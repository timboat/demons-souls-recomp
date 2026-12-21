"""Check a translation folder before it is installed or sent in: structure, placeholders, control codes, glyphs.

  python translations/check_translation.py translations/arabic                 without game files
  python translations/check_translation.py translations/arabic --game game     against a game folder (any disc)

Without --game it checks what the folder alone can show: translation.json, the ids, control characters and tags that
are not closed. With --game it also compares every string with the text it replaces on that disc:
  - placeholders: the <?tags?> (button icons, names and numbers the game fills in) and % codes must be the same ones;
  - ids the disc does not have, and how many of the disc's strings have no translation;
  - # and %% (both mean something to the game) and the number of lines;
  - glyphs: every character must be in both of the disc's fonts, or be one the translation adds, or already be in the
    text it replaces.
The game folder must hold the disc's own text: with a translation installed it is refused. It reads the game files and writes nothing. Messages name strings by "file, group, id" and never print game text.
Exit code: 0 no errors (warnings are possible), 1 errors, 2 it could not check.

The text file (translation.json "text") is {"menu" | "item": {group id: {string id: text}}}. "to_game" names a Python
function of the folder ("module.function") that turns a text into what is stored in the game's files, and
"adds_glyphs" a list of the code points its installer adds to the fonts; both are optional. They are imported, so check
only a folder whose scripts you trust.
"""
import argparse
import importlib
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
for _p in (os.path.join(ROOT, 'tools'), os.path.join(HERE, 'arabic'), HERE):    # arabic: fmg.py and ccm.py
    if _p not in sys.path:
        sys.path.insert(0, _p)
import gamefiles  # noqa: E402

TAG = re.compile(r'<\?[^<>]*\?>')
PERCENT = re.compile(r'(?<!%)%[-+0]*\d*(?:\.\d+)?l?[diuxXfgsc]')      # %d, %02d, %s; not "5% more"
FONTS = ('dsfont24', 'talkfont24')
SHOWN = 20       # messages printed per kind


class Report:
    def __init__(self):
        self.items = []         # (is it an error, kind, where)

    def error(self, kind, where=''):
        self.items.append((True, kind, where))

    def warn(self, kind, where=''):
        self.items.append((False, kind, where))

    @property
    def errors(self):
        return sum(1 for e, _, _ in self.items if e)

    def kinds(self):
        return {k for _, k, _ in self.items}

    def show(self):
        by = {}
        for e, k, w in self.items:
            by.setdefault((not e, k), []).append(w)
        for (warning, kind), where in sorted(by.items()):
            n = f' ({len(where)})' if len(where) > 1 else ''
            print(f"{'WARNING' if warning else 'ERROR'}: {kind}{n}")
            for w in where[:SHOWN]:
                if w:
                    print('    ' + w)
            if len(where) > SHOWN:
                print(f'    ... and {len(where) - SHOWN} more')


def load_json(path):
    """JSON with a repeated key refused (json.load would keep the last one and lose the other)."""
    def pairs(ps):
        d = {}
        for k, v in ps:
            if k in d:
                raise ValueError(f'the key "{k}" is there twice')
            d[k] = v
        return d
    with open(path, encoding='utf-8') as f:
        return json.load(f, object_pairs_hook=pairs)


def attribute(folder, spec):
    """'module.name' of the translation's folder."""
    mod, _, name = spec.rpartition('.')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    return getattr(importlib.import_module(mod), name)


def check_folder(folder, r):
    """(translation.json, {file: {group: {id: text}}}), with what is wrong in them alone added to r."""
    try:
        t = load_json(os.path.join(folder, 'translation.json'))
    except (OSError, ValueError) as e:
        r.error('translation.json cannot be read', str(e))
        return None, None
    if not isinstance(t, dict):
        r.error('translation.json is not an object')
        return None, None
    for k in ('id', 'name', 'installer', 'backup'):
        if not t.get(k) or not isinstance(t[k], str):
            r.error('translation.json: missing entry', k)
    discs = t.get('discs') or ([t['disc']] if t.get('disc') else [])
    if not discs:
        r.error('translation.json: missing entry', 'discs')
    for d in discs:
        if d not in gamefiles.RELEASES:
            r.error('translation.json: unknown disc', f"{d} (known: {', '.join(gamefiles.RELEASES)})")
    if isinstance(t.get('installer'), str) and not os.path.isfile(os.path.join(folder, t['installer'])):
        r.error('the installer named in translation.json is missing', t['installer'])
    if not t.get('text'):
        r.error('translation.json: missing entry', 'text (the file with the strings)')
        return t, None
    try:
        raw = load_json(os.path.join(folder, t['text']))
    except (OSError, ValueError) as e:
        r.error('the text file cannot be read', f"{t['text']}: {e}")
        return t, None
    text = {}
    if not isinstance(raw, dict):
        r.error('the text file is not an object', t['text'])
        return t, None
    for b, groups in raw.items():
        if b not in ('menu', 'item') or not isinstance(groups, dict):
            r.error('the text file: only "menu" and "item" are known, each an object of groups', b)
            continue
        for g, strings in groups.items():
            if not g.isdecimal() or not isinstance(strings, dict):
                r.error('a group is not a number with an object of strings', f'{b}, {g}')
                continue
            for k, v in strings.items():
                where = f'{b}, {g}, {k}'
                if not k.isdecimal() or not isinstance(v, str):
                    r.error('a string is not a number with a text', where)
                    continue
                text.setdefault(b, {}).setdefault(int(g), {})[int(k)] = v
                check_text(v, where, r)
    return t, text


def check_text(v, where, r):
    """What can be wrong with a text by itself."""
    codes = sorted({ord(c) for c in v if (ord(c) < 0x20 and c != '\n') or 0x7F <= ord(c) < 0xA0
                    or 0xD800 <= ord(c) < 0xE000 or ord(c) == 0xFEFF})
    if codes:
        r.error('control characters the game does not use (only a line break is allowed)',
                f"{where}: {', '.join(f'U+{c:04X}' for c in codes)}")
    if any(ord(c) > 0xFFFF for c in v):
        r.error('characters above U+FFFF (the game cannot draw them)', where)
    rest = TAG.sub('', v)
    if '<?' in rest or '?>' in rest:
        r.error('a <?tag?> is not closed or not opened', where)
    if not v.strip():
        r.warn('empty translations (the game shows nothing there)', where)


def game_text(usrdir, release):
    """{file: {group: {id: text}}} of a game folder."""
    import fmg
    import souls_formats as sf
    return {b: {e['id']: fmg.read(e['data']) for e in
                sf.Bnd3(gamefiles.load(os.path.join(usrdir, gamefiles.msg_dir(release), b + '.msgbnd'))).entries}
            for b in ('menu', 'item')}


def game_glyphs(usrdir, release, adds):
    """Code points in both fonts; the fonts an installer draws into when the translation adds letters."""
    from ccm import Ccm
    d = gamefiles.font_from(release) if adds else gamefiles.font_dir(release)
    out = None
    for f in FONTS:
        c = Ccm(gamefiles.load(os.path.join(usrdir, d, f + '.ccm')))
        have = {cp for a, b, _ in c.groups for cp in range(a, b + 1)}
        out = have if out is None else out & have
    return out


def check_against(text, disc, glyphs, r, to_game=None, reference=True):
    """text and disc: {file: {group: {id: text}}}. reference: this disc's text is the one that was translated; on
    another disc a string with other placeholders is only a warning (the installer leaves the disc's own there)."""
    missing = 0
    bad = r.error if reference else r.warn
    for b, groups in text.items():
        for g, strings in groups.items():
            src = disc.get(b, {}).get(g)
            if src is None:
                r.warn('groups this disc does not have', f'{b}, {g}')
                continue
            for k, v in strings.items():
                where = f'{b}, {g}, {k}'
                if k not in src:
                    r.warn('ids this disc does not have (not used there)', where)
                    continue
                o = src[k] or ''
                if sorted(TAG.findall(v)) != sorted(TAG.findall(o)):
                    bad('placeholders (<?tags?>) differ from the text on the disc', where)
                    continue
                a, z = TAG.sub('', v), TAG.sub('', o)
                if sorted(PERCENT.findall(a)) != sorted(PERCENT.findall(z)):
                    bad('% codes differ from the text on the disc', where)
                if a.count('#') != z.count('#') or a.count('%%') != z.count('%%'):
                    r.warn('a different number of # or %% than on the disc', where)
                if v.count('\n') > o.count('\n') and reference:
                    r.warn('more lines than on the disc (check that it fits)', where)
                try:
                    out = to_game(v) if to_game else v
                except Exception as e:
                    r.error('to_game failed', f'{where}: {type(e).__name__}')
                    continue
                if sorted(TAG.findall(out)) != sorted(TAG.findall(v)):
                    r.error('to_game changes the placeholders', where)
                lost = sorted({ord(c) for c in TAG.sub('', out) if c != '\n' and ord(c) not in glyphs and c not in o})
                if lost:
                    r.error('characters the fonts do not have',
                            f"{where}: {', '.join(f'U+{c:04X}' for c in lost)}")
    for b, groups in disc.items():
        for g, strings in groups.items():
            have = text.get(b, {}).get(g, {})
            missing += sum(1 for k, v in strings.items() if v and v.strip() and k not in have)
    return missing


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    ap = argparse.ArgumentParser(description='Check a translation folder.')
    ap.add_argument('folder', help='the folder with translation.json')
    ap.add_argument('--game', help='a game folder to compare with (the one with PS3_GAME)')
    a = ap.parse_args(argv)
    folder = os.path.abspath(a.folder)
    if not os.path.isfile(os.path.join(folder, 'translation.json')):
        print(f'No translation.json in {folder}.')
        return 2
    r = Report()
    t, text = check_folder(folder, r)
    if text is not None:
        print(f"{t.get('name', '?')}: {sum(len(s) for g in text.values() for s in g.values())} strings")
    if text is not None and a.game:
        import translations
        cur = translations.installed(a.game)
        if cur:
            print(f"{cur['name']} is installed in {a.game}, so the disc's own text is not there to compare with. Take it "
                  'out first: translations.py apply en.')
            return 2
        usrdir = os.path.join(os.path.abspath(a.game), 'PS3_GAME', 'USRDIR')
        release = gamefiles.release_of(usrdir)
        if release is None:
            print(f'No game text found in {usrdir}: nothing was compared.')
            return 2
        try:
            to_game = attribute(folder, t['to_game']) if t.get('to_game') else None
            adds = set(attribute(folder, t['adds_glyphs'])) if t.get('adds_glyphs') else set()
            disc = game_text(usrdir, release)
            glyphs = game_glyphs(usrdir, release, adds) | adds
        except Exception as e:
            print(f'Could not read the game files or the translation\'s scripts: {type(e).__name__}: {e}')
            return 2
        discs = t.get('discs') or [t.get('disc')]
        if release not in discs:
            r.warn('translation.json does not list this disc', release)
        missing = check_against(text, disc, glyphs, r, to_game, release == discs[0])
        print(f"Compared with the {gamefiles.RELEASES[release]['name']} disc's text: {missing} of its strings have no "
              f'translation (they stay as they are).')
    elif text is not None:
        print('No --game: placeholders and glyphs were not compared with the game.')
    r.show()
    print(f'{r.errors} errors, {len(r.items) - r.errors} warnings.')
    return 1 if r.errors else 0


if __name__ == '__main__':
    sys.exit(main())
