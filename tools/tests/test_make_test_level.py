"""Tests for the test level generator (tools/make_test_level.py, NOTES fix 366): made-up data only. One test more reads the
20 rest pose files of a real game folder, when DES_TEST_GAME names one.

  python3 tools/tests/test_make_test_level.py
"""
import copy
import math
import os
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import make_random as mr                        # noqa: E402
import make_test_level as tl                    # noqa: E402
from test_make_item_catalog import bnd3         # noqa: E402

PERF_SPOT = (-12.0, -45.0)          # break_ab.ps1 -Spot testlevel stands here for the three breaks
CHAIN_SPOT = tl.SECTIONS[0]['spots'][102][:2]   # and here for the explosions


def level(count=300, tiles=2):
    objects = tl.layout(count)
    return tl.build_msb(objects, tiles, {}), objects


def change(msb, find, off, fmt, value):
    """The MSB with one field of the first part of that name changed (off from the part's start, or its type data)."""
    lists = mr.msb_read(msb)
    parts = mr.msb_section(lists, 'PARTS_PARAM_ST')[2]
    i = next(k for k, e in enumerate(parts) if mr.ent_name(e) == find)
    e = bytearray(parts[i])
    at = struct.unpack_from('>I', e, 0x58 if off[0] == 'base' else 0x5C)[0] + off[1] if isinstance(off, tuple) else off
    struct.pack_into(fmt, e, at, value)
    parts[i] = bytes(e)
    return mr.msb_write(lists)


def flver(low=0.0):
    return b'FLVER\0'.ljust(0x28, b'\0') + struct.pack('>6f', -.5, low, -.5, .5, 1, .5) + bytes(64)


def pose(x=1.0, y=0.0, z=0.0, moving=0):
    """The 8 bytes of one loose piece, as the game packs them."""
    q = [round(v * 64) & 0x1FFF for v in (x, y, z)]
    return bytes((1, 2, 3)) + (q[0] << 27 | q[1] << 14 | q[2] << 1 | moving).to_bytes(5, 'big')


def fake_poses(objects):
    """One recording an object: its number is in the x of the first piece."""
    flat = [o for sec in objects for o in sec]
    return tl.write_poses(len(flat), {i: (1, [pose(2 + i % 50, .1)] + [pose()] * (tl.MODELS[o['model']][0] - 1)) for i, o in enumerate(flat)})


def fake_game(root):
    usr = os.path.join(root, mr.USR)
    d = os.path.join(usr, 'MAP', tl.FLOOR.upper())
    for p in (d, os.path.join(usr, 'MAP', 'MAPSTUDIO'), os.path.join(usr, 'SCRIPT'), os.path.join(usr, 'OBJ')):
        os.makedirs(p)
    nvm = b'nvm data'
    mcp = struct.pack('>8I6f', 2, 0, 1, 0x10, 0x6363620A, 0, 0, 0x10, -50, -1, -50, 50, 2, 50)
    files = {'m0000b0.flver': flver(), 'm0000b0.flver.dcx': b'packed', 'h0000b0.hkx': b'hh', 'l0000b0.hkx': b'll', 'n0000b0.nvm': nvm,
             tl.FLOOR + '.mcg': b'mcg', tl.FLOOR + '.mcp': mcp,
             tl.FLOOR + '.nvmbnd': ('N:\\map\\%s\\n0000B0.nvm' % tl.FLOOR).encode() + nvm}
    for n, b in files.items():
        with open(os.path.join(d, n), 'wb') as f:
            f.write(b)
    for m in tl.MODELS:
        with open(os.path.join(usr, 'OBJ', m + '.objbnd'), 'wb') as f:
            f.write(bnd3({200: flver(-0.17 if m == 'o6752' else 0)}))
    with open(os.path.join(usr, 'EBOOT.elf'), 'wb') as f:
        f.write(b'program')
    os.makedirs(os.path.join(usr, 'MAP', 'BREAKOBJ'))
    objects = tl.layout(130)                            # stands in for a real map with every model in it
    for n, b in ((('BREAKOBJ', 'm02_00_00_00.breakobj'), fake_poses(objects)),
                 (('MAPSTUDIO', 'm02_00_00_00.msb'), tl.build_msb(objects, 1, {}))):
        with open(os.path.join(usr, 'MAP', *n), 'wb') as f:
            f.write(b)
    return usr


class RestPoses(unittest.TestCase):
    def test_places(self):
        for want in ((0, 0, 0, False), (3.25, -1.5, 63.984375, True), (-64, 63.984375, -0.015625, False)):
            self.assertEqual(tl.pose_place(pose(*want)), want)

    def test_there_and_back(self):
        poses = {0: (1, [pose()]), 8: (2, [pose(i / 8) for i in range(255)]), 9: (1, [pose()] * 32)}
        b = tl.write_poses(10, poses)
        self.assertEqual(b[8:14].hex(), '0000000a0103')               # ten objects; bits 0, 8 and 9
        self.assertEqual(b[14:17].hex(), '200b01')                    # type 1, 11 bytes, 1 piece
        self.assertEqual(tl.read_poses(b), (10, poses))
        self.assertEqual(tl.write_poses(*tl.read_poses(b)), b)

    def test_broken_files(self):
        b = tl.write_poses(10, {3: (1, [pose()] * 4)})
        for bad in (b'', b[:11], b[:13], b[:14], b[:-1], b + b'x', b'x' + b[1:], b[:16] + b'\5' + b[17:]):
            with self.assertRaises(ValueError):
                tl.read_poses(bad)
        for poses in ({10: (1, [pose()])}, {0: (1, [])}, {0: (8, [pose()])}, {0: (1, [pose()] * 256)}):
            with self.assertRaises(ValueError):
                tl.write_poses(10, poses)

    def test_which_recordings(self):
        flat, high, slope, never = [pose()] * 4, [pose(y=.5)] + [pose()] * 3, [pose(y=-2)] * 4, [pose(moving=1)] * 3 + [pose()]
        heap = [pose(x=0)] * 4                                       # all in one place: nobody recorded it
        self.assertEqual(tl.flat_poses([never, high, heap, slope, flat]), [flat, high])
        self.assertEqual(len(tl.flat_poses([flat] * 20)), tl.POSE_CHOICE)

    def test_every_object_has_poses_that_fit(self):
        objects = tl.layout(130)
        msb = tl.build_msb(objects, 1, {})
        _, models, parts = tl.check_msb(msb)
        with tempfile.TemporaryDirectory() as t:
            recorded = tl.disc_poses(fake_game(os.path.join(t, 'game')))
        b = tl.level_poses(objects, recorded)
        self.assertEqual(tl.check_poses(b, parts, models), [])
        n, poses = tl.read_poses(b)
        self.assertEqual((n, len(poses)), (sum(map(len, objects)),) * 2)
        first = [poses[i][1][0] for i, o in enumerate(o for sec in objects for o in sec) if o['model'] == 'o0105']
        self.assertEqual(len(set(first)), min(tl.POSE_CHOICE, len(first)))        # not all alike
        self.assertIn('for 9 objects', tl.check_poses(tl.write_poses(9, {}), parts, models)[0])
        wrong = dict(poses)
        wrong[4] = 1, [pose()]
        del wrong[7]
        self.assertEqual(len(tl.check_poses(tl.write_poses(n, wrong), parts, models)), 2)
        self.assertEqual(tl.check_poses(b'x', parts, models), ['not a breakobj file'])
        with self.assertRaises(SystemExit):
            tl.level_poses(objects, dict(recorded, o0106=[]))

    def test_without_them(self):
        with tempfile.TemporaryDirectory() as t:
            usr = fake_game(os.path.join(t, 'game'))
            files, objects, tiles = tl.build(usr)
            rel = 'MAP/BREAKOBJ/m99_70_00_00.breakobj'
            bare = tl.build(usr, poses=False)[0]
            self.assertEqual({k: v for k, v in files.items() if k != rel}, bare)
            self.assertIn(b'rest poses for all objects', tl.describe(objects, tiles, files[rel]))
            self.assertIn(b'no rest poses', tl.describe(objects, tiles))
            out = os.path.join(t, 'level')
            tl.write(os.path.join(t, 'game'), out, files, b'x', True)
            self.assertIsNotNone(mr.find(os.path.join(out, mr.USR), *rel.split('/')))
            tl.write(os.path.join(t, 'game'), out, bare, b'x', True)
            self.assertIsNone(mr.find(os.path.join(out, mr.USR), *rel.split('/')))

    @unittest.skipUnless(os.environ.get('DES_TEST_GAME'), 'DES_TEST_GAME names no game folder')
    def test_the_real_files(self):
        folder = mr.find(os.path.join(os.environ['DES_TEST_GAME'], mr.USR), 'MAP', 'BREAKOBJ')
        names = [f for f in os.listdir(folder) if f.lower().endswith('.breakobj') and not f.lower().startswith('m99')]
        self.assertEqual(len(names), 20)
        for f in names:
            b = mr.rd(os.path.join(folder, f))
            self.assertEqual(tl.write_poses(*tl.read_poses(b)), b, f)


class Layout(unittest.TestCase):
    def test_sizes(self):
        for want in (50, 130, 300, 430):
            objects = [o for sec in tl.layout(want) for o in sec]
            self.assertLess(abs(len(objects) - want), 12)
            self.assertLessEqual(sum(tl.MODELS[o['model']][0] for o in objects), tl.PIECES)

    def test_ids_do_not_move_with_the_size(self):
        for n in (50, 300, 430):
            objects = tl.layout(n)[0]
            of = lambda name: [o['id'] for o in objects if o['group'].startswith(name) and o['id'] != -1]
            self.assertEqual(of('small powder'), list(range(2001, 2011)))
            self.assertEqual(of('big powder'), list(range(2011, 2021)))
            self.assertEqual(of('one of each'), [2021, 2022])
            self.assertEqual(of('powder barrels among')[0], 2023)

    def test_chains_reach_the_next_barrel(self):
        """The middle of the next barrel in each row is inside the radius of the explosion."""
        radius = {'o0140': 1.5, 'o0141': 3.0}
        objects = tl.layout(300)[0]
        for name in ('small powder', 'big powder', 'powder barrels among'):
            ex = [o for o in objects if o['group'].startswith(name) and o['id'] != -1]
            seen, todo = {ex[0]['id']}, [ex[0]]
            while todo:
                a = todo.pop()
                for b in ex:
                    if b['id'] not in seen and math.hypot(a['x'] - b['x'], a['z'] - b['z']) < radius[a['model']]:
                        seen.add(b['id'])
                        todo.append(b)
            self.assertEqual(len(seen), len(ex), name)

    def test_the_way_is_clear(self):
        for n in (50, 300, 430):
            for o in tl.layout(n)[0]:
                if o['z'] < 40:
                    self.assertGreaterEqual(abs(o['x']), 4)

    def test_perf_spot(self):
        """break_ab.ps1 breaks the nearest 10, 50 and 150 objects of the medium level: none of them may explode."""
        objects = sorted(tl.layout(tl.SIZES['medium'])[0], key=lambda o: math.dist((o['x'], o['z']), PERF_SPOT))
        self.assertTrue(all(o['id'] == -1 for o in objects[:210]))
        self.assertFalse(tl.SILENT & {o['model'] for o in objects[:150]})

    def test_the_spots_see_what_they_are_for(self):
        """Both perf spots look along +z: what breaks must be in the picture (35 degrees to each side, camera 4 m behind)."""
        objects = tl.layout(tl.SIZES['medium'])[0]
        seen = lambda o, spot: abs(math.degrees(math.atan2(o['x'] - spot[0], o['z'] - spot[1] + 4))) < 35 and o['z'] > spot[1] - 4
        near = sorted(objects, key=lambda o: math.dist((o['x'], o['z']), PERF_SPOT))
        for n, least in ((10, 10), (50, 40), (150, 80)):
            self.assertGreaterEqual(sum(seen(o, PERF_SPOT) for o in near[:n]), least)
        ex = [o for o in objects if o['id'] in range(2001, 2021) or o['id'] in range(2023, 2032)]
        self.assertGreaterEqual(sum(seen(o, CHAIN_SPOT) for o in ex), 20)

    def test_silent_models_only_in_the_sample_row(self):
        for o in tl.layout(tl.SIZES['medium'])[0]:
            self.assertTrue(o['model'] not in tl.SILENT or o['group'].startswith('one of each'))


class Msb(unittest.TestCase):
    def test_good(self):
        for n, tiles in ((50, 1), (300, 2), (430, 5)):
            msb, objects = level(n, tiles)
            bad, models, parts = tl.check_msb(msb)
            self.assertEqual(bad, [])
            self.assertEqual(sum(p['kind'] == tl.OBJECT_T for p in parts), len(objects[0]))
            self.assertEqual([p['pos'][2] for p in parts if p['kind'] == tl.HIT_T], [100.0 * i for i in range(tiles)])
            self.assertEqual(tl.check_lua(tl.build_lua(objects), parts, models), [])

    def test_same_bytes_again(self):
        self.assertEqual(level()[0], level()[0])
        self.assertEqual(tl.build_lua(tl.layout(300)), tl.build_lua(tl.layout(300)))

    def test_faults_are_found(self):
        msb, _ = level()
        for find, off, fmt, value, text in (
                ('o0105_0000', 0xC, '>i', 999, 'wrong model number'),
                ('o0105_0000', 0xC, '>i', 0, 'wrong model number'),
                ('o0105_0000', 8, '>i', 5, 'running number'),
                ('o0105_0000', ('base', 0), '>i', 2001, 'used twice'),
                ('o0105_0000', ('base', 0), '>i', 12000, 'outside 0-9999'),
                ('o0105_0000', 0x38, '>I', 0, 'draw groups'),
                ('o0105_0000', 0x14, '>f', 60.0, 'beside the floor'),
                ('o0140_0001', 0x14, '>f', -5.0, 'stand in each other'),
                ('h0000B0', 0x48, '>I', 0, 'display groups'),
                ('h0000B0', 0x1C, '>f', 1.0, 'floor pieces and their collision'),
                ('c2110_0000', ('data', 0x1C), '>i', 3, 'collision part 3'),
                ('c0000_0000', 0x24, '>f', 0.0, 'does not look along +z'),
                ('c0000_0000', ('base', 0), '>i', 998, 'no player part 999')):
            bad = tl.check_msb(change(msb, find, off, fmt, value))[0]
            self.assertTrue(any(text in b for b in bad), (find, text, bad))

    def test_script_faults_are_found(self):
        msb, objects = level()
        _, models, parts = tl.check_msb(msb)
        lua = tl.build_lua(objects)
        for old, new in ((b'(13101,2001,-1', b'(13101,2099,-1'), (b'SingleReset(proxy,13102);', b''), (b'(proxy,13103,2003,10190)', b'(proxy,13103,2003,10200)'),
                         (b'CreateBulletOwner(proxy,400);', b''), (b'(13102,2002', b'(13101,2002')):
            self.assertEqual(lua.count(old), 1)
            self.assertTrue(tl.check_lua(lua.replace(old, new), parts, models), old)

    def test_a_second_section(self):
        """What HOW TO ADD A SECTION says is all it takes."""
        keep = copy.deepcopy(tl.SECTIONS)
        try:
            tl.SECTIONS.append(dict(name='more', tile=1, ids=2101, flags=13201, spots={201: (0, -45, 'start')},
                                    groups=[tl.group('row', (-5, 0), (3, 0), (4, 1), ['o0141', 'o0106'], grow=False)]))
            msb, objects = level(300, 3)
            bad, models, parts = tl.check_msb(msb)
            self.assertEqual(bad + tl.check_lua(tl.build_lua(objects), parts, models), [])
            self.assertEqual([o['id'] for o in objects[1]], [2101, -1, 2102, -1])
            self.assertEqual({o['z'] for o in objects[1]}, {100.0})
            self.assertEqual([p['pos'][2] for p in parts if p['id'] == 201], [55.0])
            self.assertIn(b'TestLevel_Section2(proxy)', tl.build_lua(objects))
        finally:
            tl.SECTIONS[:] = keep


class Files(unittest.TestCase):
    def test_load_list(self):
        self.assertEqual(tl.load_list().split(b'\r\n')[0], b'map:/MapStudio/m99_70_00_00.msb')
        self.assertEqual(tl.load_list().count(b'\r\n'), 4)

    def test_build_and_write(self):
        with tempfile.TemporaryDirectory() as t:
            game, out = os.path.join(t, 'game'), os.path.join(t, 'level')
            usr = fake_game(game)
            files, objects, tiles = tl.build(usr)
            self.assertEqual((files, tiles), (tl.build(usr)[0], 2))
            d = 'MAP/M99_70_00_00/m99_70_00_00'
            self.assertEqual(files[d + '.mcp'][0x10:0x14].hex(), '63460000')
            self.assertEqual(struct.unpack_from('>6f', files[d + '.mcp'], 0x20), (-51, -2, -51, 51, 20, 151))
            self.assertIn(b'\\m99_70_00_00\\n0000B0.nvm', files[d + '.nvmbnd'])
            parts = tl.check_msb(files['MAP/MAPSTUDIO/m99_70_00_00.msb'])[2]
            self.assertAlmostEqual(next(p for p in parts if p['name'] == 'o6752_0000')['pos'][1], 0.17, 5)
            text = tl.describe(objects, tiles)
            for files_only in (True, False, False):      # the third run replaces the second one's files
                tl.write(game, out, files, text, files_only)
                for rel, data in files.items():
                    self.assertEqual(mr.rd(os.path.join(out, mr.USR, *rel.split('/'))), data)
                self.assertEqual(os.path.exists(os.path.join(out, mr.USR, 'EBOOT.elf')), not files_only)
            self.assertIsNone(mr.find(usr, 'MAP', 'M99_70_00_00'))
            self.assertEqual(os.listdir(os.path.join(usr, 'SCRIPT')), [])
            self.assertEqual(sorted(os.listdir(t)), ['game', 'level'])

    def test_the_fallback_block(self):
        with tempfile.TemporaryDirectory() as t:
            usr = fake_game(os.path.join(t, 'game'))
            try:
                tl.use_block(60)
                files = tl.build(usr)[0]
            finally:
                tl.use_block(70)
            self.assertEqual(len(files), 13)
            self.assertTrue(all('70' not in f for f in files))
            self.assertEqual(files['MAP/M99_60_00_00/m99_60_00_00.mcp'][0x10:0x14].hex(), '633c0000')
            self.assertIn(b'Initialize_m99_60_00_00(proxy)', files['SCRIPT/m99_60_00_00.lua'])
            self.assertFalse([f for f, b in files.items() if b'm99_70' in b])

    def test_effect_sounds(self):
        mark = bytes.fromhex('4b000000030001000000030000000400010000003e000000')
        self.assertEqual(tl.effect_sounds(b'xx' + mark + struct.pack('<i', 96108) + b'x' + mark + struct.pack('<i', 7)), [96108, 7])
        self.assertEqual(tl.effect_sounds(b'nothing'), [])

    def test_a_shared_file_is_not_written_through(self):
        with tempfile.TemporaryDirectory() as t:
            a, b = os.path.join(t, 'a'), os.path.join(t, 'b')
            with open(a, 'wb') as f:
                f.write(b'the player\'s')
            os.link(a, b)
            tl.put(b, b'new')
            self.assertEqual((mr.rd(a), mr.rd(b)), (b'the player\'s', b'new'))

    def test_folders_that_are_refused(self):
        with tempfile.TemporaryDirectory() as t:
            game = os.path.join(t, 'game')
            os.makedirs(os.path.join(game, 'sub'))
            other = os.path.join(t, 'other')
            os.makedirs(other)
            with open(os.path.join(other, 'mine.txt'), 'w') as f:
                f.write('x')
            for out in (game, os.path.join(game, 'sub'), t, other):
                with self.assertRaises(SystemExit):
                    tl.write(game, out, {}, b'', True)
            self.assertEqual(os.listdir(other), ['mine.txt'])


if __name__ == '__main__':
    unittest.main()
