"""Tests for the translations: which disc offers what, where each disc's text is, the check script, and the update
taking a translation out first (translations/, tools/ps3_update.py, NOTES fix 341). Made-up data only.

  python3 tools/tests/test_translations.py
"""
import contextlib
import io
import json
import os
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
for p in (os.path.join(ROOT, 'translations', 'arabic'), os.path.join(ROOT, 'translations'),
          os.path.join(ROOT, 'setup'), os.path.dirname(HERE), HERE):
    sys.path.insert(0, p)
import check_translation as ct                  # noqa: E402
import drb_rtl                                  # noqa: E402
import fmg                                      # noqa: E402
import gamefiles                                # noqa: E402
import translations as tr                       # noqa: E402
from test_make_item_catalog import bnd3, dcx    # noqa: E402

TITLES = {'US': b'BLUS30443', 'EU': b'BLES00932', 'ASIA': b'BCAS20071', 'JAPAN': b'BCJS30022'}
# every text folder of each disc (the European one has them all)
FOLDERS = {'US': ('', 'NA_ENGLISH', 'FRENCH'), 'ASIA': ('', 'ASIA_ENGLISH', 'KOREAN', 'TCHINESE'), 'JAPAN': ('',),
           'EU': ('', 'NA_ENGLISH', 'ASIA_ENGLISH', 'KOREAN', 'TCHINESE', 'UK_ENGLISH', 'FRENCH')}
SAMPLE = {1: 'Press <?enter?>', 2: 'Level %d', 3: 'Two\nlines', 4: 'Not translated', 5: None}


def sfo(title):
    key, val = b'TITLE_ID\0', title + b'\0'
    return struct.pack('<4sIIII', b'\0PSF', 0x101, 36, 48, 1) + struct.pack('<HHIII', 0, 0x204, len(val), 16, 0) + \
        key.ljust(12, b'\0') + val


def ccm(chars):
    cps = sorted({ord(c) for c in chars})
    d = struct.pack('>IIHHHHHHII', 0x10000, 0, 26, 512, 512, 0x20, len(cps), len(cps), 0x20, 0x20 + 12 * len(cps)) + bytes(4)
    d += b''.join(struct.pack('>III', c, c, i) for i, c in enumerate(cps))
    d += struct.pack('>ffffhhhh', 0, 0, 0.1, 0.1, 0, 10, 10, 0) * len(cps)
    return d[:4] + struct.pack('>I', len(d)) + d[8:]


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def make_game(root, release, texts=SAMPLE):
    game = os.path.join(root, release)
    usr = os.path.join(game, 'PS3_GAME', 'USRDIR')
    write(os.path.join(game, 'PS3_GAME', 'PARAM.SFO'), sfo(TITLES[release]))
    for d in FOLDERS[release]:
        for b in ('menu', 'item'):
            write(os.path.join(usr, 'MSG', d, b + '.msgbnd.dcx'), dcx(bnd3({7: fmg.write(texts)})))
    letters = ''.join(map(chr, range(32, 127)))
    for d in ('', 'NA_ENGLISH', 'ASIA_ENGLISH', 'EU'):
        for f in ct.FONTS:
            write(os.path.join(usr, 'FONT', d, f + '.ccm.dcx'), dcx(ccm(letters + ('\u00e9' if d == 'EU' else ''))))
    return game


def make_translation(root, menu, **more):
    d = os.path.join(root, 'xx')
    t = {'id': 'xx', 'name': 'Test', 'installer': 'install.py', 'backup': 'xx_backup', 'text': 'xx.json',
         'discs': ['US', 'EU']}
    t.update(more)
    write(os.path.join(d, 'translation.json'), json.dumps(t).encode())
    write(os.path.join(d, 'xx.json'), json.dumps({'menu': {'7': menu}}).encode())
    write(os.path.join(d, 'install.py'), b'')
    return d


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='trtest_')
        self.addCleanup(shutil.rmtree, self.tmp)


class Choices(Base):
    def test_arabic_is_offered_on_every_disc(self):
        for release in TITLES:
            disc, ch = tr.choices(make_game(self.tmp, release))
            self.assertEqual(disc, release)
            ar = next(c for c in ch if c['id'] == 'ar')
            self.assertTrue(ar['available'], release)
            # in English's place: the same variables as the original text
            self.assertEqual(ar['env'], ch[0]['env'])
            self.assertEqual(ch[0]['env'], {'PS3_LANG': 'en'} if release in ('EU', 'ASIA') else {})

    def test_no_game_yet(self):
        disc, ch = tr.choices(os.path.join(self.tmp, 'nothing'))
        self.assertIsNone(disc)
        ar = next(c for c in ch if c['id'] == 'ar')
        self.assertFalse(ar['available'])
        self.assertIn('not set up', ar['note'])

    def test_a_translation_for_some_discs_only(self):
        games = {r: make_game(self.tmp, r) for r in ('EU', 'JAPAN')}
        old = tr.translations
        self.addCleanup(setattr, tr, 'translations', old)
        for t in ({'discs': ['US', 'EU']}, {'disc': 'EU'}):    # the second: the older format
            tr.translations = lambda t=t: [dict(t, id='xx', name='Test', folder='', installer='')]
            self.assertTrue(tr.choices(games['EU'])[1][-1]['available'])
            c = tr.choices(games['JAPAN'])[1][-1]
            self.assertFalse(c['available'])
            self.assertIn('Japanese', c['note'])
            self.assertIn('European', c['note'])


class Rebuild(Base):
    """A translation whose folder changed since it was installed is built again."""
    def setUp(self):
        super().setUp()
        self.game = make_game(self.tmp, 'US')
        self.folder = make_translation(self.tmp, {})
        write(os.path.join(self.folder, 'install.py'), (
            'import os, sys\nsys.path.insert(0, %r)\nimport gamefiles\nb = os.path.join(sys.argv[2], "xx_backup")\n'
            'if "--uninstall" in sys.argv:\n    os.remove(os.path.join(b, "INSTALLED.txt")); os.rmdir(b); sys.exit()\n'
            'os.makedirs(b, exist_ok=True)\nwith open(os.path.join(b, "INSTALLED.txt"), "w") as f:\n'
            '    f.write("source " + gamefiles.source_hash(os.path.dirname(os.path.abspath(__file__))) + chr(10))\n'
            % os.path.join(ROOT, 'translations')).encode())
        with open(os.path.join(self.folder, 'translation.json'), encoding='utf-8') as f:
            t = dict(json.load(f), folder=self.folder)
        p = mock.patch.object(tr, 'translations', lambda: [t])
        p.start()
        self.addCleanup(p.stop)

    def run_(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), mock.patch.object(sys, 'argv', ['translations.py', *args, '--game', self.game]):
            tr.main()
        return out.getvalue()

    def installed(self):
        return json.loads(self.run_('list'))['installed']

    def test_changed_folder(self):
        self.assertIsNone(self.installed())
        self.run_('apply', 'xx')
        self.assertEqual(self.installed(), 'xx')
        self.assertIn('already installed', self.run_('apply', 'xx'))
        write(os.path.join(self.folder, 'xx.json'), b'{"menu": {}}')
        self.assertEqual(self.installed(), 'xx-old')
        self.assertIn('building it again', self.run_('apply', 'xx'))
        self.assertEqual(self.installed(), 'xx')

    def test_installed_by_an_older_version(self):
        write(os.path.join(self.game, 'xx_backup', 'INSTALLED.txt'), b'Installed over these files:\n')
        self.assertEqual(self.installed(), 'xx-old')
        self.run_('apply', 'en')
        self.assertIsNone(self.installed())

    def test_line_ends_do_not_matter(self):
        a = gamefiles.source_hash(self.folder)
        p = os.path.join(self.folder, 'install.py')
        with open(p, 'rb') as f:
            d = f.read()
        write(p, d.replace(b'\n', b'\r\n'))
        self.assertEqual(gamefiles.source_hash(self.folder), a)


class Layout(Base):
    def test_release_and_folders(self):
        for release in TITLES:
            usr = os.path.join(make_game(self.tmp, release), 'PS3_GAME', 'USRDIR')
            self.assertEqual(gamefiles.release_of(usr), release)
            self.assertTrue(gamefiles.has(os.path.join(usr, gamefiles.msg_dir(release), 'menu.msgbnd')))
        self.assertIsNone(gamefiles.release_of(self.tmp))
        self.assertEqual(gamefiles.msg_dir('EU'), os.path.join('MSG', 'UK_ENGLISH'))
        self.assertEqual(gamefiles.font_dir('EU'), os.path.join('FONT', 'EU'))
        self.assertEqual(gamefiles.font_dir('JAPAN'), 'FONT')

    def test_the_compressed_file_wins(self):
        """Update 1.04 replaces only the .dcx: the plain file next to it is the old one."""
        p = os.path.join(self.tmp, 'a.bin')
        write(p, b'old')
        self.assertEqual(gamefiles.load(p), b'old')
        write(p + '.dcx', dcx(b'new'))
        self.assertEqual(gamefiles.load(p), b'new')


class Check(Base):
    GOOD = {'1': '<?enter?> pr', '2': 'Nv %d', '3': 'Zw\ndrie'}

    def run_check(self, menu, release='US', game=True, **more):
        d = make_translation(self.tmp, menu, **more)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ct.main([d] + (['--game', make_game(self.tmp, release)] if game else []))
        return rc, out.getvalue()

    def test_good(self):
        rc, out = self.run_check(self.GOOD)
        self.assertEqual(rc, 0, out)
        self.assertIn('0 errors, 0 warnings', out)
        self.assertIn('5 of its strings', out)     # menu 4, and the four of item

    def test_placeholders(self):
        rc, out = self.run_check(dict(self.GOOD, **{'1': 'pr'}))
        self.assertEqual(rc, 1)
        self.assertIn('placeholders', out)
        self.assertIn('menu, 7, 1', out)
        self.assertNotIn('Press', out)             # never the game's text
        rc, out = self.run_check(dict(self.GOOD, **{'2': 'Nv %s'}))
        self.assertEqual(rc, 1, out)
        rc, out = self.run_check(dict(self.GOOD, **{'2': 'Nv %d, 5% dan'}))
        self.assertEqual(rc, 0, out)

    def test_placeholders_on_another_disc_warn(self):
        rc, out = self.run_check(dict(self.GOOD, **{'1': 'pr'}), 'EU')
        self.assertEqual(rc, 0)
        self.assertIn('WARNING: placeholders', out)

    def test_control_codes_without_a_game(self):
        for bad in ('a\tb', 'a\r\nb', '\ufeffa', 'a <?enter', '\U0001F600'):
            rc, out = self.run_check({'1': bad}, game=False)
            self.assertEqual(rc, 1, ascii(bad))
        self.assertEqual(self.run_check(self.GOOD, game=False)[0], 0)

    def test_glyphs(self):
        eacute = dict(self.GOOD, **{'2': '\u00e9 %d'})
        rc, out = self.run_check(eacute)
        self.assertEqual(rc, 1)
        self.assertIn('U+00E9', out)
        self.assertEqual(self.run_check(eacute, 'EU')[0], 0)       # FONT/EU has it
        d = make_translation(self.tmp, eacute, adds_glyphs='xx_hooks.ADDED', to_game='xx_hooks.to_game')
        write(os.path.join(d, 'xx_hooks.py'), b"ADDED = [0xE9]\ndef to_game(s):\n    return s\n")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(ct.main([d, '--game', make_game(self.tmp, 'US')]), 0)

    def test_ids_and_structure(self):
        rc, out = self.run_check(dict(self.GOOD, **{'99': 'x'}))
        self.assertEqual(rc, 0)
        self.assertIn('ids this disc does not have', out)
        self.assertEqual(self.run_check({'x1': 'a'}, game=False)[0], 1)
        self.assertEqual(self.run_check(self.GOOD, game=False, discs=['MARS'])[0], 1)
        d = make_translation(self.tmp, {})
        write(os.path.join(d, 'xx.json'), b'{"menu": {"7": {"1": "a", "1": "b"}}}')
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(ct.main([d]), 1)
            self.assertEqual(ct.main([self.tmp]), 2)

    def test_the_shipped_translations_pass(self):
        for t in tr.translations():
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(ct.main([t['folder']]), 0, out.getvalue())


    def test_an_installed_translation_is_refused(self):
        d = make_translation(self.tmp, self.GOOD)
        game = make_game(self.tmp, 'US')
        os.makedirs(os.path.join(game, 'arabic_backup'))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(ct.main([d, '--game', game]), 2)
        self.assertIn('Arabic is installed', out.getvalue())


class Movie(Base):
    def test_a_title_movie_that_does_not_fit_leaves_the_rest(self):
        """make_ar_title_movie.build() exits (SystemExit) then."""
        try:
            import apply_ar
        except ImportError as e:       # numpy / Pillow
            self.skipTest(str(e))

        def movie(src, dst):
            write(dst, b'half')
            raise SystemExit('the movie does not fit')

        def copy(src, dst):
            if src != dst:
                shutil.copyfile(src, dst)
        usr, out = os.path.join(self.tmp, 'usr'), os.path.join(self.tmp, 'out')
        write(os.path.join(usr, 'MENU', 'menu.tpf'), b'tpf')
        fake = {n: mock.Mock(build=copy) for n in ('make_ar_title', 'make_ar_hud', 'make_ar_banners')}
        fake['make_ar_title_movie'] = mock.Mock(build=movie)
        with mock.patch.dict(sys.modules, fake), mock.patch.object(apply_ar.drb_rtl, 'main'), \
                mock.patch('shutil.which', return_value='ffmpeg'), contextlib.redirect_stdout(io.StringIO()):
            apply_ar.layout(usr, out)
        self.assertTrue(os.path.isfile(os.path.join(out, 'MENU', 'menu.tpf')))
        self.assertFalse(os.path.exists(os.path.join(out, 'MOVIE', 'ds_title.pam')))


def drb(boxes):
    """A menu.drb of Text shapes only: [(left, top, right, bottom, FMG id, string id)], all left-aligned."""
    def sec(tag, body, count):
        d = tag.encode()[::-1] + struct.pack('>III', len(body), count, 0) + body
        return d + bytes(-len(d) % 16)
    shpr = b''.join(struct.pack('>hhhh', *b[:4]) + bytes(14) + bytes([0, 1]) + bytes(4) + struct.pack('>II', *b[4:])
                    for b in boxes)
    size = len(shpr) // len(boxes)
    return bytes(16) + sec('STR\0', 'Text\0'.encode('utf-16-be'), 1) + sec('SHPR', shpr, len(boxes)) + \
        sec('SHAP', b''.join(struct.pack('>II', 0, i * size) for i in range(len(boxes))), len(boxes)) + sec('END\0', b'', 0)


class MenuLayout(Base):
    def test_only_the_status_tabs_wide_labels_stay_left(self):
        """The name, sex and class labels as wide as their row; the same strings in narrower boxes go right."""
        boxes = [(12, 10, 336, 33, 77, 32002), (12, 42, 336, 65, 77, 32000), (12, 74, 336, 97, 77, 32001),
                 (256, 211, 406, 240, 77, 32001), (137, 159, 373, 185, 77, 32002), (12, 10, 336, 33, 77, 32003),
                 (12, 10, 336, 33, 76, 1)]
        src, dst = os.path.join(self.tmp, 'in.drb'), os.path.join(self.tmp, 'out.drb')
        write(src, drb(boxes))
        with contextlib.redirect_stdout(io.StringIO()):
            drb_rtl.main(src, dst)
        with open(dst, 'rb') as f:
            d = f.read()
        shapes = drb_rtl.drbparse.parse(d)[1]
        self.assertEqual([d[s['off'] + 0x16] & 1 for s in shapes], [0, 0, 0, 1, 1, 1, 0])


class Update(Base):
    def test_a_translation_that_cannot_come_out_stops_the_update(self):
        import ps3_update
        game = make_game(self.tmp, 'ASIA')
        with mock.patch.object(tr, 'installed', return_value={'name': 'Test'}), \
                mock.patch.object(tr, 'run_installer', return_value=1):
            with self.assertRaises(ps3_update.UpdateError):
                ps3_update.take_out_translation(game)

    def test_a_translation_comes_out_before_the_update(self):
        import ps3_update
        game = make_game(self.tmp, 'ASIA')
        f = os.path.join(game, 'PS3_GAME', 'USRDIR', 'MSG', 'ASIA_ENGLISH', 'menu.msgbnd.dcx')
        with open(f, 'rb') as h:
            original = h.read()
        write(os.path.join(game, 'arabic_backup', 'MSG', 'ASIA_ENGLISH', 'menu.msgbnd.dcx'), original)
        write(f, b'arabic')
        with contextlib.redirect_stdout(io.StringIO()):
            ps3_update.take_out_translation(game)
            ps3_update.take_out_translation(game)      # nothing installed: nothing happens
        with open(f, 'rb') as h:
            self.assertEqual(h.read(), original)
        self.assertFalse(os.path.exists(os.path.join(game, 'arabic_backup')))


if __name__ == '__main__':
    unittest.main()
