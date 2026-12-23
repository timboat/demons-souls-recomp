#!/usr/bin/env python3
"""DEVELOPER TOOL: builds our own test level, map m99_70_00_00, from your own game folder (docs/TEST_LEVEL.md, NOTES fix 366).

  python tools/make_test_level.py                          game/ -> game_testlevel/, a complete game folder made of hard
                                                           links (no extra disk space) plus the level
  python tools/make_test_level.py <game> --out <folder>    other folders
  python tools/make_test_level.py ... --files-only         only the level's own files, in the same folder structure
  python tools/make_test_level.py ... --objects small|medium|large|<50..450>    how full section 1 is (default medium)
  python tools/make_test_level.py ... --tiles <n>          floor tiles of 100 x 100 m (default: one more than the sections use)
  python tools/make_test_level.py ... --rest-poses off     without the recorded rest poses of the loose pieces (fix 373): a break
                                                           of 500 pieces and more is then far dearer than in a real map
  python tools/make_test_level.py ... --check              builds nothing: reads the level in the output folder again and
                                                           checks every reference in it
  python tools/make_test_level.py ... --block 60           the same level in place of the disc's own m99_60_00_00 (only in the
                                                           output folder): for the case that the new block 70 does not load

The source folder is only read. The same options and game files always give the same bytes. The level has its own saves
(PS3_GAMEDATA_ROOT, see docs/TEST_LEVEL.md): a save made in it must never get into a normal game, which has no such map.

The parts of the level come from the disc: the floor, its collision and navmesh from the developers' test map
m99_99_98_10, the objects from OBJ/, the ground texture and light of area 99. New are the map file (MSB), the script and
the load list. Which objects stand where is plain data: SECTIONS below. x = to the right, z = ahead, in metres; the player
arrives at the near end of the section's tile (z = -45) and looks along +z (yaw 180: yaw 0 looks along -z).
"""
import argparse
import math
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import make_random as mr     # noqa: E402  (MSB and PARAM readers, link_tree through br)
import souls_formats as sf   # noqa: E402
import make_nl2_enemies as nl2   # noqa: E402  (script_bundle: makes a world's script bundle)

BLOCK = 'm99_70_00_00'
MAP_ID = 0x63460000
FLOOR = 'm99_99_98_10'                     # a flat 100 x 100 m floor, y = 0
TILE = 100.0
STAMP = 'TEST_LEVEL.txt'
BUNDLE = 'SCRIPT/m99.luabnd.dcx.sdat'      # the name the game opens; a plain DCX there is fine (fix 335)

POSES = 'MAP/BREAKOBJ/%s.breakobj'         # where the pieces of broken objects come to rest (NOTES fix 373)

# ------------------------------------------------------------------------------------------------- the level as data

# Objects that fall apart: number of loose pieces (rigid bodies of oNNNN_1.hkx) and what they are. All have 1 hit point.
MODELS = {
    'o0105': (25, 'barrel'), 'o0106': (19, 'crate'), 'o0140': (25, 'small powder barrel'),
    'o0141': (50, 'big powder barrel'), 'o2400': (53, 'wood'), 'o2402': (59, 'wood'), 'o2410': (48, 'wood'),
    'o4211': (21, 'pottery'), 'o4215': (26, 'pottery'), 'o4216': (37, 'wood'), 'o4217': (17, 'metal'),
    'o6242': (57, 'wood'), 'o6245': (70, 'barrel cart'), 'o6750': (49, 'stone'), 'o6751': (49, 'stone'),
    'o6752': (45, 'stone'),
}
# Models whose sounds are in the bank of another area (ds_se_m04, ds_se_m06), so they break without one here. They stand only in
# the row "one of each": a group that is timed has to make its noise too.
SILENT = {'o4211', 'o4215', 'o4217', 'o6750', 'o6751', 'o6752'}
# Objects that explode when fire touches them -> BehaviorParam row of the explosion (Boletaria's own two kinds: fire damage
# 155 / 165, half a second after the hit, radius 1.5 / 3 m). Every one of these gets an entity id and an event flag.
EXPLOSIVE = {'o0140': 10190, 'o0141': 10200}


def group(name, at, step, size, models, grow=True, every_other=None):
    """A block of objects: its corner nearest the player and the path (x, z), the step between objects (dx, dz), (columns,
    rows) at size 1, and the models, dealt out in turn. grow: --objects changes its size. every_other: this model on every
    second place of every second row."""
    return dict(name=name, at=at, step=step, size=size, models=models, grow=grow, every_other=every_other)


# HOW TO ADD A SECTION: append a dict to SECTIONS. It needs
#   name    shown in TEST_LEVEL.txt
#   tile    its floor tile: x -50..50, z tile * 100 - 50 .. tile * 100 + 50. All positions are relative to the tile's
#           middle. One section a tile, so nothing in one section reaches another; the floor grows by itself.
#   ids     first entity id of its exploding objects (99 are kept for a section: 2001, 2101, 2201 ...)
#   flags   first of its 99 event flags. No script, talk script or map of the disc names a number in 13086-13499 or
#           13606-13999: 13101, 13201, 13301, 13401, 13601, 13701 ... are free.
#   spots   {spawn point: (x, z, what)}: section n uses n01, n02 ... (n = 1 for the first section), so the warp
#           99,70,201 leads to section 2. Never 400 (the bullet owner), and no number an object uses.
#   groups  a list of group(...)
# A section that needs other things (enemies, lifts, script events) gets its own function: parts are added in build_msb
# and script text in build_lua, both take the section dict. Then make the level again and run --check.
SECTIONS = [
    dict(name='break field', tile=0, ids=2001, flags=13101, spots={
        101: (0, -22, 'between the crates and the close rows, the heavy heap ahead'),
        102: (0, 0, 'before the two rows of powder barrels and the mixed block'),
        103: (0, 38, 'the sample row'),
    }, groups=[
        group('crates and barrels', (-5, -38), (-1.6, 1.6), (12, 10), ['o0106', 'o0105']),
        group('crates and barrels, close rows', (5, -38), (1.2, 2.5), (12, 4), ['o0105', 'o0106']),
        group('heavy heap', (-5, -14), (-2.1, 2.5), (5, 5), ['o2402', 'o6245', 'o6242', 'o2400']),
        group('small powder barrels, a chain', (-5, 14), (-1.2, 0), (10, 1), ['o0140'], grow=False),
        group('big powder barrels, a chain', (-5, 27), (-2.5, 0), (10, 1), ['o0141'], grow=False),
        group('one of each, 5 m apart', (-37.5, 44), (5, 0), (16, 1),
              ['o0105', 'o0106', 'o4217', 'o4211', 'o4215', 'o4216', 'o0140', 'o0141', 'o2400', 'o2402', 'o2410', 'o6242',
               'o6245', 'o6750', 'o6751', 'o6752'], grow=False),
        group('powder barrels among crates', (5, 12), (1.3, 1.3), (7, 7), ['o0106', 'o0105'], every_other='o0141'),
    ]),
]
SIZES = {'small': 130, 'medium': 300, 'large': 430}
LIMIT, PIECES = 600, 12000                 # what one disc map holds: 634 objects that break, 12,047 pieces if all do
START = (0.0, -45.0)                       # the warp points 999 and -1, on tile 0
OWNER = 400                                # entity id of the hidden character that owns the explosions
OWNER_AT = (-48.0, -48.0)
OWNER_MODEL, OWNER_NPC, OWNER_THINK = 'c2110', 211099, 211007      # the disc's own choice (Stonefang 2-1): 1 hit point
FLOOR_PAGES = {0: 1000, 7: 9999}           # MAP/M99/m99_NNNN.tpf: the ground texture, the light's environment map


def cells(g, f):
    """[(column, row, model)] of a group at scale f."""
    nx, nz = g['size']
    if g['grow']:
        nx, nz = max(2, round(nx * f)), max(2, round(nz * f))
    m = g['models']
    return [(c, r, g['every_other'] if g['every_other'] and c % 2 and r % 2 else m[(c + r) % len(m)])
            for r in range(nz) for c in range(nx)]


def section_objects(s, f):
    """[dict(model, x, z, id, group)] in world coordinates; id -1 = does not explode."""
    out, eid = [], s['ids']
    for g in s['groups']:
        for c, r, model in cells(g, f):
            o = dict(model=model, x=g['at'][0] + c * g['step'][0], z=s['tile'] * TILE + g['at'][1] + r * g['step'][1],
                     id=-1, group=g['name'], flag=None)
            if model in EXPLOSIVE:
                o['id'], o['flag'] = eid, s['flags'] + eid - s['ids']
                eid += 1
            out.append(o)
    if eid - s['ids'] > 99:
        raise ValueError('section "%s": more than 99 exploding objects' % s['name'])
    return out


def scale_for(count):
    """The scale at which all sections together come nearest to <count> objects."""
    fit = []
    for k in range(20, 151):
        models = [m for s in SECTIONS for g in s['groups'] for _, _, m in cells(g, k / 100)]
        if len(models) <= LIMIT and sum(MODELS[m][0] for m in models) <= PIECES:
            fit.append((abs(len(models) - count), k / 100))
    return min(fit)[1]


def layout(count):
    """[[object, ...] for each section]"""
    f = scale_for(count)
    return [section_objects(s, f) for s in SECTIONS]


# --------------------------------------------------------------------------------------------------------- MSB entries

def pad4(b):
    return b + b'\0' * (-len(b) % 4)


def model_entry(name, kind, index, uses, path):
    names = name.encode() + b'\0' + path.encode() + b'\0'
    return struct.pack('>8I', 0x20, kind, index, 0x20 + len(name) + 1, uses, 0, 0, 0) + pad4(names)


BASE = (0, 0x00010100, 0, 0)               # after the entity id and the light / fog bytes


def part_entry(name, kind, index, model, pos, data, eid=-1, draw=(1, 0, 0, 0), disp=(0, 0, 0, 0), light=0, yaw=0.0):
    names = pad4(name.encode() + b'\0\0')
    b = 0x68 + len(names)
    head = struct.pack('>5I', 0x68, kind, index, model, 0x68 + len(name) + 1) + \
        struct.pack('>9f', *pos, 0.0, yaw, 0.0, 1.0, 1.0, 1.0) + struct.pack('>8I', *draw, *disp) + \
        struct.pack('>4I', b, b + 0x18, 0, 0)
    return head + names + struct.pack('>iI4I', eid, light, *BASE) + data


FLOOR_T, OBJECT_T, ENEMY_T, PLAYER_T, HIT_T, NAV_T = 0, 1, 2, 4, 5, 8      # part types
M_FLOOR, M_OBJECT, M_CHR, M_HIT, M_NAV = 0, 1, 2, 5, 6                     # model types
OBJECT_DATA = struct.pack('>2I2i2I', 0, 0, -1, -1, 0, 0)
PLAYER_LIGHT = 0x19140000                  # as the player part of m99_99_98_10


def hit_data():
    pages = [FLOOR_PAGES.get(i, -1) for i in range(16)]
    return struct.pack('>6I', 0x08000000, 0, 1, 0, 0, 0) + struct.pack('>16h', *pages) + bytes(0x14)


def owner_data(coll):
    return struct.pack('>IIfIII2i', 0, 0, 3.0, OWNER_NPC, 0, 0, -1, coll) + bytes(8) + b'\xff' * 0x18


def build_msb(objects, tiles, lift):
    """objects = layout(); lift = {model: height at which it stands on the floor} -> MSB bytes"""
    flat = [o for sec in objects for o in sec]
    names = sorted({o['model'] for o in flat})
    data = 'N:\\DemonsSoul\\data\\Model\\'
    mpath = data + 'map\\%s\\' % BLOCK
    spots = [(999, START, 0), (-1, START, 0)] + [(k, v[:2], s['tile']) for s in SECTIONS for k, v in sorted(s['spots'].items())]
    models = [('m0000B0', M_FLOOR, tiles, mpath + 'sib\\m0000B0.sib')]
    models += [(n, M_OBJECT, sum(o['model'] == n for o in flat), data + 'obj\\%s\\sib\\%s.sib' % (n, n)) for n in names]
    models += [('c0000', M_CHR, len(spots), data + 'chr\\c0000\\sib\\c0000.SIB'),
               (OWNER_MODEL, M_CHR, 1, data + 'chr\\%s\\sib\\%s.sib' % (OWNER_MODEL, OWNER_MODEL)),
               ('h0000B0', M_HIT, tiles, mpath + 'hkxwin\\h0000B0.HKXwin'),
               ('n0000B0', M_NAV, 1, mpath + 'navimesh\\n0000B0.SIB')]
    at = {m[0]: i for i, m in enumerate(models)}
    count, mlist = {}, []
    for n, kind, uses, path in models:
        mlist.append(model_entry(n, kind, count.get(kind, 0), uses, path))
        count[kind] = count.get(kind, 0) + 1
    tile_name = lambda n, i: n if i == 0 else '%s_%04d' % (n, i - 1)       # as the disc names a model used twice
    first_hit = tiles + len(flat) + 1 + len(spots)
    parts = [part_entry(tile_name('m0000B0', i), FLOOR_T, i, at['m0000B0'], (0, 0, TILE * i), bytes(8)) for i in range(tiles)]
    used = {}
    for i, o in enumerate(flat):
        k = used[o['model']] = used.get(o['model'], -1) + 1
        parts.append(part_entry('%s_%04d' % (o['model'], k), OBJECT_T, i, at[o['model']],
                                (o['x'], lift.get(o['model'], 0.0), o['z']), OBJECT_DATA, eid=o['id']))
    parts.append(part_entry(OWNER_MODEL + '_0000', ENEMY_T, 0, at[OWNER_MODEL], (OWNER_AT[0], 0, OWNER_AT[1]),
                            owner_data(first_hit), eid=OWNER, draw=(0, 0, 0, 0)))
    for i, (eid, (x, z), tile) in enumerate(spots):
        b = bytearray(part_entry('c0000_%04d' % i, PLAYER_T, i, at['c0000'], (x, 0, tile * TILE + z), bytes(0x10), eid=eid,
                                 draw=(0, 0, 0, 0), light=PLAYER_LIGHT, yaw=180.0))        # 0 would look along -z
        struct.pack_into('>I', b, struct.unpack_from('>I', b, 0x58)[0] + 8, 0x02000200)
        parts.append(bytes(b))
    parts += [part_entry(tile_name('h0000B0', i), HIT_T, i, at['h0000B0'], (0, 0, TILE * i), hit_data(), disp=(1, 0, 0, 0))
              for i in range(tiles)]
    parts.append(part_entry('n0000B0', NAV_T, 0, at['n0000B0'], (0, 0, 0), struct.pack('>8I', 1, 0, 0, 0, 0, 0, 0, 0),
                            draw=(0, 0, 0, 0)))
    # the tree: one node with everything but the players and the owner
    listed = [i for i, p in enumerate(parts) if struct.unpack_from('>I', p, 4)[0] not in (PLAYER_T, ENEMY_T)]
    lo, hi = (-51.0, -2.0, -51.0), (51.0, 20.0, tiles * TILE - 49)
    mid = [(a + b) / 2 for a, b in zip(lo, hi)]
    node = struct.pack('>3fI3fI3fI', *lo, 0, *hi, 0, *mid, 0) + struct.pack('>fI', math.dist(lo, hi) / 2, len(listed)) + \
        struct.pack('>%dH' % len(listed), *listed)
    node += bytes(4 + -len(node) % 4)
    return mr.msb_write([[0, b'MODEL_PARAM_ST\0\0', mlist], [0, b'EVENT_PARAM_ST\0\0', []], [0, b'POINT_PARAM_ST\0\0', []],
                         [0, b'PARTS_PARAM_ST\0\0', parts], [0, b'MAPSTUDIO_TREE_ST\0\0\0', [node]]])


# ------------------------------------------------------------------------------------------------------------- scripts

def build_lua(objects):
    """One event for each exploding object, as Boletaria's own barrels have them (m02_00_00_00.lua, OnEvent_391 ...):
    fire touches it -> its flag's event -> the hidden owner casts the explosion at it. The flags are cleared when the map
    is loaded, so everything is whole again."""
    L = ['-- %s: the test level (tools/make_test_level.py). Made by a tool: change the tool, not this file.' % BLOCK, '',
         'function Initialize_%s(proxy)' % BLOCK, '\tprint("Initialize %s begin");' % BLOCK,
         '\tCreateBulletOwner(proxy,%d);' % OWNER]
    L += ['\tTestLevel_Section%d(proxy);' % (i + 1) for i in range(len(objects))]
    L += ['\tprint("Initialize %s end");' % BLOCK, 'end', '']
    for i, (s, objs) in enumerate(zip(SECTIONS, objects)):
        ex = [o for o in objs if o['id'] != -1]
        L += ['-- section %d: %s' % (i + 1, s['name']), 'function TestLevel_Section%d(proxy)' % (i + 1)]
        for o in ex:
            L += ['\tSingleReset(proxy,%d);' % o['flag'],
                  '\tproxy:OnFireDamage(%d,%d,-1,"OnEvent_%d",once);' % (o['flag'], o['id'], o['flag'])]
        L += ['\tprint("test level section %d: %d objects explode");' % (i + 1, len(ex)), 'end', '']
        for o in ex:
            L += ['function OnEvent_%d(proxy,param) TestLevel_Boom(proxy,%d,%d,%d); end' % (
                o['flag'], o['flag'], o['id'], EXPLOSIVE[o['model']])]
        L += ['']
    L += ['function TestLevel_Boom(proxy,flag,object,behavior)', '\tproxy:CastPointSpell(%d,object,behavior,0,0,0);' % OWNER,
          '\tproxy:SetEventFlag(flag,true);', 'end', '']
    return '\r\n'.join(L).encode('ascii')


def build_eventboss():
    L = ['function EventBoss_Initialize_%s(proxy)' % BLOCK, 'end', '', 'function BossInit(proxy,param)', 'end', '']
    return '\r\n'.join(L).encode('ascii')


def load_list():
    m = 'map:/%s/%s' % (BLOCK, BLOCK)
    return ''.join(x + '\r\n' for x in ('map:/MapStudio/%s.msb' % BLOCK, m + '.mcg', m + '.mcp', m + '.nvmbnd')).encode()


def patch_mcp(b, tiles):
    """The one room of the floor's map: our map id, and a box round every tile."""
    if len(b) != 56 or struct.unpack_from('>I', b, 0x10)[0] != 0x6363620A:
        raise ValueError('%s.mcp is not as expected' % FLOOR)
    b = bytearray(b)
    struct.pack_into('>I', b, 0x10, MAP_ID)
    struct.pack_into('>6f', b, 0x20, -51, -2, -51, 51, 20, tiles * TILE - 49)
    return bytes(b)


# ---------------------------------------------------------------------------------------------------------- rest poses

# MAP/BREAKOBJ/<map>.breakobj, read from func_0024DB68 and func_001E3000 (NOTES fix 373): "OBJB", 0x08051701, the number of
# objects in the map file (all of them, in its order), one bit per object (the lowest bit first) for "has poses", then for each
# of those: u16 = break type << 13 | size of this record, u8 = number of pieces, and 8 bytes for each piece:
#   s8 x, s8 y of the axis and u8 angle of the rotation, then 40 bits: x, y and z of 13 bits, 1/64 m from the object's own
#   position, in the world's directions (the object's yaw is part of the recording), and the lowest bit: 1 = the piece goes on
#   moving, 0 = it is at rest there, out of the physics
# From level 5 on (1000 counted pieces; those of a new break count twice at first) the game puts the pieces of broken objects
# there at once. Without the file they all go on moving.
POSE_MAGIC = struct.pack('>2I', 0x4F424A42, 0x08051701)
BREAK_TYPE = 1                             # what func_002484C8 breaks everything with
POSE_CHOICE = 8                            # the flattest recordings of a model are used in turn


def read_poses(b):
    """-> (number of objects, {object: (break type, [8 bytes, ...])}). ValueError when the file is not whole."""
    if len(b) < 12 or b[:8] != POSE_MAGIC:
        raise ValueError('not a breakobj file')
    n = struct.unpack_from('>I', b, 8)[0]
    at, out = 12 + (n + 7) // 8, {}
    if n > 0xFFFF or len(b) < at:
        raise ValueError('breakobj file cut short')
    for i in range(n):
        if b[12 + i // 8] >> (i % 8) & 1:
            if at + 3 > len(b):
                raise ValueError('breakobj file cut short')
            head, pieces = struct.unpack_from('>HB', b, at)
            size = head & 0x1FFF
            if size != 3 + 8 * pieces or at + size > len(b):
                raise ValueError('breakobj: object %d: %d bytes for %d pieces' % (i, size, pieces))
            out[i] = head >> 13, [b[k:k + 8] for k in range(at + 3, at + size, 8)]
            at += size
    if at != len(b):
        raise ValueError('breakobj: %d bytes too many' % (len(b) - at))
    return n, out


def write_poses(n, poses):
    bits, body = bytearray((n + 7) // 8), b''
    for i in sorted(poses):
        kind, pieces = poses[i]
        if not 0 <= i < n or not 0 <= kind < 8 or not 0 < len(pieces) < 256:
            raise ValueError('breakobj: object %d' % i)
        bits[i // 8] |= 1 << i % 8
        body += struct.pack('>HB', kind << 13 | 3 + 8 * len(pieces), len(pieces)) + b''.join(pieces)
    return POSE_MAGIC + struct.pack('>I', n) + bytes(bits) + body


def pose_place(p):
    """(x, y, z, goes on moving) of one piece, in metres from its object."""
    s16 = lambda v: ((v & 0xFFFF) ^ 0x8000) - 0x8000
    return (s16(p[3] << 8 | p[4] & 0xF8) / 512, s16(p[4] << 13 | p[5] << 5 | p[6] >> 6 << 3) / 512,
            s16(p[6] << 10 | (p[7] & 0xFE) << 2) / 512, bool(p[7] & 1))


def flat_poses(sets):
    """The recordings to use on our flat floor, the flattest first. Not those where most pieces never came to rest (nobody
    recorded them), nor those that fell down a slope or an edge."""
    rows = []
    for k, pieces in enumerate(sets):
        at = [pose_place(p) for p in pieces]
        low, high = min(a[1] for a in at), max(a[1] for a in at)
        if 2 * sum(a[3] for a in at) <= len(at) and low > -0.5 and max(math.hypot(a[0], a[2]) for a in at) > 0.5:
            rows.append((high - low, k))
    return [sets[k] for _, k in sorted(rows)[:POSE_CHOICE]]


def disc_poses(usr):
    """{model: [pieces of one recording, ...]} for our models, from every map of the disc that has them."""
    out = {m: [] for m in MODELS}
    folder = need(usr, 'MAP', 'BREAKOBJ')
    for f in sorted(os.listdir(folder), key=str.lower):
        name = f.split('.')[0]
        if not f.lower().endswith('.breakobj') or name.lower().startswith('m99'):
            continue
        n, poses = read_poses(mr.rd(os.path.join(folder, f)))
        msb = mr.msb_read(mr.rd(need(usr, 'MAP', 'MAPSTUDIO', name + '.msb')))
        models = [mr.ent_name(e) for e in mr.msb_section(msb, 'MODEL_PARAM_ST')[2]]
        objs = [models[p['model']] for p in read_parts(msb) if p['kind'] == OBJECT_T]
        if len(objs) != n:
            raise SystemExit('%s: %d objects, its map has %d' % (f, n, len(objs)))
        for i, (kind, pieces) in poses.items():
            if kind == BREAK_TYPE and objs[i] in out and len(pieces) == MODELS[objs[i]][0]:
                out[objs[i]].append(pieces)
    return out


def level_poses(objects, recorded):
    """The level's own file: every object gets one of its model's recordings, in turn."""
    good, used, out = {m: flat_poses(s) for m, s in recorded.items()}, {}, {}
    flat = [o for sec in objects for o in sec]
    for i, o in enumerate(flat):
        m = o['model']
        if not good.get(m):
            raise SystemExit('no recorded rest pose for %s in the maps of this game folder' % m)
        k = used[m] = used.get(m, -1) + 1
        out[i] = BREAK_TYPE, good[m][k % len(good[m])]
    return write_poses(len(flat), out)


def check_poses(b, parts, models):
    bad = []
    try:
        n, poses = read_poses(b)
    except ValueError as e:
        return [str(e)]
    objs = [models[p['model']][0] for p in parts if p['kind'] == OBJECT_T]
    if n != len(objs):              # the game then uses none of them
        return ['the rest poses are for %d objects, the map has %d' % (n, len(objs))]
    for i, m in enumerate(objs):
        kind, pieces = poses.get(i, (None, []))
        if kind != BREAK_TYPE or len(pieces) != MODELS.get(m, (0,))[0]:
            bad.append('object %d (%s): break type %s, %d pieces in the rest poses' % (i, m, kind, len(pieces)))
    return bad


# --------------------------------------------------------------------------------------------------------------- build

def need(usr, *parts):
    p = mr.find(usr, *parts)
    if not p:
        raise SystemExit('%s is not in the game folder' % '/'.join(parts))
    return p


def objbnd(usr, model):
    return {e['id']: e['data'] for e in sf.Bnd3(mr.rd(need(usr, 'OBJ', model + '.objbnd'))).entries}


def stand_height(flver):
    """How far a model must be raised so that it does not stand in the floor (its lowest point, FLVER header +0x28)."""
    low = struct.unpack_from('>f', flver, 0x2C)[0]
    return round(max(0.0, -low), 2)


def build(usr, count=SIZES['medium'], tiles=None, poses=True):
    """-> ({path under USRDIR: bytes}, layout(), tiles)"""
    objects = layout(count)
    tiles = tiles or max(s['tile'] for s in SECTIONS) + 2
    if tiles <= max(s['tile'] for s in SECTIONS):
        raise SystemExit('--tiles %d is too few: the sections need %d' % (tiles, max(s['tile'] for s in SECTIONS) + 1))
    lift = {}
    for m in sorted({o['model'] for sec in objects for o in sec}):
        lift[m] = stand_height(objbnd(usr, m)[200])
    src = lambda f: mr.rd(need(usr, 'MAP', FLOOR, f))
    d = 'MAP/%s/' % BLOCK.upper()
    files = {d + f: src(f) for f in ('m0000b0.flver', 'm0000b0.flver.dcx', 'h0000b0.hkx', 'l0000b0.hkx', 'n0000b0.nvm')}
    files[d + BLOCK + '.mcg'] = src(FLOOR + '.mcg')
    files[d + BLOCK + '.mcp'] = patch_mcp(src(FLOOR + '.mcp'), tiles)
    files[d + BLOCK + '.nvmbnd'] = src(FLOOR + '.nvmbnd').replace(FLOOR.encode(), BLOCK.encode())     # its inner path
    files[d + BLOCK + '.arealoadlist'] = load_list()
    files['MAP/MAPSTUDIO/%s.msb' % BLOCK] = build_msb(objects, tiles, lift)
    files['SCRIPT/%s.lua' % BLOCK] = build_lua(objects)
    files['SCRIPT/%s_eventboss.lua' % BLOCK] = build_eventboss()
    if poses:
        files[POSES % BLOCK] = level_poses(objects, disc_poses(usr))
    return files, objects, tiles


def bundle(usr, files):
    """SCRIPT/m99.luabnd: the shared scripts, the level's two and the AI scripts of the owner. The game takes event scripts
    from such a bundle only, never from the loose files (NOTES fix 366)."""
    events = [(f.split('/')[1], d) for f, d in files.items() if f.startswith('SCRIPT/') and f.endswith('.lua')]
    return nl2.script_bundle(nl2.world_bundles(usr), events, mr.ai_needs(nl2.params(usr)[1], {OWNER_THINK}))[0]


def describe(objects, tiles, poses=None):
    """TEST_LEVEL.txt: what stands where. poses = the level's breakobj file, if it has one."""
    pieces = lambda os_: sum(MODELS[o['model']][0] for o in os_)
    flat = [o for sec in objects for o in sec]
    rest = 'no rest poses (--rest-poses off): a big break is dearer than in a real map'
    if poses:
        all_ = [p for _, ps in read_poses(poses)[1].values() for p in ps]
        rest = 'rest poses for all objects; %d of the %d pieces rest at once in a big break' % (sum(not p[7] & 1 for p in all_), len(all_))
    L = ['Test level %s (tools/make_test_level.py, docs/TEST_LEVEL.md). A developer tool.' % BLOCK,
         'Keep the saves made here apart from your normal ones: a game folder without this level cannot load them.', '',
         '%d objects that break, %d loose pieces if all do, %d explode, %d models, %d floor tiles of 100 x 100 m' % (
             len(flat), pieces(flat), sum(o['id'] != -1 for o in flat), len({o['model'] for o in flat}), tiles),
         rest,
         'warp 99,%d,<point>: 999 = the start (x %g, z %g), looking along +z' % (MAP_ID >> 16 & 255, *START)]
    for i, (s, objs) in enumerate(zip(SECTIONS, objects)):
        L += ['', 'section %d: %s (tile %d, middle at z %g)' % (i + 1, s['name'], s['tile'], s['tile'] * TILE)]
        L += ['  point %d  x %6.1f  z %6.1f  %s' % (k, v[0], s['tile'] * TILE + v[1], v[2]) for k, v in sorted(s['spots'].items())]
        for g in s['groups']:
            gs = [o for o in objs if o['group'] == g['name']]
            ids = [o['id'] for o in gs if o['id'] != -1]
            L.append('  %-30s %3d objects %5d pieces  x %6.1f .. %6.1f  z %6.1f .. %6.1f%s' % (
                g['name'], len(gs), pieces(gs), min(o['x'] for o in gs), max(o['x'] for o in gs),
                min(o['z'] for o in gs), max(o['z'] for o in gs),
                '  explode: objects %d-%d' % (min(ids), max(ids)) if ids else ''))
    return '\r\n'.join(L).encode() + b'\r\n'


def put(path, data):
    """Always a new file: one that is there may be a hard link shared with another game folder."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.lexists(path):
        os.remove(path)
    with open(path, 'xb') as f:
        f.write(data)


def write(game, out, files, text, files_only):
    game, out = os.path.realpath(game), os.path.realpath(out)
    same = os.path.normcase(out) == os.path.normcase(game)
    if same or os.path.normcase(out).startswith(os.path.normcase(game) + os.sep) or \
            os.path.normcase(game).startswith(os.path.normcase(out) + os.sep):
        raise SystemExit('the output folder must not be the game folder, nor in it or round it')
    if os.path.isdir(out) and os.listdir(out) and not os.path.isfile(os.path.join(out, STAMP)):
        raise SystemExit('%s is not empty and was not made by this tool (no %s in it)' % (out, STAMP))
    put(os.path.join(out, STAMP), text)            # first: a run that was stopped can be repeated
    if not files_only:
        mr.br.link_tree(game, out)
    for rel, data in files.items():
        cur = os.path.join(out, mr.USR)            # in the letter case of the folders that are there
        parts = rel.split('/')
        for p in parts[:-1]:
            hit = next((x for x in os.listdir(cur) if x.lower() == p.lower()), None) if os.path.isdir(cur) else None
            cur = os.path.join(cur, hit or p)
        put(os.path.join(cur, parts[-1]), data)
    if POSES % BLOCK not in files:                 # made with them before, now without
        old = mr.find(os.path.join(out, mr.USR), *(POSES % BLOCK).split('/')) if os.path.isdir(os.path.join(out, mr.USR)) else None
        if old:
            os.remove(old)


# --------------------------------------------------------------------------------------------------------------- check

def read_parts(msb):
    """[dict] of the PARTS list: what the checks need, taken from the bytes."""
    out = []
    for e in mr.msb_section(msb, 'PARTS_PARAM_ST')[2]:
        _, kind, idx, model = struct.unpack_from('>4i', e, 0)
        bo, to = struct.unpack_from('>2I', e, 0x58)
        out.append(dict(name=mr.ent_name(e), kind=kind, index=idx, model=model, pos=struct.unpack_from('>3f', e, 0x14),
                        yaw=struct.unpack_from('>f', e, 0x24)[0],
                        draw=struct.unpack_from('>4I', e, 0x38), disp=struct.unpack_from('>4I', e, 0x48),
                        id=struct.unpack_from('>i', e, bo)[0], data=e[to:]))
    return out


def check_msb(b):
    """-> (problems, models [(name, type)], parts). Only the file itself, no game files."""
    bad = []
    say = lambda ok, text: ok or bad.append(text)
    msb = mr.msb_read(b)
    say(mr.msb_write(msb) == b, 'the MSB does not read and write back to the same bytes')
    say([li[1].rstrip(b'\0') for li in msb] == [b'MODEL_PARAM_ST', b'EVENT_PARAM_ST', b'POINT_PARAM_ST', b'PARTS_PARAM_ST',
                                               b'MAPSTUDIO_TREE_ST'], 'MSB lists')
    ments = mr.msb_section(msb, 'MODEL_PARAM_ST')[2]
    models = [(mr.ent_name(e), struct.unpack_from('>I', e, 4)[0]) for e in ments]
    parts = read_parts(msb)
    say(len({m[0] for m in models}) == len(models), 'a model is listed twice')
    say(len({p['name'] for p in parts}) == len(parts), 'a part name is used twice')
    for what, rows in (('model', [(t, struct.unpack_from('>I', e, 8)[0]) for (_, t), e in zip(models, ments)]),
                       ('part', [(p['kind'], p['index']) for p in parts])):
        say([t for t, _ in rows] == sorted(t for t, _ in rows), 'the %s types are not together and rising' % what)
        n = {}
        for t, i in rows:
            say(i == n.get(t, 0), '%s type %d: running number %d, expected %d' % (what, t, i, n.get(t, 0)))
            n[t] = n.get(t, 0) + 1
    kind_of = {FLOOR_T: M_FLOOR, OBJECT_T: M_OBJECT, ENEMY_T: M_CHR, PLAYER_T: M_CHR, HIT_T: M_HIT, NAV_T: M_NAV}
    uses = [0] * len(models)
    for p in parts:
        if not 0 <= p['model'] < len(models) or models[p['model']][1] != kind_of.get(p['kind']):
            bad.append('%s: wrong model number %d' % (p['name'], p['model']))
        else:
            uses[p['model']] += 1
            say(p['name'].split('_')[0] == models[p['model']][0], '%s uses model %s' % (p['name'], models[p['model']][0]))
    for e, (n, _), u in zip(ments, models, uses):
        say(struct.unpack_from('>I', e, 0x10)[0] == u and u, 'model %s: use count' % n)
    ids = [p['id'] for p in parts if p['id'] != -1]
    say(len(set(ids)) == len(ids), 'entity ids used twice: %s' % sorted({i for i in ids if ids.count(i) > 1}))
    say(all(0 <= i <= 9999 for i in ids), 'an entity id is outside 0-9999')
    for p in parts:
        if p['kind'] == ENEMY_T:
            c = struct.unpack_from('>i', p['data'], 0x1C)[0]
            say(0 <= c < len(parts) and parts[c]['kind'] == HIT_T, '%s: collision part %d is none' % (p['name'], c))
    floor = [p['pos'] for p in parts if p['kind'] == FLOOR_T]
    say(floor and floor == [p['pos'] for p in parts if p['kind'] == HIT_T], 'floor pieces and their collision differ')
    for p in parts:
        say(any(abs(p['pos'][0] - t[0]) <= TILE / 2 and abs(p['pos'][2] - t[2]) <= TILE / 2 for t in floor),
            '%s stands beside the floor' % p['name'])
        if p['kind'] in (FLOOR_T, OBJECT_T, HIT_T):
            say(p['draw'] == (1, 0, 0, 0), '%s: draw groups' % p['name'])
        if p['kind'] == PLAYER_T:
            say(p['yaw'] == 180.0, '%s does not look along +z' % p['name'])
        if p['kind'] == HIT_T:
            say(p['disp'] == (1, 0, 0, 0), '%s: display groups' % p['name'])
    obj = [p['pos'] for p in parts if p['kind'] == OBJECT_T]
    say(all(math.dist(a, b) > 0.7 for i, a in enumerate(obj) for b in obj[:i]), 'two objects stand in each other')
    say(any(p['kind'] == PLAYER_T and p['id'] == 999 for p in parts), 'no player part 999')
    for e in mr.msb_section(msb, 'MAPSTUDIO_TREE_ST')[2]:
        n = struct.unpack_from('>I', e, 0x34)[0]
        want = [i for i, p in enumerate(parts) if p['kind'] not in (PLAYER_T, ENEMY_T)]
        say(list(struct.unpack_from('>%dH' % n, e, 0x38)) == want, 'the tree does not list every part')
    return bad, models, parts


def check_lua(lua, parts, models):
    """Every event's object is an exploding part of the map, every exploding part has its event, ids and flags once."""
    bad = []
    text = lua.decode('ascii')
    reg = [(int(a), int(b), int(c)) for a, b, c in re.findall(r'proxy:OnFireDamage\((\d+),(\d+),-1,"OnEvent_(\d+)",once\);', text)]
    fun = {int(a): (int(b), int(c), int(d)) for a, b, c, d in
           re.findall(r'^function OnEvent_(\d+)\(proxy,param\) TestLevel_Boom\(proxy,(\d+),(\d+),(\d+)\); end\r?$', text, re.M)}
    reset = {int(a) for a in re.findall(r'SingleReset\(proxy,(\d+)\);', text)}
    boom = {p['id']: models[p['model']][0] for p in parts if p['kind'] == OBJECT_T and models[p['model']][0] in EXPLOSIVE}
    if sorted(o for _, o, _ in reg) != sorted(boom):
        bad.append('the script\'s exploding objects are not those of the map')
    flags = [f for f, _, _ in reg]
    if len(set(flags)) != len(flags) or any(not 0 < f <= 17023 for f in flags) or reset != set(flags) or set(fun) != set(flags):
        bad.append('event flags: used twice, out of range (1-17023), not reset, or without a function')
    for f, o, name in reg:
        if name != f or fun.get(f) != (f, o, EXPLOSIVE.get(boom.get(o))):
            bad.append('event %d: wrong function for object %d' % (f, o))
    for want in ('Initialize_%s(proxy)' % BLOCK, 'CreateBulletOwner(proxy,%d);' % OWNER, 'CastPointSpell(%d,' % OWNER):
        if want not in text:
            bad.append('the script has no ' + want)
    if not any(p['kind'] == ENEMY_T and p['id'] == OWNER for p in parts):
        bad.append('no character %d to own the explosions' % OWNER)
    return bad


def effect_sounds(ffx):
    """The sounds an effect plays: action 0x4B, one number. 230 of the 243 such numbers in the disc's effect bundles are names
    in its sound banks (the others are 970006000 and 777777775)."""
    mark = bytes.fromhex('4b000000030001000000030000000400010000003e000000')
    return [struct.unpack_from('<i', ffx, m.end())[0] for m in re.finditer(re.escape(mark), ffx)]


def sound_names(usr, bank):
    return set(re.findall(rb'[a-z]\d{9}', mr.rd(need(usr, 'SOUND', bank + '.mosb'))))


def check(game, out):
    """Reads the level in <out> again; everything it names must be there. The game's own files come from <game>."""
    bad = []
    say = lambda ok, text: ok or bad.append(text)
    lvl, usr = os.path.join(out, mr.USR), os.path.join(game, mr.USR)

    def mine(*parts):
        cur = lvl
        for p in parts:
            hit = next((x for x in os.listdir(cur) if x.lower() == p.lower()), None) if os.path.isdir(cur) else None
            if hit is None:
                bad.append('missing: ' + '/'.join(parts))
                return b''
            cur = os.path.join(cur, hit)
        return mr.rd(cur)
    msb = mine('MAP', 'MAPSTUDIO', BLOCK + '.msb')
    lua = mine('SCRIPT', BLOCK + '.lua')
    boss = mine('SCRIPT', BLOCK + '_eventboss.lua')
    listed = mine('MAP', BLOCK, BLOCK + '.arealoadlist')
    if bad:
        return bad, [], []
    b, models, parts = check_msb(msb)
    bad += b + check_lua(lua, parts, models)
    poses = mr.find(lvl, *(POSES % BLOCK).split('/'))
    if poses:                                      # there may be none: --rest-poses off
        bad += check_poses(mr.rd(poses), parts, models)
    packed = mine(*BUNDLE.split('/'))
    if packed:
        inside = {mr.script_name(e): e['data'] for e in sf.Bnd3(sf.dcx_decompress(packed)[0]).entries}
        say(inside.get(BLOCK + '.lua') == lua and inside.get(BLOCK + '_eventboss.lua') == boss, 'the script bundle has other level scripts')
        for n in ('global_event.lua', 'event_define.lua', 'goal_list.lua', '%06d_battle.lua' % 211001, '%06d_logic.lua' % 211001):
            say(n in inside, 'the script bundle has no ' + n)
    say(b'function EventBoss_Initialize_%s(proxy)' % BLOCK.encode() in boss and b'function BossInit' in boss, 'the eventboss script')
    lines = listed.decode().split('\r\n')
    say(len(lines) == 5 and not lines[4], 'the load list is not four CRLF lines')
    for x in lines[:4]:
        mine(*x.replace('map:/', 'MAP/').split('/'))
    d = {n: mine('MAP', BLOCK, n) for n in (BLOCK + '.mcp', BLOCK + '.nvmbnd', 'm0000b0.flver', 'm0000b0.flver.dcx', 'h0000b0.hkx',
                                            'l0000b0.hkx', 'n0000b0.nvm')}
    if bad:
        return bad, models, parts
    say(struct.unpack_from('>I', d[BLOCK + '.mcp'], 0x10)[0] == MAP_ID, 'the mcp names another map')
    box = struct.unpack_from('>6f', d[BLOCK + '.mcp'], 0x20)
    say(all(box[i] <= p['pos'][i] <= box[i + 3] for p in parts for i in range(3)), 'a part is outside the mcp room')
    nvm = sf.Bnd3(d[BLOCK + '.nvmbnd']).entries
    say(len(nvm) == 1 and nvm[0]['data'] == d['n0000b0.nvm'] and '\\%s\\n0000B0.nvm' % BLOCK in nvm[0]['name'], 'the nvmbnd')
    say(sf.dcx_decompress(d['m0000b0.flver.dcx'])[0] == d['m0000b0.flver'], 'm0000b0.flver and its .dcx differ')
    say(d['m0000b0.flver'][:6] == b'FLVER\0', 'm0000b0.flver is no model')
    # the game's files behind the names
    defs = mr.paramdefs(usr)
    pb = next((p for n in ('gameparamna', 'gameparam') for p in [mr.find(usr, 'PARAM', 'GAMEPARAM', n + '.parambnd.dcx')] if p), None)
    if not pb:
        return bad + ['no gameparam bundle in the game folder'], models, parts
    bnd = sf.Bnd3(sf.dcx_decompress(mr.rd(pb))[0])
    param = lambda name, d_: mr.Param(mr.bundle_entry(bnd, name), defs[d_])
    objp, npc, beh = param('objectparam', 'ObjectParam'), param('npcparam', 'NpcParam'), param('behaviorparam', 'BehaviorParam')
    think, bul, atk = param('npcthinkparam', 'NpcThinkParam'), param('bullet', 'BulletParam'), param('atkparam_npc', 'AtkParam')
    boxes, heard = {}, sound_names(usr, 'ds_se_main') | sound_names(usr, 'ds_se_m02')    # what is loaded here: ds_test_level_sfx_area
    for n, t in models:
        if t == M_OBJECT:
            row = int(n[1:])
            say(n in MODELS, '%s is not in the MODELS table' % n)
            say(mr.find(usr, 'OBJ', n + '.objbnd.dcx') is not None, 'missing: OBJ/%s.objbnd.dcx' % n)
            ob = objbnd(usr, n)
            ids, boxes[n] = set(ob), struct.unpack_from('>6f', ob[200], 0x28)
            say({100, 200, 201, 300, 301} <= ids, '%s has no broken model, no pieces or no texture of its own: %s' % (n, sorted(ids)))
            say(row in objp.rows and objp.get(row, 'hp') == 1, '%s: ObjectParam gives it no single hit point' % n)
            say(any(s[:5] == n.encode() for s in heard) == (n not in SILENT), '%s: the SILENT list is wrong about its sounds' % n)
        elif t == M_CHR:
            say(mr.find(usr, 'CHR', n, n + '.chrbnd.dcx') is not None, 'missing: CHR/%s/%s.chrbnd.dcx' % (n, n))
    rects = [(p['name'], p['pos'][0], p['pos'][2], boxes[models[p['model']][0]]) for p in parts if p['kind'] == OBJECT_T]
    for i, (n, x, z, a) in enumerate(rects):
        for m, u, w, b in rects[:i]:
            say(x + a[0] >= u + b[3] or u + b[0] >= x + a[3] or z + a[2] >= w + b[5] or w + b[2] >= z + a[5],
                '%s and %s stand in each other' % (m, n))
    say(OWNER_NPC in npc.rows and npc.get(OWNER_NPC, 'aiThinkId') == OWNER_THINK and OWNER_THINK in think.rows, 'the owner\'s NpcParam')
    for r in sorted(set(EXPLOSIVE.values())):
        ok = r in beh.rows and beh.get(r, 'refType') == 1
        b1 = beh.get(r, 'bulletParamId') if ok else None
        b2 = bul.get(b1, 'HitBulletID') if b1 in bul.rows else None
        say(b2 in bul.rows and bul.get(b2, 'atkId_Bullet') in atk.rows, 'behaviour %d leads to no explosion' % r)
        fx = b'f%07d.ffx' % bul.get(b2, 'sfxId_Bullet') if b2 in bul.rows else b'?'
        p = mr.find(usr, 'SFX', 'ds_sfxbnd_m02.ffxbnd')
        ffx = [e['data'] for e in sf.Bnd3(mr.rd(p)).entries if e['name'].endswith('\\' + fx.decode())] if p else []
        say(ffx, 'the m02 effects have no %s' % fx.decode())
        for d in ffx:
            snd = effect_sounds(d)
            say(snd and all(b's%09d' % s in heard for s in snd), '%s: no sound for it in ds_se_main and ds_se_m02: %s' % (fx.decode(), snd))
    for p in parts:
        if p['kind'] == HIT_T:
            for page in struct.unpack_from('>16h', p['data'], 0x18):
                say(page == -1 or mr.find(usr, 'MAP', 'M99', 'm99_%04d.tpf.dcx' % page), 'missing: texture page %d' % page)
    say(mr.find(usr, 'PARAM', 'DRAWPARAM', 'a99_drawparam.parambnd.dcx') is not None, 'missing: a99_drawparam')
    return bad, models, parts


# ---------------------------------------------------------------------------------------------------------------- main

def object_count(v):
    n = SIZES.get(v) or (int(v) if v.isdigit() else 0)
    if not 50 <= n <= 450:
        raise argparse.ArgumentTypeError('small, medium, large or a number from 50 to 450')
    return n


def use_block(block):
    global BLOCK, MAP_ID
    BLOCK, MAP_ID = 'm99_%02d_00_00' % block, 99 << 24 | block << 16


def main():
    ap = argparse.ArgumentParser(description='Our own test level %s, made from your game folder (developer tool)' % BLOCK)
    ap.add_argument('game', nargs='?', default=os.path.join(ROOT, 'game'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'game_testlevel'))
    ap.add_argument('--files-only', action='store_true', help="only the level's files, not a complete game folder")
    ap.add_argument('--objects', type=object_count, default=SIZES['medium'], help='small, medium, large or a number from 50 to 450')
    ap.add_argument('--tiles', type=int, choices=range(1, 21), metavar='1..20')
    ap.add_argument('--block', type=int, choices=(60, 70), default=70, help="60: in place of the disc's m99_60_00_00 (a fallback)")
    ap.add_argument('--rest-poses', choices=('on', 'off'), default='on',
                    help='on (default): pieces of a big break rest at once, as in the real maps; off: they all go on moving')
    ap.add_argument('--check', action='store_true', help='only check the level that is in the output folder')
    a = ap.parse_args()
    use_block(a.block)
    usr = os.path.join(a.game, mr.USR)
    if not os.path.isdir(usr):
        sys.exit('%s is not a game folder (no %s in it)' % (a.game, mr.USR))
    if not a.check:
        files, objects, tiles = build(usr, a.objects, a.tiles, a.rest_poses == 'on')
        files[BUNDLE] = bundle(usr, files)
        text = describe(objects, tiles, files.get(POSES % BLOCK))
        write(a.game, a.out, files, text, a.files_only)
        print(text.decode().replace('\r\n', '\n'))
        print('wrote %d files, %d bytes, to %s' % (len(files), sum(map(len, files.values())), os.path.abspath(a.out)))
    bad, models, parts = check(a.game, a.out)
    for x in bad:
        print('PROBLEM: ' + x)
    if bad:
        sys.exit(1)
    print('check: %d models, %d parts, every reference found' % (len(models), len(parts)))


if __name__ == '__main__':
    main()
