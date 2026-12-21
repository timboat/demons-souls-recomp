"""Randomiser: build game_random/ from your own game/ with the items in the world shuffled.

  python tools/make_random.py                 builds or refreshes game_random/ for the chosen run (the run's seed is
                                              made the first time and kept, so a playthrough's world stays the same)
  python tools/make_random.py --run <n>       the run (default: DES_RANDOM_RUN, else the last played, else 1)
  python tools/make_random.py --seed <text>   another seed for that run; --seed new = a fresh one
  python tools/make_random.py --check         builds nothing: prints what would be shuffled and checks the rules

What is shuffled (mode "items"): what lies in the world -- every treasure the maps place (MSB treasure events: on
the ground, on corpses, in chests) -- and the demon's souls the bosses give (the lots their map scripts hand over
with GetRateItem), swapped between all those places. Each place keeps its own item-lot id, so the game's memory of
what you already picked up stays right; only what the lot holds moves (items, counts, chances). A boss gives what
landed in its lot, and its demon's soul lies somewhere in the world. Stays where it is: keys and other key items
(goods type 1: the Prison of Hope keys, the Copper Key ...), lots that enemies also drop (NpcParam), empty lots and
the unused test map (m99). Enemy drops, shops, other NPC gifts and the starting classes are not changed.

game_random/ = hard links to game/ (no extra space) + the shuffled gameparam bundle (loose and .dcx); with enemies
also the maps and the world script bundles, which get the AI scripts of the enemies moved in. game/ is never
written. game_random/RANDOM_SPOILER.txt lists every place and what it now holds.

Runs (one world per playthrough), never your normal saves -- start a new character in each:
  random/runs/<n>/seed.txt       the run's seed
  random/runs/<n>/gamedata/      its saves (PS3_GAMEDATA_ROOT)
  random/runs/<n>/settings.txt   "mode=items|enemies|both" and "hp=match|own", as last built
  random/last.txt                the number of the run built last: the play scripts read it after this tool
The one random/seed.txt and random/gamedata of older versions are moved (never copied or deleted) into a run.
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
MODES = ('items', 'enemies', 'both')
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


# ---------------------------------------------------------------------------------------------------- enemies

ENEMY_MAPS = ('m02', 'm03', 'm04', 'm05', 'm06', 'm08')   # the worlds and the tutorial (not m01 Nexus / m07 / m99)
KEEP_MODELS = ('c0000', 'c3110')   # human-model characters (NPCs, phantoms) and crystal lizards stay
NEW_TYPES = 4                      # enemy models a map block may gain (each is loaded with the block: memory)
PART_ENEMY, MODEL_CHR = 2, 2


def msb_read(b):
    """An MSB as its lists: [(unk, name bytes up to the first entry, [entry bytes, ...])]. Every entry's own
    offsets are relative to it (names, base / type data, the tree's node data), so the lists can be rebuilt."""
    out, o = [], 0
    while True:
        unk, no, cnt = struct.unpack_from('>III', b, o)
        offs = list(struct.unpack_from('>%dI' % cnt, b, o + 12))
        nxt, ents = offs[-1], offs[:-1]
        end = nxt if nxt else len(b)
        if no != o + 12 + 4 * cnt:
            raise ValueError('MSB list header not as expected')
        bounds = ents + [end]
        out.append([unk, b[no:ents[0] if ents else end], [b[bounds[i]:bounds[i + 1]] for i in range(len(ents))]])
        if not nxt:
            return out
        o = nxt


def msb_write(lists):
    out = bytearray()
    for li, (unk, name, ents) in enumerate(lists):
        o, cnt = len(out), len(ents) + 1
        p = o + 12 + 4 * cnt + len(name)
        offs = []
        for e in ents:
            offs.append(p)
            p += len(e)
        out += struct.pack('>III', unk, o + 12 + 4 * cnt, cnt) + struct.pack('>%dI' % cnt,
                                                                            *(offs + [p if li + 1 < len(lists) else 0]))
        out += name + b''.join(ents)
    return bytes(out)


def ent_name(e):
    o = struct.unpack_from('>I', e, 0)[0]
    return e[o:e.index(b'\0', o)].decode('shift_jis', 'replace')


def msb_section(lists, name):
    return next(li for li in lists if li[1].rstrip(b'\0').startswith(name.encode()))


def enemy_parts(lists, npc):
    """[(index in PARTS, model name, npc id)] of the map's ordinary enemies: what may be swapped."""
    models = [ent_name(m) for m in msb_section(lists, 'MODEL_PARAM_ST')[2]]
    out = []
    for i, e in enumerate(msb_section(lists, 'PARTS_PARAM_ST')[2]):
        if struct.unpack_from('>i', e, 4)[0] != PART_ENEMY:
            continue
        model = models[struct.unpack_from('>i', e, 0xC)[0]]
        to = struct.unpack_from('>I', e, 0x5C)[0]
        nid = struct.unpack_from('>i', e, to + 0xC)[0]
        if model in KEEP_MODELS or nid not in npc.rows:
            continue
        if npc.get(nid, 'isDemon') or npc.get(nid, 'npcType') != 0 or npc.get(nid, 'teamType') != 0 \
                or npc.get(nid, 'hp') <= 0:
            continue                       # bosses, Phalanx's blobs, dragons; friends and NPCs; set pieces
        out.append((i, model, nid))
    return out


def param_add_rows(b, rows, size):
    """A DeS PARAM (rows (id, data offset, name offset) from 0x30, sorted by id; row data; names) with rows added:
    rows = [(new id, row data bytes, name bytes incl. NUL)]. The names start offset (u32 at 0) and the data start
    (u16 at 4) move with the table."""
    n = struct.unpack_from('>H', b, 0xA)[0]
    old = [struct.unpack_from('>III', b, 0x30 + 12 * i) for i in range(n)]
    k = len(rows)
    table_end = 0x30 + 12 * n
    data_start = struct.unpack_from('>H', b, 0x4)[0]
    data_end = min(r[2] for r in old)
    if not all(r[1] + size <= data_end for r in old) or data_start < table_end or data_start + 12 * k > 0xFFFF:
        raise ValueError('PARAM not laid out as expected')
    names_at = data_end + 12 * k + size * k
    new_names = b''.join(nm for _, _, nm in rows)
    head = bytearray(b[:0x30])
    struct.pack_into('>I', head, 0, struct.unpack_from('>I', b, 0)[0] + 12 * k + size * k)
    struct.pack_into('>H', head, 0x4, data_start + 12 * k)
    struct.pack_into('>H', head, 0xA, n + k)
    table = [(r[0], r[1] + 12 * k, r[2] + 12 * k + size * k) for r in old]
    p, q = data_end + 12 * k, len(b) + 12 * k + size * k
    for rid, data, nm in rows:
        assert len(data) == size
        table.append((rid, p, q))
        p += size
        q += len(nm)
    table.sort()
    return bytes(head) + b''.join(struct.pack('>III', *t) for t in table) + b[table_end:data_end] + \
        b''.join(d for _, d, _ in rows) + b[data_end:] + new_names


def enemy_plan(usr, bnd, defs, seed, hp_match):
    """-> ({msb file: new bytes}, NpcParam rows to add, spoiler lines, NpcParam, its row size, {world: think ids of
    the enemies now there}). Every ordinary enemy of the worlds becomes a random enemy type from anywhere in the game; a
    block gains at most NEW_TYPES models it did not load before."""
    npc = Param(bundle_entry(bnd, 'npcparam'), defs['NpcParam'])
    size = defs['NpcParam']['__size__'][0]
    d = find(usr, 'MAP', 'MAPSTUDIO')
    maps = {f[:-4]: rd(os.path.join(d, f)) for f in sorted(os.listdir(d))
            if f.lower().endswith('.msb') and f.startswith(ENEMY_MAPS) and len(f) == 16}
    # the types: (model, npc id) seen in the worlds, and each model's entry (with its .sib path) to copy
    types, model_entry = {}, {}
    for m, b in maps.items():
        L = msb_read(b)
        for e in msb_section(L, 'MODEL_PARAM_ST')[2]:
            model_entry.setdefault(ent_name(e), e)
        for i, model, nid in enemy_parts(L, npc):
            types.setdefault(model, set()).add(nid)
    # only enemies with a name: the nameless ones are set pieces (the rays over the Shrine, the cut world's ghosts)
    named = npc_names(usr, npc)
    for model in list(types):
        types[model] = {n for n in types[model] if named.get(n)}
        if not types[model]:
            del types[model]
    pool = sorted(types)
    hp_rows, new_rows, used_ids = {}, [], set(npc.rows)
    next_id = [8000000]

    def hp_clone(nid, hp):
        if not hp_match or npc.get(nid, 'hp') == hp:
            return nid
        if (nid, hp) not in hp_rows:
            while next_id[0] in used_ids:
                next_id[0] += 1
            rid = next_id[0]
            used_ids.add(rid)
            o = npc.rows[nid]
            data = bytearray(npc.b[o:o + size])
            struct.pack_into('>I', data, defs['NpcParam']['hp'][0], hp)
            new_rows.append((rid, bytes(data), b'\0'))
            hp_rows[(nid, hp)] = rid
        return hp_rows[(nid, hp)]

    out, spoil, think_ids = {}, [], {}
    for m, b in maps.items():
        L = msb_read(b)
        targets = enemy_parts(L, npc)
        if not targets:
            continue
        rng = random.Random('des-random/enemies/%s/%s' % (seed, m))
        mods = msb_section(L, 'MODEL_PARAM_ST')[2]
        have = [ent_name(e) for e in mods]
        n_types = max(3, len({t[1] for t in targets}))
        pick = rng.sample(pool, min(n_types, len(pool)))
        new = [x for x in pick if x not in have]
        for x in new[NEW_TYPES:]:            # too many new models for one block: keep the first NEW_TYPES
            pick.remove(x)
        if not pick:
            continue
        for x in pick:
            if x not in have:                # the model entry, copied from a map that has it
                e = bytearray(model_entry[x])
                struct.pack_into('>i', e, 8, sum(1 for y in mods if struct.unpack_from('>i', y, 4)[0] == MODEL_CHR))
                mods.append(bytes(e))
                have.append(x)
        parts = msb_section(L, 'PARTS_PARAM_ST')[2]
        for i, model, nid in targets:
            nm_ = rng.choice(pick)
            nn = rng.choice(sorted(types[nm_]))
            e = bytearray(parts[i])
            struct.pack_into('>i', e, 0xC, have.index(nm_))
            to = struct.unpack_from('>I', e, 0x5C)[0]
            struct.pack_into('>i', e, to + 0xC, hp_clone(nn, npc.get(nid, 'hp')))
            parts[i] = bytes(e)
            # the think row: NpcParam's aiThinkId (what the game's own placements have scripts for); the row with the
            # NpcParam's own id too, where there is one, to be safe (a few scripts more)
            think_ids.setdefault(m[:3], set()).update((npc.get(nn, 'aiThinkId'), nn))
            spoil.append((m, ent_name(parts[i]), model, nid, nm_, nn, npc.get(nid, 'hp')))
        counts = {}                          # every model's instance count (+0x10) as the parts now use them
        for e in parts:
            k = struct.unpack_from('>i', e, 0xC)[0]
            counts[k] = counts.get(k, 0) + 1
        for k, e in enumerate(mods):
            e = bytearray(e)
            struct.pack_into('>i', e, 0x10, counts.get(k, 0))
            mods[k] = bytes(e)
        out[m] = msb_write(L)
    return out, new_rows, spoil, npc, size, think_ids


# -------------------------------------------------------------------------------------------------- enemy AI

# An enemy's AI is Lua: its NpcThinkParam row names a battle goal and a logic, scripted in <id>_battle.lua and
# <id>_logic.lua. Each world's script bundle (SCRIPT/mXX.luabnd.dcx) holds only those of its own enemies, so an enemy
# from another world would stand still: the scripts it needs are copied into the bundle of the world it is in.
AI_SCRIPT = re.compile(r'\d{6}_(battle|logic)\.lua')


def script_name(e):
    return e['name'].replace('\\', '/').rsplit('/', 1)[-1].lower()


def ai_needs(think, ids):
    """The script files the think rows <ids> run (ids without a row are left out)."""
    out = set()
    for t in ids:
        if t in think.rows:
            out.add('%06d_battle.lua' % think.get(t, 'battleGoalID'))
            out.add('%06d_logic.lua' % think.get(t, 'logicId'))
    return out


def ai_closure(want, sources):
    """<want> (those the game has) plus the AI scripts whose functions or goals they use."""
    code = {n: '\n'.join(ln.split('--', 1)[0] for ln in e['data'].decode('shift_jis', 'replace').splitlines())
            for n, e in sources.items()}
    owner = {}
    for n, t in code.items():
        for x in re.findall(r'(?:\bfunction\s+|REGISTER_GOAL\s*\(\s*)(\w+)', t):
            owner[x] = n
    todo, got = [n for n in want if n in sources], set()
    while todo:
        n = todo.pop()
        if n not in got:
            got.add(n)
            todo += [owner[x] for x in re.findall(r'\b(GOAL_\w+|\w+(?=\s*\())', code[n]) if x in owner]
    return got


def ai_bundles(usr, think, need):
    """need = {world 'mXX': set of think ids} -> ({world: new bundle bytes (.dcx)}, number of scripts added)."""
    worlds, sources = {}, {}
    for w in ENEMY_MAPS:
        p = find(usr, 'SCRIPT', w + '.luabnd.dcx')
        if not p:
            continue
        raw, info = sf.dcx_decompress(rd(p))
        worlds[w] = (sf.Bnd3(raw), info)
        for e in worlds[w][0].entries:
            if AI_SCRIPT.fullmatch(script_name(e)):
                sources.setdefault(script_name(e), e)
    out, added = {}, 0
    for w, ids in sorted(need.items()):
        if w not in worlds:
            continue
        bnd, info = worlds[w]
        have = {script_name(e) for e in bnd.entries}
        new = sorted(ai_closure(ai_needs(think, ids), sources) - have)
        if not new:
            continue
        eid = max(e['id'] for e in bnd.entries)
        for n in new:
            eid += 1
            bnd.entries.append(dict(sources[n], id=eid))
        raw = bnd.write()
        assert sf.Bnd3(raw).write() == raw
        out[w] = sf.dcx_compress(raw, info)
        assert sf.dcx_decompress(out[w])[0] == raw
        added += len(new)
    return out, added


# ---------------------------------------------------------------------------------------------------- build

def tool_hash():
    return hashlib.sha256(rd(os.path.abspath(__file__))).hexdigest()[:16]


def stamp_text(mode, seed, game_dir, hp_match):
    tr = sorted(d for d in os.listdir(game_dir) if d.endswith('_backup'))
    return 'built by tools/make_random.py from game/\nmode %s\nseed %s\nhp %s\ntool %s\ntranslation %s\n' % (
        mode, seed, 'match' if hp_match else 'own', tool_hash(), ','.join(tr))


def describe(nm, items):
    return ' + '.join('%s%s%s' % (nm.get((c, i), '%s %d' % (CAT.get(c, hex(c)), i)), ' x%d' % n if n > 1 else '',
                                  ' (%d%%)' % bp if bp < 100 else '') for c, i, n, bp in items) or 'nothing'


def npc_names(usr, npc):
    """NpcParam id -> its English name (NPC名.fmg via nameId), for the spoilers."""
    p = next((find(usr, 'MSG', lang, 'item.msgbnd.dcx') for lang in ('NA_ENGLISH', 'ASIA_ENGLISH')
              if find(usr, 'MSG', lang, 'item.msgbnd.dcx')), None)
    if not p:
        return {}
    e = [e for e in sf.Bnd3(sf.dcx_decompress(rd(p))[0]).entries if e['name'].endswith('NPC名.fmg')]
    t = br.fmg_strings(e[0]['data']) if e else {}
    return {r: t.get(npc.get(r, 'nameId')) or '' for r in npc.rows}


def put(out, game_dir, rel, data):
    """game_random/<rel> = data; the hard link to game/ is removed first, never written through."""
    src, p = os.path.join(game_dir, rel), os.path.join(out, rel)
    if os.path.lexists(p):
        os.remove(p)
    with open(p, 'xb') as f:
        f.write(data)
    assert not (os.path.exists(src) and os.path.samefile(src, p))


def build(game_dir, out, mode, seed, hp_match=True, check=False):
    usr = os.path.join(game_dir, USR)
    gp = find(usr, 'PARAM', 'GAMEPARAM')
    pb = next((b for b in ('gameparamna.parambnd', 'gameparam.parambnd')
               if find(usr, 'PARAM', 'GAMEPARAM', b + '.dcx')), None)
    if pb is None:
        sys.exit('no gameparam bundle in game/')
    raw, info = sf.dcx_decompress(rd(find(usr, 'PARAM', 'GAMEPARAM', pb + '.dcx')))
    bnd = sf.Bnd3(raw)
    defs = paramdefs(usr)
    lines = []
    if mode in ('items', 'both'):
        lots, pairs, kept, where = plan(usr, bnd, defs, seed)
        nm = names(usr)
        before = {p: lot_items(lots, p) for p, _ in pairs}
        apply(lots, pairs)
        after = {p: lot_items(lots, p) for p, _ in pairs}
        log('items: %d places shuffled (%d now hold something else), %d kept in place' % (
            len(pairs), sum(1 for p in before if before[p] != after[p]), len(kept)))
        assert sorted(map(tuple, before.values())) == sorted(map(tuple, after.values())), 'items lost or duplicated'
        assert not set(kept) & set(dict(pairs))
        lines.append('ITEMS. Place (map, item lot): what it held -> what it holds now.\n')
        for p, _ in sorted(pairs, key=lambda x: (where[x[0]][0], x[0])):
            lines.append('%s  lot %-7d %s  ->  %s' % (','.join(sorted(set(where[p]))), p, describe(nm, before[p]),
                                                     describe(nm, after[p])))
        lines.append('\nKept in place:')
        for lot, why in sorted(kept.items()):
            lines.append('%s  lot %-7d %s (%s)' % (','.join(sorted(set(where[lot]))), lot,
                                                   describe(nm, lot_items(lots, lot)), why))
        if check:
            for lot, why in sorted(kept.items()):
                log('kept %d (%s): %s' % (lot, why, describe(nm, lot_items(lots, lot))))
    msbs, scripts = {}, {}
    if mode in ('enemies', 'both'):
        msbs, rows, spoil, npc, size, think_ids = enemy_plan(usr, bnd, defs, seed, hp_match)
        think = Param(bundle_entry(bnd, 'npcthinkparam'), defs['NpcThinkParam'])
        scripts, added = ai_bundles(usr, think, think_ids)
        if rows:
            npc.entry['data'] = param_add_rows(npc.entry['data'], rows, size)
        nn = npc_names(usr, npc)
        log('enemies: %d swapped in %d map blocks, %d new NpcParam rows for the HP (%s)' % (
            len(spoil), len(msbs), len(rows), 'matched' if hp_match else 'their own'))
        log('enemy AI: %d scripts added to %d world script bundles' % (added, len(scripts)))
        lines.append('\nENEMIES. Map, part: the enemy that was there (HP) -> the one there now.\n')
        for m, part, om, on, nmod, nnid, hp in spoil:
            lines.append('%s  %-12s %s %s (%d HP)  ->  %s %s' % (m, part, om, nn.get(on, on), hp, nmod, nn.get(nnid, nnid)))
    if check:
        return None
    new_raw = bnd.write()
    assert sf.Bnd3(new_raw).write() == new_raw
    new_dcx = sf.dcx_compress(new_raw, info)
    assert sf.dcx_decompress(new_dcx)[0] == new_raw

    sp = os.path.join(out, STAMP)
    text = stamp_text(mode, seed, game_dir, hp_match)
    if os.path.isfile(sp) and rd(sp).decode() == text and os.path.isfile(os.path.join(out, USR, 'EBOOT.elf')):
        log('game_random is up to date (seed %s)' % seed)
        return out
    if os.path.isfile(sp):
        os.remove(sp)
    # what the last build wrote: taken out first, so game/'s own file is linked back where this build leaves it
    old = os.path.join(out, 'RANDOM_FILES.txt')
    if os.path.isfile(old):
        for rel in rd(old).decode().split('\n'):
            if rel and os.path.lexists(os.path.join(out, rel)):
                os.remove(os.path.join(out, rel))
    log('game_random: hard links to game/ ...')
    br.link_tree(game_dir, out)
    written = []
    rel_dir = os.path.relpath(gp, game_dir)
    for name, data in ((pb + '.dcx', new_dcx), (pb, new_raw)):
        if name == pb and not os.path.isfile(os.path.join(gp, name)):
            continue                                   # no loose twin on this disc
        put(out, game_dir, os.path.join(rel_dir, name), data)
        written.append(os.path.join(rel_dir, name))
    msd = os.path.relpath(find(usr, 'MAP', 'MAPSTUDIO'), game_dir)
    for m, data in sorted(msbs.items()):
        put(out, game_dir, os.path.join(msd, m + '.msb'), data)
        written.append(os.path.join(msd, m + '.msb'))
    sd = os.path.relpath(find(usr, 'SCRIPT'), game_dir) if scripts else ''
    for w, data in sorted(scripts.items()):
        # the game opens the .sdat name; a plain DCX there is fine (as boss rush does)
        put(out, game_dir, os.path.join(sd, w + '.luabnd.dcx.sdat'), data)
        written.append(os.path.join(sd, w + '.luabnd.dcx.sdat'))
    with open(old, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(written) + '\n')
    with open(os.path.join(out, SPOILER), 'w', encoding='utf-8', newline='\n') as f:
        f.write('Randomiser spoilers: mode %s, seed %s.\n\n' % (mode, seed) + '\n'.join(lines) + '\n')
    with open(sp, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    log('game_random ready (seed %s); spoilers in game_random/%s' % (seed, SPOILER))
    return out


# ------------------------------------------------------------------------------------------------------- runs

RUN_RE = re.compile(r'[0-9]{1,4}')   # a run is a number, 1..9999: nothing else ever becomes part of a path


def run_number(text):
    """'7' -> 7; None for anything that is not a run number."""
    text = (text or '').strip()
    return int(text) if RUN_RE.fullmatch(text) and int(text) > 0 else None


def write_text(path, text):
    """Whole or not at all: an interrupted write leaves the old file."""
    with open(path + '.tmp', 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    os.replace(path + '.tmp', path)


def free_run(runs):
    n = 1
    while os.path.lexists(os.path.join(runs, str(n))):
        n += 1
    return n


def move_save(src, dst):
    """src -> dst by renaming. A relative link (saves kept elsewhere) would point somewhere else from the run's folder:
    dst gets a link of its own to the same place, and the old one is renamed to <name>.link."""
    if os.path.islink(src) and not os.path.isabs(os.readlink(src)):
        real = os.path.realpath(src)
        if not os.path.lexists(dst):
            try:
                target = os.path.relpath(real, os.path.realpath(os.path.dirname(dst)))
            except ValueError:               # another drive
                target = real
            os.symlink(target, dst, target_is_directory=not os.path.isfile(real))
        if os.path.realpath(dst) == real:
            os.rename(src, src + '.link')
    elif not os.path.lexists(dst):
        os.rename(src, dst)


def migrate(state):
    """random/seed.txt and random/gamedata (one world for every character) become a run: run 1, or the first free
    number. Renames only, through random/runs/moving, so nothing is ever copied, overwritten or deleted, and a move
    cut short is finished the next time."""
    runs = os.path.join(state, 'runs')
    stage = os.path.join(runs, 'moving')
    old_seed, old_save = os.path.join(state, 'seed.txt'), os.path.join(state, 'gamedata')
    while True:
        if not os.path.isdir(stage):
            # an empty gamedata with no seed is no playthrough (a build that failed): left where it is
            if not (os.path.isfile(old_seed) or (os.path.isdir(old_save) and os.listdir(old_save))):
                return
            os.makedirs(stage)
        for src, name in ((old_save, 'gamedata'), (old_seed, 'seed.txt')):
            if os.path.lexists(src):
                move_save(src, os.path.join(stage, name))
        n = free_run(runs)
        os.rename(stage, os.path.join(runs, str(n)))
        write_text(os.path.join(state, 'last.txt'), '%d\n' % n)
        log('the saves and seed in random/ are now run %d (random/runs/%d)' % (n, n))


def pick_run(state, want):
    """The run to play: the one asked for, else the last played, else 1 (or, run 1 being gone, the lowest there is).
    The launchers' scan_runs picks the same."""
    if (want or '').strip():
        n = run_number(want)
        if n is None:
            sys.exit('DES_RANDOM_RUN / --run must be a run number (1 to 9999)')
        return n
    p = os.path.join(state, 'last.txt')
    last = run_number(rd(p).decode('utf-8', 'replace')) if os.path.isfile(p) else None
    try:
        names = os.listdir(os.path.join(state, 'runs'))
    except OSError:
        names = []
    runs = {int(x) for x in names if run_number(x) and str(int(x)) == x
            and os.path.isdir(os.path.join(state, 'runs', x))}
    return last if last in runs else 1 if 1 in runs or not runs else min(runs)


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
    write_text(p, seed + '\n')
    return seed


def item_catalog(game, gamedata):
    """The mod menu (DES_MODMENU=1) reads its item list from the saves' root, which here is the run's: made there
    from game/ as the setup makes the usual one (tools/make_item_catalog.py), when missing or older than that tool.
    Never fails the launch: without it the menu's Items page only says the list is missing."""
    tool = os.path.join(HERE, 'make_item_catalog.py')
    tsv = os.path.join(gamedata, 'modmenu', 'items.tsv')
    try:
        if os.path.isfile(tsv) and os.path.getmtime(tsv) >= os.path.getmtime(tool):
            return
        import make_item_catalog
        make_item_catalog.main(['--game', game, '--gamedata', gamedata, '--quiet'])
    except Exception as e:
        log('no item list for the mod menu (%s)' % e)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--mode', default=os.environ.get('DES_RANDOM') or 'items', choices=MODES)
    ap.add_argument('--seed', default=os.environ.get('DES_RANDOM_SEED') or None,
                    help='any text; "new" for a fresh one; default: the run\'s own (random/runs/<n>/seed.txt)')
    ap.add_argument('--run', default=os.environ.get('DES_RANDOM_RUN') or None,
                    help='which run (world + saves), a number; default: the last played, else 1')
    ap.add_argument('--hp', default=os.environ.get('DES_RANDOM_HP') or 'match', choices=('match', 'own'),
                    help='enemies: match = a new enemy has the HP of the one it replaced (default); own = its own')
    ap.add_argument('--check', action='store_true', help='print the plan, build nothing')
    ap.add_argument('--game', default=os.path.join(ROOT, 'game'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'game_random'))
    ap.add_argument('--state', default=os.path.join(ROOT, 'random'), help='where the runs live')
    a = ap.parse_args()
    if not os.path.isdir(os.path.join(a.game, USR)):
        sys.exit('no game/ yet -- run the setup first')
    if os.path.realpath(a.out) == os.path.realpath(a.game):
        sys.exit('--out must not be the game folder')
    if a.check:
        build(a.game, a.out, a.mode, a.seed or 'check', hp_match=a.hp == 'match', check=True)
        return
    try:
        migrate(a.state)
    except OSError as e:
        sys.exit('could not move the old randomiser saves into a run (%s). Close the game and anything using '
                 'the random folder, then try again. Nothing was deleted.' % e)
    n = pick_run(a.state, a.run)
    run = os.path.join(a.state, 'runs', str(n))
    try:
        os.makedirs(os.path.join(run, 'gamedata'), exist_ok=True)
    except OSError as e:
        sys.exit('no save folder for run %d (%s). If it is a link, make sure the folder it points to is there.' % (n, e))
    seed = read_seed(run, a.seed)
    log('randomiser run %d' % n)
    build(a.game, a.out, a.mode, seed, hp_match=a.hp == 'match')
    write_text(os.path.join(run, 'settings.txt'), 'mode=%s\nhp=%s\n' % (a.mode, a.hp))
    write_text(os.path.join(a.state, 'last.txt'), '%d\n' % n)
    if os.environ.get('DES_MODMENU') == '1':
        item_catalog(a.game, os.path.join(run, 'gamedata'))


if __name__ == '__main__':
    main()
