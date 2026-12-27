"""setup/kit_copy.py, and what setup/update.py does on Linux: which ZIP it takes, the scripts' right to run, and the
player's own key map (docs/NOTES.md 489)."""
import os, stat, sys, tempfile, unittest, zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import build                                                     # noqa: E402
import kit_copy                                                  # noqa: E402
import setup as setup_py                                         # noqa: E402
import update                                                    # noqa: E402

POSIX = os.name != 'nt'
MAP = 'linux/native/input.toml'


def write(root, rel, data, mode=0o644):
    p = os.path.join(root, *rel.split('/'))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data)
    os.chmod(p, mode)
    return p


def read(root, rel):
    with open(os.path.join(root, *rel.split('/')), 'rb') as f:
        return f.read()


class Folder(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.t = t.name
        self.src, self.dst = os.path.join(self.t, 'kit'), os.path.join(self.t, 'data')
        err = mock.patch('sys.stderr')
        err.start()
        self.addCleanup(err.stop)


class Files(Folder):
    def test_only_what_differs_is_written(self):
        write(self.src, 'project/a.cpp', b'a')
        write(self.src, 'project/b.cpp', b'b')
        write(self.src, 'linux/play.sh', b'#!/bin/sh\n', 0o755)
        self.assertEqual(kit_copy.copy_files(self.src, self.dst), 3)
        for n in ('a', 'b'):
            os.utime(os.path.join(self.dst, 'project', n + '.cpp'), (1000, 1000))
        write(self.dst, 'game/save', b'mine')
        write(self.src, 'project/b.cpp', b'new')
        self.assertEqual(kit_copy.copy_files(self.src, self.dst), 1)
        self.assertEqual(os.path.getmtime(os.path.join(self.dst, 'project', 'a.cpp')), 1000)   # not compiled again
        self.assertGreater(os.path.getmtime(os.path.join(self.dst, 'project', 'b.cpp')), 1000)
        self.assertEqual((read(self.dst, 'project/b.cpp'), read(self.dst, 'game/save')), (b'new', b'mine'))
        if POSIX:
            self.assertTrue(os.access(os.path.join(self.dst, 'linux', 'play.sh'), os.X_OK))

    def test_the_players_key_map_stays(self):
        with mock.patch.object(kit_copy, 'SHIPPED', {kit_copy.sha(b'one')}):
            write(self.src, MAP, b'two')
            write(self.dst, MAP, b'one')                     # an older kit's, not edited: replaced
            kit_copy.copy_files(self.src, self.dst)
            self.assertEqual(read(self.dst, MAP), b'two')
            write(self.src, MAP, b'three')                   # "two" is in no list, but this copy wrote it
            kit_copy.copy_files(self.src, self.dst)
            self.assertEqual(read(self.dst, MAP), b'three')
            write(self.dst, MAP, b'mine')
            write(self.src, MAP, b'four')
            kit_copy.copy_files(self.src, self.dst)
            self.assertEqual((read(self.dst, MAP), read(self.dst, MAP + '.new')), (b'mine', b'four'))

    def test_the_repositorys_key_map_is_known(self):
        with open(os.path.join(HERE, '..', '..', *MAP.split('/')), 'rb') as f:
            self.assertIn(kit_copy.sha(f.read()), kit_copy.SHIPPED, 'add its sha256 to kit_copy.SHIPPED')


class Tools(Folder):
    def kit(self, name, ident):
        app = os.path.join(self.t, name)
        write(app, 'usr/lib/kit-id', ident + b'\n')
        write(app, 'usr/lib/llvm/bin/clang-cl', b'x', 0o755)
        write(app, 'opt/python3.12/bin/python3.12', b'py', 0o755)
        write(app, 'usr/share/demons-souls-recomp/README.md', b'not a tool')
        return app

    def test_same_path_from_every_mount(self):
        kits = os.path.join(self.dst, 'deps', 'kit')
        one = kit_copy.copy_tools(self.kit('mnt1', b'v1'), kits)
        clang = os.path.join(one, 'usr', 'lib', 'llvm', 'bin', 'clang-cl')
        os.utime(clang, (1000, 1000))
        self.assertEqual(kit_copy.copy_tools(self.kit('mnt2', b'v1'), kits), one)
        self.assertEqual(os.path.getmtime(clang), 1000)      # not copied again
        self.assertFalse(os.path.exists(os.path.join(one, 'usr', 'share')))
        two = kit_copy.copy_tools(self.kit('mnt3', b'v2'), kits)
        self.assertEqual(os.listdir(kits), ['v2'])           # the older kit's tools are gone
        self.assertTrue(os.path.isfile(os.path.join(two, 'opt', 'python3.12', 'bin', 'python3.12')))

    def test_a_copy_cut_short_is_made_again(self):
        kits = os.path.join(self.dst, 'deps', 'kit')
        write(kits, 'v1.part/usr/lib/half', b'')
        write(kits, 'v1/usr/lib/half', b'')
        out = kit_copy.copy_tools(self.kit('mnt1', b'v1'), kits)
        self.assertEqual(os.listdir(kits), ['v1'])
        self.assertFalse(os.path.exists(os.path.join(out, 'usr', 'lib', 'half')))

    def test_no_bad_folder_names(self):
        self.assertEqual(kit_copy.kit_id(self.kit('m', b'../x')), 'unnamed')
        self.assertEqual(kit_copy.kit_id(self.kit('n', b'..')), 'unnamed')
        self.assertEqual(kit_copy.kit_id(self.t), 'unnamed')


class LostTools(Folder):
    def test_a_build_folder_with_tools_that_are_gone(self):
        cache = write(self.t, 'b/CMakeCache.txt', b'')
        self.assertIsNone(build.lost_tool(cache))
        self.assertIsNone(build.lost_tool(cache + 'x'))
        here = os.path.abspath(__file__).replace('\\', '/')
        gone = os.path.join(self.t, 'mount', 'ninja').replace('\\', '/')
        for text, want in ((f'CMAKE_MAKE_PROGRAM:FILEPATH={here}\nDS_LLVM_BIN:UNINITIALIZED={os.path.dirname(here)}\n', None),
                           (f'CMAKE_MAKE_PROGRAM:FILEPATH={gone}\n', gone),
                           (f'X:PATH={gone}\nDS_LLVM_BIN:PATH={gone}\r\n', gone),
                           ('CMAKE_MAKE_PROGRAM:FILEPATH=ninja\n', None)):
            write(self.t, 'b/CMakeCache.txt', text.encode())
            self.assertEqual(build.lost_tool(cache), want)
        write(self.t, 'b/CMakeFiles/x', b'')
        write(self.t, 'b/a.obj', b'')
        build.configure_afresh(os.path.dirname(cache))
        self.assertEqual(os.listdir(os.path.dirname(cache)), ['a.obj'])


class Update(Folder):
    RELEASE = {'tag_name': 'v9', 'assets': [{'name': n} for n in (
        'DemonsSoulsRecomp-Setup-x86_64.AppImage', 'DemonsSoulsRecomp-v9-Windows.zip', 'DemonsSoulsRecomp_v9-Linux.zip',
        'DemonsSoulsRecomp_v9-macOS.zip')]}

    def test_each_system_takes_its_own_zip(self):
        for plat, want in (('linux', '_v9-Linux.zip'), ('darwin', '_v9-macOS.zip'), ('win32', '-v9-Windows.zip')):
            with mock.patch.object(sys, 'platform', plat):
                self.assertTrue(update.latest(self.RELEASE)[1]['name'].endswith(want))
        old = {'tag_name': 'v1', 'assets': [{'name': 'DemonsSoulsRecomp-v1.zip'}]}
        with mock.patch.object(sys, 'platform', 'linux'):
            self.assertEqual(update.latest(old)[1]['name'], 'DemonsSoulsRecomp-v1.zip')

    def zip(self, files):
        p = os.path.join(self.t, 'u.zip')
        with zipfile.ZipFile(p, 'w') as z:
            for rel, data, mode in files:
                i = zipfile.ZipInfo('DemonsSoulsRecomp-v9-Linux/' + rel)
                i.create_system, i.external_attr = 3, (0o100000 | mode) << 16
                z.writestr(i, data)
        return p

    def test_scripts_stay_executable_and_the_key_map_stays(self):
        write(self.dst, 'linux/play.sh', b'old', 0o644)
        write(self.dst, 'linux/same.sh', b'same', 0o644)
        write(self.dst, MAP, b'mine')
        z = self.zip([('linux/play.sh', b'new', 0o755), ('linux/same.sh', b'same', 0o755), (MAP, b'theirs', 0o644)])
        with mock.patch.object(update, 'ROOT', self.dst), mock.patch.object(update, 'VERSION', os.path.join(self.dst, 'VERSION')), \
                mock.patch.object(update, 'say'):
            self.assertEqual(update.apply(z, 'v9'), 1)
        self.assertEqual((read(self.dst, 'linux/play.sh'), read(self.dst, MAP), read(self.dst, MAP + '.new')),
                         (b'new', b'mine', b'theirs'))
        if POSIX:
            for n in ('play.sh', 'same.sh'):
                self.assertEqual(stat.S_IMODE(os.stat(os.path.join(self.dst, 'linux', n)).st_mode), 0o755)


class RelativePaths(Folder):
    def test_paths_are_meant_from_the_folder_the_player_started_in(self):
        p = write(self.t, 'my disc.iso', b'')
        with mock.patch.dict(os.environ, DS_START_DIR=self.t):
            a = setup_py.parse_args(['my disc.iso', '--key', '00FF'])
        self.assertEqual((a['image'], a['key']), (p, '00FF'))
        with mock.patch.dict(os.environ):
            os.environ.pop('DS_START_DIR', None)
            self.assertEqual(setup_py.parse_args(['my disc.iso'])['image'], 'my disc.iso')


if __name__ == '__main__':
    unittest.main()
