"""Builds the mod menu's item list from the player's own game files: <gamedata>/modmenu/items.tsv.

The menu's Items page (opt-in, DES_MODMENU=1) shows every item of the game with its English name and gives it
to the player with the game's own AddInventoryItem. The list is NEVER shipped: this tool reads the game's
parameter tables and message files on the player's PC, at setup / update time, and writes the list next to
the player's saves. Nothing of the game is copied into the repo or anywhere outside <gamedata>/modmenu/.

  make_item_catalog.py [--game DIR] [--gamedata DIR] [--region US|EU|ASIA|JAPAN] [--quiet] [--stdout]

  --game      the unpacked disc folder (the one holding PS3_GAME/); default <repo>/game
  --gamedata  the port's save/data root; default $PS3_GAMEDATA_ROOT, else <repo>/gamedata
              (the menu reads <gamedata>/modmenu/items.tsv, the same root as its save backups)
  --region    force the region tag of the header; default: read from PARAM.SFO's TITLE_ID
  --stdout    print the table instead of writing the file (nothing is written; for tests)
  exit code   0 written, 1 no game files here, 2 files found but not readable (one line on stderr says why)

File format (UTF-8, LF, deterministic: no time stamp, rows sorted by category in the order below, then id):

  DES_MODMENU_ITEMS 1 <region>
  <category><TAB><id><TAB><maxStack><TAB><name>
  ...

  category   weapon | shield | armor | goods | spell | ring | material | key
               weapon    EquipParamWeapon rows that are not shields (arrows and bolts too)
               shield    EquipParamWeapon rows with weaponCategory 12
               armor     EquipParamProtector rows (head, body, arms, legs)
               goods     EquipParamGoods consumables (goodsType 0)
               spell     Magic.param rows that have a name; NOT given by AddInventoryItem (see below)
               ring      EquipParamAccessory rows (rings and charms)
               material  EquipParamGoods upgrade materials (goodsType 2) and Demon's Souls (goodsType 3)
               key       EquipParamGoods key / event items (goodsType 1)
  id         decimal, the param row id: the same number the game's event scripts pass to
             proxy:AddInventoryItem(id, type, quantity); the item TYPE is not part of the id, it follows from
             the category (type constants, SCRIPT/event_define.lua): weapon, shield -> TYPE_WEAPON 0x00000000;
             armor -> TYPE_PROTECTOR 0x10000000; ring -> TYPE_ACCESSORY 0x20000000;
             goods, material, key -> TYPE_GOODS 0x40000000. A spell's id is a Magic.param id (1000.. sorcery,
             2000.. miracles): the game grants it with proxy:SetMagicGameDataStateForEvent(id), not with
             AddInventoryItem.
  maxStack   how many the menu offers at most (1..99): 1 for everything that does not stack (weapons, armor,
             shields, rings, spells, keys, Demon's Souls), 99 for stacking goods and materials; arrows and
             bolts: their weapon row's maxBulletNum (clamped to 1..99, 99 when it is 0). The game's own limit per
             item is not in the parameter tables (EquipParamGoods has no such field), so this is the menu's cap.
  name       the item's English name as the game shows it (item.msgbnd's FMG: goods 10, weapons 11, armor 12,
             rings 13, spells 14), control characters and tabs replaced by spaces, never empty.

Rows without a name, with a placeholder name (test / debug / dummy data), with a Japanese name in an English
region (unused rows) or a duplicate (category, id) are
dropped; the counts per category (and what was dropped) go to stdout. Only the standard library is used; the
DCX / BND3 readers are tools/souls_formats.py's.
"""
import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)

FORMAT_VERSION = 1
CATEGORIES = ('weapon', 'shield', 'armor', 'goods', 'spell', 'ring', 'material', 'key')

# BND3 entry ids of the item message bundle (item.msgbnd): one FMG each
FMG_GOODS, FMG_WEAPON, FMG_PROTECTOR, FMG_ACCESSORY, FMG_MAGIC = 10, 11, 12, 13, 14
# BND3 entry ids of the parameter bundle (gameparam*.parambnd): one PARAM each
PRM_WEAPON, PRM_PROTECTOR, PRM_ACCESSORY, PRM_GOODS, PRM_MAGIC = 0, 1, 2, 3, 13

WEAPON_CAT_OFF, WEAPON_CAT_SHIELD, WEAPON_CAT_ARROW, WEAPON_CAT_BOLT = 6, 12, 13, 14   # equipparamweapon.paramdef
WEAPON_BULLET_OFF = 22          # u16 maxBulletNum
GOODS_TYPE_OFF = 2              # u8 goodsType: 0 consumable, 1 key / event item, 2 material, 3 Demon's Soul
STACK_CAP = 99

# English folder of the item / menu message files per release (the disc has one folder per language; the
# files straight in MSG/ are the Japanese ones)
MSG_DIRS = ('NA_ENGLISH', 'ENGLISH', 'EU_ENGLISH', 'EN', 'ENGLISH_UK', 'UK_ENGLISH')
TITLE_REGION = {'BLUS30443': 'US', 'BLES00932': 'EU', 'BCAS20071': 'ASIA', 'BCJS30022': 'JAPAN'}


class CatalogError(Exception):
    """One-line reason a catalogue cannot be made; exit code 2."""


class NoGame(CatalogError):
    """No game files at the given place; exit code 1."""


# ------------------------------------------------------------------------------------------------ readers

def read_file(path):
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError as e:
        raise CatalogError('cannot read %s: %s' % (path, e.strerror or e))


def unpack_container(path):
    """A .dcx (any DCX variant souls_formats knows) or a plain BND3 file -> {entry id: data}."""
    import souls_formats as sf
    raw = read_file(path)
    try:
        if raw[:4] != b'BND3':
            raw = sf.dcx_decompress(raw)[0]
        b = sf.Bnd3(raw)
    except Exception as e:   # truncated / garbage: struct.error, zlib.error, ValueError, IndexError ...
        raise CatalogError('%s is not a readable BND3/DCX archive (%s: %s)' % (path, type(e).__name__, e))
    out = {}
    for e in b.entries:
        if e.get('id') is not None and e['id'] not in out:
            out[e['id']] = e['data']
    return out


def parse_fmg(f):
    """Big-endian FMG (as the game's message files): {id: text}. Offsets are bounds-checked; a bad group or
    string is skipped, not fatal."""
    out = {}
    if len(f) < 0x1C:
        raise CatalogError('FMG too short (%d bytes)' % len(f))
    ng, ns, soff = struct.unpack_from('>III', f, 0xC)
    if ng > 0x10000 or soff + 4 * ns > len(f) or 0x1C + 12 * ng > len(f):
        raise CatalogError('FMG header out of range')
    for g in range(ng):
        fi, a, z = struct.unpack_from('>iii', f, 0x1C + 12 * g)
        if z < a or fi < 0 or fi + (z - a) >= ns or z - a > 0x100000:
            continue
        for k in range(z - a + 1):
            o = struct.unpack_from('>I', f, soff + 4 * (fi + k))[0]
            if o == 0 or o + 2 > len(f):
                continue
            e = o
            while e + 2 <= len(f) and f[e:e + 2] != b'\0\0':
                e += 2
            if e + 2 > len(f):
                continue   # unterminated: truncated file
            try:
                out[a + k] = f[o:e].decode('utf-16-be')
            except UnicodeDecodeError:
                pass
    return out


def parse_param(d):
    """PARAM -> list of (row id, row data offset, row data end). Layout (big-endian, as the game's): u32 at +0 =
    start of the name strings (the end of the row data), row count u16 at +0x0A, row table at +0x30 of
    {id, data offset, name offset}; a row's data runs to the next row's data (by offset) or to the strings."""
    if len(d) < 0x30:
        raise CatalogError('PARAM too short (%d bytes)' % len(d))
    n = struct.unpack_from('>H', d, 0x0A)[0]
    if 0x30 + 12 * n > len(d):
        raise CatalogError('PARAM row table out of range (%d rows in %d bytes)' % (n, len(d)))
    rows = []
    for k in range(n):
        rid, off, _ = struct.unpack_from('>iII', d, 0x30 + 12 * k)
        if off >= len(d):
            raise CatalogError('PARAM row %d data out of range' % rid)
        rows.append((rid, off))
    ends = sorted({o for _, o in rows} | {min(struct.unpack_from('>I', d, 0)[0], len(d))})
    nxt = {a: b for a, b in zip(ends, ends[1:])}
    return [(rid, off, nxt.get(off, len(d))) for rid, off in rows]


def clean_name(s):
    s = re.sub(r'[\x00-\x1f\x7f-\x9f  ﻿]+', ' ', s or '')
    return re.sub(r' {2,}', ' ', s).strip()


# placeholder names of the game's unused / test data (not items a player should be given)
JUNK = re.compile(r'(?i)(^|\W)(debug(ging)?|dummy|test)(\W|$)|^(none|null|-+|\?+|\.+|n/a)$|^[<>%]')


CJK = re.compile('[\u3000-\u9fff\uf900-\ufaff\uff00-\uffef]')


def junk(name):
    return bool(JUNK.search(name))


# ------------------------------------------------------------------------------------------------ locate

def find_usrdir(game):
    for u in (os.path.join(game, 'PS3_GAME', 'USRDIR'), os.path.join(game, 'USRDIR'), game):
        if os.path.isdir(os.path.join(u, 'PARAM')) or os.path.isdir(os.path.join(u, 'MSG')):
            return u
    return None


def region_of(game, forced=None):
    if forced:
        return forced.upper()
    for sfo in (os.path.join(game, 'PS3_GAME', 'PARAM.SFO'), os.path.join(game, 'PARAM.SFO')):
        try:
            with open(sfo, 'rb') as f:
                raw = f.read(1 << 16)
        except OSError:
            continue
        for tid, key in TITLE_REGION.items():
            if tid.encode() in raw:
                return key
    return 'UNKNOWN'


def first_existing(*paths):
    for p in paths:
        if os.path.isfile(p):
            return p
    return None


def locate(usr):
    prm = os.path.join(usr, 'PARAM', 'GAMEPARAM')
    param = first_existing(os.path.join(prm, 'gameparamna.parambnd.dcx'), os.path.join(prm, 'gameparam.parambnd.dcx'),
                           os.path.join(prm, 'gameparamna.parambnd'), os.path.join(prm, 'gameparam.parambnd'))
    msg = os.path.join(usr, 'MSG')
    names = None
    if os.path.isdir(msg):
        subs = {n.upper(): n for n in os.listdir(msg) if os.path.isdir(os.path.join(msg, n))}
        order = [s for s in MSG_DIRS if s in subs] + sorted(s for s in subs if 'ENGLISH' in s and s not in MSG_DIRS)
        for s in order + [None]:
            base = msg if s is None else os.path.join(msg, subs[s])
            names = first_existing(os.path.join(base, 'item.msgbnd.dcx'), os.path.join(base, 'item.msgbnd'))
            if names:
                break
    return param, names


# ------------------------------------------------------------------------------------------------ build

def build(game, region=None):
    """-> (region, rows [(category, id, maxStack, name)], stats dict). Raises CatalogError."""
    usr = find_usrdir(game)
    if not usr:
        raise NoGame('no game files in %s (expected PS3_GAME/USRDIR with PARAM and MSG)' % game)
    param_path, msg_path = locate(usr)
    if not param_path:
        raise CatalogError('PARAM/GAMEPARAM/gameparam*.parambnd(.dcx) not found under %s' % usr)
    if not msg_path:
        raise CatalogError('MSG/<English>/item.msgbnd(.dcx) not found under %s' % usr)
    prm = unpack_container(param_path)
    msg = unpack_container(msg_path)
    for need in (PRM_WEAPON, PRM_PROTECTOR, PRM_ACCESSORY, PRM_GOODS):
        if need not in prm:
            raise CatalogError('%s has no parameter table %d (a different game version?)' % (param_path, need))
    for need in (FMG_GOODS, FMG_WEAPON, FMG_PROTECTOR, FMG_ACCESSORY):
        if need not in msg:
            raise CatalogError('%s has no text table %d (a different game version?)' % (msg_path, need))
    fmg = {k: parse_fmg(msg[k]) for k in (FMG_GOODS, FMG_WEAPON, FMG_PROTECTOR, FMG_ACCESSORY, FMG_MAGIC) if k in msg}
    region = region_of(game, region)
    stats = {'dropped_noname': 0, 'dropped_junk': 0, 'dropped_dup': 0, 'dropped_untranslated': 0}
    rows, seen = [], set()

    def add(cat, rid, stack, text):
        name = clean_name(text)
        if not name:
            stats['dropped_noname'] += 1
        elif junk(name) or rid < 0:
            stats['dropped_junk'] += 1
        elif region != 'JAPAN' and CJK.search(name):   # unused rows the English file still has in Japanese
            stats['dropped_untranslated'] += 1
        elif (cat, rid) in seen:
            stats['dropped_dup'] += 1
        else:
            seen.add((cat, rid))
            rows.append((cat, rid, max(1, min(STACK_CAP, stack)), name))

    def u8(d, o, end):
        return d[o] if o < end else 0

    d = prm[PRM_WEAPON]
    for rid, off, end in parse_param(d):
        c = u8(d, off + WEAPON_CAT_OFF, end)
        stack = 1
        if c in (WEAPON_CAT_ARROW, WEAPON_CAT_BOLT):
            stack = (struct.unpack_from('>H', d, off + WEAPON_BULLET_OFF)[0] if off + WEAPON_BULLET_OFF + 2 <= end else 0) or STACK_CAP
        add('shield' if c == WEAPON_CAT_SHIELD else 'weapon', rid, stack, fmg[FMG_WEAPON].get(rid))
    d = prm[PRM_PROTECTOR]
    for rid, off, end in parse_param(d):
        add('armor', rid, 1, fmg[FMG_PROTECTOR].get(rid))
    d = prm[PRM_ACCESSORY]
    for rid, off, end in parse_param(d):
        add('ring', rid, 1, fmg[FMG_ACCESSORY].get(rid))
    d = prm[PRM_GOODS]
    for rid, off, end in parse_param(d):
        t = u8(d, off + GOODS_TYPE_OFF, end)
        cat, stack = {0: ('goods', STACK_CAP), 1: ('key', 1), 2: ('material', STACK_CAP), 3: ('material', 1)}.get(t, ('goods', STACK_CAP))
        add(cat, rid, stack, fmg[FMG_GOODS].get(rid))
    if PRM_MAGIC in prm and FMG_MAGIC in fmg:
        for rid, off, end in parse_param(prm[PRM_MAGIC]):
            add('spell', rid, 1, fmg[FMG_MAGIC].get(rid))
    # a name that repeats within a category (weapon upgrade levels share one text) gets a suffix so rows can be told apart:
    # " +N" (id % 100, the upgrade level) when that is unique among the repeats, else " (id)"
    groups = {}
    for i, r in enumerate(rows):
        groups.setdefault((r[0], r[3]), []).append(i)
    for (cat, nm), idx in groups.items():
        if len(idx) < 2:
            continue
        lv = [rows[i][1] % 100 for i in idx]
        for i, v in zip(idx, lv):
            c_, rid, st, _ = rows[i]
            rows[i] = (c_, rid, st, '%s +%d' % (nm, v) if len(set(lv)) == len(lv) else '%s (%d)' % (nm, rid))
        stats['renamed_dup_names'] = stats.get('renamed_dup_names', 0) + len(idx)
    order = {c: i for i, c in enumerate(CATEGORIES)}
    rows.sort(key=lambda r: (order[r[0]], r[1]))
    if not rows:
        raise CatalogError('no named items found in %s / %s' % (param_path, msg_path))
    stats['param'] = os.path.relpath(param_path, usr)
    stats['msg'] = os.path.relpath(msg_path, usr)
    return region, rows, stats


def render(region, rows):
    out = ['DES_MODMENU_ITEMS %d %s' % (FORMAT_VERSION, region)]
    out += ['%s\t%d\t%d\t%s' % r for r in rows]
    return '\n'.join(out) + '\n'


def write_catalog(gamedata, text):
    """<gamedata>/modmenu/items.tsv, written through a temp file in the same folder (never anywhere else)."""
    d = os.path.join(gamedata, 'modmenu')
    try:
        os.makedirs(d, exist_ok=True)
        tmp = os.path.join(d, 'items.tsv.tmp')
        with open(tmp, 'wb') as f:
            f.write(text.encode('utf-8'))
        os.replace(tmp, os.path.join(d, 'items.tsv'))
    except OSError as e:
        raise CatalogError('cannot write %s: %s' % (os.path.join(d, 'items.tsv'), e.strerror or e))
    return os.path.join(d, 'items.tsv')


def main(argv=None):
    ap = argparse.ArgumentParser(description='Build the mod menu item list from the game files (see the module doc).')
    ap.add_argument('--game', default=os.path.join(REPO, 'game'))
    ap.add_argument('--gamedata', default=os.environ.get('PS3_GAMEDATA_ROOT') or os.path.join(REPO, 'gamedata'))
    ap.add_argument('--region')
    ap.add_argument('--quiet', action='store_true')
    ap.add_argument('--stdout', action='store_true')
    a = ap.parse_args(argv)

    def say(m):
        if not a.quiet:
            print(m)
    try:
        if not os.path.isdir(a.game):
            print('make_item_catalog: no game folder at %s' % a.game, file=sys.stderr)
            return 1
        region, rows, stats = build(a.game, a.region)
        text = render(region, rows)
        if a.stdout:
            sys.stdout.write(text)
            return 0
        path = write_catalog(a.gamedata, text)
        counts = ', '.join('%s %d' % (c, sum(1 for r in rows if r[0] == c)) for c in CATEGORIES)
        say('item list: %d items (%s) region %s -> %s' % (len(rows), counts, region, path))
        dropped = ', '.join('%s %d' % (k[8:], v) for k, v in stats.items() if k.startswith('dropped_') and v)
        if dropped:
            say('  dropped: ' + dropped)
        return 0
    except NoGame as e:
        print('make_item_catalog: %s' % e, file=sys.stderr)
        return 1
    except CatalogError as e:
        print('make_item_catalog: %s' % e, file=sys.stderr)
        return 2
    except Exception as e:   # never a traceback in the setup log
        print('make_item_catalog: unexpected %s: %s' % (type(e).__name__, e), file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
