import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))
import tuxidroid  # noqa: E402

STATES = {'working', 'partly', 'untested', 'missing', 'none'}
FEATURES = {'display', 'touch', 'gpu', 'buttons', 'backlight', 'wifi', 'bluetooth', 'speaker', 'microphone',
            'cellular', 'sensors', 'camera', 'battery', 'sleep'}
UUID = '0a1b2c3d-04'


class Ports(unittest.TestCase):
    def test_every_port_is_complete(self):
        for board, p in tuxidroid.ports().items():
            with self.subTest(board):
                self.assertEqual(p['board'], board)
                self.assertIn(p['status'], ('started', 'experimental', 'daily'))
                self.assertTrue(p['maintainers'])
                self.assertEqual(set(p['features']), FEATURES)
                self.assertLessEqual(set(p['features'].values()), STATES)
                self.assertNotIn('root=', p['boot']['options'])  # the installer finds it
                self.assertNotIn('\n', p['boot']['options'])
                self.assertRegex(p['version'], r'^[0-9a-zA-Z.-]+$')


@unittest.skipUnless(shutil.which('zstd') and shutil.which('sha256sum'), 'needs zstd and sha256sum')
class Install(unittest.TestCase):
    """install.sh on a folder that looks like a device with Orchard Linux."""

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root, self.image = Path(t.name, 'root'), Path(t.name, 'image')
        for d in ('etc/orchard', 'proc/device-tree', 'boot/loader/entries', 'lib/firmware/apple/sgx543-n41'):
            (self.root / d).mkdir(parents=True)
        (self.root / 'lib/firmware/apple/sgx543-n41/gl-event.pds').touch()
        (self.root / 'etc/orchard/boot-entry').write_text(f'title=Linux\noptions=quiet root=PARTUUID={UUID} rw\n')
        (self.root / 'boot/loader/entries/arch.conf').write_text('linux\n')
        self.device('n41')
        self.make('one')

    def device(self, board):
        (self.root / 'proc/device-tree/compatible').write_bytes(f'apple,{board}ap\0apple,s5l8950x\0'.encode())

    def make(self, text):
        self.image.mkdir(exist_ok=True)
        p = tuxidroid.port('n41')
        p['boot']['free_mib'] = 1
        for n in ('system', 'vendor'):
            (self.image / f'{n}.img.zst').write_bytes(subprocess.run(['zstd', '-c'], input=f'{n} {text}'.encode(), capture_output=True, check=True).stdout)
        for n in ('zImage', 'n41.dtb', 'initramfs.cpio'):
            (self.image / n).write_text(f'{n} {text}')
        (self.image / 'image.conf').write_text(tuxidroid.conf(p))
        names = ['system.img.zst', 'vendor.img.zst', 'zImage', 'n41.dtb', 'initramfs.cpio', 'image.conf']
        (self.image / 'SHA256SUMS').write_text(''.join(f'{hashlib.sha256((self.image / n).read_bytes()).hexdigest()}  {n}\n' for n in names))

    def run_it(self, path=os.environ['PATH']):
        return subprocess.run(['/bin/sh', str(HERE / 'installer/install.sh'), str(self.image)], env={'ROOT': str(self.root), 'PATH': path},
                              capture_output=True, text=True)

    def refused(self, why):
        r = self.run_it()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(why, r.stderr)
        self.assertFalse((self.root / 'android').exists())
        self.assertEqual([p.name for p in (self.root / 'boot/loader/entries').iterdir()], ['arch.conf'])

    def test_adds_android_and_leaves_linux(self):
        r = self.run_it()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('ENTRY tuxidroid-0a1b2c3d-19.1', r.stdout)
        self.assertEqual((self.root / 'android/system.img').read_text(), 'system one')
        entry = (self.root / 'boot/loader/entries/tuxidroid-0a1b2c3d-19.1.conf').read_text()
        self.assertIn(f'options root=PARTUUID={UUID} n41.dir=/android ', entry)
        for line in entry.splitlines():
            if line.split()[0] in ('linux', 'initrd', 'devicetree'):
                self.assertTrue((self.root / 'boot' / line.split()[1].lstrip('/')).is_file(), line)
        self.assertEqual((self.root / 'boot/loader/entries/arch.conf').read_text(), 'linux\n')

    @unittest.skipUnless(sys.version_info >= (3, 14), 'needs Python 3.14')
    def test_unpacks_without_the_zstd_command(self):
        """As on Orchard's Alpine. The image has a hole, and ends in one."""
        whole = b'a' * 5000 + bytes(3 << 20) + b'b' * 77 + bytes(2 << 20)
        (self.image / 'system.img.zst').write_bytes(subprocess.run(['zstd', '-c'], input=whole, capture_output=True, check=True).stdout)
        sums = self.image / 'SHA256SUMS'
        sums.write_text(''.join(f'{tuxidroid.sha256(self.image / n)}  {n}\n' for n in [x.split()[1] for x in sums.read_text().splitlines()]))
        tools = self.root / 'tools'
        tools.mkdir()
        for n in ('sh', 'sed', 'tr', 'grep', 'sha256sum', 'df', 'awk', 'ls', 'mkdir', 'cat', 'cp', 'mv', 'sync'):
            (tools / n).symlink_to(shutil.which(n))
        (tools / 'python3').symlink_to(sys.executable)
        r = self.run_it(str(tools))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.root / 'android/system.img').read_bytes(), whole)

    def test_update_keeps_the_data(self):
        self.run_it()
        (self.root / 'android/data').mkdir()
        (self.root / 'android/data/photo').write_text('mine')
        self.make('two')
        self.assertEqual(self.run_it().returncode, 0)
        self.assertEqual((self.root / 'android/system.img').read_text(), 'system two')
        self.assertEqual((self.root / 'android/data/photo').read_text(), 'mine')
        self.assertEqual(list(self.root.rglob('*.new')), [])

    def test_refuses_another_device(self):
        self.device('n42')
        self.refused('not for this device')

    def test_refuses_damaged_files(self):
        (self.image / 'vendor.img.zst').write_bytes(b'x')
        self.refused('damaged')

    def test_refuses_without_the_firmware(self):
        (self.root / 'lib/firmware/apple/sgx543-n41/gl-event.pds').rename(self.root / 'elsewhere')
        self.refused('lacks')

    def test_refuses_a_system_orchard_did_not_install(self):
        (self.root / 'etc/orchard/boot-entry').rename(self.root / 'elsewhere')
        self.refused('not a system Orchard installed')


if __name__ == '__main__':
    unittest.main()
