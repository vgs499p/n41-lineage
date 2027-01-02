from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE / 'tools'))
import images  # noqa: E402

STATES = {'working', 'partly', 'untested', 'missing', 'none'}
FEATURES = {'display', 'touch', 'gpu', 'buttons', 'backlight', 'wifi', 'bluetooth', 'speaker', 'microphone',
            'cellular', 'sensors', 'camera', 'battery', 'sleep'}


class Ports(unittest.TestCase):
    def test_every_port_is_complete(self):
        for board, p in images.ports().items():
            with self.subTest(board):
                self.assertEqual(p['board'], board)
                self.assertIn(p['status'], ('started', 'experimental', 'daily'))
                self.assertTrue(p['maintainers'])
                self.assertEqual(set(p['features']), FEATURES)
                self.assertLessEqual(set(p['features'].values()), STATES)
                self.assertNotIn('root=', p['boot']['options'])  # the installer finds it
                self.assertNotIn('\n', p['boot']['options'])
                self.assertRegex(p['version'], r'^[0-9a-zA-Z.-]+$')


if __name__ == '__main__':
    unittest.main()
