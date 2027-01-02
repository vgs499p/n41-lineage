"""image/finish.sh against a stand-in for the phone's root. ORCHARD_BOOT_ENTRIES names Orchard's
boot-entries (in their install-tools-armv7.tar.gz); without it only the refusals are tested."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest

HERE = Path(__file__).resolve().parent.parent
SCRIPT = os.environ.get('ORCHARD_BOOT_ENTRIES')
SHELL = os.environ.get('FINISH_SHELL', 'sh').split()
UUID, OLD, IOS = '1a2b3c4d-0000-4000-8000-000000000001', '99999999-0000-4000-8000-000000000002', 'AAAAAAAA-0000-4000-8000-000000000003'


class Finish(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = r = Path(self.tmp.name)
        for d in ('android', 'run/orchard', 'boot/loader/entries', 'boot/old', 'boot/ios', 'usr/lib/modules/19.1/dtb', 'etc'):
            (r / d).mkdir(parents=True)
        for f in ('android/system.img', 'android/vendor.img', 'usr/lib/modules/19.1/vmlinuz',
                  'usr/lib/modules/19.1/initrd', 'usr/lib/modules/19.1/dtb/x-n41.dtb', 'boot/old/linux',
                  'boot/ios/linux', 'run/orchard/layer.tar.gz'):
            (r / f).write_bytes(f.encode())
        for name, uuid in (('old', OLD), ('ios', IOS.lower())):
            (r / f'boot/loader/entries/{name}.conf').write_text(f'title {name}\nlinux /{name}/linux\noptions root=PARTUUID={uuid} rw\n')
        self.firmware = self.bundle({'mixin.json': b'{"private": ["lib/firmware/apple/cal.bin", "lib/firmware/apple/mav5/a.mbn"], "n": {}}',
                                     'lib/firmware/apple/mav5/a.mbn': b'modem',
                                     'lib/firmware/apple/cal.bin': b'secret', 'lib/firmware/brcm/wifi.bin': b'wifi'})

    def tearDown(self):
        self.tmp.cleanup()

    def bundle(self, files):
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode='w:gz') as t:
            for name, content in files.items():
                info = tarfile.TarInfo(name)
                info.size = len(content)
                t.addfile(info, io.BytesIO(content))
        return data.getvalue()

    def finish(self, indent=None, **change):
        r = self.root
        (r / 'run/orchard/firmware.tar.gz').write_bytes(self.firmware)
        plan = {'image': {'bytes': 5, 'map': {'format': 1, 'ranges': [[0, 5], [9, 1]]}},
                'root': {'partuuid': UUID}, 'boot': {'partuuid': IOS}, 'present': [IOS], 'account': None,
                'layer': {'path': '/run/orchard/layer.tar.gz'},
                'firmware': {'path': '/run/orchard/firmware.tar.gz', 'bytes': len(self.firmware),
                             'sha256': hashlib.sha256(self.firmware).hexdigest()},
                'entry': {'id': 'android', 'title': 'Android \"12L\"', 'options': 'n41.dir=/android a=1', 'devicetree': 'x-n41.dtb'}}
        for key, value in change.items():
            plan[key] = {**plan.get(key, {}), **value}
        (r / 'run/orchard/plan.json').write_text(json.dumps(plan, indent=indent))
        done = subprocess.run([*SHELL, str(HERE / 'image/finish.sh'), str(r / 'run/orchard/plan.json')],
                              env={**os.environ, 'ROOT': str(r)}, capture_output=True, text=True)
        self.log = done.stderr
        return done.returncode, [json.loads(line) for line in done.stdout.splitlines()]

    @unittest.skipUnless(SCRIPT, 'ORCHARD_BOOT_ENTRIES is not set')
    def test_android_gets_firmware_and_the_default_entry(self):
        r = self.root
        shutil.copy(SCRIPT, r / 'run/orchard/boot-entries')
        code, events = self.finish()
        self.assertEqual(code, 0, (events, self.log))
        self.assertEqual([e.get('step') for e in events],
                         ['firmware', 'remove-old-entries', 'platform-layer', 'boot-entry', 'boot-default', None])
        self.assertEqual(events[-1], {'event': 'finished'})
        self.assertEqual(events[3]['entry'], 'android-1a2b3c4d-19.1.conf')
        entry = (r / 'boot/loader/entries/android-1a2b3c4d-19.1.conf').read_text()
        self.assertIn('title Android "12L"\n', entry)
        self.assertIn(f'options root=PARTUUID={UUID} rw n41.dir=/android a=1', entry)
        self.assertEqual((r / 'boot/android-1a2b3c4d/19.1/linux').read_bytes(), b'usr/lib/modules/19.1/vmlinuz')
        self.assertIn('default android-1a2b3c4d-*', (r / 'boot/loader/loader.conf').read_text())
        cal, wifi = r / 'usr/lib/firmware/apple/cal.bin', r / 'usr/lib/firmware/brcm/wifi.bin'
        modem = r / 'android/data/vendor/modem/a.mbn'
        self.assertEqual((modem.read_bytes(), modem.stat().st_mode & 0o777, modem.parent.stat().st_mode & 0o777), (b'modem', 0o600, 0o700))
        self.assertFalse((r / 'usr/lib/firmware/apple/mav5').exists())
        self.assertEqual(self.properties(), {'persist.sys.usb.config': 'none'})
        self.assertFalse((r / 'android/data/misc/adb').exists())
        self.assertEqual((cal.read_bytes(), cal.stat().st_mode & 0o777, wifi.stat().st_mode & 0o777), (b'secret', 0o600, 0o644))
        # The replaced system's files go; those of a partition that stays do not
        self.assertFalse((r / 'boot/loader/entries/old.conf').exists() or (r / 'boot/old').exists())
        self.assertTrue((r / 'boot/loader/entries/ios.conf').exists() and (r / 'boot/ios/linux').exists())

    def properties(self):
        data, found = (self.root / 'android/data/property/persistent_properties').read_bytes(), {}
        while data:
            self.assertEqual((data[0], data[2]), (10, 10))
            record, data = data[2:2 + data[1]], data[2 + data[1]:]
            name, rest = record[2:2 + record[1]], record[2 + record[1]:]
            self.assertEqual((rest[0], rest[1]), (18, len(rest) - 2))
            found[name.decode()] = rest[2:].decode()
        return found

    @unittest.skipUnless(SCRIPT, 'ORCHARD_BOOT_ENTRIES is not set')
    def test_usb_debugging_trusts_the_computer_that_installs(self):
        shutil.copy(SCRIPT, self.root / 'run/orchard/boot-entries')
        code, events = self.finish(usb_debugging={'key': 'QAAAAc+/=='})
        self.assertEqual(code, 0, (events, self.log))
        self.assertEqual(self.properties(), {'persist.sys.usb.config': 'adb', 'persist.vendor.adb_keep_keys': '1'})
        keys = self.root / 'android/data/misc/adb/adb_keys'
        self.assertEqual((keys.read_text(), keys.stat().st_mode & 0o777), ('QAAAAc+/== lineage-idevice\n', 0o640))

    def test_a_strange_debugging_key_is_refused(self):
        self.refused('plan-invalid', usb_debugging={'key': 'x y'})

    def refused(self, code, **change):
        status, events = self.finish(**change)
        self.assertEqual((status, events[-1]['event'], events[-1]['code']), (1, 'error', code), self.log)
        self.assertFalse(list((self.root / 'boot/loader/entries').glob('android*')))

    def test_an_image_for_another_device_is_refused(self):
        self.refused('wrong-device', entry={'devicetree': 'x-n42.dtb'})

    def test_damaged_firmware_is_refused(self):
        self.refused('firmware-mismatch', firmware={'sha256': '0' * 64})

    def test_firmware_can_not_write_elsewhere(self):
        for name in ('etc/passwd', 'lib/firmware/../../etc/passwd'):
            self.firmware = self.bundle({name: b'x'})
            self.refused('unsafe-archive')

    def test_a_plan_spread_over_lines_reads_too(self):
        self.refused('wrong-device', indent=1, entry={'devicetree': 'x-n42.dtb'})


if __name__ == '__main__':
    unittest.main()
