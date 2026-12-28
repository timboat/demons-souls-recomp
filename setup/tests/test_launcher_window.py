"""The launcher window's AppImage beside a native Linux build (setup/update.py): when it is downloaded, that it can run,
and that nothing here ever fails a build. Runs on Windows too, with the system's name replaced."""
import hashlib, io, os, stat, sys, tempfile, unittest
from contextlib import redirect_stdout
from unittest import mock
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import dl, progress, update   # noqa: E402
NEW = b'\x7fELF----AI\x02 new'


def rel(data=NEW, name=update.LINUX_ASSET):
    return {'tag_name': 'v9', 'assets': [
        {'name': update.LAUNCHER_ASSET, 'browser_download_url': 'win', 'digest': 'sha256:' + '0' * 64},
        {'name': name, 'browser_download_url': 'linux', 'size': len(data),
         'digest': 'sha256:' + hashlib.sha256(data).hexdigest()}]}


class LinuxLauncher(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = t.name
        os.makedirs(os.path.join(self.root, 'port', 'build_linux'))
        self.app = os.path.join(self.root, update.LINUX_LAUNCHER)
        self.urls = []

        def fetch(url, dest, sha, *a, **k):
            self.urls.append(url)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest, 'wb') as f:
                f.write(NEW)

        for p in (mock.patch.object(update.sys, 'platform', 'linux'), mock.patch.object(dl, 'fetch', fetch),
                  mock.patch.object(update.platform, 'machine', return_value='x86_64')):
            p.start()
            self.addCleanup(p.stop)
        if os.name == 'nt':   # only what update.py asks, or os itself would change under tempfile
            real = update.os

            class Posix:
                name = 'posix'

                def __getattr__(self, k):
                    return getattr(real, k)
            p = mock.patch.object(update, 'os', Posix())
            p.start()
            self.addCleanup(p.stop)

    def run_it(self, f, *a, **k):
        with redirect_stdout(io.StringIO()) as out:
            r = f(*a, **k)
        self.out = out.getvalue()
        return r

    def test_missing_is_downloaded_and_can_run(self):
        with mock.patch.object(update, 'release', return_value=rel()):
            self.assertEqual(self.run_it(update.linux_launcher, root=self.root), 0)
        with open(self.app, 'rb') as f:
            self.assertEqual(f.read(), NEW)
        self.assertEqual(self.urls, ['linux'])
        if os.name != 'nt':
            self.assertTrue(os.stat(self.app).st_mode & stat.S_IXUSR)
        self.assertEqual(os.listdir(os.path.join(self.root, 'deps')), [])

    def test_there_already_asks_nothing(self):
        with open(self.app, 'wb') as f:
            f.write(b'old')
        with mock.patch.object(update, 'release', side_effect=AssertionError('no question to GitHub')):
            self.assertEqual(self.run_it(update.linux_launcher, root=self.root), 0)
        self.assertNotIn('AssertionError', self.out)
        self.assertEqual(self.out, '')

    def test_newest_replaces_an_old_one(self):
        with open(self.app, 'wb') as f:
            f.write(b'old')
        with mock.patch.object(update, 'release', return_value=rel()):
            self.run_it(update.linux_launcher, True, self.root)
        with open(self.app, 'rb') as f:
            self.assertEqual(f.read(), NEW)

    def test_the_same_one_is_kept_and_can_run(self):
        with open(self.app, 'wb') as f:
            f.write(NEW)
        self.assertIsNone(self.run_it(update.update_launcher, rel(), self.root))
        self.assertEqual(self.urls, [])
        if os.name != 'nt':
            self.assertTrue(os.stat(self.app).st_mode & stat.S_IXUSR)

    def test_never_an_error(self):
        for bad in (OSError('offline'), RuntimeError('anything')):
            with mock.patch.object(update, 'release', side_effect=bad):
                self.assertEqual(self.run_it(update.linux_launcher, root=self.root), 0)
            self.assertIn('launcher.py opens its own', self.out)
        with mock.patch.object(update, 'release', return_value=rel()), \
                mock.patch.object(dl, 'fetch', side_effect=progress.Failure('download_hash', 'bad hash')):
            self.assertEqual(self.run_it(update.linux_launcher, root=self.root), 0)
        self.assertFalse(os.path.exists(self.app))

    def test_a_release_without_it(self):
        self.assertIn('has no ' + update.LINUX_ASSET, self.run_it(update.update_launcher, rel(name='x'), self.root))
        self.assertEqual(self.urls, [])

    def test_not_for_the_proton_kit_nor_other_computers(self):
        os.rmdir(os.path.join(self.root, 'port', 'build_linux'))
        self.assertIn('native build only', self.run_it(update.update_launcher, rel(), self.root))
        os.mkdir(os.path.join(self.root, 'port', 'build_linux'))
        with mock.patch.object(update.platform, 'machine', return_value='aarch64'):
            self.assertIn('Linux PCs', self.run_it(update.update_launcher, rel(), self.root))
        with mock.patch.object(update.sys, 'platform', 'darwin'):
            self.assertIn('Linux PCs', self.run_it(update.update_launcher, rel(), self.root))
        self.assertEqual(self.urls, [])


if __name__ == '__main__':
    unittest.main()
