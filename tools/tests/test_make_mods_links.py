"""make_mods.link_tree: files of game/ on another drive are copied (hard links do not reach them), and only once."""
import os, shutil, sys, tempfile, unittest
from unittest import mock
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import make_mods


class Links(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.game, self.out = os.path.join(self.dir, 'game'), os.path.join(self.dir, 'game_mods')
        self.src, self.dst = os.path.join(self.game, 'movie', 'a.pam'), os.path.join(self.out, 'movie', 'a.pam')
        os.makedirs(os.path.dirname(self.src))
        self.write(self.src, 'film')

    def write(self, path, text, time=1284076800):
        with open(path, 'w') as f:
            f.write(text)
        os.utime(path, (time, time))

    def build(self, far=True):
        """-> how many files were copied. far: as if game/ were on another drive."""
        real_stat, real_copy, game, n = os.stat, shutil.copy2, self.game, []

        def stat(p, *a, **k):
            s = real_stat(p, *a, **k)
            if not far or not str(p).startswith(game + os.sep):
                return s
            return mock.Mock(wraps=s, st_dev=s.st_dev + 1, st_ino=s.st_ino, st_mode=s.st_mode, st_size=s.st_size,
                             st_mtime=s.st_mtime, st_nlink=s.st_nlink, st_atime_ns=s.st_atime_ns,
                             st_mtime_ns=s.st_mtime_ns, st_flags=0)

        def copy(a, b):
            n.append(b)
            return real_copy(a, b)
        link = mock.Mock(side_effect=OSError(18, 'another drive')) if far else os.link
        with mock.patch.object(os, 'stat', stat), mock.patch.object(os, 'link', link), \
                mock.patch.object(shutil, 'copy2', copy):
            make_mods.link_tree(self.game, self.out)
        return len(n)

    def read(self):
        with open(self.dst) as f:
            return f.read()

    def test_same_drive_is_linked(self):
        self.assertEqual(self.build(far=False), 0)
        self.assertTrue(os.path.samefile(self.src, self.dst))

    def test_copied_once(self):
        self.assertEqual(self.build(), 1)
        self.assertEqual(self.build(), 0)
        self.assertEqual(self.read(), 'film')

    def test_changed_file_is_copied_again(self):
        self.build()
        self.write(self.src, 'FILM', 1284076900)
        self.assertEqual(self.build(), 1)
        self.assertEqual(self.read(), 'FILM')

    def test_cut_copy_is_made_again(self):
        self.build()
        self.write(self.dst, 'fi')
        self.assertEqual(self.build(), 1)
        self.assertEqual(self.read(), 'film')

    def test_file_of_a_mod_is_no_copy(self):   # same size and time, but a hard link to the mod's own file
        self.build()
        os.remove(self.dst)
        mod = os.path.join(self.dir, 'mod.pam')
        self.write(mod, 'mod!')
        os.link(mod, self.dst)
        self.assertEqual(self.build(), 1)
        self.assertEqual(self.read(), 'film')


if __name__ == '__main__':
    unittest.main()
