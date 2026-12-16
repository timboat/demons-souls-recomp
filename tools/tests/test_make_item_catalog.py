"""Tests for tools/make_item_catalog.py with a made-up game folder (no real game data anywhere in the repo).

  python3 tools/tests/test_make_item_catalog.py          (standard library unittest; a second or two)
"""
import contextlib
import hashlib
import io
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import make_item_catalog as mic   # noqa: E402

TOOL = os.path.join(TOOLS, 'make_item_catalog.py')


# ------------------------------------------------------------------------------------------ fixture builders

def dcx(payload):
    z = zlib.compress(payload)
    return (b'DCX\0' + b'\0' * 12 + b'DCS\0' + struct.pack('>II', len(payload), len(z)) + b'DCP\0DFLT' + b'\0' * 8 +
            b'DCA\0' + struct.pack('>I', 8) + z)


def bnd3(entries):
    """entries {id: bytes} -> BND3 (big-endian, ids + names)."""
    n = len(entries)
    table = 0x20
    names_at = table + 20 * n
    names = b''
    name_offs = []
    for i in entries:
        name_offs.append(names_at + len(names))
        names += ('N:\\x\\%d.bin' % i).encode() + b'\0'
    data_at = (names_at + len(names) + 15) & ~15
    out = bytearray(b'BND3' + b'07D7R6\0\0' + bytes([0x0E, 1, 0, 0]) + struct.pack('>ii', n, data_at) + b'\0' * 8)
    out += b'\0' * (data_at - len(out))
    pos = data_at
    for k, (i, d) in enumerate(entries.items()):
        out[table + 20 * k:table + 20 * k + 20] = struct.pack('>B3xiiii', 0x02, len(d), pos, i, name_offs[k])
        pos += len(d)
    out[names_at:names_at + len(names)] = names
    for i, d in entries.items():
        out += d
    return bytes(out)


def fmg(texts):
    """{id: str} -> FMG, one group per id run (what the game's files look like)."""
    ids = sorted(texts)
    groups, count = [], 0
    for i in ids:
        if groups and groups[-1][2] == i - 1:
            groups[-1][2] = i
        else:
            groups.append([count, i, i])
        count += 1
    ns = sum(g[2] - g[1] + 1 for g in groups)
    soff = 0x1C + 12 * len(groups)
    f = bytearray(0x1C)
    struct.pack_into('>III', f, 0xC, len(groups), ns, soff)
    for g in groups:
        f += struct.pack('>iii', *g)
    assert len(f) == soff
    f += b'\0' * (4 * ns)
    for fi, a, z in groups:
        for i in range(a, z + 1):
            o = len(f)
            f += texts[i].encode('utf-16-be') + b'\0\0'
            struct.pack_into('>I', f, soff + 4 * (fi + i - a), o)
    struct.pack_into('>I', f, 4, len(f))
    return bytes(f)


def param(rows, size):
    """rows [(id, bytes of `size`)] -> PARAM (row count at +0x0A, row table at +0x30, strings offset at +0)."""
    n = len(rows)
    data_at = 0x30 + 12 * n
    out = bytearray(0x30)
    struct.pack_into('>H', out, 0x0A, n)
    pos = data_at
    for rid, row in rows:
        out += struct.pack('>iII', rid, pos, 0)
        pos += size
    for rid, row in rows:
        assert len(row) == size
        out += row
    struct.pack_into('>I', out, 0, len(out))
    return bytes(out)


def weapon_row(cat, bullets=0):
    r = bytearray(176)
    r[mic.WEAPON_CAT_OFF] = cat
    struct.pack_into('>H', r, mic.WEAPON_BULLET_OFF, bullets)
    return bytes(r)


def goods_row(gtype):
    r = bytearray(80)
    r[mic.GOODS_TYPE_OFF] = gtype
    return bytes(r)


def make_game(root, region_tid=b'BLUS30443', variant='na', plain=False):
    """A made-up <root>/PS3_GAME/USRDIR with the two files the tool reads."""
    usr = os.path.join(root, 'PS3_GAME', 'USRDIR')
    os.makedirs(os.path.join(usr, 'PARAM', 'GAMEPARAM'))
    os.makedirs(os.path.join(usr, 'MSG', 'NA_ENGLISH'))
    with open(os.path.join(root, 'PS3_GAME', 'PARAM.SFO'), 'wb') as f:
        f.write(b'\0PSF\0\0\0\0TITLE_ID\0' + region_tid + b'\0')
    prm = bnd3({
        0: param([(1, weapon_row(0)), (2, weapon_row(0)), (10000, weapon_row(0)), (10001, weapon_row(0)),
                  (150000, weapon_row(12)), (160000, weapon_row(13, 50)), (170000, weapon_row(14, 0)),
                  (5, weapon_row(0)), (19000, weapon_row(0)), (20000, weapon_row(0))], 176),
        1: param([(10100, bytes(100)), (10200, bytes(100)), (10300, bytes(100))], 100),
        2: param([(100, bytes(60)), (101, bytes(60))], 60),
        3: param([(7, goods_row(3)), (9, goods_row(1)), (1000, goods_row(0)), (2000, goods_row(2)),
                  (2001, goods_row(2)), (9999, goods_row(0))], 80),
        13: param([(0, bytes(40)), (1000, bytes(40)), (2000, bytes(40))], 40),
        21: param([(1, bytes(192))], 192),
    })
    msg = bnd3({
        10: fmg({7: "False King Demon's Soul", 9: 'Copper Key', 1000: 'Crescent Moon Grass', 2000: 'Shard of Hardstone',
                 2001: 'Tab\there\r\nand\x07bell  spaces', 9999: 'White Eye Stone'}),
        11: fmg({1: 'All-purpose catalyst (For Debugging)', 2: 'Dummy thing', 10000: 'Dagger', 10001: 'Dagger+1',
                 150000: 'Buckler', 160000: 'Arrow', 170000: 'Bolt', 19000: '\u5f98\u5f8a\u77ed\u5263', 20000: 'Test'}),
        12: fmg({10100: 'Fluted Helm', 10200: 'Fluted Armor', 10300: ''}),
        13: fmg({100: 'Ring of Great Strength', 101: 'Ring of Mind'}),
        14: fmg({0: 'Test', 1000: 'Soul Arrow', 2000: "God's Wrath"}),
        18: fmg({2000: 'Dregling'}),
    })
    pfile = os.path.join(usr, 'PARAM', 'GAMEPARAM', 'gameparamna.parambnd' + ('' if plain else '.dcx'))
    with open(pfile, 'wb') as f:
        f.write(prm if plain else dcx(prm))
    with open(os.path.join(usr, 'MSG', 'NA_ENGLISH', 'item.msgbnd' + ('' if plain else '.dcx')), 'wb') as f:
        f.write(msg if plain else dcx(msg))
    return usr


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = mic.main(argv)
    return rc, out.getvalue(), err.getvalue()


def slurp(p):
    with open(p, 'rb') as f:
        return f.read()


def tree(root):
    out = []
    for d, _, fs in os.walk(root):
        for f in fs:
            p = os.path.join(d, f)
            out.append((os.path.relpath(p, root), os.path.getsize(p), hashlib.sha1(slurp(p)).hexdigest()))
    return sorted(out)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='itemcat_')
        self.game = os.path.join(self.tmp, 'game')
        self.gd = os.path.join(self.tmp, 'gamedata')
        os.makedirs(self.gd)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def items(self):
        with open(os.path.join(self.gd, 'modmenu', 'items.tsv'), 'rb') as f:
            return f.read()


class Format(Base):
    def test_rows(self):
        make_game(self.game)
        rc, out, err = run(['--game', self.game, '--gamedata', self.gd])
        self.assertEqual((rc, err), (0, ''), out)
        raw = self.items()
        self.assertNotIn(b'\r', raw)
        self.assertTrue(raw.endswith(b'\n'))
        lines = raw.decode('utf-8').split('\n')[:-1]
        self.assertEqual(lines[0], 'DES_MODMENU_ITEMS 1 US')
        got = [l.split('\t') for l in lines[1:]]
        self.assertTrue(all(len(r) == 4 and r[3] and r[3] == r[3].strip() for r in got))
        want = [
            ['weapon', '10000', '1', 'Dagger'], ['weapon', '10001', '1', 'Dagger+1'],
            ['weapon', '160000', '50', 'Arrow'], ['weapon', '170000', '99', 'Bolt'],
            ['shield', '150000', '1', 'Buckler'],
            ['armor', '10100', '1', 'Fluted Helm'], ['armor', '10200', '1', 'Fluted Armor'],
            ['goods', '1000', '99', 'Crescent Moon Grass'], ['goods', '9999', '99', 'White Eye Stone'],
            ['spell', '1000', '1', 'Soul Arrow'], ['spell', '2000', '1', "God's Wrath"],
            ['ring', '100', '1', 'Ring of Great Strength'], ['ring', '101', '1', 'Ring of Mind'],
            ['material', '7', '1', "False King Demon's Soul"], ['material', '2000', '99', 'Shard of Hardstone'],
            ['material', '2001', '99', 'Tab here and bell spaces'],
            ['key', '9', '1', 'Copper Key'],
        ]
        self.assertEqual(got, want)
        self.assertIn('dropped: noname', out)
        self.assertIn('weapon 4', out)

    def test_sorted_by_category_then_numeric_id(self):
        make_game(self.game)
        run(['--game', self.game, '--gamedata', self.gd])
        rows = [l.split('\t') for l in self.items().decode().split('\n')[1:-1]]
        order = {c: i for i, c in enumerate(mic.CATEGORIES)}
        keys = [(order[r[0]], int(r[1])) for r in rows]
        self.assertEqual(keys, sorted(keys))
        self.assertEqual(len(keys), len(set(keys)))

    def test_deterministic(self):
        make_game(self.game)
        run(['--game', self.game, '--gamedata', self.gd])
        a = self.items()
        gd2 = os.path.join(self.tmp, 'gd2')
        run(['--game', self.game, '--gamedata', gd2])
        with open(os.path.join(gd2, 'modmenu', 'items.tsv'), 'rb') as f:
            self.assertEqual(a, f.read())

    def test_plain_bnd_and_region_tag(self):
        make_game(self.game, region_tid=b'BLES00932', plain=True)
        rc, _, err = run(['--game', self.game, '--gamedata', self.gd])
        self.assertEqual((rc, err), (0, ''))
        self.assertEqual(self.items().split(b'\n')[0], b'DES_MODMENU_ITEMS 1 EU')
        rc, _, _ = run(['--game', self.game, '--gamedata', self.gd, '--region', 'asia'])
        self.assertEqual(self.items().split(b'\n')[0], b'DES_MODMENU_ITEMS 1 ASIA')

    def test_japanese_names_kept_in_japan(self):
        make_game(self.game, region_tid=b'BCJS30022')
        run(['--game', self.game, '--gamedata', self.gd])
        self.assertIn('徘徊短剣'.encode(), self.items())

    def test_stdout_writes_nothing(self):
        make_game(self.game)
        before = tree(self.tmp)
        rc, out, _ = run(['--game', self.game, '--gamedata', self.gd, '--stdout'])
        self.assertEqual(rc, 0)
        self.assertTrue(out.startswith('DES_MODMENU_ITEMS 1 US\n'))
        self.assertEqual(before, tree(self.tmp))

    def test_writes_only_under_modmenu(self):
        make_game(self.game)
        before = tree(self.game)
        run(['--game', self.game, '--gamedata', self.gd])
        self.assertEqual(before, tree(self.game))
        self.assertEqual([t[0] for t in tree(self.gd)], [os.path.join('modmenu', 'items.tsv')])

    def test_cli_process(self):
        make_game(self.game)
        r = subprocess.run([sys.executable, '-I', TOOL, '--game', self.game, '--gamedata', self.gd, '--quiet'],
                           capture_output=True, text=True)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, '', ''))
        self.assertTrue(os.path.isfile(os.path.join(self.gd, 'modmenu', 'items.tsv')))


class Robust(Base):
    def check_fail(self, rc_expected):
        rc, out, err = run(['--game', self.game, '--gamedata', self.gd])
        self.assertEqual(rc, rc_expected, (out, err))
        self.assertEqual(len([l for l in err.split('\n') if l]), 1, err)
        self.assertNotIn('Traceback', err)
        self.assertFalse(os.path.exists(os.path.join(self.gd, 'modmenu', 'items.tsv')))

    def test_no_game(self):
        self.check_fail(1)
        os.makedirs(self.game)
        self.check_fail(1)

    def test_missing_files(self):
        usr = make_game(self.game)
        os.remove(os.path.join(usr, 'MSG', 'NA_ENGLISH', 'item.msgbnd.dcx'))
        self.check_fail(2)

    def test_garbage_and_truncated(self):
        usr = make_game(self.game)
        pf = os.path.join(usr, 'PARAM', 'GAMEPARAM', 'gameparamna.parambnd.dcx')
        good = slurp(pf)
        for blob in (b'', b'DCX\0', os.urandom(500), good[:len(good) // 2], good[:40], b'BND3' + b'\xff' * 60):
            with open(pf, 'wb') as f:
                f.write(blob)
            self.check_fail(2)

    def test_keeps_the_old_file_on_failure(self):
        usr = make_game(self.game)
        run(['--game', self.game, '--gamedata', self.gd])
        old = self.items()
        with open(os.path.join(usr, 'MSG', 'NA_ENGLISH', 'item.msgbnd.dcx'), 'wb') as f:
            f.write(b'junk')
        rc, _, err = run(['--game', self.game, '--gamedata', self.gd])
        self.assertEqual(rc, 2)
        self.assertEqual(old, self.items())

    def test_unwritable_gamedata(self):
        make_game(self.game)
        blocker = os.path.join(self.tmp, 'blocker')
        open(blocker, 'w').close()
        rc, _, err = run(['--game', self.game, '--gamedata', blocker])
        self.assertEqual(rc, 2)
        self.assertIn('cannot write', err)

    def test_fuzz_inner_tables(self):
        """Truncated / bit-flipped PARAM and FMG tables inside valid containers: an exit code and one line, no crash."""
        make_game(self.game)
        usr = os.path.join(self.game, 'PS3_GAME', 'USRDIR')
        pf = os.path.join(usr, 'PARAM', 'GAMEPARAM', 'gameparamna.parambnd')
        mf = os.path.join(usr, 'MSG', 'NA_ENGLISH', 'item.msgbnd')
        shutil.rmtree(self.game)
        make_game(self.game, plain=True)
        pristine = {p: slurp(p) for p in (pf, mf)}
        rnd = random.Random(7)
        for _ in range(300):
            p = rnd.choice((pf, mf))
            b = bytearray(pristine[p])
            if rnd.random() < 0.4:
                b = b[:rnd.randrange(len(b))]
            else:
                for _ in range(rnd.randrange(1, 12)):
                    b[rnd.randrange(len(b))] = rnd.randrange(256)
            with open(p, 'wb') as f:
                f.write(b)
            rc, out, err = run(['--game', self.game, '--gamedata', self.gd, '--stdout'])
            self.assertIn(rc, (0, 1, 2), (rc, err))
            self.assertNotIn('unexpected', err)
            self.assertNotIn('Traceback', err)
            if rc:
                self.assertEqual(len([l for l in err.split('\n') if l]), 1, err)
            with open(p, 'wb') as f:
                f.write(pristine[p])


class Units(unittest.TestCase):
    def test_clean_name(self):
        self.assertEqual(mic.clean_name('a\tb\nc\x00d  e '), 'a b c d e')
        self.assertEqual(mic.clean_name(None), '')
        self.assertEqual(mic.clean_name('\x01\x02'), '')

    def test_junk(self):
        for n in ('None', '-', '???', 'Test', 'dummy item', '(For Debugging)', '%d'):
            self.assertTrue(mic.junk(n), n)
        for n in ('Dagger', 'Tester Ring', 'Moonlight Greatsword', "Phalanx's Contest"):
            self.assertFalse(mic.junk(n), n)

    def test_fmg_bounds(self):
        with self.assertRaises(mic.CatalogError):
            mic.parse_fmg(b'\0' * 10)
        f = fmg({1: 'abc', 2: 'def'})
        self.assertEqual(mic.parse_fmg(f), {1: 'abc', 2: 'def'})
        self.assertEqual(mic.parse_fmg(f[:-6]).get(1), 'abc')   # last string cut: dropped, not a crash

    def test_param_bounds(self):
        with self.assertRaises(mic.CatalogError):
            mic.parse_param(b'\0' * 20)
        p = bytearray(param([(1, bytes(8))], 8))
        struct.pack_into('>H', p, 0x0A, 5000)
        with self.assertRaises(mic.CatalogError):
            mic.parse_param(bytes(p))


if __name__ == '__main__':
    unittest.main(verbosity=1)
