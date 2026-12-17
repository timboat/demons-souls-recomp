#!/usr/bin/env python3
"""EXPERIMENTAL: puts the unfinished Northern Limit 2 (map 7,1) enemies into the game as a mod archive (docs/NOTES.md fix 322).

  python tools/make_nl2_enemies.py [game_folder] [out.zip]

Reads MAP/MapStudio/m07_01_00_00.msb and SCRIPT/m07_01_00_00.lua from the game folder (default: game/), writes
mods/50-NL2-enemies-EXPERIMENTAL.zip (a mod for the mods/ folder: nothing in game/ is changed). What it does:
  - MSB: every placed enemy part (type 2) gets collision index COLL (the retail data has -1 there, and the game then
    never activates the character); the 21 parts stand where the map designers put them.
  - Lua: the enemies are no longer hidden until a candelabra is destroyed (Second_Initialize hid them with SetDrawEnable false).
Reach the area with DES_WARP_AT=<sec>:7,1,999. The Shadow Men are translucent and (so far) stand still.
"""
import os, struct, sys, zipfile

COLL = 112   # a collision part of NL2 (h0008B1 in the table); any loaded one makes the characters active (fix 322)
MSB = 'MAP/MapStudio/m07_01_00_00.msb'
LUA = 'SCRIPT/m07_01_00_00.lua'


def cstr(d, o):
    return d[o:d.index(b'\0', o)].decode('ascii')


def tables(d):
    out, off = {}, 0
    for _ in range(8):
        _, no, cnt = struct.unpack_from('>III', d, off)
        offs = struct.unpack_from('>%dI' % cnt, d, off + 12)
        out[cstr(d, no)] = offs[:-1]
        if not offs[-1] or offs[-1] >= len(d):
            break
        off = offs[-1]
    return out


def patch_msb(data):
    d = bytearray(data)
    t = tables(d)
    n = 0
    for o in t['PARTS_PARAM_ST']:
        if struct.unpack_from('>I', d, o + 4)[0] == 2:          # enemy
            to = struct.unpack_from('>I', d, o + 0x5C)[0]
            struct.pack_into('>i', d, o + to + 0x1C, COLL)      # collision index (was -1)
            n += 1
    assert n, 'no enemy parts: is this the US m07_01 MSB?'
    return bytes(d), n


def patch_lua(data):
    old = b'for i=first_id_enemy , end_id_enemy -1, 1 do proxy:SetDrawEnable( i, false ); end --'
    assert data.count(old) == 1, 'unexpected m07_01 lua'
    return data.replace(old, old.replace(b'false', b'true'))


def main():
    game = sys.argv[1] if len(sys.argv) > 1 else 'game'
    here = os.path.dirname(os.path.abspath(__file__))
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, '..', 'mods', '50-NL2-enemies-EXPERIMENTAL.zip')
    usr = os.path.join(game, 'PS3_GAME', 'USRDIR')
    msb, n = patch_msb(open(os.path.join(usr, MSB), 'rb').read())
    lua = patch_lua(open(os.path.join(usr, LUA), 'rb').read())
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr(MSB, msb)
        z.writestr(LUA, lua)
        z.writestr('README.txt', 'EXPERIMENTAL: Northern Limit 2 enemies (docs/NOTES.md fix 322). Warp: DES_WARP_AT=<sec>:7,1,999.\n')
    print('wrote', os.path.abspath(out), '(%d enemy parts)' % n)


if __name__ == '__main__':
    main()
