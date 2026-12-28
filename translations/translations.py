"""The game's language, for the launchers' "Language" setting.

  python translations/translations.py list  [--game DIR]          the choices for this disc, as JSON
  python translations/translations.py apply <id> [--game DIR]     make the game folder match a choice

Three kinds of choice:
  - "original": the disc's own language (English; Japanese on the Japanese disc).
  - "official": the European disc's other languages (French, German, Spanish, Italian). They are on the disc already:
    the launcher only sets the environment the entry gives (PS3_LANG), nothing is installed.
  - "translation": a custom translation in translations/<folder>/ (its translation.json says which discs it is for and
    which script installs it). It takes the place of the disc's original text (gamefiles.py says which files).
    Installing builds its files from the player's own game files and keeps the originals; removing puts them back.
    Only one translation is installed at a time.

`apply` prints one line per step and ends with "OK <id>" (exit 0), or prints the reason on stderr (exit 1).
`list` prints {"disc": "US" | "EU" | "ASIA" | "JAPAN" | null, "installed": <id> | null, "choices": [...]}, each choice
{"id", "label", "kind", "env": {...}, "available": bool, "note": str}. The launcher shows the labels, keeps the id,
sets "env" when it starts the game, and calls `apply <id>` before starting when the id is a translation that is not
installed yet, or when a translation is installed and the choice is now something else. "installed" is "<id>-old" for a
translation built by an older version of its folder: no choice has that id, so the launcher applies it again.

New translation: a folder translations/<name>/ with translation.json:
  {"id": "ar", "name": "Arabic", "native": "العربية", "discs": ["US", "EU", "ASIA", "JAPAN"],
   "installer": "install_arabic.py", "backup": "arabic_backup", "needs": "a note for the launcher (optional)",
   "text": "ar_text.json", "to_game": "apply_ar.to_game", "adds_glyphs": "make_ar_font.ALL_ADDED"}
"discs": the releases it can be installed on. The last three are for check_translation.py, which checks a translation's
text (see its own help); a text file without "to_game" / "adds_glyphs" is taken as it is, with the disc's own letters.
The installer takes --game <folder> and --uninstall, and keeps the originals in <folder>/<backup>. With a line
"source <gamefiles.source_hash of its folder>" in <backup>/INSTALLED.txt it is built again when the folder changes;
without INSTALLED.txt it stays as it is.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, 'setup'))
sys.path.insert(0, HERE)
import gamefiles  # noqa: E402

OFFICIAL_EU = [('fr', 'Français (French)'), ('de', 'Deutsch (German)'), ('es', 'Español (Spanish)'),
               ('it', 'Italiano (Italian)')]
OFFICIAL_ASIA = [('ko', '한국어 (Korean)'), ('zh-t', '繁體中文 (Traditional Chinese)')]


def disc_of(game):
    try:
        import region
        r = region.detect(game)
        return region.REGIONS[r].get('update_of', r) if r else None   # the 1.04 update: still that disc's texts
    except Exception:
        return None


def translations():
    out = []
    for name in sorted(os.listdir(HERE)):
        p = os.path.join(HERE, name, 'translation.json')
        if os.path.isfile(p):
            with open(p, encoding='utf-8') as f:
                t = json.load(f)
            t['folder'] = os.path.join(HERE, name)
            out.append(t)
    return out


def discs_of(t):
    """The releases a translation.json names: "discs", or the single "disc" of the older format."""
    return list(t['discs']) if t.get('discs') else [t['disc']] if t.get('disc') else []


def installed(game):
    for t in translations():
        if os.path.isdir(os.path.join(game, t.get('backup', t['id'] + '_backup'))):
            return t
    return None


def up_to_date(t, game):
    """False when the installed translation was made by another version of its folder."""
    try:
        with open(os.path.join(game, t.get('backup', t['id'] + '_backup'), 'INSTALLED.txt'), encoding='utf-8') as f:
            return 'source ' + gamefiles.source_hash(t['folder']) in f.read().splitlines()
    except OSError:
        return True


def choices(game):
    disc = disc_of(game)
    # Without PS3_LANG the game gets the language of the PC, and the European and Asian discs then show their own
    # French, Korean, ...: English is asked for by name. A translation is in English's place, so it needs the same.
    env = gamefiles.RELEASES[disc]['env'] if disc in gamefiles.RELEASES else {}
    # the original text: English, except on the Japan disc (Japanese only, whatever the system language)
    ch = [{'id': 'en', 'label': '日本語 (Japanese)' if disc == 'JAPAN' else 'English', 'kind': 'original', 'env': dict(env),
           'available': True, 'note': ''}]
    for d, langs, where in (('EU', OFFICIAL_EU, 'European'), ('ASIA', OFFICIAL_ASIA, 'Asian')):
        if disc == d:
            for code, label in langs:
                ch.append({'id': code, 'label': label, 'kind': 'official', 'env': {'PS3_LANG': code},
                           'available': True, 'note': f'On the {where} disc'})
    for t in translations():
        ok = disc is not None and disc in discs_of(t)
        label = f"{t['native']} ({t['name']})" if t.get('native') else t['name']
        note = t.get('needs', '')
        if not ok:
            made = [gamefiles.RELEASES[d]['name'] for d in discs_of(t) if d in gamefiles.RELEASES]
            note = ('The game files are not set up yet' if disc is None else
                    f"Not made for the {gamefiles.RELEASES[disc]['name']} disc (only: {', '.join(made) or 'none'})")
        ch.append({'id': t['id'], 'label': label, 'kind': 'translation', 'env': dict(env), 'available': ok, 'note': note})
    return disc, ch


def remove(game):
    """Take the installed translation out (the original files go back). Its name, or None when there was none."""
    t = installed(game)
    if t is None:
        return None
    if run_installer(t, game, True):
        sys.exit(f"Could not remove {t['name']}.")
    return t['name']


def run_installer(t, game, uninstall):
    cmd = [sys.executable, os.path.join(t['folder'], t['installer']), '--game', game] + (['--uninstall'] if uninstall else [])
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8',
                          errors='replace', bufsize=1) as p:
        for line in p.stdout:
            print(line.rstrip(), flush=True)
    return p.returncode


def apply(choice, game):
    disc, ch = choices(game)
    c = next((x for x in ch if x['id'] == choice), None)
    if c is None:
        sys.exit(f'No language "{choice}" for this game folder.')
    if not c['available']:
        sys.exit(f"{c['label']}: {c['note']}.")
    cur = installed(game)
    if cur and cur['id'] == choice and up_to_date(cur, game):
        print(f"{c['label']} is already installed.", flush=True)
        print('OK ' + choice, flush=True)
        return
    if cur and cur['id'] == choice:
        print(f"{cur['name']} has changed since it was installed: building it again.", flush=True)
    elif cur:
        print(f"Removing {cur['name']} (the original files go back)...", flush=True)
        remove(game)
    if c['kind'] == 'translation':
        t = next(x for x in translations() if x['id'] == choice)
        print(f"Installing {t['name']}: building it from your game files (a few minutes, longer with a translated opening movie)...", flush=True)
        if run_installer(t, game, False):
            sys.exit(f"Could not install {t['name']} (the messages above say why).")
    print('OK ' + choice, flush=True)


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')   # labels are not ASCII; launchers read UTF-8
    ap = argparse.ArgumentParser(description='The game language for the launchers.')
    ap.add_argument('action', choices=('list', 'apply'))
    ap.add_argument('choice', nargs='?')
    ap.add_argument('--game', default=os.path.join(ROOT, 'game'))
    a = ap.parse_args()
    game = os.path.abspath(a.game)
    if a.action == 'list':
        disc, ch = choices(game)
        cur = installed(game)
        cur = cur and cur['id'] + ('' if up_to_date(cur, game) else '-old')
        print(json.dumps({'disc': disc, 'installed': cur, 'choices': ch}, ensure_ascii=False))
    else:
        if not a.choice:
            sys.exit('apply needs a language id (see list).')
        apply(a.choice, game)


if __name__ == '__main__':
    main()
