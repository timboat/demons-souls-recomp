"""Randomiser: build game_random/ from your own game/ with the items in the world shuffled.

  python tools/make_random.py                 builds or refreshes game_random/ (the seed in random/seed.txt, made the
                                              first time and kept, so a playthrough's world stays the same)
  python tools/make_random.py --seed <text>   another seed (written to random/seed.txt); --seed new = a fresh one
  python tools/make_random.py --check         builds nothing: prints what would be shuffled and checks the rules

What is shuffled (mode "items"): what lies in the world -- every treasure the maps place (MSB treasure events: on
the ground, on corpses, in chests) -- and the demon's souls the bosses give (the lots their map scripts hand over
with GetRateItem), swapped between all those places. Each place keeps its own item-lot id, so the game's memory of
what you already picked up stays right; only what the lot holds moves (items, counts, chances). A boss gives what
landed in its lot, and its demon's soul lies somewhere in the world. Stays where it is: keys and other key items
(goods type 1: the Prison of Hope keys, the Copper Key ...), lots that enemies also drop (NpcParam), empty lots and
the unused test map (m99). Enemy drops, shops, other NPC gifts and the starting classes are not changed.

game_random/ = hard links to game/ (no extra space) + the shuffled gameparam bundle (loose and .dcx); game/ is never
written. game_random/RANDOM_SPOILER.txt lists every place and what it now holds. Saves: random/gamedata (PLAY.bat),
never your normal ones -- start a new character.
"""
import argparse
import hashlib
import os
import random
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import souls_formats as sf   # noqa: E402
import make_boss_rush as br  # noqa: E402  (msb_lists, fmg_strings, link_tree)

USR = os.path.join('PS3_GAME', 'USRDIR')
STAMP = 'RANDOM_BUILT.txt'
SPOILER = 'RANDOM_SPOILER.txt'
MODES = ('items',)
CAT = {0: 'weapon', 0x10000000: 'armour', 0x20000000: 'ring', 0x40000000: 'goods'}
GOODS = 0x40000000
KEEP_GOODS_TYPES = (1,)          # key items: never moved (they open the way)
SOULS_TYPE = 3                   # demon's souls: shuffled, and the bosses' rewards with them
TEST_MAPS = ('m99',)


def log(msg):
    print('  ' + msg, flush=True)


def rd(p):
    with open(p, 'rb') as f:
        return f.read()


def find(usr, *parts):
    """A path under USRDIR in the disc's own letter case."""
    cur = usr
    for p in parts:
        hit = next((x for x in os.listdir(cur) if x.lower() == p.lower()), None)
        if hit is None:
            return None
        cur = os.path.join(cur, hit)
    return cur


# ---------------------------------------------------------------------------------------------------- params

SIZES = {'u8': 1, 's8': 1, 'u16': 2, 's16': 2, 'u32': 4, 's32': 4, 'f32': 4}
FMTS = {'u8': 'B', 's8': 'b', 'u16': 'H', 's16': 'h', 'u32': 'I', 's32': 'i', 'f32': 'f'}


def paramdefs(usr):
    """{'ItemLotParam': {field: (offset, type)}, ...} from the game's own PARAMDEF bundle."""
    raw = sf.dcx_decompress(rd(find(usr, 'PARAMDEF', 'paramdef.paramdefbnd.dcx')))[0]
    out = {}
    for e in sf.Bnd3(raw).entries:
        d = e['data']
        n, fs = struct.unpack_from('>HH', d, 8)
        o, fields = 0, {}
        for i in range(n):
            f = 0x30 + i * fs
            typ = d[f + 64:f + 72].split(b'\0')[0].decode()
            cnt = struct.unpack_from('>i', d, f + 100)[0]
            name = d[f + 140:f + 172].split(b'\0')[0].decode('ascii', 'replace')
            if ':' in name:
                raise ValueError('bit fields in %s: not handled' % e['name'])
            if not typ.startswith('dummy'):
                fields[name] = (o, typ)
            o += cnt if typ.startswith('dummy') else SIZES[typ]
        fields['__size__'] = (o, None)
        out[e['name'].replace('\\', '/').rsplit('/', 1)[-1].split('.')[0]] = fields
    return out


class Param:
    """One PARAM of the bundle (big-endian): rows (id, data offset, name offset) from 0x30."""

    def __init__(self, entry, fields):
        self.entry, self.f = entry, fields
        self.b = bytearray(entry['data'])
        n = struct.unpack_from('>H', self.b, 0xA)[0]
        self.rows = {}
        for i in range(n):
            rid, d, _ = struct.unpack_from('>III', self.b, 0x30 + 12 * i)
            self.rows[rid] = d

    def get(self, rid, field):
        o, t = self.f[field]
        return struct.unpack_from('>' + FMTS[t], self.b, self.rows[rid] + o)[0]

    def save(self):
        self.entry['data'] = bytes(self.b)


def bundle_entry(bnd, name):
    return next(e for e in bnd.entries if e['name'].replace('\\', '/').lower().endswith('/' + name.lower() + '.param'))


# ------------------------------------------------------------------------------------------------- the world

def treasures(usr):
    """{item lot id: [map, ...]} for every treasure the maps place (MSB event type 4: +0x14 -> its data:
    0, the part it sits on, then 5 x (item lot, -1))."""
    out = {}
    d = find(usr, 'MAP', 'MAPSTUDIO')
    for f in sorted(os.listdir(d)):
        if not f.lower().endswith('.msb'):
            continue
        b = rd(os.path.join(d, f))
        for r in br.msb_lists(b).get('EVENT_PARAM_ST', []):
            if struct.unpack_from('>i', b, r + 8)[0] != 4:
                continue
            to = struct.unpack_from('>I', b, r + 0x14)[0]
            for k in range(5):
                lot = struct.unpack_from('>i', b, r + to + 8 + 8 * k)[0]
                if lot > 0:
                    out.setdefault(lot, []).append(f[:-4])
    return out


def boss_rewards(usr):
    """{item lot id: [map script, ...]} for every lot an event script hands over with proxy:GetRateItem(<lot>)
    (not in a -- comment): the bosses' demon's souls and a few gifts."""
    out = {}
    d = find(usr, 'SCRIPT')
    for f in sorted(os.listdir(d)) if d else []:
        if not f.lower().endswith('.luabnd.dcx'):
            continue
        for e in sf.Bnd3(sf.dcx_decompress(rd(os.path.join(d, f)))[0]).entries:
            name = e['name'].replace('\\', '/').rsplit('/', 1)[-1]
            for line in e['data'].decode('shift_jis', 'replace').splitlines():
                code = line.split('--', 1)[0]
                for m in re.finditer(r'GetRateItem\(\s*(\d+)\s*\)', code):
                    out.setdefault(int(m.group(1)), []).append(name.rsplit('.', 1)[0] + ' (boss / event reward)')
    return out


def names(usr):
    """{(category, id): English name} for the spoiler list, from item.msgbnd (USA / Europe English, Asia English);
    empty when the disc has none (the ids are listed then)."""
    for lang in ('NA_ENGLISH', 'ASIA_ENGLISH', ''):
        p = find(usr, 'MSG', *([lang] if lang else []), 'item.msgbnd.dcx')
        if p:
            break
    else:
        return {}
    bnd = sf.Bnd3(sf.dcx_decompress(rd(p))[0])
    tables = {'アイテム名': GOODS, '武器名': 0, '防具名': 0x10000000, 'アクセサリ名': 0x20000000}
    out = {}
    for e in bnd.entries:
        base = e['name'].replace('\\', '/').rsplit('/', 1)[-1].rsplit('.', 1)[0]
        if base in tables:
            for i, s in br.fmg_strings(e['data']).items():
                if s:
                    out[(tables[base], i)] = s
    return out


def lot_items(lots, rid):
    out = []
    for i in range(1, 9):
        c, it = lots.get(rid, 'lotItemCategory%02d' % i), lots.get(rid, 'lotItemId%02d' % i)
        if c != -1 and it > 0:
            out.append((c, it, lots.get(rid, 'lotItemNum%02d' % i), lots.get(rid, 'lotItemBasePoint%02d' % i)))
    return out


def plan(usr, bnd, defs, seed):
    """-> (lots Param, [(place lot, from lot)], kept reasons, treasure map)."""
    lots = Param(bundle_entry(bnd, 'itemlotparam'), defs['ItemLotParam'])
    goods = Param(bundle_entry(bnd, 'equipparamgoods'), defs['EquipParamGoods'])
    npc = Param(bundle_entry(bnd, 'npcparam'), defs['NpcParam'])
    dropped = {npc.get(r, 'itemLotId_%d' % k) for r in npc.rows for k in range(1, 7)}
    where = treasures(usr)
    # the bosses' rewards: the scripts' GetRateItem lots that hold a demon's soul
    souls = lambda lot: any(c == GOODS and i in goods.rows and goods.get(i, 'goodsType') == SOULS_TYPE
                            for c, i, _, _ in lot_items(lots, lot))
    for lot, at in boss_rewards(usr).items():
        if lot in lots.rows and souls(lot):
            where[lot] = at + [m for m in where.get(lot, []) if not m.startswith(TEST_MAPS)]
    pool, kept = [], {}
    for lot, maps in sorted(where.items()):
        why = None
        if all(m.startswith(TEST_MAPS) for m in maps):
            why = 'test map'
        elif lot not in lots.rows:
            why = 'no such lot'
        elif lot in dropped and not souls(lot):    # a boss's own drop (Phalanx, the Vanguard) is its soul: moves
            why = 'enemies drop it too'
        else:
            it = lot_items(lots, lot)
            if not it:
                why = 'empty'
            elif any(c == GOODS and i in goods.rows and goods.get(i, 'goodsType') in KEEP_GOODS_TYPES
                     for c, i, _, _ in it):
                why = 'key item'
        if why:
            kept[lot] = why
        else:
            pool.append(lot)
    src = list(pool)
    random.Random('des-random/items/' + seed).shuffle(src)
    return lots, list(zip(pool, src)), kept, where


def apply(lots, pairs):
    """Each place's lot gets the contents (rarity + the 8 item slots) of its source lot; ids and the rest stay."""
    end = lots.f['hostOnlyItemCate'][0]          # rarity at 0, the slots up to the host-only item
    old = {s: bytes(lots.b[lots.rows[s]:lots.rows[s] + end]) for _, s in pairs}
    for place, s in pairs:
        d = lots.rows[place]
        lots.b[d:d + end] = old[s]
    lots.save()


# ---------------------------------------------------------------------------------------------------- build

def tool_hash():
    return hashlib.sha256(rd(os.path.abspath(__file__))).hexdigest()[:16]


def stamp_text(mode, seed, game_dir):
    tr = sorted(d for d in os.listdir(game_dir) if d.endswith('_backup'))
    return 'built by tools/make_random.py from game/\nmode %s\nseed %s\ntool %s\ntranslation %s\n' % (
        mode, seed, tool_hash(), ','.join(tr))


def describe(nm, items):
    return ' + '.join('%s%s%s' % (nm.get((c, i), '%s %d' % (CAT.get(c, hex(c)), i)), ' x%d' % n if n > 1 else '',
                                  ' (%d%%)' % bp if bp < 100 else '') for c, i, n, bp in items) or 'nothing'


def build(game_dir, out, mode, seed, check=False):
    usr = os.path.join(game_dir, USR)
    gp = find(usr, 'PARAM', 'GAMEPARAM')
    pb = next((b for b in ('gameparamna.parambnd', 'gameparam.parambnd')
               if find(usr, 'PARAM', 'GAMEPARAM', b + '.dcx')), None)
    if pb is None:
        sys.exit('no gameparam bundle in game/')
    pb_dcx = find(usr, 'PARAM', 'GAMEPARAM', pb + '.dcx')
    raw, info = sf.dcx_decompress(rd(pb_dcx))
    bnd = sf.Bnd3(raw)
    defs = paramdefs(usr)
    lots, pairs, kept, where = plan(usr, bnd, defs, seed)
    nm = names(usr)
    before = {p: lot_items(lots, p) for p, _ in pairs}
    apply(lots, pairs)
    after = {p: lot_items(lots, p) for p, _ in pairs}
    moved = sum(1 for p in before if before[p] != after[p])
    log('%d treasures shuffled (%d now hold something else), %d kept in place' % (len(pairs), moved, len(kept)))
    # the rules, checked on the result
    assert sorted(map(tuple, before.values())) == sorted(map(tuple, after.values())), 'items lost or duplicated'
    for lot in kept:
        assert lot not in dict(pairs)
    if check:
        for lot, why in sorted(kept.items()):
            log('kept %d (%s): %s' % (lot, why, describe(nm, lot_items(lots, lot))))
        return None
    new_raw = bnd.write()
    assert sf.Bnd3(new_raw).write() == new_raw
    new_dcx = sf.dcx_compress(new_raw, info)
    assert sf.dcx_decompress(new_dcx)[0] == new_raw

    sp = os.path.join(out, STAMP)
    text = stamp_text(mode, seed, game_dir)
    if os.path.isfile(sp) and rd(sp).decode() == text and os.path.isfile(os.path.join(out, USR, 'EBOOT.elf')):
        log('game_random is up to date (seed %s)' % seed)
        return out
    if os.path.isfile(sp):
        os.remove(sp)
    log('game_random: hard links to game/ ...')
    br.link_tree(game_dir, out)
    rel_dir = os.path.relpath(gp, game_dir)
    for name, data in ((pb + '.dcx', new_dcx), (pb, new_raw)):
        src = os.path.join(gp, name)
        if not os.path.isfile(src) and name == pb:
            continue                                   # no loose twin on this disc
        p = os.path.join(out, rel_dir, name)
        if os.path.lexists(p):
            os.remove(p)                               # a hard link shared with game/: never written through
        with open(p, 'xb') as f:
            f.write(data)
        assert not os.path.samefile(src, p) and rd(src) != data
    with open(os.path.join(out, SPOILER), 'w', encoding='utf-8', newline='\n') as f:
        f.write('Randomiser spoilers: mode %s, seed %s. Place (map, item lot): what it held -> what it holds now.\n\n'
                % (mode, seed))
        for p, _ in sorted(pairs, key=lambda x: (where[x[0]][0], x[0])):
            f.write('%s  lot %-7d %s  ->  %s\n' % (','.join(sorted(set(where[p]))), p, describe(nm, before[p]),
                                                  describe(nm, after[p])))
        f.write('\nKept in place:\n')
        for lot, why in sorted(kept.items()):
            f.write('%s  lot %-7d %s (%s)\n' % (','.join(sorted(set(where[lot]))), lot,
                                                describe(nm, lot_items(lots, lot)), why))
    with open(sp, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    log('game_random ready (seed %s); spoilers in game_random/%s' % (seed, SPOILER))
    return out


def read_seed(state, want):
    p = os.path.join(state, 'seed.txt')
    if want and want != 'new':
        seed = want
    elif want != 'new' and os.path.isfile(p):
        seed = rd(p).decode('utf-8', 'replace').strip()
    else:
        seed = ''
    if not seed:
        seed = '%08d' % random.SystemRandom().randrange(10 ** 8)
    seed = ''.join(ch for ch in seed if ch.isalnum() or ch in '-_')[:40] or '0'
    os.makedirs(state, exist_ok=True)
    with open(p, 'w', encoding='utf-8', newline='\n') as f:
        f.write(seed + '\n')
    return seed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--mode', default='items', choices=MODES)
    ap.add_argument('--seed', default=os.environ.get('DES_RANDOM_SEED') or None,
                    help='any text; "new" for a fresh one; default: the last one (random/seed.txt)')
    ap.add_argument('--check', action='store_true', help='print the plan, build nothing')
    ap.add_argument('--game', default=os.path.join(ROOT, 'game'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'game_random'))
    ap.add_argument('--state', default=os.path.join(ROOT, 'random'), help='where seed.txt and the saves live')
    a = ap.parse_args()
    if not os.path.isdir(os.path.join(a.game, USR)):
        sys.exit('no game/ yet -- run the setup first')
    if os.path.realpath(a.out) == os.path.realpath(a.game):
        sys.exit('--out must not be the game folder')
    seed = read_seed(a.state, a.seed) if not a.check else (a.seed or 'check')
    build(a.game, a.out, a.mode, seed, check=a.check)


if __name__ == '__main__':
    main()
