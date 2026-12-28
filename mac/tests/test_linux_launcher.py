"""linux/native/launcher.py's video settings (resolution, window size, picture shape, upscale filter) and what
linux/native/play.sh does with DES_SIZE / DES_ASPECT / DES_UPSCALE. Pure functions and a fake game: no window is
opened (tkinter is only imported inside the launcher's main_window), no game or real save is touched."""
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
LAUNCHER = ROOT / 'linux/native/launcher.py'
VIDEO_VARS = ('DES_RES_SCALE', 'DES_SIZE', 'DES_ASPECT', 'DES_UPSCALE')


def load_launcher():
    spec = importlib.util.spec_from_file_location('linux_native_launcher', LAUNCHER)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


L = load_launcher()


def clean_env():
    """The process environment without the settings under test (a developer's own DES_ names stay out of the tests)."""
    e = {k: v for k, v in os.environ.items() if k not in VIDEO_VARS + ('LD_ASPECT', 'LD_UPSCALE', 'LD_RES_SCALE')}
    return e


class LauncherVideoSettings(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='des launcher ')
        self.addCleanup(self.tmp.cleanup)
        p = mock.patch.object(L, 'CONF_DIR', self.tmp.name)
        p.start()
        self.addCleanup(p.stop)
        p = mock.patch.object(L, 'CONF', os.path.join(self.tmp.name, 'linux-launcher.json'))
        p.start()
        self.addCleanup(p.stop)
        p = mock.patch.dict(os.environ, clean_env(), clear=True)
        p.start()
        self.addCleanup(p.stop)

    def env(self, **conf):
        c = L.load_conf()
        c.update(conf)
        return L.play_env(c)

    def test_defaults_set_nothing(self):
        c = L.load_conf()
        for key, _label, var, choices, d in L.VIDEO:
            self.assertEqual(c[key], d)
            self.assertEqual(d, 'off')
            self.assertIn(d, [val for _s, val in choices])
        e = L.play_env(c)
        for var in VIDEO_VARS:
            self.assertNotIn(var, e)

    def test_every_choice_is_written_as_its_value(self):
        for key, _label, var, choices, _d in L.VIDEO:
            for _shown, val in choices:
                e = self.env(**{key: val})
                if val == 'off':
                    self.assertNotIn(var, e, (key, val))
                else:
                    self.assertEqual(e[var], val, (key, val))
                # nothing else of the video group moves
                for other in VIDEO_VARS:
                    if other != var:
                        self.assertNotIn(other, e)

    def test_resolution_is_a_number(self):
        e = self.env(res_scale='0.5')
        self.assertEqual(float(e['DES_RES_SCALE']), 0.5)
        e = self.env(res_scale='0.6667')
        self.assertEqual(round(float(e['DES_RES_SCALE']) * 12), 8)      # twelfths: 2/3 = 854x480
        for _s, val in [x for x in L.VIDEO if x[0] == 'res_scale'][0][3]:
            if val != 'off':
                self.assertRegex(val, r'^\d+(\.\d+)?$')
                self.assertTrue(0.5 <= float(val) <= 4.0)
                self.assertAlmostEqual(round(float(val) * 12), float(val) * 12, delta=0.01)

    def test_window_sizes_are_in_range_and_ordered_labels(self):
        sizes = [val for _s, val in [x for x in L.VIDEO if x[0] == 'win_size'][0][3] if val != 'off']
        self.assertIn('1024x768', sizes)
        self.assertIn('1280x800', sizes)
        for sz in sizes:
            m = re.fullmatch(r'(\d+)x(\d+)', sz)
            self.assertTrue(m, sz)
            self.assertTrue(320 <= int(m.group(1)) <= 8192 and 180 <= int(m.group(2)) <= 8192, sz)
        for _key, _label, _var, choices, _d in L.VIDEO:      # a shown name is never empty or repeated
            names = [s for s, _v in choices]
            self.assertEqual(len(names), len(set(names)))
            self.assertTrue(all(names))

    def test_environment_of_the_launcher_is_replaced_by_the_settings(self):
        with mock.patch.dict(os.environ, {'DES_SIZE': '800x600', 'DES_ASPECT': 'crop', 'DES_UPSCALE': 'nearest',
                                          'DES_RES_SCALE': '2'}):
            e = self.env()                      # all four at their defaults: they set nothing, the old values are gone
            for var in VIDEO_VARS:
                self.assertNotIn(var, e)
            e = self.env(aspect='stretch')      # one setting is on: only its variable is
            self.assertEqual(e['DES_ASPECT'], 'stretch')
            for var in ('DES_SIZE', 'DES_UPSCALE', 'DES_RES_SCALE'):
                self.assertNotIn(var, e)

    def test_old_and_odd_conf_files_keep_working(self):
        old = os.path.join(self.tmp.name, 'linux-launcher.json')
        Path(old).write_text('{"fps": "30", "name": "Old", "pic_aa": "fxaa", "future_key": 1}')
        c = L.load_conf()
        self.assertEqual(c['fps'], '30')
        self.assertNotIn('future_key', c)
        for key in ('res_scale', 'win_size', 'aspect', 'upscale'):
            self.assertEqual(c[key], 'off')
        e = L.play_env(c)
        self.assertEqual(e['PS3_AA'], 'fxaa')
        for var in VIDEO_VARS:
            self.assertNotIn(var, e)
        # a value no choice has (hand edited, from a later version) sets nothing; broken JSON is the defaults
        Path(old).write_text('{"win_size": "13x7", "aspect": "diagonal", "res_scale": "9", "upscale": "xbr"}')
        e = L.play_env(L.load_conf())
        for var in VIDEO_VARS:
            self.assertNotIn(var, e)
        Path(old).write_text('{not json')
        self.assertEqual(L.load_conf()['res_scale'], 'off')

    def test_save_and_load_round_trip(self):
        c = L.load_conf()
        c.update(res_scale='0.5', win_size='1024x768', aspect='crop', upscale='nearest')
        L.save_conf(c)
        e = L.play_env(L.load_conf())
        self.assertEqual((e['DES_RES_SCALE'], e['DES_SIZE'], e['DES_ASPECT'], e['DES_UPSCALE']),
                         ('0.5', '1024x768', 'crop', 'nearest'))


class MenuChanges(unittest.TestCase):
    """menu_settings.ini, written by the game's Settings menu, taken over into the settings (NOTES 497)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='des menu ')
        self.addCleanup(self.tmp.cleanup)
        self.file = Path(self.tmp.name) / 'menu_settings.ini'
        for p in (mock.patch.object(L, 'CONF_DIR', self.tmp.name),
                  mock.patch.object(L, 'CONF', os.path.join(self.tmp.name, 'linux-launcher.json')),
                  mock.patch.object(L, 'game_running', lambda: self.running),
                  mock.patch.dict(os.environ, clean_env(), clear=True)):
            p.start()
            self.addCleanup(p.stop)
        self.running = False

    def take(self, text, **conf):
        self.file.write_bytes(text.encode('utf-8'))
        c = L.load_conf()
        c.update(conf)
        changed = L.take_menu_changes(c, self.tmp.name)
        return c, changed, self.file.read_text() if self.file.exists() else None

    def test_taken_while_the_launchers_choice_stands(self):
        c, changed, left = self.take('# x\npid=0\nDES_FPS=30;60\nPS3_AA=smaa;fxaa\nPS3_SHARPEN=;0.50\nDES_GOD=1;0\n'
                                     'DES_ASPECT=letterbox;stretch\nDES_RES_SCALE=1.5;\nDES_FULLSCREEN=1;0\n',
                                     pic_aa='fxaa', pic_sharpen='0.50', fullscreen=False)
        self.assertEqual((c['fps'], c['pic_aa'], c['pic_sharpen'], c['god'], c['aspect'], c['res_scale'], c['fullscreen']),
                         ('30', 'smaa', 'off', True, 'letterbox', '1.5', True))
        self.assertEqual(len(changed), 8)       # and menu_play
        self.assertIsNone(left)
        self.assertEqual(L.load_conf()['pic_aa'], 'smaa')       # saved
        # changed in the launcher since: the line goes, the launcher's choice stays
        c, changed, left = self.take('PS3_AA=smaa;fxaa\n', pic_aa='off')
        self.assertEqual((c['pic_aa'], changed, left), ('off', [], None))

    def test_what_stays_in_the_file(self):
        text = ('pid=9\nDES_RES_SCALE=2;;new;\nAUDIO_MUTE=1;\nPS3_MOUSE_SENS=2;1\nFUTURE=1;0\nPS3_LUT_PRESET=warm;file\n'
                'DES_FPS=72;60\n')
        self.assertEqual(self.take(text)[1:], ([], text))
        c, changed, left = self.take(text + 'PS3_GRAIN=0.25;\r\n')
        self.assertEqual((c['pic_grain'], changed, left), ('0.25', ['pic_grain'], text))
        self.assertEqual(self.take('DES_RES_SCALE=2;1.5;started;1.5\n')[1:], ([], 'DES_RES_SCALE=2;1.5;started;1.5\n'))
        with mock.patch.dict(os.environ, {'LD_RES_SCALE': '3'}):
            self.assertEqual(self.take('DES_RES_SCALE=2;\n')[1:], ([], 'DES_RES_SCALE=2;\n'))

    def test_a_start_by_hand_is_taken_whatever_was_is(self):
        c, changed, left = self.take('PS3_AA=smaa;;direct\nDES_FPS=30;unlimited;direct\n', pic_aa='fxaa')
        self.assertEqual((c['pic_aa'], c['fps'], left), ('smaa', '30', None))
        text = 'DES_RES_SCALE=2;;new;1.5;direct\nPS3_ANISO=6;;direct\nPS3_MOUSE_SENS=1;1;direct\n'
        self.assertEqual(self.take(text)[1:], ([], text))
        with mock.patch.dict(os.environ, {'PS3_LUT': 'a.png'}):     # "off" cannot be said beside a LUT file
            self.assertEqual(self.take('PS3_LUT_PRESET=;warm;direct\n')[1:], ([], 'PS3_LUT_PRESET=;warm;direct\n'))

    def test_the_shared_table_of_starts(self):
        """The table the game's start rule is tested with too (test_settings_model.cpp)."""
        rows = [[x.strip() for x in r.split('|')] for r in
                (Path(__file__).parent / 'settings_start_cases.txt').read_text().splitlines() if r and not r.startswith('#')]
        self.assertGreaterEqual(len(rows), 20)
        for line, own, _script, _u, _l, _hu, _hl, taken, left, _then in rows:
            with self.subTest(line=line, own=own):
                text = 'PS3_AA=%s\n' % line
                for _ in range(2):
                    c, _changed, rest = self.take(text, pic_aa=own)
                    self.assertEqual((c['pic_aa'], rest), (taken, text if left == '=' else None))
                    if rest is None:
                        break
                    own = taken

    def test_play_says_that_a_launcher_starts_it(self):
        self.assertEqual(L.play_env(L.load_conf())['DES_LAUNCHER'], '1')

    def test_the_menus_gameplay_options_stay_out_of_boss_rush_and_co_op(self):
        def play(c, **k):
            e = L.play_env(dict(c, **k))
            return [v for v in ('DES_GOD', 'DES_EASY', 'DES_OMNIROLL', 'DES_MANA_REGEN') if v in e]
        # easy mode is the launcher's own choice
        c, _changed, left = self.take('DES_GOD=1;0\nDES_EASY=1;0;direct\nDES_MANA_REGEN=1;0\n', easy=True)
        self.assertIsNone(left)
        self.assertEqual(sorted(L.load_conf()['menu_play']), ['god', 'mana'])       # saved
        for k in (dict(), dict(game='random', coop='host'), dict(game='game_remaster')):
            self.assertEqual(play(c, **k), ['DES_GOD', 'DES_EASY', 'DES_MANA_REGEN'], k)
        for k in (dict(game='bossrush'), dict(coop='host'), dict(coop='join')):
            self.assertEqual(play(c, **k), ['DES_EASY'], k)
        # turned off in the menu while boss rush is chosen here: compared with the choice, not with what boss rush gets
        c, _changed, left = self.take('DES_GOD=0;1\n', god=True, mana=True, menu_play=['god', 'mana'], game='bossrush')
        self.assertEqual((c['god'], c['menu_play'], left), (False, ['mana'], None))

    def test_not_while_a_game_runs(self):
        self.running = True
        c, changed, left = self.take('PS3_AA=smaa;\n')
        self.assertEqual((c['pic_aa'], changed, left), ('off', [], 'PS3_AA=smaa;\n'))


@unittest.skipUnless(sys.platform.startswith('linux') and shutil.which('bash'), 'play.sh is a bash script for Linux')
class PlayShVideoSettings(unittest.TestCase):
    """play.sh with a fake build that prints the environment it was started with."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='des linux play ')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        (self.root / 'linux/native').mkdir(parents=True)
        shutil.copyfile(ROOT / 'linux/native/play.sh', self.root / 'linux/native/play.sh')
        build = self.root / 'port/build_linux'
        build.mkdir(parents=True)
        exe = build / 'DemonsSoulsRecomp'
        exe.write_text('#!/bin/sh\nenv | grep -E "^(DES_|LD_)(SIZE|ASPECT|UPSCALE|RES_SCALE${ALSO:-})=" | sort > "$CAPTURE"\n')
        exe.chmod(0o755)
        elf = self.root / 'game/PS3_GAME/USRDIR/EBOOT.elf'
        elf.parent.mkdir(parents=True)
        elf.write_bytes(b'fixture')
        env = {k: v for k, v in clean_env().items() if not k.startswith('DES_') and not k.startswith('PS3')}
        env.update(CAPTURE=str(self.root / 'capture'), DES_LOG_DIR=str(self.root / 'logs'), DES_MODS='0',
                   DES_DISTROBOX='', DES_FPS='30', PS3_HDD0_ROOT=str(self.root / 'h0'),
                   PS3_HDD1_ROOT=str(self.root / 'h1'), PS3_DEV_FLASH=str(self.root / 'fl'),
                   PS3RECOMP_SPIRV_CACHE=str(self.root / 'spirv'))
        self.env = env

    def play(self, **extra):
        env = dict(self.env, **extra)
        return subprocess.run(['/bin/bash', str(self.root / 'linux/native/play.sh')], env=env,
                              capture_output=True, text=True, timeout=30)

    def captured(self):
        p = self.root / 'capture'
        return dict(l.split('=', 1) for l in p.read_text().split('\n') if l) if p.exists() else {}

    def test_nothing_set_nothing_forwarded(self):
        r = self.play()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.captured(), {})

    def test_forwarded(self):
        r = self.play(DES_SIZE='1024x768', DES_ASPECT='crop', DES_UPSCALE='nearest')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.captured(), {'DES_SIZE': '1024x768', 'DES_ASPECT': 'crop', 'DES_UPSCALE': 'nearest'})

    def test_ld_names_become_des_names_and_win(self):
        r = self.play(DES_ASPECT='stretch', LD_ASPECT='letterbox', LD_UPSCALE='nearest', DES_UPSCALE='smooth')
        self.assertEqual(r.returncode, 0, r.stderr)
        c = self.captured()
        self.assertEqual((c['DES_ASPECT'], c['DES_UPSCALE']), ('letterbox', 'nearest'))

    def test_the_choices_the_settings_menu_compares_with(self):
        def dmi(name):
            p = Path('/sys/class/dmi/id') / name
            return p.read_text().strip() if p.exists() else ''
        deck = dmi('board_vendor') == 'Valve' and dmi('product_name') in ('Jupiter', 'Galileo')     # full screen without a choice
        self.assertEqual(self.play(ALSO='|FULLSCREEN|FPS_ASKED').returncode, 0)
        self.assertEqual(self.captured(), {'DES_FULLSCREEN': '1' if deck else '0', 'DES_FPS_ASKED': '30'})
        self.assertEqual(self.play(ALSO='|FULLSCREEN|FPS_ASKED', DES_FULLSCREEN='0').returncode, 0)
        self.assertEqual(self.captured(), {'DES_FULLSCREEN': '0', 'DES_FPS_ASKED': '30'})
        self.env.pop('DES_FPS')
        self.assertEqual(self.play(ALSO='|FULLSCREEN|FPS_ASKED', DES_FULLSCREEN='1').returncode, 0)
        self.assertEqual(self.captured(), {'DES_FULLSCREEN': '1', 'DES_FPS_ASKED': 'auto'})

    def test_size_range_and_shape(self):
        for ok in ('320x180', '8192x8192', '1280x720'):
            self.assertEqual(self.play(DES_SIZE=ok).returncode, 0, ok)
        for bad in ('1024', '1024x', 'x768', '319x720', '1280x179', '8193x720', '1280x8193', 'axb', '1024x768x2', '1024*768',
                    '-1024x768', '0x0'):
            r = self.play(DES_SIZE=bad)
            self.assertEqual(r.returncode, 1, bad)
            self.assertIn('DES_SIZE', r.stderr, bad)


if __name__ == '__main__':
    unittest.main()
