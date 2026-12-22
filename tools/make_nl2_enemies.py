#!/usr/bin/env python3
"""EXPERIMENTAL: puts the unfinished Northern Limit 2 (map 7,1) enemies into the game as a mod archive (docs/NOTES.md
fixes 322 and 344).

  python tools/make_nl2_enemies.py [game_folder] [out.zip] [--coll N] [--no-ai] [--no-navmesh]

Reads your own game folder (default: game/) and writes mods/50-NL2-enemies-EXPERIMENTAL.zip (a mod for the mods/
folder: nothing in game/ is changed). The disc has all the pieces but never joins them. What the archive adds:
  - MSB: each enemy gets the collision part it stands on (the disc has -1 there, and the game then never activates the
    character). It is found from the navmesh under the enemy's feet: navmesh nXXXX belongs to collision hXXXX.
  - AI: SCRIPT/m07.luabnd.dcx.sdat, the script bundle this world lacks. The game loads the AI scripts from the
    world's bundle only, so without it no enemy of the area has a brain. The scripts are copied from the other worlds.
  - Navmesh: m07_01_00_00.nvmbnd made from the area's loose .nvm files, and its line in the area's load list.
  - Lua: the enemies are not hidden until a candelabra is destroyed (the shadows meant to stand there do not exist).

--coll N       give every enemy collision part N instead (104-147 on the US disc; 112 = what fix 322 tested)
--no-ai, --no-navmesh   leave that part out (to find out in the game which part does what)

Reach the area with DES_WARP_AT=<sec>:7,1,999 or the mod menu's Teleport page. Tested in the game with the USA disc
(2026-12-22): the enemies stand, notice, chase, attack and can be killed, and none falls. Not tested: the Asian, Japanese
and European discs, breaking a candelabra, a full walk through the level (docs/NOTES.md fix 344 has the details).
"""
import argparse
import os
import re
import struct
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_random as mr     # noqa: E402  (MSB, PARAM and AI script readers)
import souls_formats as sf   # noqa: E402

BLOCK = 'm07_01_00_00'
MSB = 'MAP/MapStudio/%s.msb' % BLOCK
LUA = 'SCRIPT/%s.lua' % BLOCK
LIST = 'MAP/M07_01_00_00/%s.arealoadlist' % BLOCK
NVMBND = 'MAP/M07_01_00_00/%s.nvmbnd' % BLOCK
LUABND = 'SCRIPT/m07.luabnd.dcx.sdat'      # the name the game opens; a plain DCX there is fine (fix 335)
ENEMY, HIT, NAVMESH = 2, 5, 8              # PARTS types
MAX_FALL = 2.0                             # how far a navmesh may be from the enemy's feet


def usr_file(usr, rel):
    p = mr.find(usr, *rel.split('/'))
    if not p:
        sys.exit('%s is not in the game folder' % rel)
    return p


# ---------------------------------------------------------------------------------------------------- navmesh

def nvm_read(d):
    """NVM (big-endian) -> (vertices, triangles as vertex indices)."""
    one, nv, vo, nt, to = struct.unpack_from('>5I', d, 0)
    if one != 1 or vo + 12 * nv > len(d) or to + 28 * nt > len(d):
        raise ValueError('not an NVM file as expected')
    return [struct.unpack_from('>3f', d, vo + 12 * i) for i in range(nv)], \
        [struct.unpack_from('>3I', d, to + 28 * i) for i in range(nt)]


def height_gap(mesh, pos):
    """How far (up or down) the mesh is from pos, straight above or below it; None when it is not there."""
    verts, tris = mesh
    x, y, z = pos
    best = None
    for t in tris:
        a, b, c = (verts[i] for i in t)
        den = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
        if abs(den) < 1e-9:
            continue
        u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / den
        v = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / den
        w = 1 - u - v
        if min(u, v, w) >= -1e-3:
            gap = abs(u * a[1] + v * b[1] + w * c[1] - y)
            best = gap if best is None else min(best, gap)
    return best


def region_under(meshes, pos):
    """The number of the navmesh pos stands on (meshes = {number: nvm_read()}), or None."""
    hits = sorted((g, k) for k, m in meshes.items() for g in [height_gap(m, pos)] if g is not None and g <= MAX_FALL)
    return hits[0][1] if hits else None


def nvm_files(usr):
    """[(file name, bytes)] of the area's loose navmeshes, in name order."""
    d = mr.find(usr, 'MAP', BLOCK)
    if not d:
        sys.exit('MAP/%s is not in the game folder' % BLOCK)
    return [(f, mr.rd(os.path.join(d, f))) for f in sorted(os.listdir(d), key=str.lower) if f.lower().endswith('.nvm')]


def nvm_bundle(files, like):
    """A .nvmbnd of the files, as another map's (like) is laid out."""
    b = sf.Bnd3(like)
    e0 = b.entries[0]
    root = e0['name'].rsplit('\\', 2)[0]
    b.entries = [dict(e0, id=i, name='%s\\%s\\%s' % (root, BLOCK, re.sub(r'(?i)b1\.nvm$', 'B1.nvm', f)),
                      data=d, usize=len(d)) for i, (f, d) in enumerate(files)]
    out = b.write()
    assert [(e['name'], e['data']) for e in sf.Bnd3(out).entries] == [(e['name'], e['data']) for e in b.entries]
    return out


def patch_loadlist(data):
    """The area's load list with the navmesh bundle after the .mcp, where the other worlds have it."""
    line = ('map:/%s/%s.nvmbnd' % (BLOCK, BLOCK)).encode()
    if line in data:
        return data
    mcp = ('map:/%s/%s.mcp\r\n' % (BLOCK, BLOCK)).encode()
    assert data.count(mcp) == 1, 'unexpected %s' % LIST
    return data.replace(mcp, mcp + line + b'\r\n')


# -------------------------------------------------------------------------------------------------------- MSB

def patch_msb(data, meshes, npc_rows, coll=None):
    """-> (new MSB, [(enemy name, NpcParam id, its collision part)], [names left inactive]). coll = one part index for
    every enemy (fix 322). Else: the part under its feet, and enemies without an NpcParam row (three models parked
    at one spot) stay as they are."""
    lists = mr.msb_read(data)
    parts = mr.msb_section(lists, 'PARTS_PARAM_ST')[2]
    kind = [struct.unpack_from('>i', e, 4)[0] for e in parts]
    if coll is not None and not (0 <= coll < len(parts) and kind[coll] == HIT):
        sys.exit('--coll %d is not a collision part of %s' % (coll, BLOCK))
    by_name = {mr.ent_name(e).lower(): i for i, e in enumerate(parts) if kind[i] in (HIT, NAVMESH)}
    placed, left = [], []
    for i, e in enumerate(parts):
        if kind[i] != ENEMY:
            continue
        name = mr.ent_name(e)
        to = struct.unpack_from('>I', e, 0x5C)[0]
        npc = struct.unpack_from('>i', e, to + 0xC)[0]
        c = coll
        if c is None:
            k = region_under(meshes, struct.unpack_from('>3f', e, 0x14)) if npc in npc_rows else None
            c = by_name.get('h%04db1' % k) if k is not None else None
        if c is None:
            left.append(name)
            continue
        e = bytearray(e)
        struct.pack_into('>i', e, to + 0x1C, c)      # collision index (was -1)
        parts[i] = bytes(e)
        placed.append((name, npc, mr.ent_name(parts[c])))
    assert placed, 'no enemy parts: is this the m07_01 MSB?'
    # a navmesh serves the collision with the same number: the same group bits (n0035B1 repeats n0034B1's on the disc)
    for name, i in by_name.items():
        if kind[i] == NAVMESH and 'h' + name[1:] in by_name:
            h, e = parts[by_name['h' + name[1:]]], bytearray(parts[i])
            ho, no = struct.unpack_from('>I', h, 0x5C)[0], struct.unpack_from('>I', e, 0x5C)[0]
            e[no:no + 16] = h[ho + 8:ho + 24]
            parts[i] = bytes(e)
    out = mr.msb_write(lists)
    assert len(out) == len(data)
    return out, placed, left


# ---------------------------------------------------------------------------------------------------- scripts

def patch_lua(data):
    old = b'for i=first_id_enemy , end_id_enemy -1, 1 do proxy:SetDrawEnable( i, false ); end --'
    assert data.count(old) == 1, 'unexpected m07_01 lua'
    return data.replace(old, old.replace(b'false', b'true'))


def world_bundles(usr):
    out = {}
    for w in mr.ENEMY_MAPS:
        p = mr.find(usr, 'SCRIPT', w + '.luabnd.dcx')
        if p:
            raw, info = sf.dcx_decompress(mr.rd(p))
            out[w] = (sf.Bnd3(raw), info)
    return out


def script_bundle(worlds, events, needs):
    """The m07.luabnd.dcx the disc lacks. worlds = world_bundles(); events = [(file name, bytes)] of the world's event
    scripts; needs = AI script names of its enemies. Laid out as the other worlds': shared scripts, event scripts (ids
    from 0), then the AI library and the enemies' scripts (ids from 1000). -> (bytes, AI script names)"""
    sources = {}
    for bnd, _ in worlds.values():
        for e in bnd.entries:
            if mr.AI_SCRIPT.fullmatch(mr.script_name(e)):
                sources.setdefault(mr.script_name(e), e)
    missing = sorted(n for n in needs if n not in sources)
    assert not missing, 'no world has %s' % ', '.join(missing)
    names = sorted(mr.ai_closure(needs, sources))
    bnd, info = worlds[sorted(worlds)[0]]
    own = re.compile(r'm\d\d_\d\d_\d\d_\d\d(_eventboss)?\.lua')
    shared = [e for e in bnd.entries if e['id'] < 1000 and not own.fullmatch(mr.script_name(e))]
    library = [e for e in bnd.entries if e['id'] >= 1000 and not mr.AI_SCRIPT.fullmatch(mr.script_name(e))]
    root = shared[0]['name'].rsplit('\\', 1)[0]
    first = shared + [dict(shared[0], name=root + '\\' + n, data=d, usize=len(d)) for n, d in events]
    ai = library + [sources[n] for n in names]
    bnd.entries = [dict(e, id=i) for i, e in enumerate(first)] + [dict(e, id=1000 + i) for i, e in enumerate(ai)]
    raw = bnd.write()
    assert sf.Bnd3(raw).write() == raw
    dcx = sf.dcx_compress(raw, info)
    assert sf.dcx_decompress(dcx)[0] == raw
    return dcx, names


# ------------------------------------------------------------------------------------------------------- main

def params(usr):
    pb = next((p for b in ('gameparamna', 'gameparam') for p in [mr.find(usr, 'PARAM', 'GAMEPARAM', b + '.parambnd.dcx')]
               if p), None)
    if not pb:
        sys.exit('no gameparam bundle in the game folder')
    bnd, defs = sf.Bnd3(sf.dcx_decompress(mr.rd(pb))[0]), mr.paramdefs(usr)
    return mr.Param(mr.bundle_entry(bnd, 'npcparam'), defs['NpcParam']), \
        mr.Param(mr.bundle_entry(bnd, 'npcthinkparam'), defs['NpcThinkParam'])


def build(usr, coll=None, ai=True, navmesh=True, log=print):
    """-> {path under USRDIR: bytes}"""
    npc, think = params(usr)
    nvms = nvm_files(usr)
    meshes = {int(f[1:5]): nvm_read(d) for f, d in nvms if re.fullmatch(r'(?i)n\d{4}b1\.nvm', f)}
    files = {}
    files[MSB], placed, left = patch_msb(mr.rd(usr_file(usr, MSB)), meshes, npc.rows, coll)
    for name, nid, hit in placed:
        log('  %-12s NpcParam %-7d on %s' % (name, nid, hit))
    if left:
        log('  left as they are: ' + ', '.join(left))
    lua = patch_lua(mr.rd(usr_file(usr, LUA)))
    files[LUA] = lua
    if ai:
        sd = mr.find(usr, 'SCRIPT')
        events = [(f.lower(), lua if f.lower() == LUA.rsplit('/', 1)[1] else mr.rd(os.path.join(sd, f)))
                  for f in sorted(os.listdir(sd), key=str.lower)
                  if re.fullmatch(r'(?i)m07_\d\d_\d\d_\d\d(_eventboss)?\.lua', f)]
        ids = {npc.get(n, 'aiThinkId') for _, n, _ in placed if n in npc.rows}
        files[LUABND], names = script_bundle(world_bundles(usr), events, mr.ai_needs(think, ids))
        log('  AI scripts: ' + ', '.join(names))
    if navmesh:
        files[NVMBND] = nvm_bundle(nvms, mr.rd(usr_file(usr, 'MAP/M02_00_00_00/m02_00_00_00.nvmbnd')))
        files[LIST] = patch_loadlist(mr.rd(usr_file(usr, LIST)))
        log('  navmesh: %d files' % len(nvms))
    return files


def main():
    ap = argparse.ArgumentParser(description='Northern Limit 2 enemies as a mod archive (experimental)')
    ap.add_argument('game', nargs='?', default='game')
    ap.add_argument('out', nargs='?', default=os.path.join(HERE, '..', 'mods', '50-NL2-enemies-EXPERIMENTAL.zip'))
    ap.add_argument('--coll', type=int, help='one collision part for every enemy (112 = fix 322)')
    ap.add_argument('--no-ai', action='store_true', help='without the script bundle')
    ap.add_argument('--no-navmesh', action='store_true', help='without the navmesh bundle')
    a = ap.parse_args()
    usr = os.path.join(a.game, mr.USR)
    if not os.path.isdir(usr):
        sys.exit('%s is not a game folder (no %s in it)' % (a.game, mr.USR))
    files = build(usr, a.coll, not a.no_ai, not a.no_navmesh)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with zipfile.ZipFile(a.out, 'w', zipfile.ZIP_DEFLATED) as z:
        for rel, data in files.items():
            z.writestr(rel, data)
        z.writestr('README.txt', 'EXPERIMENTAL: Northern Limit 2 enemies (docs/NOTES.md fixes 322 and 344). '
                                 'Warp: DES_WARP_AT=<sec>:7,1,999.\n')
    print('wrote %s (%d files)' % (os.path.abspath(a.out), len(files)))


if __name__ == '__main__':
    main()
