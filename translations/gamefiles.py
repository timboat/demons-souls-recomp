"""Where each Demon's Souls release keeps the text and the fonts it shows for English, for the translation installers.

A translation replaces the text the game shows when the language is English (Japanese on the Japan disc, which has
nothing else). That folder is not the same on every disc:

  release   text               fonts               the game picks it
  US        MSG/NA_ENGLISH     FONT/NA_ENGLISH     always
  EU        MSG/UK_ENGLISH     FONT/EU             for any console language but French, German, Spanish and Italian
  ASIA      MSG/ASIA_ENGLISH   FONT/ASIA_ENGLISH   for any console language but Korean and Chinese
  JAPAN     MSG                FONT                always

The European disc also has MSG/NA_ENGLISH and FONT/NA_ENGLISH (and the Asian folders), but its executable never opens
them. Read from the executables of the USA and European discs and of update 1.04 of the Asian and Japanese ones; the
file lists of all four discs agree (docs/NOTES.md fix 341). The string ids are the same on every release.
"""
import hashlib
import os

# msg, font: folders under MSG/ and FONT/ ('' = the files in MSG/ and FONT/ themselves). env: what the launcher sets
# so that the game shows this text whatever the language of the PC is. font_from: the font folder to draw new letters
# into, when it is not the one the game opens: FONT/EU's pages are full of accented letters, and the same disc's
# FONT/NA_ENGLISH (the USA font) has the same pages with room for them.
RELEASES = {
    'US': {'name': 'USA', 'msg': 'NA_ENGLISH', 'font': 'NA_ENGLISH', 'env': {}},
    'EU': {'name': 'European', 'msg': 'UK_ENGLISH', 'font': 'EU', 'font_from': 'NA_ENGLISH',
           'env': {'PS3_LANG': 'en'}},
    'ASIA': {'name': 'Asian', 'msg': 'ASIA_ENGLISH', 'font': 'ASIA_ENGLISH', 'env': {'PS3_LANG': 'en'}},
    'JAPAN': {'name': 'Japanese', 'msg': '', 'font': '', 'env': {}},
}


def source_hash(folder):
    """A hash of a translation folder's own files. The installer notes it in <backup>/INSTALLED.txt ("source <hash>"), so
    that an update of the translation is seen (translations.py: up_to_date)."""
    h = hashlib.sha256()
    for d, dirs, files in os.walk(folder):
        dirs[:] = sorted(x for x in dirs if x != '__pycache__')
        for f in sorted(files):
            with open(os.path.join(d, f), 'rb') as fh:
                h.update(os.path.relpath(os.path.join(d, f), folder).replace(os.sep, '/').encode() + b'\0')
                h.update(hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).digest())   # a git and a ZIP copy differ in line ends
    return h.hexdigest()[:32]


def has(path):
    """The file itself or its compressed copy (.dcx)."""
    return os.path.isfile(path) or os.path.isfile(path + '.dcx')


def release_of(usrdir):
    """The release whose files are in this PS3_GAME/USRDIR ('US' / 'EU' / 'ASIA' / 'JAPAN'), told by its text
    folders, or None. EU first: that disc has every other release's folders too."""
    for r in ('EU', 'US', 'ASIA', 'JAPAN'):
        if has(os.path.join(usrdir, 'MSG', RELEASES[r]['msg'], 'menu.msgbnd')):
            return r
    return None


def msg_dir(release):
    return os.path.join('MSG', RELEASES[release]['msg']) if RELEASES[release]['msg'] else 'MSG'


def font_dir(release):
    return os.path.join('FONT', RELEASES[release]['font']) if RELEASES[release]['font'] else 'FONT'


def font_from(release):
    r = RELEASES[release]
    return os.path.join('FONT', r['font_from']) if 'font_from' in r else font_dir(release)


def load(path):
    """A game file's contents: its .dcx when there is one (the game opens that one, and update 1.04 replaces only
    that one), else the file itself. Needs tools/ on sys.path."""
    if os.path.isfile(path + '.dcx'):
        import souls_formats as sf
        with open(path + '.dcx', 'rb') as f:
            return sf.dcx_decompress(f.read())[0]
    with open(path, 'rb') as f:
        return f.read()
