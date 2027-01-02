#!/usr/bin/env python3
"""The Android ports and their newest builds.

  images.py list            the ports there are
  images.py fetch BOARD     download a port's newest builds, for make-image.py

Needs Python 3.11.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tomllib
import urllib.request

HERE = Path(__file__).resolve().parent.parent
CACHE = Path(os.environ.get('LINEAGE_IDEVICE_CACHE') or Path.home() / '.cache/lineage-idevice')
IMAGES = ('system.img.zst', 'vendor.img.zst')


def ports():
    return {p.parent.name: tomllib.loads(p.read_text()) for p in sorted((HERE.parent / 'devices').glob('*/port.toml'))}


def port(board):
    known = ports()
    if board not in known:
        sys.exit(f'There is no port for {board}. Ports: {", ".join(known)}. docs/porting.md says how to make one.')
    return known[board]


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def get(url):
    headers = {'User-Agent': 'lineage-idevice'}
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
    """What make-image.py reads: one name=value a line; only "needs" repeats."""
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
    sums['image.conf'] = sha256(out / 'image.conf')
    (out / 'SHA256SUMS').write_text(''.join(f'{s}  {n}\n' for n, s in sorted(sums.items())))
    print(f'The builds are ready: {out}')
    return out


def check(folder, board):
    lines = [line.split('  ', 1) for line in (folder / 'SHA256SUMS').read_text().splitlines()]
    wrong = [n for s, n in lines if not (folder / n).is_file() or sha256(folder / n) != s]
    if wrong:
        sys.exit(f'Damaged or missing in {folder}: {", ".join(wrong)}')
    if f'board={board}\n' not in (folder / 'image.conf').read_text():
        sys.exit(f'{folder} is not an image for the {board}')
    return [n for _, n in lines] + ['SHA256SUMS']


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = a.add_subparsers(dest='do', required=True)
    s.add_parser('list')
    c = s.add_parser('fetch')
    c.add_argument('board')
    c.add_argument('--output', help='folder for the builds')
    o = a.parse_args()
    if o.do == 'list':
        for board, p in ports().items():
            print(f'{board:8}{p["name"]:24}{p["system"]} {p["version"]:8}{p["status"]}')
    else:
        fetch(o.board, o.output)


if __name__ == '__main__':
    main()
