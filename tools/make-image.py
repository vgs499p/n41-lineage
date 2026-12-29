#!/usr/bin/env python3
"""Make a port's fetched builds into what the app installs: one ext4 image and its manifest.

  tools/make-image.py BOARD FOLDER OUTPUT --busybox FILE [--url URL]

FOLDER is what `tuxidroid.py fetch` made. OUTPUT gets root.blocks.zst, root.map.json,
release-armv7.toml and index.toml, in the form Orchard's installers read. FILE is a static
busybox for the device: the one in the initrd of Orchard's platform layer (`--layer` takes it from
that archive). URL is where the files will be; without it the manifest names the local ones.
Needs e2fsprogs and zstd. No root and no container.
"""
import argparse
import gzip
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))
import tuxidroid  # noqa: E402

BLOCK = 4096
APPLETS = ('awk basename cat chmod chown cmp cp cut date dd df dirname find grep gzip head ln ls mkdir mount mv od '
           'reboot rm rmdir sed sh sha256sum sleep sort sync tail tar tr umount uname wc').split()
# The features are Orchard's own image recipe's (boot/root-image), whatever this computer's defaults are
CONFIG = '''[defaults]
\tbase_features = sparse_super,large_file,filetype,resize_inode,dir_index,ext_attr
\tdefault_mntopts = acl,user_xattr
\tenable_periodic_fsck = 0
\tblocksize = 4096
\tinode_size = 256
\tinode_ratio = 16384
[fs_types]
\text4 = {
\t\tfeatures = has_journal,extent,huge_file,flex_bg,metadata_csum,metadata_csum_seed,64bit,dir_nlink,extra_isize,orphan_file
\t}
'''


def e2(name):
    """e2fsprogs is not on the PATH on macOS (Homebrew)."""
    found = shutil.which(name, path=f'/opt/homebrew/opt/e2fsprogs/sbin:/usr/local/opt/e2fsprogs/sbin:{os.environ["PATH"]}:/usr/sbin:/sbin')
    return found or sys.exit(f'{name} is missing: install e2fsprogs')


def out(*argv, **kw):
    return subprocess.run([str(a) for a in argv], check=True, stdout=subprocess.PIPE, text=True, **kw).stdout


def busybox_of(layer):
    """bin/busybox out of the initrd (a gzip cpio, newc) in Orchard's platform layer."""
    with tarfile.open(layer) as t:
        initrd = next(m for m in t if re.fullmatch(r'usr/lib/modules/[^/]+/initrd', m.name))
        data = gzip.decompress(t.extractfile(initrd).read())
    at = 0
    while data[at:at + 6] == b'070701':
        size, length = int(data[at + 54:at + 62], 16), int(data[at + 94:at + 102], 16)
        name = data[at + 110:at + 110 + length - 1].decode()
        start = at + 110 + length + (-(110 + length) % 4)
        if name.removeprefix('./') == 'bin/busybox':
            return data[start:start + size]
        at = start + size + (-size % 4)
    sys.exit(f'{layer}: no busybox in its initrd')


def tree(p, folder, stage, busybox):
    """The files of the partition. /boot, /proc and the others are only places to mount on."""
    boot = p['boot']
    for d in ('android/data', 'boot', 'dev', 'proc', 'run', 'sys', 'etc/orchard', 'usr/bin', 'usr/lib/firmware'):
        (stage / d).mkdir(parents=True)
    for link in ('bin', 'sbin', 'lib'):
        (stage / link).symlink_to('usr/lib' if link == 'lib' else 'usr/bin')
    for name in ('system', 'vendor'):
        subprocess.run(['zstd', '-dqf', '--sparse', str(folder / f'{name}.img.zst'), '-o', str(stage / f'android/{name}.img')], check=True)
    kernel = stage / 'usr/lib/modules' / p['version']
    (kernel / 'dtb').mkdir(parents=True)
    shutil.copy(folder / boot['kernel'], kernel / 'vmlinuz')
    shutil.copy(folder / boot['initramfs'], kernel / 'initrd')
    shutil.copy(folder / boot['dtb'], kernel / 'dtb' / boot['tree'])
    (stage / 'usr/bin/busybox').write_bytes(busybox)
    for a in APPLETS:
        (stage / 'usr/bin' / a).symlink_to('busybox')
    shutil.copy(HERE / 'image/finish.sh', stage / 'usr/bin/python3')
    shutil.copy(HERE / 'image/init.sh', stage / 'usr/bin/init')
    for f in ('busybox', 'python3', 'init'):
        (stage / 'usr/bin' / f).chmod(0o755)
    (stage / 'etc/os-release').write_text(f'ID=android\nNAME="Android"\nVERSION_ID={p["android"]}\nPRETTY_NAME="{title(p)}"\n')
    (stage / 'etc/orchard/release.json').write_text(json.dumps({'distro': 'android', 'version': p['version'], 'board': p['board']}) + '\n')
    (stage / 'usr/lib/firmware/README').write_text('The installer puts Apple\'s firmware here, from their own download.\n')


def title(p):
    return f'{p["system"]} {p["version"]} (Android {p["android"]})'


def used(image):
    """(all blocks, [[first, count], ...] in use), checked against the superblock's free count."""
    text = out(e2('dumpe2fs'), image, stderr=subprocess.DEVNULL)
    total, free_count = (int(re.search(rf'^{n}:\s+(\d+)', text, re.M)[1]) for n in ('Block count', 'Free blocks'))
    free = []
    for line in re.findall(r'^\s+Free blocks: (.*)$', text, re.M):
        for part in filter(None, (w.strip() for w in line.split(','))):
            low, _, high = part.partition('-')
            free.append((int(low), int(high or low)))
    if sum(h - low + 1 for low, h in free) != free_count:
        sys.exit('The free blocks do not add up')
    ranges, at = [], 0
    for low, high in sorted(free) + [(total, total)]:
        if low > at:
            ranges.append([at, low - at])
        at = high + 1
    return total, ranges


def pack(image, ranges, target):
    with open(target, 'wb') as f, open(image, 'rb') as i:
        z = subprocess.Popen(['zstd', '-q', '-T0', '-12', '--long=25', '-c'], stdin=subprocess.PIPE, stdout=f)
        for first, count in ranges:
            i.seek(first * BLOCK)
            left = count * BLOCK
            while left:
                b = i.read(min(4 << 20, left))
                z.stdin.write(b)
                left -= len(b)
        z.stdin.close()
        if z.wait():
            sys.exit('zstd failed')


def receipt(path, url, **more):
    where = f'{url.rstrip("/")}/{path.name}' if url else path.resolve().as_uri()
    values = {'url': where, 'bytes': path.stat().st_size, 'sha256': tuxidroid.sha256(path), **more}
    return ''.join(f'{k} = {json.dumps(v)}\n' for k, v in values.items())


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('board')
    a.add_argument('folder', type=Path)
    a.add_argument('output', type=Path)
    g = a.add_mutually_exclusive_group(required=True)
    g.add_argument('--busybox', type=Path)
    g.add_argument('--layer', type=Path)
    a.add_argument('--url')
    a.add_argument('--build', default='local', help='what the app calls this build')
    o = a.parse_args()
    p = tuxidroid.port(o.board)
    tuxidroid.check(o.folder, o.board)
    o.output.mkdir(parents=True, exist_ok=True)
    busybox = o.busybox.read_bytes() if o.busybox else busybox_of(o.layer)
    with tempfile.TemporaryDirectory(dir=o.output) as tmp:
        stage, image, config = Path(tmp) / 'root', Path(tmp) / 'root.img', Path(tmp) / 'mke2fs.conf'
        stage.mkdir()
        tree(p, o.folder, stage, busybox)
        files = [f for f in stage.rglob('*')]
        size = sum(f.stat().st_blocks * 512 for f in files if f.is_file() and not f.is_symlink())
        config.write_text(CONFIG)
        # Room for the filesystem's own structures; the device grows it to its partition
        out(e2('mke2fs'), '-q', '-F', '-t', 'ext4', '-b', BLOCK, '-m', 0, '-L', 'root', '-E',
            'nodiscard,lazy_itable_init=0,lazy_journal_init=0,root_owner=0:0', '-d', stage, image,
            (size + size // 4 + (512 << 20)) // BLOCK, env={**os.environ, 'MKE2FS_CONFIG': str(config)})
        # Everything is root's, whoever made the image
        owners = ''.join(f'sif "/{f.relative_to(stage)}" {k} 0\n' for f in files for k in ('uid', 'gid'))
        subprocess.run([e2('debugfs'), '-w', '-f', '-', str(image)], input=owners, text=True, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(stage)
        out(e2('e2fsck'), '-fn', image, stderr=subprocess.DEVNULL)
        total, ranges = used(image)
        pack(image, ranges, o.output / 'root.blocks.zst')
    restored = sum(n for _, n in ranges) * BLOCK
    maps = o.output / 'root.map.json'
    maps.write_text(json.dumps({'format': 1, 'block_size': BLOCK, 'blocks': total, 'restored_bytes': restored, 'ranges': ranges}))
    manifest = o.output / 'release-armv7.toml'
    manifest.write_text(f'''schema = 2
kind = "orchard.install"
distro = "android"
name = {json.dumps(title(p))}
version = {json.dumps(o.build)}
architecture = "armv7"
cmdline = {json.dumps('rootwait ' + p['boot']['options'])}
boards = {json.dumps([o.board])}

[install]
base = "none"
minimum_bytes = {restored + (1 << 30)}
recommended_bytes = {restored + (4 << 30)}

[root]
{receipt(o.output / 'root.blocks.zst', o.url, compression='zstd', format='blocks', expanded_bytes=restored, members=len(files))}
[root.map]
{receipt(maps, o.url)}''')
    row = receipt(manifest, o.url)
    (o.output / 'index.toml').write_text(f'schema = 2\nkind = "orchard.index"\ndistro = "android"\n\n[release]\n{row}\n[releases.armv7]\n{row}')
    print(f'{title(p)} for the {o.board}: {restored / 1e9:.2f} GB, {(o.output / "root.blocks.zst").stat().st_size / 1e6:.0f} MB to download')


if __name__ == '__main__':
    main()
