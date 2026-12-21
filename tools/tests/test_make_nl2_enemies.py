"""Tests for the Northern Limit 2 enemies mod (tools/make_nl2_enemies.py, NOTES fix 344): made-up data only.

  python3 tools/tests/test_make_nl2_enemies.py
"""
import os
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import make_nl2_enemies as nl                   # noqa: E402
import make_random as mr                        # noqa: E402
import souls_formats as sf                      # noqa: E402
from test_make_item_catalog import bnd3, dcx    # noqa: E402


def nvm(y, x0, x1):
    """A flat square floor at height y, x0..x1 by 0..10."""
    v = [(x0, y, 0), (x1, y, 0), (x1, y, 10), (x0, y, 10)]
    t = [(0, 1, 2), (0, 2, 3)]
    vo, to = 0x80, 0x80 + 12 * len(v)
    d = struct.pack('>6I', 1, len(v), vo, len(t), to, to + 28 * len(t)).ljust(0x80, b'\0')
    return d + b''.join(struct.pack('>3f', *p) for p in v) + b''.join(struct.pack('>7I', *a, 0, 0, 0, 0) for a in t)


def part(name, kind, pos=(0, 0, 0), data=b''):
    head = 0x60
    nm = name.encode() + b'\0'
    nm += b'\0' * (-len(nm) % 4)
    e = bytearray(head) + nm + data
    struct.pack_into('>2i', e, 0, head, kind)
    struct.pack_into('>3f', e, 0x14, *pos)
    struct.pack_into('>2I', e, 0x58, head + len(nm), head + len(nm))
    return bytes(e)


def enemy(name, npc, pos):
    return part(name, nl.ENEMY, pos, struct.pack('>8i', 0, 0, 0, npc, 0, 0, -1, -1))


def hit(k):
    return part('h%04dB1' % k, nl.HIT, data=bytes(8) + struct.pack('>4I', 1 << k, 0, 0, 0) + bytes(8))


def nav(k, bits):
    return part('n%04dB1' % k, nl.NAVMESH, data=struct.pack('>4I', bits, 0, 0, 0))


def msb(parts):
    return mr.msb_write([[0, b'MODEL_PARAM_ST\0\0', [b'\0' * 16]], [0, b'PARTS_PARAM_ST\0\0', parts]])


def read_parts(d):
    return mr.msb_section(mr.msb_read(d), 'PARTS_PARAM_ST')[2]


def coll(e):
    return struct.unpack_from('>i', e, struct.unpack_from('>I', e, 0x5C)[0] + 0x1C)[0]


MESHES = {0: nl.nvm_read(nvm(95, 0, 10)), 1: nl.nvm_read(nvm(75, 0, 10)), 2: nl.nvm_read(nvm(45, 20, 30))}


class Navmesh(unittest.TestCase):
    def test_the_floor_under_the_feet(self):
        self.assertEqual(nl.region_under(MESHES, (5, 95.1, 5)), 0)
        self.assertEqual(nl.region_under(MESHES, (5, 75.1, 5)), 1)      # not the floor 20 m above
        self.assertEqual(nl.region_under(MESHES, (25, 44.8, 5)), 2)     # a little below its floor
        self.assertIsNone(nl.region_under(MESHES, (15, 95, 5)))
        self.assertIsNone(nl.region_under(MESHES, (5, 60, 5)))          # too far from both

    def test_bundle(self):
        like = sf.Bnd3(bnd3({0: b'old'}))
        like.entries[0]['name'] = 'N:\\x\\map\\m02_00_00_00\\n0000B0.nvm'
        got = sf.Bnd3(nl.nvm_bundle([('n0000b1.nvm', b'one'), ('n_layout.nvm', b'two')], like.write())).entries
        self.assertEqual([(e['id'], e['name'].rsplit('\\', 2)[1:], e['data']) for e in got],
                         [(0, ['m07_01_00_00', 'n0000B1.nvm'], b'one'), (1, ['m07_01_00_00', 'n_layout.nvm'], b'two')])

    def test_load_list(self):
        old = b'map:/MapStudio/m07_01_00_00.msb\r\nmap:/m07_01_00_00/m07_01_00_00.mcp\r\n'
        new = nl.patch_loadlist(old)
        self.assertEqual(new, old + b'map:/m07_01_00_00/m07_01_00_00.nvmbnd\r\n')
        self.assertEqual(nl.patch_loadlist(new), new)


class Msb(unittest.TestCase):
    PARTS = [enemy('a', 7, (5, 95.1, 5)), enemy('b', 7, (25, 45, 5)), enemy('model', 9, (5, 95, 5)),
             hit(0), hit(1), hit(2), nav(0, 1), nav(1, 2), nav(2, 2)]      # the last repeats the bits of n0001

    def test_each_enemy_gets_its_own_floor(self):
        d = msb(self.PARTS)
        out, placed, left = nl.patch_msb(d, MESHES, {7: 0})
        p = read_parts(out)
        self.assertEqual([coll(e) for e in p[:3]], [3, 5, -1])
        self.assertEqual((placed, left), ([('a', 7, 'h0000B1'), ('b', 7, 'h0002B1')], ['model']))
        self.assertEqual([struct.unpack_from('>I', e, struct.unpack_from('>I', e, 0x5C)[0])[0] for e in p[6:]], [1, 2, 4])
        self.assertEqual(p[3:6], read_parts(d)[3:6])

    def test_one_part_for_all(self):
        p = read_parts(nl.patch_msb(msb(self.PARTS), MESHES, {7: 0}, 4)[0])
        self.assertEqual([coll(e) for e in p[:3]], [4, 4, 4])

    def test_only_a_collision_part_will_do(self):
        for bad in (-1, 0, 6, 9):                # none, an enemy, a navmesh, past the end
            with self.assertRaises(SystemExit):
                nl.patch_msb(msb(self.PARTS), MESHES, {7: 0}, bad)


def world(event, ai):
    b = sf.Bnd3(bnd3({i: s for i, s in enumerate([b'define', event[1], b'lib'] + list(ai.values()))}))
    names = ['event_define.lua', event[0], 'ai\\out\\goal_list.lua'] + ['ai\\out\\' + n for n in ai]
    for i, (e, n) in enumerate(zip(b.entries, names)):
        e['name'], e['id'] = 'N:\\x\\script\\' + n, i if i < 2 else 998 + i
    raw, info = sf.dcx_decompress(dcx(b.write()))
    return sf.Bnd3(raw), info


class Scripts(unittest.TestCase):
    def test_bundle(self):
        worlds = {'m02': world(('m02_00_00_00.lua', b'x'), {'100000_battle.lua': b'function Unused() end'}),
                  'm03': world(('m03_02_00_00.lua', b'y'), {'212000_battle.lua': b'function A() Shared() end',
                                                            '300000_battle.lua': b'function Shared() end'})}
        out, names = nl.script_bundle(worlds, [('m07_01_00_00.lua', b'event')], {'212000_battle.lua'})
        self.assertEqual(names, ['212000_battle.lua', '300000_battle.lua'])
        got = sf.Bnd3(sf.dcx_decompress(out)[0]).entries
        self.assertEqual([(e['id'], mr.script_name(e), e['data']) for e in got],
                         [(0, 'event_define.lua', b'define'), (1, 'm07_01_00_00.lua', b'event'),
                          (1000, 'goal_list.lua', b'lib'), (1001, '212000_battle.lua', b'function A() Shared() end'),
                          (1002, '300000_battle.lua', b'function Shared() end')])

    def test_a_script_no_world_has(self):
        with self.assertRaises(AssertionError):
            nl.script_bundle({'m02': world(('m02_00_00_00.lua', b'x'), {})}, [], {'212000_battle.lua'})


if __name__ == '__main__':
    unittest.main()
