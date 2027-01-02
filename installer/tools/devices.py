#!/usr/bin/env python3
"""Writes docs/devices.md: tools/devices.py ORCHARD_CHECKOUT [--check]

For every Apple device Orchard knows: what Android could use there in theory. That is what Orchard's
Linux drives on it (devices/*/device.toml), and for devices with a port here, what the port says.
"""
from pathlib import Path
import sys
import tomllib

HERE = Path(__file__).resolve().parents[1]
# our column: Orchard's features behind it, and the port.toml key
COLUMNS = {
    'Screen': (['display'], 'display'), 'Touch': (['touch'], 'touch'),
    'GPU': (['gpu_desktop'], 'gpu'), 'Storage': (['storage_read', 'storage_write'], None),
    'Wi-Fi': (['wifi'], 'wifi'), 'Bluetooth': (['bluetooth_audio', 'bluetooth_input'], 'bluetooth'),
    'Speaker': (['audio_output'], 'speaker'), 'Mic': (['audio_input'], 'microphone'),
    'Mobile data': (['cellular'], 'cellular'), 'Rotation': (['accelerometer'], 'sensors'),
    'Camera': (['camera'], 'camera'), 'Battery': (['battery'], 'battery'),
    'Sleep': (['suspend', 'resume'], 'sleep'),
}
LINUX = {'working': '🐧', 'untested': '🤔', 'missing': '❌', 'none': '–'}
ANDROID = {'working': '✅', 'partly': '🟡', 'untested': '🤔', 'missing': '❌', 'none': '–'}
WORST = ['missing', 'untested', 'working', 'none']
START = ['display', 'touch', 'storage_read', 'storage_write']


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    orchard = Path(sys.argv[1])
    toml = lambda p: tomllib.loads(p.read_text())
    chips = {c['cpid']: c for c in map(toml, sorted((orchard / 'chips').glob('*.toml'))) if 'cpid' in c}
    ports = {p.parent.name: toml(p) for p in (HERE.parent / 'devices').glob('*/port.toml')}
    groups, unknown = {}, []
    for f in sorted((orchard / 'devices').glob('*/device.toml')):
        d = toml(f)
        board, about = f.parent.name, d['device']
        if not about.get('apple_products'):
            continue
        chip = chips.get(d.get('match', {}).get('dfu', {}).get('chip'))
        platform = d.get('kernel', {}).get('platform')
        if 'features' not in d or not chip or not platform:
            unknown.append(f'{about["name"]} (`{board}`)')
            continue
        have, cells = d['features'], []
        port = ports.get(board)
        for need, key in COLUMNS.values():
            if port and key:
                cells.append(ANDROID[port['features'][key]])
            else:
                states = [have.get(n, 'missing') for n in need]
                cells.append(LINUX[min(states, key=WORST.index)])
        start = [have.get(n, 'missing') for n in START]
        if port:
            verdict = f'**Has a port** ({port["status"]})'
        elif 'none' in start:
            verdict = 'No touchscreen'
        elif 'missing' in start:
            verdict = 'Not yet: ' + ', '.join(n.replace('_', ' ') for n, s in zip(START, start) if s == 'missing')
        elif set(start) == {'working'} and have.get('gpu_desktop') == 'working':
            verdict = 'Good candidate'
        elif set(start) == {'working'}:
            verdict = 'Possible, GPU ' + ('untested' if have.get('gpu_desktop') == 'untested' else 'missing')
        else:
            verdict = 'Possible, basics untested'
        order = (not port, not verdict.startswith('Good'), not verdict.startswith('Possible, GPU'), not verdict.startswith('Possible'), about['name'])
        groups.setdefault(platform, []).append((order, about['name'], board, chip['name'], verdict, cells))
    titles = {
        'apple-armv7': ('32-bit: A5, A5X, A6, A6X', 'Android 12L is the version to aim for: the newest one the iPhone 5 port has been shown to run, and its '
                        'SurfaceFlinger still draws with OpenGL ES 2.0, all this GPU has. The iPhone 5 port\'s kernel, GPU driver and hardware code are the place to start from. '
                        'A5 devices have only 512 MB of memory (the A5X has 1 GB), below what Android 12L is made for; expect trouble there.'),
        'apple-4k': ('64-bit, 4 KB pages: A7, A8, A8X', 'LineageOS 24.0 (Android 17) is the version to aim for; it runs on 4 KB and 16 KB pages alike. Nobody has started a 64-bit port here yet: the first port has to build the 64-bit images '
                     'and a GPU driver for Android. Most of these have 1 GB of memory, so Android Go settings are a must.'),
        'apple-16k': ('64-bit, 16 KB pages: A9 and later', 'Orchard\'s kernel for these uses 16 KB memory pages. LineageOS 24.0 (Android 17) is the version to aim for; Android supports such pages from version 15 on, and apps '
                      'with native code have to be built for it, so some older ones won\'t start. Nobody has started one here yet.'),
    }
    out = ['# What every device could do', '',
           'Made by `tools/devices.py` from [Orchard Linux\'s device descriptions]'
           '(https://github.com/OrchardLinux/orchard/tree/main/devices) and the ports in `devices/`. Don\'t edit it by hand.', '',
           '**This is theory for every device without a port.** Android can only use hardware that the Linux kernel has a driver for, and '
           'each part also needs its Android side written once. So 🐧 means "the hard half exists", not "works in Android".', '',
           '| Sign | Means |', '|---|---|',
           '| ✅ | Seen working in Android on this device |', '| 🟡 | Works partly in Android; the port\'s `port.toml` says how |',
           '| 🐧 | Works in Orchard Linux on this device: possible in Android |', '| 🤔 | There is a driver, but nobody tried it on this device |',
           '| ❌ | No driver yet |', '| – | The device doesn\'t have it |', '',
           '**Good candidate** means screen, touch, storage and GPU all work in Linux today. Start there.', '']
    for key, (title, text) in titles.items():
        rows = sorted(groups.get(key, []))
        out += [f'## {title}', '', text, '', '| Device | Board | Chip | Port | ' + ' | '.join(COLUMNS) + ' |', '|---' * (4 + len(COLUMNS)) + '|']
        out += [f'| {name} | `{board}` | {chip} | {verdict} | ' + ' | '.join(cells) + ' |' for _, name, board, chip, verdict, cells in rows]
        out += ['']
    out += ['## Not started in Linux yet', '', 'They need a Linux port, or a kernel, first: ' + ', '.join(sorted(unknown)) + '.', '']
    lost = set(groups) - set(titles)
    if lost:
        sys.exit(f'platforms without a chapter: {lost}')
    text, target = '\n'.join(out), HERE / 'docs/devices.md'
    if '--check' in sys.argv:
        sys.exit(0 if target.read_text() == text else 'docs/devices.md is not current: run tools/devices.py')
    target.write_text(text)
    print({k: len(v) for k, v in groups.items()}, len(unknown), 'unknown')


if __name__ == '__main__':
    main()
