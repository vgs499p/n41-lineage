#!/usr/bin/env python3
"""Android beside iOS, on devices that Orchard Linux starts.

  tuxidroid.py list                 the ports there are
  tuxidroid.py fetch BOARD          make an install image from the port's newest builds
  tuxidroid.py install BOARD        put it on the device, which has to be running Orchard Linux
  tuxidroid.py start BOARD          start Android on it

What follows "--" goes to Orchard's tool, such as: start n41 -- --ios-key FILE

Needs Python 3.11 and Orchard's tool (https://orchardlinux.org/).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tomllib
import urllib.request

HERE = Path(__file__).resolve().parent
CACHE = Path(os.environ.get('TUXIDROID_CACHE') or Path.home() / '.cache/tuxidroid')
IMAGES = ('system.img.zst', 'vendor.img.zst')
REMOTE = '/var/tmp/tuxidroid'


def ports():
    return {p.parent.name: tomllib.loads(p.read_text()) for p in sorted((HERE / 'devices').glob('*/port.toml'))}


def port(board):
    known = ports()
    if board not in known:
        sys.exit(f'There is no port for {board}. Ports: {", ".join(known)}. docs/porting.md says how to make one.')
    return known[board]


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def get(url):
    headers = {'User-Agent': 'tuxidroid'}
    if url.startswith('https://api.github.com/') and os.environ.get('GH_TOKEN'):
        headers['Authorization'] = 'Bearer ' + os.environ['GH_TOKEN']
    return urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60)


def release(repo, tag):
    with get(f'https://api.github.com/repos/{repo}/releases/tags/{tag}') as r:
        return {a['name']: a for a in json.load(r)['assets']}


def download(asset, target):
    """GitHub's own checksum decides whether a file is complete and whether a kept one is still current."""
    kind, _, want = (asset.get('digest') or '').partition(':')
    if kind != 'sha256':
        sys.exit(f'{asset["name"]}: GitHub gives no checksum for it')
    if target.exists() and sha256(target) == want:
        return want
    print(f'Downloading {asset["name"]} ({asset["size"] / 1e6:.0f} MB)', flush=True)
    part = target.with_name(target.name + '.part')
    with get(asset['browser_download_url']) as r, open(part, 'wb') as f:
        shutil.copyfileobj(r, f, 1 << 20)
    if sha256(part) != want:
        sys.exit(f'{asset["name"]} arrived damaged. Try again.')
    part.replace(target)
    return want


def conf(p):
    """What install.sh reads: one name=value a line; only "needs" repeats."""
    boot = p['boot']
    values = [('board', p['board']), ('title', f'{p["system"]} {p["version"]} (Android {p["android"]})'),
              ('version', p['version'])]
    values += [(k, boot[k]) for k in ('kernel', 'dtb', 'initramfs', 'architecture', 'free_mib', 'options')]
    values += [('needs', n) for n in boot.get('needs', [])]
    return ''.join(f'{k}={v}\n' for k, v in values)


def fetch(board, out=None):
    p = port(board)
    out = Path(out) if out else CACHE / board
    out.mkdir(parents=True, exist_ok=True)
    b, sums = p['builds'], {}
    for tag, names in ((b['kernel'], [p['boot'][k] for k in ('kernel', 'dtb', 'initramfs')]), (b['images'], IMAGES)):
        assets = release(b['repo'], tag)
        missing = [n for n in names if n not in assets]
        if missing:
            sys.exit(f'{b["repo"]}, release {tag}: no {", ".join(missing)}')
        for n in names:
            sums[n] = download(assets[n], out / n)
    (out / 'image.conf').write_text(conf(p))
    shutil.copy(HERE / 'installer/install.sh', out / 'install.sh')
    for n in ('image.conf', 'install.sh'):
        sums[n] = sha256(out / n)
    (out / 'SHA256SUMS').write_text(''.join(f'{s}  {n}\n' for n, s in sorted(sums.items())))
    print(f'The image is ready: {out}')
    return out


def check(folder, board):
    lines = [line.split('  ', 1) for line in (folder / 'SHA256SUMS').read_text().splitlines()]
    wrong = [n for s, n in lines if not (folder / n).is_file() or sha256(folder / n) != s]
    if wrong:
        sys.exit(f'Damaged or missing in {folder}: {", ".join(wrong)}')
    if f'board={board}\n' not in (folder / 'image.conf').read_text():
        sys.exit(f'{folder} is not an image for the {board}')
    return [n for _, n in lines] + ['SHA256SUMS']


def orchard(board, command, *args, **kw):
    tool = shutil.which('orchard')
    if not tool:
        sys.exit("Orchard's tool is not installed: https://orchardlinux.org/")
    return subprocess.run([tool, command, '--device', board, *args], **kw)


def confirm(text, yes):
    if not yes and input(text + ' [y/N] ').strip().lower() not in ('y', 'yes'):
        sys.exit('Nothing was changed.')


def install(board, image, yes):
    p = port(board)
    folder = Path(image) if image else fetch(board)
    names = check(folder, board)
    if orchard(board, 'exec', '--', 'test', '-r', '/etc/orchard/boot-entry').returncode:
        sys.exit(f'The {p["name"]} has to be connected and running an installed Orchard Linux.\n'
                 'Install one with `orchard install`, start it with `orchard launch`, then try again.')
    confirm(f'{p["name"]}: add {p["system"]} {p["version"]} ({p["status"]}) beside its Linux? '
            'iOS, Linux and the partitions stay as they are.', yes)
    if orchard(board, 'exec', '--', 'mkdir', '-p', REMOTE).returncode:
        sys.exit('Could not make a folder on the device.')
    for n in names:
        print(f'Copying {n}', flush=True)
        if orchard(board, 'push', str(folder / n), f'{REMOTE}/{n}').returncode:
            sys.exit(f'Copying {n} failed. Run this again.')
    # sudo or doas without a password, or say what to type: a password belongs on the device only
    has_sudo = orchard(board, 'exec', '--', 'test', '-x', '/usr/bin/sudo').returncode == 0
    command = ['sudo' if has_sudo else 'doas', 'sh', f'{REMOTE}/install.sh', REMOTE]
    if orchard(board, 'exec', '--', command[0], '-n', *command[1:]).returncode:
        sys.exit('The files are on the device. If it only asked for a password, finish there:\n'
                 f'  orchard shell --device {board}\n  {" ".join(command)}')
    print(f'Done. The copied files are still in {REMOTE} on the device.\n'
          f'Now run: ./tuxidroid.py start {board}')


def start(board, extra):
    """m1n1's boot manager takes the entry's name; the Linux on the device knows it."""
    port(board)
    r = orchard(board, 'exec', '--', 'cat', '/android/entry', text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    kept = CACHE / f'{board}.entry'
    if r.returncode == 0:
        kept.parent.mkdir(parents=True, exist_ok=True)
        kept.write_text(r.stdout)
    entry = kept.read_text().strip() if kept.exists() else ''
    if not re.fullmatch(r'tuxidroid-[0-9a-zA-Z.-]+', entry):
        sys.exit('This computer does not know the entry yet. Start Orchard Linux on the device '
                 '(`orchard launch`) and run this again.')
    if r.returncode == 0:
        sys.exit('Orchard Linux is running. Restart the device into iOS, then run this again.')
    sys.exit(orchard(board, 'launch', '--entry', entry, *extra).returncode)


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = a.add_subparsers(dest='do', required=True)
    s.add_parser('list')
    for name in ('fetch', 'install', 'start'):
        c = s.add_parser(name)
        c.add_argument('board')
        if name == 'fetch':
            c.add_argument('--output', help='folder for the image')
        if name == 'install':
            c.add_argument('--image', help='an image made or downloaded before')
            c.add_argument('--yes', action='store_true', help='do not ask')
    argv, extra = sys.argv[1:], []
    if '--' in argv:
        argv, extra = argv[:argv.index('--')], argv[argv.index('--') + 1:]
    o = a.parse_args(argv)
    if extra and o.do != 'start':
        a.error('only "start" takes options for Orchard\'s tool')
    if o.do == 'list':
        for board, p in ports().items():
            print(f'{board:8}{p["name"]:24}{p["system"]} {p["version"]:8}{p["status"]}')
    elif o.do == 'fetch':
        fetch(o.board, o.output)
    elif o.do == 'install':
        install(o.board, o.image, o.yes)
    else:
        start(o.board, extra)


if __name__ == '__main__':
    main()
