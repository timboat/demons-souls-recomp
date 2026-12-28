"""Launch-script integration using a fake host window, never a game or real save."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class Play(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='des play ')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        (self.root / 'mac').mkdir()
        shutil.copyfile(Path(__file__).parents[1] / 'play.sh', self.root / 'mac/play.sh')
        self.build = self.root / 'custom build'
        self.build.mkdir()
        (self.build / 'DemonsSoulsRecomp').write_text('#!/bin/sh\necho "game=${PS3_WINDOW_MODE-unset}" >> "$CAPTURE.env"\n')
        (self.build / 'DemonsSoulsRecomp_window').write_text('''#!/bin/sh
printf '%s\\n' "$PS3_HDD0_ROOT" "$PS3_HDD1_ROOT" "$PS3_DEV_FLASH" "$PS3_RES_SCALE" "$@" > "$CAPTURE"
echo "window=$PS3_WINDOW_MODE asked=$DES_FPS_ASKED" > "$CAPTURE.env"
while [ "$1" != -- ]; do shift; done
shift
exec "$@"
''')
        for binary in self.build.iterdir():
            binary.chmod(0o755)
        elf = self.root / 'game/PS3_GAME/USRDIR/EBOOT.elf'
        elf.parent.mkdir(parents=True)
        elf.write_bytes(b'fixture')
        self.env = dict(os.environ, DES_BUILD=str(self.build), DES_GAME='game', DES_MOVIES='0', DES_FPS='30',
                        PS3RECOMP_FFMPEG_AVCODEC='/unused', CAPTURE=str(self.root / 'capture'),
                        PS3RECOMP_MSL_CACHE=str(self.root / 'cache'), DES_LOG_DIR=str(self.root / 'logs'),
                        PS3_HDD0_ROOT=str(self.root / 'test hdd0'), PS3_HDD1_ROOT=str(self.root / 'test hdd1'),
                        PS3_DEV_FLASH=str(self.root / 'test flash'), PS3_RES_SCALE='1.5')

    def run_play(self, size='1280x720'):
        return subprocess.run(['/bin/sh', str(self.root / 'mac/play.sh')],
                              env=dict(self.env, DES_SIZE=size), capture_output=True, text=True, timeout=10)

    def use_default_build(self):
        default = self.root / 'port/build_mac'
        shutil.copytree(self.build, default)
        self.env.pop('DES_BUILD')

    def test_default_build_and_valid_sizes(self):
        self.use_default_build()
        for size in ('1x1', '1280x720', '16384x16384', '005x009'):
            with self.subTest(size=size):
                result = self.run_play(size)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_custom_build_and_roots(self):
        result = self.run_play('1920x1080')
        self.assertEqual(result.returncode, 0, result.stderr)
        values = (self.root / 'capture').read_text().splitlines()
        self.assertEqual(values[:4], [self.env[k] for k in ('PS3_HDD0_ROOT', 'PS3_HDD1_ROOT', 'PS3_DEV_FLASH', 'PS3_RES_SCALE')])
        self.assertIn(str(self.build / 'DemonsSoulsRecomp'), values)
        self.assertIn('1920x1080', values)
        self.assertFalse((self.root / 'hdd0').exists())

    def test_relative_build_and_default_roots(self):
        self.env['DES_BUILD'] = 'custom build'
        for key in ('PS3_HDD0_ROOT', 'PS3_HDD1_ROOT', 'PS3_DEV_FLASH'):
            self.env.pop(key)
        result = self.run_play()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.root / 'capture').read_text().splitlines()[:3],
                         [str(self.root / name) for name in ('hdd0', 'hdd1', 'no_flash')])

    def test_full_screen_from_the_settings_menu(self):
        """The window gets the menu's choice, the game the launcher's (NOTES 497)."""
        ini = self.root / 'menu_settings.ini'
        self.env.pop('PS3_WINDOW_MODE', None)
        for line, own, window, game in (
                ('PS3_WINDOW_MODE=fullscreen;', None, 'fullscreen', 'unset'),
                ('PS3_WINDOW_MODE=;fullscreen\r', 'borderless', 'windowed', 'borderless'),
                ('PS3_WINDOW_MODE=fullscreen;', 'fullscreen', 'fullscreen', 'fullscreen'),   # the launcher's own by now
                ('PS3_WINDOW_MODE=;fullscreen', None, '', 'unset'),                          # changed in the launcher since
                ('PS3_WINDOW_MODE=fullscreen;;direct', None, 'fullscreen', 'unset'),         # chosen in a start by hand
                ('PS3_WINDOW_MODE=;fullscreen;direct\r', 'fullscreen', 'windowed', 'fullscreen'),
                ('PS3_WINDOW_MODE=;fullscreen;direct', None, '', 'unset'),
                ('PS3_AA=fxaa;', None, '', 'unset')):
            with self.subTest(line=line, own=own):
                ini.write_text('pid=0\n%s\n' % line)
                if own:
                    self.env['PS3_WINDOW_MODE'] = own
                result = self.run_play()
                self.env.pop('PS3_WINDOW_MODE', None)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((self.root / 'capture.env').read_text().split('\n')[:2],
                                 ['window=%s asked=30' % window, 'game=%s' % game])
        ini.write_text('PS3_WINDOW_MODE=fullscreen;\n')
        self.env['DES_SETTINGS_MENU'] = '0'
        self.assertEqual(self.run_play().returncode, 0)
        self.assertIn('window= ', (self.root / 'capture.env').read_text())

    def test_invalid_size_preserves_logs(self):
        self.use_default_build()
        logs = self.root / 'logs'
        logs.mkdir()
        current = logs / 'last_run_err.txt'
        current.write_text('previous session')
        for size in ('0x720', '1280x0', '1280x720oops', '1280x720x3', '12xx3', 'x720', '-1x720', '999999999999999999999x720', '16385x720'):
            with self.subTest(size=size):
                self.assertNotEqual(self.run_play(size).returncode, 0)
                self.assertEqual(current.read_text(), 'previous session')
                self.assertFalse((self.root / 'capture').exists())


class PlayProton(unittest.TestCase):
    """linux/play.sh up to the start of the game, with a stand-in for Wine: the rate variables (NOTES 497)."""

    def rates(self, fps, hz, deck):
        with tempfile.TemporaryDirectory(prefix='des proton ') as tmp:
            root = Path(tmp)
            (root / 'linux').mkdir()
            (root / 'bin').mkdir()
            text = (Path(__file__).parents[2] / 'linux/play.sh').read_text()
            head, rest = text.split('case "$(cat /sys/class/dmi/id/board_vendor', 1)
            text = head + 'case "%s" in\n' % ('Valve/Jupiter' if deck else 'x/y') + rest.split('\n', 1)[1]
            (root / 'linux/play.sh').write_text(text, newline='\n')
            for name, body in (('wine', 'env > "$CAPTURE"'), ('xrandr', 'echo "   1920x1080     %s.00*+  50.00"' % hz)):
                (root / 'bin' / name).write_text('#!/bin/sh\n%s\n' % body, newline='\n')
                (root / 'bin' / name).chmod(0o755)
            (root / 'game.exe').write_bytes(b'')
            elf = root / 'game/PS3_GAME/USRDIR/EBOOT.elf'
            elf.parent.mkdir(parents=True)
            elf.write_bytes(b'fixture')
            env = {k: v for k, v in os.environ.items() if not k.startswith(('DES_', 'PS3_', 'LD_PRESENT', 'DS_'))}
            env.update(DS_RUNNER='wine', WINE=(root / 'bin/wine').as_posix(), DS_EXE=(root / 'game.exe').as_posix(), DS_RUN_DIRECT='1',
                       DES_RECORD='0', DES_MODS='0', DES_GPU_CLOCK='auto', CAPTURE=(root / 'capture').as_posix(),
                       PATH=str(root / 'bin') + os.pathsep + env.get('PATH', ''))
            if fps:
                env['DES_FPS'] = fps
            r = subprocess.run([os.environ.get('DES_TEST_SH', '/bin/sh'), (root / 'linux/play.sh').as_posix()], env=env,
                               capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            got = dict(x.split('=', 1) for x in (root / 'capture').read_text(errors='replace').splitlines() if '=' in x)
            return [got.get(k) for k in ('DES_FPS_ASKED', 'DES_FPS', 'DES_FPS_AUTO', 'DES_REFRESH', 'DES_60FPS')]

    def test_what_the_settings_menu_reads(self):
        self.assertEqual(self.rates('', '60', True), ['auto', '30', '30', '60', None])
        self.assertEqual(self.rates('60', '60', True), ['60', '60', '30', '60', '1'])
        self.assertEqual(self.rates('', '100', False), ['auto', '50', '50', '100', '1'])
        self.assertEqual(self.rates('30', '144', False), ['30', '30', '72', '144', None])


if __name__ == '__main__':
    unittest.main()
