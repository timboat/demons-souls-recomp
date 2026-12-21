"""Check the game files against the install record, and replace only the missing or damaged ones from your disc image.

  python setup/repair.py                                   check, then offer to repair (REPAIR.bat)
  python setup/repair.py check  [--full] [--image P]       report only. Exit 0 all good, 1 bad files, 2 cannot check
  python setup/repair.py repair [--full] [--image P] [--key HEX|file.dkey] [--yes]

check compares the sizes. --full also compares the content of every file (a few minutes).
The image is the .iso, Redump .zip or dumped disc folder you installed from. Without --image the recorded one is used.

The record is game/.disc_record.json (every file of the disc: size and sha256), written when the game is extracted. An
install from before it existed gets one from your disc image the first time, after the image has been matched to the
installed files.

What is never touched: files the disc does not have (saves, gamedata, mods, texture packs, your own files), files the
update 1.04 replaced (checked against the update, repaired from its package), and files a translation replaced.
A repaired file is first written to game/.repair_tmp and verified. Only when every one is verified they are moved into
place; the old damaged files are kept in repair_backup/. Run it again after an interruption: it goes on.
"""
import hashlib
import json
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, 'tools'))

import disc_cleanup  # noqa: E402
import region  # noqa: E402

RECORD = '.disc_record.json'
STAGE = '.repair_tmp'          # in game/: same volume as the files it replaces
BACKUPS = 'repair_backup'      # next to game/
USR = 'PS3_GAME/USRDIR/'
WHY = {'missing': 'missing', 'size': 'wrong size', 'content': 'damaged content'}
FETCHED_KEYS = []              # main(): the key file this run downloaded is deleted again, as after a setup


class Refused(Exception):
    """Cannot check or repair. Nothing in the game folder was changed."""


def say(msg=''):
    print(msg, flush=True)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


# --- paths ------------------------------------------------------------------------------------------------------

def safe_rel(rel):
    """A relative '/' path that stays inside the game folder and is not one of the folder's own dot files."""
    if not isinstance(rel, str) or not rel or rel.startswith(('/', '.')):
        return False
    return all(p not in ('', '.', '..') and '\\' not in p and ':' not in p and '\0' not in p for p in rel.split('/'))


def resolve(base, rel):
    """base/rel, each part matched without regard to case against what is on disk (the path, existing or not)."""
    cur = base
    for part in rel.split('/'):
        p = os.path.join(cur, part)
        if not os.path.lexists(p):
            try:
                p = os.path.join(cur, next((n for n in os.listdir(cur) if n.lower() == part.lower()), part))
            except OSError:
                pass
        cur = p
    return cur


def target_path(game, rel):
    if not safe_rel(rel):
        raise Refused(f'unsafe file name in the record or image: {rel!r}')
    p = resolve(game, rel)
    if not disc_cleanup.is_inside(os.path.realpath(os.path.dirname(p)), os.path.realpath(game)):
        raise Refused(f'{rel} leads outside the game folder (a link): nothing was changed')
    return p


# --- what the disc holds ----------------------------------------------------------------------------------------

def folder_files(src):
    """{relative path: full path} of a dumped disc folder, as the setup copies it."""
    out = {}
    for d, dirs, files in os.walk(src):
        if os.path.normcase(d) == os.path.normcase(src):
            dirs[:] = [x for x in dirs if x != 'PS3_UPDATE' and not x.startswith('.')]
            files = [x for x in files if not x.startswith('.')]
        for f in files:
            p = os.path.join(d, f)
            out[os.path.relpath(p, src).replace(os.sep, '/')] = p
    return out


def image_listing(image):
    """{relative path as installed: (size, source)} of an image or folder dump. source: the file of a folder dump,
    or the ISO9660 name in an image."""
    if os.path.isdir(image):
        if not os.path.isdir(os.path.join(image, 'PS3_GAME')):
            raise Refused(f'{image} has no PS3_GAME folder')
        out = {rel: (os.path.getsize(p), p) for rel, p in folder_files(image).items()}
    else:
        import iso_extract
        import udf_rename
        files = iso_extract.listing(image)
        names = udf_rename.disc_paths(image)
        out = {names.get(k, k).lstrip('/'): (v[1], k) for k, v in files.items()}
    bad = [r for r in out if not safe_rel(r)]
    if bad:
        raise Refused(f'unsafe file name in the disc image: {bad[0]!r}')
    return out


def image_title(image):
    if os.path.isdir(image):
        sfo = os.path.join(image, 'PS3_GAME', 'PARAM.SFO')
        if not os.path.isfile(sfo):
            return None
        with open(sfo, 'rb') as f:
            return region.sfo_title_id(f.read())
    import iso_extract
    return iso_extract.title_id(image)


def image_files(image, listing, key):
    """{relative path: [size, sha256]} of everything on the disc: reads all of it, writes nothing."""
    if os.path.isdir(image):
        return {rel: [size, sha256(src)] for rel, (size, src) in listing.items()}
    import iso_extract
    r = iso_extract.extract(image, None, ['--all'], key, hash_stream=True)
    return {rel: [size, r['file_sha256'].get(src)] for rel, (size, src) in listing.items()}


# --- the record -------------------------------------------------------------------------------------------------

def record_path(root):
    return os.path.join(root, 'game', RECORD)


def load_record(root):
    try:
        with open(record_path(root), encoding='utf-8') as f:
            r = json.load(f)
        files = r['files']
        if r.get('schema') == 1 and files and all(safe_rel(k) for k in files):
            return r
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        pass
    return None


def write_record(root, title_id, files):
    p = record_path(root)
    with open(p + '.tmp', 'w', encoding='utf-8') as f:
        json.dump({'schema': 1, 'title_id': title_id, 'files': files}, f, indent=0, sort_keys=True)
    os.replace(p + '.tmp', p)


def drop_record(root):
    try:
        os.remove(record_path(root))
    except OSError:
        pass


def has_record(root):
    return load_record(root) is not None or disc_cleanup.load_manifest(root) is not None


def record_install(root, image, title_id, stream):
    """The game step, just after the extraction. stream: what iso_extract.extract returned (None: a folder dump).
    A failure is only a warning: the record can be made again from the disc image."""
    try:
        listing = image_listing(image)
        if stream is None:
            say('  recording the game files for later checks...')
            files = {rel: [size, sha256(src)] for rel, (size, src) in listing.items()}
        else:
            hashes = stream.get('file_sha256') or {}
            files = {rel: [size, hashes.get(src)] for rel, (size, src) in listing.items()}
        write_record(root, title_id, files)
    except (Exception, SystemExit) as e:   # noqa: BLE001
        say(f'  (could not record the game files for later checks: {e})')


def installed_title(root):
    rec = load_record(root)
    if rec and rec.get('title_id'):
        return rec['title_id']
    m = disc_cleanup.load_manifest(root)
    if m and m.get('title_id'):
        return m['title_id']
    try:
        with open(os.path.join(root, 'game', 'PS3_GAME', 'PARAM.SFO'), 'rb') as f:
            return region.sfo_title_id(f.read())
    except Exception:   # noqa: BLE001 -- damaged or gone
        return None


# --- what the setup changed after the extraction ----------------------------------------------------------------

def update_marker(game):
    import ps3_update
    return ps3_update.installed(game)


def backup_tree(folder, prefix=''):
    """Lower-case relative paths of the files under a folder of originals."""
    out = set()
    for d, _, files in os.walk(folder):
        for f in files:
            if f != 'INSTALLED.txt':
                out.add((prefix + os.path.relpath(os.path.join(d, f), folder).replace(os.sep, '/')).lower())
    return out


def translated(game):
    """Files a translation replaced (translations/translations.py keeps the originals in game/<name>_backup)."""
    out = set()
    try:
        for n in os.listdir(game):
            if n.endswith('_backup'):
                out |= backup_tree(os.path.join(game, n), USR)
    except OSError:
        pass
    return out


def update_contents(pkg_path, keys_path, title, files):
    """{relative path: bytes} of what update 1.04 puts over the disc files (tools/ps3_update.py install)."""
    import ps3_update
    try:
        pkg, keys = ps3_update.open_update(pkg_path, title, keys_path)
        known = {k.lower(): k for k in files}
        dirs = {k.lower().rsplit('/', 1)[0] for k in files if '/' in k}
        out = {}
        for name, off, size, kind in pkg.items():
            if kind == 4 or not name.startswith('USRDIR/'):
                continue
            rel = 'PS3_GAME/' + name
            if not safe_rel(rel) or rel.lower().rsplit('/', 1)[0] not in dirs:
                continue
            data = pkg.data(off, size)
            out[known.get(rel.lower(), rel)] = data
            plain = known.get(rel.lower()[:-len('.sdat')]) if rel.lower().endswith('.sdat') else None
            if plain:
                out[plain] = ps3_update.sdat_decrypt(data, keys)
        return out
    except ps3_update.UpdateError as e:
        raise Refused(f'the update package cannot be used: {e}')


def expected_files(root, disc, marker, upd):
    """{relative path: (size or None, sha256 or None, source)}: what game/ should hold. source: 'disc', 'update'
    (size None: replaced by the update and not known more exactly) or 'translation' (only checked for being there).
    upd: update_contents() or None."""
    game = os.path.join(root, 'game')
    out = {rel: (v[0], v[1], 'disc') for rel, v in disc.items()}
    low = {k.lower(): k for k in out}
    if marker:
        for k in backup_tree(os.path.join(game, '.disc_files')):
            if k in low:
                out[low[k]] = (None, None, 'update')
        new = dict((marker.get('written') or {}))
        if upd is not None:
            new = {k: [len(v), hashlib.sha256(v).hexdigest()] for k, v in upd.items()}
        for k, v in new.items():
            if safe_rel(k):
                k = low.setdefault(k.lower(), k)
                out[k] = (v[0], v[1], 'update')
    for k in translated(game):
        if k in low:
            out[low[k]] = (None, None, 'translation')
    return out


def compare(game, expected, full):
    """[(relative path, 'missing'|'size'|'content')], number of files present but not checkable."""
    bad, unchecked = [], 0
    for i, rel in enumerate(sorted(expected)):
        size, sha, _ = expected[rel]
        p = resolve(game, rel)
        if not os.path.isfile(p):
            bad.append((rel, 'missing'))
        elif size is None:
            unchecked += 1
        elif os.path.getsize(p) != size:
            bad.append((rel, 'size'))
        elif full:
            if sha is None:
                unchecked += 1
                continue
            if i % 500 == 0:
                say(f'  [{i}/{len(expected)}] comparing content...')
            try:
                if sha256(p) != sha:
                    bad.append((rel, 'content'))
            except OSError:
                bad.append((rel, 'content'))
    return bad, unchecked


def quick_check(root):
    """Sizes only, from the record on this PC (no image, no update package): the bad files, or None without a record."""
    rec = load_record(root)
    if not rec:
        return None
    game = os.path.join(root, 'game')
    return compare(game, expected_files(root, rec['files'], update_marker(game), None), False)[0]


def warn_if_damaged(root):
    try:
        bad = quick_check(root)
    except Exception:   # noqa: BLE001 -- only a warning
        return
    if bad:
        tool = 'REPAIR.bat' if os.name == 'nt' else 'python setup/repair.py'
        say(f'  WARNING: {len(bad)} game files are missing or damaged, e.g. {bad[0][0]}. Run {tool} to repair them.')


# --- the image --------------------------------------------------------------------------------------------------

class Disc:
    """The player's image, opened and matched to the install."""

    def __init__(self, S, root, args, cfg):
        args = dict(args)
        if not args.get('image'):
            m = disc_cleanup.load_manifest(root) or {}
            src = (m.get('source') or {}).get('path')
            args['image'] = next((p for p in (src, cfg.get('image')) if p and os.path.exists(p)), None)
        elif not os.path.exists(args['image']):
            raise Refused(f'the disc image is not there: {args["image"]}')
        self.path = S.get_image(args, {})
        want = installed_title(root)
        try:
            title = image_title(self.path)
            if not region.from_title_id(title):
                raise Refused(f'this is not a supported Demon\'s Souls disc: {title or "not recognised"}')
            if want and title != want:
                raise Refused(f'wrong disc: the image is {title}, the installed game is {want}. Nothing was changed.')
            self.title = title
            S.use_release(title)
            self.key = None
            if not os.path.isdir(self.path):
                import iso_extract
                needs_key, check = iso_extract.probe(self.path)
                self.key = S.disc_key(args, self.path, needs_key, check) if needs_key else None
            self.listing = image_listing(self.path)
        except Refused:
            raise
        except (Exception, SystemExit) as e:   # noqa: BLE001
            if isinstance(e, SystemExit) and not isinstance(e.code, str):
                raise
            raise Refused(f'the disc image cannot be read: {e}')

    def matches(self, files):
        """The image lists the recorded files with the recorded sizes."""
        a = {k.lower(): v[0] for k, v in self.listing.items()}
        b = {k.lower(): v[0] for k, v in files.items()}
        if a != b:
            n = sum(1 for k in set(a) | set(b) if a.get(k) != b.get(k))
            raise Refused(f'this image is not the one the game was installed from ({n} files differ in name or size). '
                          'Nothing was changed.')


def adopt(root, disc):
    """An install from before the record existed: the record is made from the image, if the image is the install's."""
    say('  This install has no record of its files yet. Reading the disc image to make one...')
    game = os.path.join(root, 'game')
    m = disc_cleanup.load_manifest(root)
    sizes = ((m or {}).get('disc') or {}).get('sizes')
    if sizes and sorted(v[0] for v in disc.listing.values()) != sorted(sizes):
        raise Refused('this image is not the one the game was installed from (its files have other sizes). '
                      'Nothing was changed.')
    files = image_files(disc.path, disc.listing, disc.key)
    changed = translated(game)
    if os.path.isdir(os.path.join(game, '.disc_files')):
        changed |= backup_tree(os.path.join(game, '.disc_files'))
    own = {k: v for k, v in files.items() if k.lower() not in changed}
    bad, _ = compare(game, {k: (v[0], v[1], 'disc') for k, v in own.items()}, True)
    content = sum(1 for _, why in bad if why == 'content')
    gone = len(bad) - content
    limit = max(3, len(own) // 20)
    eboot = USR + 'EBOOT.BIN'
    tested = region.REGIONS[region.from_title_id(disc.title)]['eboot_bin_sha256']
    wrong_eboot = not sizes and (eboot, 'content') in bad and files[eboot][1] != tested
    if content > limit or wrong_eboot or (not sizes and gone > max(3, len(own) // 4)):
        raise Refused(f'this image does not match the installed game ({content} files differ in content, {gone} in size '
                      'or are missing). Nothing was changed. If the game folder is beyond repair, delete game/ and run '
                      'the setup again.')
    write_record(root, disc.title, files)
    return load_record(root)


def fetch_keys(S):
    k = S.fetch_update_keys()
    if k:
        FETCHED_KEYS.append(k)
    return k


def find_update(S, root, cfg, args):
    """(package path, key file path) of update 1.04 for the installed game."""
    import ps3_update
    title = installed_title(root)
    S.use_release(title)
    pkg = args.get('update') or cfg.get('update')
    if not pkg or not os.path.isfile(pkg):
        pkg = ps3_update.find(title, S.update_dirs(cfg) + [os.path.join(root, 'updates')])
    if not pkg:
        say('  This game has update 1.04: its package is needed to check and repair the updated files (48 MB).')
        if not args.get('yes') and S.ask('  Download it from Sony\'s update server now? [Y/n] ').lower() == 'n':
            raise Refused(f'put the update .pkg in {os.path.join(root, "updates")} and run the repair again')
        try:
            pkg = ps3_update.download(title, os.path.join(root, 'updates'))
        except ps3_update.UpdateError as e:
            raise Refused(f'the update package could not be downloaded: {e}')
    keys = args.get('update_keys') or fetch_keys(S)
    if not keys:
        raise Refused('the keys for the update package could not be downloaded')
    return pkg, keys


# --- check and repair -------------------------------------------------------------------------------------------

def preflight(root):
    game = os.path.join(root, 'game')
    if not os.path.isfile(os.path.join(game, '.extracted')):
        raise Refused('the game files are not fully extracted yet: run the setup (SETUP.bat)')
    if os.path.isdir(os.path.join(game, '.disc_files')) and not update_marker(game):
        raise Refused('the install of update 1.04 was interrupted: run the setup (SETUP.bat) first, it finishes it')
    return game


def note_elf(root):
    """EBOOT.elf is made from EBOOT.BIN by the setup, it is not on the disc."""
    usr = os.path.join(root, 'game', 'PS3_GAME', 'USRDIR')
    if not any(os.path.isfile(os.path.join(usr, n)) for n in ('EBOOT.elf', 'EBOOT.ELF')):
        say('  EBOOT.elf is missing: run the setup (SETUP.bat) to make it again.')


def check(root, args, cfg, full=False):
    """Report. Returns the list of bad files."""
    import setup as S
    game = preflight(root)
    rec, disc = load_record(root), None
    if rec is None:
        if args.get('image'):
            disc = Disc(S, root, args, cfg)
            rec, full = adopt(root, disc), True
        else:
            m = disc_cleanup.load_manifest(root)
            snap = ((m or {}).get('final') or {}).get('files')
            if not snap or full:
                raise Refused('this install has no record of the disc\'s files (it was made before this was recorded). '
                              'Give your disc image: --image PATH. It is read once to make the record.')
            say('  No record of the disc\'s files: comparing with the sizes noted when the install finished.')
            exp = {k: (v, None, 'disc') for k, v in snap.items()
                   if safe_rel(k) and not k.lower().endswith('eboot.elf') and k.lower() not in translated(game)}
            return report(root, exp, compare(game, exp, False))
    marker, upd = update_marker(game), None
    if marker and (args.get('update') or not marker.get('written')):
        import ps3_update
        title = installed_title(root)
        pkg = args.get('update') or ps3_update.find(title, S.update_dirs(cfg) + [os.path.join(root, 'updates')])
        keys = pkg and (args.get('update_keys') or fetch_keys(S))
        if pkg and keys:
            upd = update_contents(pkg, keys, title, rec['files'])
    exp = expected_files(root, rec['files'], marker, upd)
    return report(root, exp, compare(game, exp, full))


def report(root, expected, result):
    bad, unchecked = result
    for rel, why in bad[:40]:
        say(f'  {WHY[why]}: {rel}')
    if len(bad) > 40:
        say(f'  ... and {len(bad) - 40} more')
    say(f'  {len(expected)} files checked, {len(bad)} missing or damaged.')
    if unchecked:
        say(f'  {unchecked} files were replaced by an update or translation (or have no hash) and were not compared.')
    note_elf(root)
    return bad


def stage_files(root, bad, expected, disc, upd):
    """Every replacement written to game/.repair_tmp and verified. {relative path: staged file}. Nothing else changes."""
    game = os.path.join(root, 'game')
    stage = os.path.join(game, STAGE)
    if os.path.islink(stage) or (os.path.isdir(stage) and not disc_cleanup.is_inside(os.path.realpath(stage),
                                                                                    os.path.realpath(game))):
        raise Refused(f'{stage} is a link: remove it and run the repair again')
    want, out, todo = {}, {}, {}
    for rel, _ in bad:
        size, sha, source = expected[rel]
        target_path(game, rel)
        out[rel] = os.path.join(stage, *rel.split('/'))
        if source == 'update':
            data = (upd or {}).get(rel)
            if data is None:
                raise Refused(f'{rel} was replaced by update 1.04 but is not in its package: nothing was changed')
            want[rel] = (len(data), hashlib.sha256(data).hexdigest())
            if sha and want[rel][1] != sha:
                raise Refused(f'the update package does not match what was installed ({rel}): nothing was changed')
            os.makedirs(os.path.dirname(out[rel]), exist_ok=True)
            with open(out[rel], 'wb') as f:
                f.write(data)
            continue
        hit = disc.listing.get(rel) or next((v for k, v in disc.listing.items() if k.lower() == rel.lower()), None)
        if hit is None:
            raise Refused(f'{rel} is not in this disc image: nothing was changed')
        if source == 'translation':   # gone: the disc's own file comes back
            size, sha = hit[0], None
        want[rel] = (hit[0] if size is None else size, sha)
        if sha and os.path.isfile(out[rel]) and os.path.getsize(out[rel]) == size and sha256(out[rel]) == sha:
            continue   # staged by an interrupted run
        todo[rel] = hit[1]
    if todo:
        say(f'  reading {len(todo)} files from the disc image...')
        hashes = {}
        if os.path.isdir(disc.path):
            for rel, src in todo.items():
                os.makedirs(os.path.dirname(out[rel]), exist_ok=True)
                shutil.copyfile(src, out[rel])
        else:
            import iso_extract
            raw = os.path.join(stage, '.raw')
            r = iso_extract.extract(disc.path, raw, list(todo.values()), disc.key, hash_stream=True)
            for rel, name in todo.items():
                os.makedirs(os.path.dirname(out[rel]), exist_ok=True)
                os.replace(os.path.join(raw, name.lstrip('/')), out[rel])
                hashes[rel] = r['file_sha256'][name]
        for rel in todo:
            if want[rel][1] is None:
                want[rel] = (want[rel][0], hashes.get(rel))
    for rel, p in out.items():
        size, sha = want[rel]
        if not os.path.isfile(p) or os.path.getsize(p) != size or (sha and sha256(p) != sha):
            if os.path.isfile(p):
                os.remove(p)
            raise Refused(f'{rel} read from the source does not match the record: another disc image, or the source '
                          'itself is damaged. No game file was changed.')
    return out


def linked_copies(root, rel, target):
    """The same file in the game copies made of hard links (game_remaster, game_bossrush, ...)."""
    out = []
    for n in os.listdir(root):
        if n.startswith('game_'):
            p = resolve(os.path.join(root, n), rel)
            try:
                if os.path.isfile(p) and not os.path.islink(p) and os.path.samefile(p, target):
                    out.append(p)
            except OSError:
                pass
    return out


def move_into_place(root, staged):
    game = os.path.join(root, 'game')
    keep = os.path.join(root, BACKUPS, time.strftime('%Y%m%d-%H%M%S'))
    for rel, src in sorted(staged.items()):
        target = target_path(game, rel)
        copies = []
        if os.path.lexists(target):
            copies = linked_copies(root, rel, target)
            old = os.path.join(keep, *rel.split('/'))
            os.makedirs(os.path.dirname(old), exist_ok=True)
            shutil.move(target, old)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        os.replace(src, target)
        for c in copies:
            tmp = c + '.repair_tmp'
            try:
                os.link(target, tmp)
            except OSError:
                shutil.copy2(target, tmp)
            os.replace(tmp, c)
        say(f'  repaired: {rel}')
    for d, _, _ in os.walk(os.path.join(game, STAGE), topdown=False):   # our own folder, now empty
        try:
            os.rmdir(d)
        except OSError:
            pass
    if os.path.isdir(keep):
        say(f'  the damaged files are kept in {keep} (delete it when the game works)')


def repair(root, args, cfg, full=False):
    """Check, then replace the bad files. Returns how many were repaired."""
    import setup as S
    game = preflight(root)
    rec, disc = load_record(root), None
    if rec is None:
        disc = Disc(S, root, args, cfg)
        rec, full = adopt(root, disc), True
    marker, upd = update_marker(game), None
    pkg = None
    # without the recorded list of what the update wrote, only its package says which files are the update's
    if marker and not marker.get('written'):
        pkg, keys = find_update(S, root, cfg, args)
        upd = update_contents(pkg, keys, installed_title(root), rec['files'])
    exp = expected_files(root, rec['files'], marker, upd)
    bad = report(root, exp, compare(game, exp, full))
    if not bad:
        say('  Nothing to repair.')
        return 0
    if not args.get('yes') and S.ask(f'  Replace these {len(bad)} files? [Y/n] ').lower() == 'n':
        raise Refused('nothing was changed')
    if any(exp[rel][2] == 'update' for rel, _ in bad) and upd is None:
        pkg, keys = find_update(S, root, cfg, args)
        upd = update_contents(pkg, keys, installed_title(root), rec['files'])
    if any(exp[rel][2] != 'update' for rel, _ in bad):
        if disc is None:
            disc = Disc(S, root, args, cfg)
        disc.matches(rec['files'])
    staged = stage_files(root, bad, exp, disc, upd)
    move_into_place(root, staged)
    if any(exp[rel][2] == 'translation' for rel, _ in bad):
        say('  A translated file was missing and the disc\'s own was restored: choose the language again.')
    note_elf(root)
    say(f'  Repaired {len(bad)} files.')
    return len(bad)


def repair_from_setup(args, cfg):
    """setup.step_game: the game is extracted but EBOOT.BIN is gone. A refusal stops the setup."""
    import setup as S
    try:
        repair(S.ROOT, dict(args, yes=True), cfg)
    except Refused as e:
        S.fail(f'the game files could not be repaired: {e}', 'image_unreadable')


# --- the command ------------------------------------------------------------------------------------------------

def parse(argv):
    args, mode, full = {}, 'auto', False
    a = list(argv)
    while a:
        x = a.pop(0)
        if x in ('check', 'repair') and mode == 'auto':
            mode = x
        elif x == '--full':
            full = True
        elif x == '--yes':
            args['yes'] = True
        elif x in ('--image', '--key', '--update') and a:
            args[x[2:]] = a.pop(0)
        elif not x.startswith('-') and os.path.exists(x):
            args['image'] = x   # dropped onto REPAIR.bat
        else:
            return None
    if args.get('image'):
        args['image'] = os.path.abspath(args['image'])
    return mode, full, args


def run(root, mode, full, args):
    import setup as S
    cfg = S.load_config()
    if mode == 'check':
        return 1 if check(root, args, cfg, full) else 0
    if mode == 'repair':
        repair(root, args, cfg, full)
        return 0
    # auto: a quick look first, then the content check if the player wants it
    say('Checking the game files (sizes)...')
    bad = quick_check(root)
    if bad == [] and not full:
        say('  All files are there with the right size.')
        full = S.ask('  Also compare the content of every file? It takes a few minutes. [y/N] ').lower() == 'y'
        if not full:
            return 0
    repair(root, args, cfg, full)
    return 0


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    p = parse(argv)
    if p is None:
        say(__doc__)
        return 2
    import runstate
    try:
        runstate.acquire(ROOT, 'repair')
    except runstate.Locked as e:
        say(f'ERROR: {e}')
        return 2
    try:
        if p[0] != 'check' and runstate.game_running(ROOT):
            say('ERROR: the game is running from this folder: close it first')
            return 2
        return run(ROOT, *p)
    except Refused as e:
        say(f'ERROR: {e}')
        return 2
    except OSError as e:
        say(f'ERROR: {e}. Run the repair again: it goes on where it stopped.')
        return 2
    except KeyboardInterrupt:
        say('Stopped. Run the repair again to go on.')
        return 2
    finally:
        if FETCHED_KEYS:
            import cleanup
            cleanup.safe_run(root=ROOT)
        runstate.release(ROOT)


if __name__ == '__main__':
    sys.exit(main())
