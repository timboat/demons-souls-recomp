"""What the Tk launcher's Saves, Updates and Mods windows do, without Tk (so the unit tests run headless).

Saves: the port's own save folders (<gamedata>/dev_hdd0/home/00000001/savedata/<slot>); backups are the ones
tools/make_mods.py already makes (<gamedata>/mod_backups/<date time>/savedata, newest 10 kept), made here with
make_mods.backup_saves; .zip export / import in the same layout as the Tauri launcher's (<slot>/<file> and a small
demons-souls-saves.json), so a .zip made by one opens in the other. Copying saves from RPCS3 and the saves of the
other game folders (Boss rush, Random, Co-op) are not done here (docs/LINUX_NATIVE.md, "The Tk launcher").

Updates: setup/run.py update --check / --install with --progress jsonl; this reads its "@@DS {json}" lines.
"""
import filecmp
import json
import os
import shutil
import sys
import tempfile
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

TITLE_IDS = ('BLUS30443', 'BLES00932', 'BCAS20071', 'BCJS30022')   # USA, Europe, Asia, Japan
ZIP_MANIFEST = 'demons-souls-saves.json'
MAX_ENTRIES, MAX_FILE, MAX_TOTAL = 16384, 64 << 20, 1 << 30        # as the Tauri launcher's saves.rs


class SaveError(Exception):
    pass


def _make_mods():
    tools = os.path.join(ROOT, 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    import make_mods
    return make_mods


def gamedata(root=ROOT):
    return os.environ.get('PS3_GAMEDATA_ROOT') or os.path.join(root, 'gamedata')


def savedata(root=ROOT):
    return os.path.join(gamedata(root), _make_mods().SAVES_REL)


def backups_dir(root=ROOT):
    return os.path.join(gamedata(root), 'mod_backups')


def valid_slot(name):
    return (len(name) <= 64 and any(len(name) > len(t) and name.startswith(t) for t in TITLE_IDS)
            and all(c.isascii() and (c.isalnum() or c in '_-') for c in name))


def safe_component(n):
    return bool(n) and n not in ('.', '..') and len(n) <= 255 and not any(c in n for c in '/\\\0:')


def _walk(d):
    """[(relative path with /, absolute path)] of the files under d."""
    out = []
    for base, dirs, files in os.walk(d):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(base, f)
            out.append((os.path.relpath(p, d).replace(os.sep, '/'), p))
    return out


def _slot_info(d, name):
    files = _walk(d)
    return dict(name=name, path=d, files=len(files), size=sum(os.path.getsize(p) for _, p in files),
                modified=max([os.path.getmtime(p) for _, p in files] or [0]))


def list_slots(root=ROOT, sd=None):
    sd = sd or savedata(root)
    if not os.path.isdir(sd):
        return []
    return [_slot_info(os.path.join(sd, n), n) for n in sorted(os.listdir(sd))
            if valid_slot(n) and os.path.isdir(os.path.join(sd, n))]


def list_backups(root=ROOT):
    """Newest first: dict(id, path, why, slots, modified)."""
    bd = backups_dir(root)
    if not os.path.isdir(bd):
        return []
    out = []
    for n in os.listdir(bd):
        d = os.path.join(bd, n)
        sv = os.path.join(d, 'savedata')
        if n.startswith('.') or not os.path.isdir(sv):
            continue
        try:
            with open(os.path.join(d, 'WHY.txt'), encoding='utf-8', errors='replace') as f:
                why = f.read().split('\n')[0]
        except OSError:
            why = ''
        slots = sorted(s for s in os.listdir(sv) if valid_slot(s))
        out.append(dict(id=n, path=d, why=why, slots=slots, modified=os.path.getmtime(d)))

    def age(b):   # '<date time>' then '<date time>_2' ... '_10': the suffix is a number
        num = b['id'][20:]
        return (b['id'][:19], int(num) if num.isdigit() else 0)
    return sorted(out, key=age, reverse=True)


def make_backup(root=ROOT, why='Backup made in the launcher'):
    """A copy of the saves in mod_backups (make_mods.backup_saves; the newest 10 stay). -> the new backup's id, or
    None when there are no saves to copy."""
    before = {b['id'] for b in list_backups(root)}
    _make_mods().backup_saves(gamedata(root), why)
    new = [b['id'] for b in list_backups(root) if b['id'] not in before]
    return new[0] if new else None


def _replace_dir(src, dst):
    """dst becomes a copy of src; a failure half-way leaves the old dst."""
    tmp = dst + '.new'
    old = dst + '.old'
    for p in (tmp, old):
        shutil.rmtree(p, ignore_errors=True)
    shutil.copytree(src, tmp)
    if os.path.isdir(dst):
        os.rename(dst, old)
    try:
        os.rename(tmp, dst)
    except OSError:
        if os.path.isdir(old):
            os.rename(old, dst)
        raise
    shutil.rmtree(old, ignore_errors=True)


def restore_backup(root, bid):
    """Puts the backup's slots back (each slot replaced, slots the backup does not have stay); the current saves
    are backed up first. -> (slots restored, the safety backup's id or None)."""
    if not bid or not safe_component(bid) or bid.startswith('.'):
        raise SaveError('not a backup: %r' % bid)
    sv = os.path.join(backups_dir(root), bid, 'savedata')
    if not os.path.isdir(sv):
        raise SaveError('backup %s has no savedata folder' % bid)
    slots = [s for s in sorted(os.listdir(sv)) if valid_slot(s) and os.path.isdir(os.path.join(sv, s))]
    if not slots:
        raise SaveError('backup %s has no Demon\'s Souls saves' % bid)
    # copied aside first: the safety backup below may prune the oldest of the ten, which could be this one. The
    # stage is beside mod_backups, not in it: make_mods.backup_saves prunes every folder in there (a dot-name too).
    os.makedirs(backups_dir(root), exist_ok=True)
    stage = tempfile.mkdtemp(prefix='.restore_', dir=os.path.dirname(backups_dir(root)))
    try:
        for s in slots:
            shutil.copytree(os.path.join(sv, s), os.path.join(stage, s))
        safety = make_backup(root, 'Saves before restoring the backup %s' % bid)
        dst = savedata(root)
        os.makedirs(dst, exist_ok=True)
        for s in slots:
            _replace_dir(os.path.join(stage, s), os.path.join(dst, s))
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    return slots, safety


def export_zip(root, dest, slots=None):
    """The saves (all, or the named ones) as <slot>/<file> plus the manifest. -> how many saves went in."""
    want = [s for s in list_slots(root) if slots is None or s['name'] in slots]
    if not want:
        raise SaveError('no saves to export')
    files = [(s['name'] + '/' + r, p) for s in want for r, p in _walk(s['path'])]
    if len(files) >= MAX_ENTRIES or sum(os.path.getsize(p) for _, p in files) > MAX_TOTAL:
        raise SaveError('too much for one archive')
    tmp = dest + '.part'
    with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, p in files:
            z.write(p, name)
        z.writestr(ZIP_MANIFEST, json.dumps({'game': TITLE_IDS[0], 'created': int(time.time()),
                                             'saves': [s['name'] for s in want]}))
    os.replace(tmp, dest)
    return len(want)


def _text_pfd(data):
    try:
        names = [l.strip() for l in data.decode('utf-8').splitlines() if l.strip()]
    except UnicodeDecodeError:
        return None
    return names if all(safe_component(n) and len(n) < 64 for n in names) else None


def import_zip(root, src):
    """Every Demon's Souls save folder in the .zip (anywhere in it) goes into the port's saves, each replacing the
    one of the same name; what is replaced is backed up first. Refused: a console's save (binary PARAM.PFD) and
    an RPCS3 save (no PARAM.PFD), which this launcher does not convert. -> (slots, backup id or None)."""
    slots = {}
    try:
        z = zipfile.ZipFile(src)
    except (zipfile.BadZipFile, OSError) as e:
        raise SaveError('not a .zip: %s' % e)
    with z:
        infos = [i for i in z.infolist() if not i.is_dir()]
        if len(infos) > MAX_ENTRIES or sum(i.file_size for i in infos) > MAX_TOTAL or \
                any(i.file_size > MAX_FILE for i in infos):
            raise SaveError('this archive is bigger than a save archive can be')
        for i in infos:
            parts = [p for p in i.filename.split('/') if p]
            if '__MACOSX' in parts or not all(safe_component(p) for p in parts):
                continue
            for k, p in enumerate(parts):
                if valid_slot(p):
                    if k + 2 == len(parts):
                        slots.setdefault(p, []).append((parts[k + 1], i))
                    break
        if not slots:
            raise SaveError('no Demon\'s Souls saves in this archive')
        for slot, fl in slots.items():
            pfd = [i for n, i in fl if n == 'PARAM.PFD']
            if not pfd:
                raise SaveError('%s has no PARAM.PFD: it looks like an RPCS3 save, which this launcher does not '
                                'convert (the Tauri launcher does)' % slot)
            if _text_pfd(z.read(pfd[0])) is None:
                raise SaveError('%s: its PARAM.PFD is a console\'s, so it is encrypted; decrypt it with a PS3 save '
                                'tool first' % slot)
        backup = make_backup(root, 'Saves before importing %s' % os.path.basename(src)) \
            if any(os.path.isdir(os.path.join(savedata(root), s)) for s in slots) else None
        dst = savedata(root)
        os.makedirs(dst, exist_ok=True)
        stage = os.path.join(dst, '.import')
        shutil.rmtree(stage, ignore_errors=True)
        try:
            for slot, fl in slots.items():
                d = os.path.join(stage, slot)
                os.makedirs(d)
                for n, i in fl:
                    with open(os.path.join(d, n), 'wb') as f:
                        f.write(z.read(i))
            for slot in slots:
                _replace_dir(os.path.join(stage, slot), os.path.join(dst, slot))
        finally:
            shutil.rmtree(stage, ignore_errors=True)
    return sorted(slots), backup


# --- updates ---------------------------------------------------------------------------------------------------
def run_py(root=ROOT):
    return os.path.join(root, 'setup', 'run.py')


def update_argv(op, root=ROOT):
    """setup/run.py update --check | --install, with the progress protocol on stdout."""
    return [sys.executable or 'python3', run_py(root), 'update', '--' + op, '--progress', 'jsonl']


def parse_event(line):
    """One '@@DS {json}' line -> its dict, or None for log text."""
    if not line.startswith('@@DS '):
        return None
    try:
        e = json.loads(line[5:])
    except ValueError:
        return None
    return e if isinstance(e, dict) else None


def update_summary(lines):
    """The update / error events of a --check run -> (dict(current, latest, available, notes, kind, dirty), error text)."""
    info, err = None, None
    for l in lines:
        e = parse_event(l)
        if not e:
            continue
        if e.get('ev') == 'update':
            info = dict(current=e.get('current') or '?', latest=e.get('latest') or '?',
                        available=bool(e.get('available')), notes=e.get('notes') or '', kind=e.get('kind'),
                        dirty=bool(e.get('dirty')), behind=e.get('behind'))
        elif e.get('ev') == 'error':
            err = e.get('text') or e.get('code') or 'error'
    return info, err


def pending_marker(root=ROOT):
    return os.path.join(root, 'port', '.update_pending')


def mark_update(root=ROOT):
    """An update starts: until linux/native/build.sh has built it (it removes this file) the program is the old one.
    True when this call made the mark, False when an earlier update left it."""
    p = pending_marker(root)
    if os.path.isfile(p):
        return False
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w') as f:
        f.write('update started, not built yet\n')
    return True


def unmark_update(root=ROOT):
    try:
        os.remove(pending_marker(root))
    except OSError:
        pass


def update_pending(root=ROOT):
    """The program is older than the port's files: an update was not built to its end, or a patch differs from the copy
    build.sh keeps of what it built (port/build_linux/built/; a build from before that has none and says nothing)."""
    if os.path.isfile(pending_marker(root)):
        return True
    built = os.path.join(root, 'port', 'build_linux', 'built')
    try:
        for name in os.listdir(built):
            now = os.path.join(root, 'patches', name)
            if os.path.isfile(now) and not filecmp.cmp(os.path.join(built, name), now, shallow=False):
                return True
    except OSError:
        pass
    return False


def check_update(root=ROOT, timeout=90):
    import subprocess
    try:
        r = subprocess.run(update_argv('check', root), cwd=root, capture_output=True, text=True, encoding='utf-8',
                           errors='replace', timeout=timeout, stdin=subprocess.DEVNULL)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, 'the update check did not run (%s)' % e
    info, err = update_summary(r.stdout.splitlines())
    if info is None and not err:
        err = ('the update check said nothing' + (': ' + r.stderr.strip().splitlines()[-1] if r.stderr.strip() else ''))
    return info, err


# --- mods --------------------------------------------------------------------------------------------------------
def list_mods(root=ROOT):
    """The mod archives in mods/ (what tools/make_mods.py builds from): dict(name, size)."""
    md = os.path.join(root, 'mods')
    return [dict(name=n, size=os.path.getsize(os.path.join(md, n))) for n in _make_mods().mod_archives(md)]
