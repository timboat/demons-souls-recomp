"""game_links.link_tree (the mods, boss rush, co-op, the randomiser): files of game/ are copied where hard links are not
possible, and only once; make_mods: a mod's file never stays behind. No game files.
Run: python3 tools/tests/test_make_mods_links.py"""
import io, contextlib, json, os, shutil, sys, tempfile, unittest, zipfile
from unittest import mock
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import game_links, make_boss_rush, make_mods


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

    def test_one_function_for_all(self):
        self.assertIs(make_mods.link_tree, game_links.link_tree)
        self.assertIs(make_boss_rush.link_tree, game_links.link_tree)

    def build_no_links(self, error):
        """The same drive, but no hard links (exFAT: an error, Termux: no os.link). -> files copied"""
        with mock.patch.object(os, 'link', mock.Mock(side_effect=error)), \
                mock.patch.object(shutil, 'copy2', side_effect=shutil.copy2) as c:
            make_mods.link_tree(self.game, self.out)
        return c.call_count

    def test_drive_without_links_is_copied_once(self):
        for e in (OSError(1, 'not supported'), AttributeError('link')):
            shutil.rmtree(self.out, True)
            self.assertEqual([self.build_no_links(e) for _ in range(3)], [1, 0, 0])

    def test_fat32_dates(self):   # every other second only
        self.build_no_links(OSError(1, ''))
        os.utime(self.dst, (1284076801.9, 1284076801.9))
        self.assertEqual(self.build_no_links(OSError(1, '')), 0)

    def test_links_replace_a_copy(self):   # where links work nothing is guessed from size and time
        self.build_no_links(OSError(1, ''))
        self.write(self.dst, 'mod!')
        make_mods.link_tree(self.game, self.out)
        self.assertTrue(os.path.samefile(self.src, self.dst))
        self.assertEqual(sorted(os.listdir(self.out)), ['movie'])   # the link test left nothing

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


class Leftovers(unittest.TestCase):
    """A mod's file with the size and the date of the game's own, on a drive without hard links: it must go when the mod
    goes, also after a build that was cut off and after playing once without mods."""
    P = 'param/gameparam/talkparam.param'

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.game, self.mods, self.out = [os.path.join(self.dir, d) for d in ('game', 'mods', 'game_mods')]
        os.makedirs(self.mods)
        for n, t in ((self.P, b'talk'), ('param/gameparam/moveparam.param', b'move'), ('EBOOT.elf', b'elf')):
            p = os.path.join(self.game, make_mods.USR, *n.split('/'))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as f:
                f.write(t)
            os.utime(p, (1284076800, 1284076800))
        self.file = os.path.join(self.out, make_mods.USR, *self.P.split('/'))
        self.mod('a.zip', self.P, 'TALK')
        self.run_tool()
        self.same_date()

    def same_date(self):
        os.utime(self.file, (1284076800, 1284076800))
        self.assertEqual(self.read(), b'TALK')

    def mod(self, name, path, text):
        with zipfile.ZipFile(os.path.join(self.mods, name), 'w') as z:
            z.writestr(path, text)

    def read(self):
        with open(self.file, 'rb') as f:
            return f.read()

    def run_tool(self, code=0):
        argv = ['make_mods.py', '--game', self.game, '--mods', self.mods, '--out', self.out]
        with mock.patch.object(os, 'link', side_effect=OSError(1, 'not supported')), \
                mock.patch.object(sys, 'argv', argv), contextlib.redirect_stdout(io.StringIO()):
            try:
                make_mods.main()
                rc = 0
            except SystemExit as e:
                rc = e.code
        self.assertEqual(rc, code)

    def other_mod(self):
        os.remove(os.path.join(self.mods, 'a.zip'))
        self.mod('b.zip', 'param/gameparam/moveparam.param', 'MOVE')

    def test_mod_taken_out(self):
        self.other_mod()
        self.run_tool()
        self.assertEqual(self.read(), b'talk')

    def test_played_without_mods_between(self):
        os.remove(os.path.join(self.mods, 'a.zip'))
        self.run_tool(3)
        self.run_tool(3)
        self.mod('b.zip', 'param/gameparam/moveparam.param', 'MOVE')
        self.run_tool()
        self.assertEqual(self.read(), b'talk')
        os.remove(os.path.join(self.mods, 'b.zip'))   # and the same mod again is built, not "up to date"
        self.run_tool(3)
        self.mod('a.zip', self.P, 'TALK')
        self.run_tool()
        self.assertEqual(self.read(), b'TALK')

    def test_build_cut_off(self):
        os.remove(os.path.join(self.out, make_mods.STAMP))
        real = make_mods.place

        def place(*a, **k):
            real(*a, **k)
            raise KeyboardInterrupt
        with mock.patch.object(make_mods, 'place', place), self.assertRaises(KeyboardInterrupt):
            self.run_tool()
        self.same_date()
        with open(os.path.join(self.out, make_mods.STAMP), encoding='utf-8') as f:
            self.assertEqual([x.lower() for x in json.load(f)['placed']], [self.P])
        self.other_mod()
        self.run_tool()
        self.assertEqual(self.read(), b'talk')


if __name__ == '__main__':
    unittest.main()
