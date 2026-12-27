"""launcher.py opens the new launcher when it is there, and its own window when that one cannot start."""
import os, stat, sys, tempfile, unittest
from unittest import mock
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
try:
    import launcher
except ImportError:     # no Tk (the build container)
    launcher = None


@unittest.skipUnless(launcher, 'needs Tk')
class NewLauncher(unittest.TestCase):
    def app(self, text, mode=0o755):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        p = os.path.join(d.name, 'a b.AppImage')
        with open(p, 'w') as f:
            f.write('#!/bin/sh\n' + text)
        os.chmod(p, mode)
        return p

    def test_it_runs_with_the_port_folder_and_the_arguments(self):
        a = self.app('echo "$DES_ROOT|$1" > "$0.out"\n')
        self.assertEqual(launcher.new_launcher(['--steam'], a), 0)
        with open(a + '.out') as f:
            self.assertEqual(f.read().strip(), launcher.ROOT + '|--steam')

    def test_the_old_window_opens_when_it_cannot(self):
        with mock.patch('sys.stderr'):
            self.assertIsNone(launcher.new_launcher([], self.app('exit 1\n')))
        self.assertIsNone(launcher.new_launcher([], self.app('exit 0\n', 0o644)))
        self.assertIsNone(launcher.new_launcher([], '/nowhere/x.AppImage'))

    def test_the_old_window_can_be_asked_for(self):
        a = self.app('exit 0\n')
        self.assertIsNone(launcher.new_launcher(['--classic'], a))
        with mock.patch.dict(os.environ, DES_CLASSIC_LAUNCHER='1'):
            self.assertIsNone(launcher.new_launcher([], a))


if __name__ == '__main__':
    unittest.main()
