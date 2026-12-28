"""After the install: prove that nothing needs the disc image any more, then (only if the player says so) move that one
file to the Recycle Bin / trash. Standard library and ctypes only: it runs under the plain portable Python.

The install writes game/.install_manifest.json (the one-line game/.extracted stays as it was: the Mac launcher reads it):

  phase A, at the end of the game step     what was installed from which file (write_phase_a)
  phase B, at the end of the whole install what the finished game/ looks like (write_phase_b)
  verified, from verify()                  every step ran as a no-op with the image forbidden (verify_image_free)

The launcher's finished screen reaches all of this through `run.py image` (docs/LAUNCHER.md); the native Linux
installer runs `verify`, `status` and `trash` itself:

  python setup/disc_cleanup.py verify                           prove that nothing needs the image any more
  python setup/disc_cleanup.py status [--root DIR]                  JSON: may the image be offered, why not, the texts
  python setup/disc_cleanup.py trash --token ID [--root DIR] [--allow-permanent] [--with-key]
                                                                    move exactly the recorded file to the Recycle Bin /
                                                                    trash; JSON result. Exit 0 done, 1 refused / failed,
                                                                    11: the bin cannot take it, --allow-permanent needed

Rules, all in delete_eligible() (a pure function, unit tested; its expected answers are in mac/tests/eligibility_vectors.txt):
the target is exactly the path recorded at install time, never a search result or a config value, and only a regular
.iso / .zip file whose size and modification time are what they were. A folder dump, a link, anything inside the kit,
a drive root, a file in use or mounted, a network or read-only place: never. Keep is the default everywhere.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

SCHEMA = 1
MANIFEST = '.install_manifest.json'
EXIT_NEED_PERMANENT = 11   # `trash`: the Recycle Bin cannot take the file; --allow-permanent after a second confirmation
# Windows' default Recycle Bin size when the volume has no setting of its own: a share of the volume (a GUESS, kept
# conservative: Windows uses 10 %, less on big volumes). Only decides whether the second confirmation is asked.
RECYCLE_DEFAULT_FRACTION = 0.05

REASON_TEXT = {
    'no_manifest': 'This install has no record of the disc image it came from (it was made before this was recorded).',
    'not_verified': 'The installer has not yet proved that the finished game does not need the image.',
    'already_deleted': 'The disc image was already removed.',
    'kind_folder': 'You installed from a folder: the installer never deletes folders. It is safe to remove it yourself '
                   '(it frees no space if it is on the same drive, because the files are linked).',
    'kind_unsupported': 'This kind of source is not deleted by the installer.',
    'ext': 'The recorded file is not a .iso or .zip.',
    'gone': 'The file is not there any more.',
    'not_file': 'The recorded path is not a regular file.',
    'symlink': 'This is a link: delete it yourself.',
    'reparse': 'This is a link or junction: delete it yourself.',
    'size_changed': 'This file changed since the install (its size differs), so it was not deleted.',
    'mtime_changed': 'This file changed since the install (its date differs), so it was not deleted.',
    'identity_changed': 'This is not the file that was installed from (it was replaced), so it was not deleted.',
    'inside_kit': 'This file is inside the game folder (the kit), so it was not deleted.',
    'drive_root': 'This is a drive root, so it was not deleted.',
    'locked': 'It is in use by another program (an ISO mounted as a drive?). Close it or eject the virtual drive first.',
    'mounted': 'It is mounted as a disc. Eject it first.',
    'network': 'It is on a network share: the Recycle Bin cannot be used there. Delete it yourself.',
    'readonly': 'It is on a read-only place: delete it yourself.',
    'zip_other': 'This zip holds other files besides the disc image: the installer will not move the whole archive. '
                 'Delete the image from it yourself if you want the space.',
    'game_changed': 'The installed game files changed since the install, so the check cannot vouch for them: nothing was deleted.',
}
PROTECTED_DIRS = ('game', 'updates', 'deps', 'port', 'hdd0', 'hdd1', 'gamedata', 'mods', 'setup', 'tools')


def utc_now():
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())


# --- the manifest ---------------------------------------------------------------------------------------------

def manifest_path(root):
    return os.path.join(root, 'game', MANIFEST)


def load_manifest(root):
    try:
        with open(manifest_path(root), encoding='utf-8') as f:
            m = json.load(f)
        return m if isinstance(m, dict) and m.get('schema') == SCHEMA else None
    except (OSError, ValueError):
        return None


def save_manifest(root, m):
    p = manifest_path(root)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    tmp = p + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(m, f, indent=1, sort_keys=True)
    os.replace(tmp, p)


def file_id(st):
    """(device, file index) of a stat result; (0, 0) when the system does not say (old Windows Python)."""
    return int(getattr(st, 'st_dev', 0) or 0), int(getattr(st, 'st_ino', 0) or 0)


def source_identity(path, kind):
    """What identifies the installed-from file (not its content: that is stream_sha256 from the extraction)."""
    d = {'kind': kind, 'path': os.path.abspath(path), 'realpath': os.path.realpath(path), 'deleted': None}
    try:
        st = os.stat(path)
    except OSError:
        return d
    d['mtime_ns'] = st.st_mtime_ns
    d['dev'], d['ino'] = file_id(st)
    if os.path.isfile(path):
        d['size'] = st.st_size
    return d


def sidecar_entry(path, role='dkey'):
    try:
        st = os.stat(path)
    except OSError:
        return None
    if not os.path.isfile(path):
        return None
    dev, ino = file_id(st)
    return {'role': role, 'path': os.path.abspath(path), 'realpath': os.path.realpath(path), 'size': st.st_size,
            'mtime_ns': st.st_mtime_ns, 'dev': dev, 'ino': ino}


def tree_sizes(game_dir):
    """Sizes of every regular file under game_dir, except the top-level bookkeeping (dot files and folders:
    .extracted, .install_manifest.json, .update, .disc_files, .no_update)."""
    out = []
    for d, dirs, files in os.walk(game_dir):
        if os.path.normcase(d) == os.path.normcase(game_dir):
            dirs[:] = [x for x in dirs if not x.startswith('.')]
            files = [x for x in files if not x.startswith('.')]
        for f in files:
            try:
                out.append(os.path.getsize(os.path.join(d, f)))
            except OSError:
                out.append(-1)
    return out


def check_extracted(game_dir, expected_sizes):
    """The integrity check before the .extracted marker is written: every file of the disc listing is in the extracted
    tree (the sizes are compared as a multiset: the names differ until udf_rename, so sizes are what can be matched),
    so a truncated or skipped file fails the install here and is never kept by the marker. Files that are in game/ besides
    are ignored. Returns (ok, problem text). Before this, only 'EBOOT.BIN exists' was checked."""
    from collections import Counter
    have = Counter(tree_sizes(game_dir))
    missing = Counter(expected_sizes) - have
    if not missing:
        return True, ''
    n = sum(missing.values())
    return False, (f'{n} of the disc\'s {len(expected_sizes)} files are missing or have the wrong size after the extraction '
                   f'(an interrupted or incomplete extraction; the first missing size is {min(missing)} bytes)')


def write_phase_a(root, *, kind, image, region_key, title_id, expected_sizes, key_path=None, stream=None,
                  zip_info=None):
    """Called by the game step once the tree is complete, just before game/.extracted is written. stream: the dict
    iso_extract.extract returned (sha256 of the bytes read, hashed_bytes) or None."""
    src = source_identity(image, kind)
    if zip_info:
        src['zip_member'], src['zip_member_size'], src['zip_other_members'] = zip_info
    if stream:
        src['stream_sha256'] = stream.get('sha256')
        src['stream_bytes_hashed'] = stream.get('hashed_bytes', 0)
        # the extraction stops after the last file it takes: a partial identity unless it reached the end
        src['stream_complete'] = False
    m = {'schema': SCHEMA, 'written_utc': utc_now(), 'region': region_key, 'title_id': title_id, 'source': src,
         'sidecars': [e for e in (sidecar_entry(key_path),) if e] if key_path else [],
         'disc': {'file_count': len(expected_sizes), 'total_bytes': sum(expected_sizes),
                  'sizes': sorted(expected_sizes)}}   # the disc's listing: the proof compares the finished tree with it
    m['id'] = hashlib.sha256(json.dumps([m['written_utc'], src], sort_keys=True).encode()).hexdigest()[:24]
    save_manifest(root, m)
    return m


def game_snapshot(game_dir):
    """{relative path: size} of the disc tree (see tree_sizes for what is left out)."""
    out = {}
    for d, dirs, files in os.walk(game_dir):
        top = os.path.normcase(d) == os.path.normcase(game_dir)
        if top:
            dirs[:] = [x for x in dirs if not x.startswith('.')]
        for f in files:
            if top and f.startswith('.'):
                continue
            p = os.path.join(d, f)
            try:
                out[os.path.relpath(p, game_dir).replace(os.sep, '/')] = os.path.getsize(p)
            except OSError:
                pass
    return out


def _sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def write_phase_b(root, tested=None, exe=None):
    """At the end of the whole install: the finished game/ (sizes of the disc tree, EBOOT hashes, the update, the
    lift marker, the built program). tested: {'eboot_bin_sha256', 'eboot_elf_sha256'} of the release, to say whether the
    EBOOTs are the tested ones. No manifest (an install from before this existed): nothing is made up, None."""
    m = load_manifest(root)
    if not m:
        return None
    game = os.path.join(root, 'game')
    usr = os.path.join(game, 'PS3_GAME', 'USRDIR')
    fin = {'written_utc': utc_now(), 'files': game_snapshot(game)}
    for key, name in (('eboot_bin_sha256', 'EBOOT.BIN'), ('eboot_elf_sha256', 'EBOOT.elf')):
        for n in (name, name.replace('.elf', '.ELF')):
            p = os.path.join(usr, n)
            if os.path.isfile(p):
                fin[key] = _sha256(p)
                break
        fin[key.replace('sha256', 'tested')] = bool(tested and fin.get(key) and fin[key] == tested.get(key))
    try:
        with open(os.path.join(game, '.update'), encoding='utf-8') as f:
            fin['update'] = json.load(f)
    except (OSError, ValueError):
        fin['update'] = None
    fin['lifted'] = os.path.isfile(os.path.join(root, 'port', '.lifted'))
    if exe and os.path.isfile(exe):
        fin['exe'] = {'path': os.path.abspath(exe), 'size': os.path.getsize(exe)}
    m['final'] = fin
    m.pop('verified', None)   # a new finish: the proof is made again
    save_manifest(root, m)
    return m


def check_final(root):
    """The finished game/ is what phase B recorded: every file there with its size. Returns a list of problems."""
    m = load_manifest(root)
    if not m or 'final' not in m:
        return ['no final snapshot in the manifest']
    now = game_snapshot(os.path.join(root, 'game'))
    snap = m['final']['files']
    probs = [f'missing: {k}' for k in snap if k not in now] + [f'size changed: {k}' for k in snap if k in now and now[k] != snap[k]]
    # against the disc's own listing from phase A, not only against a snapshot taken at the end: a tree that was damaged
    # after the extraction but before the snapshot is caught here. Without an update the listing must be there in full
    # (sizes); an applied update replaces files, so then only the count is compared.
    disc = m.get('disc') or {}
    if disc.get('sizes') and not m['final'].get('update'):
        ok, why = check_extracted(os.path.join(root, 'game'), disc['sizes'])
        if not ok:
            probs.append('the game files no longer match the disc listing: ' + why)
    elif disc.get('file_count') and len(now) < disc['file_count']:
        probs.append(f'only {len(now)} game files, the disc had {disc["file_count"]}')
    exe = m['final'].get('exe')
    if exe and not os.path.isfile(exe.get('path', '')):
        probs.append('the built program is missing')
    return probs[:20] + ([f'... and {len(probs) - 20} more'] if len(probs) > 20 else [])


# --- "nothing needs the image": the later steps as no-ops with the image forbidden --------------------------------

def tree_snapshot(root):
    """relative path -> (size, mtime_ns) over what the steps after the game step own: game/, the lifted code, the
    toolkit's markers, the built program's folder is left out (ninja touches its logs)."""
    out = {}
    for sub in ('game', os.path.join('port', 'recompiled'), os.path.join('port', 'spu'), os.path.join('port', 'game'),
                os.path.join('deps', 'ps3recomp')):
        base = os.path.join(root, sub)
        for d, dirs, files in os.walk(base):
            dirs[:] = [x for x in dirs if x != '.git']
            for f in files:
                p = os.path.join(d, f)
                try:
                    st = os.stat(p)
                except OSError:
                    continue
                out[os.path.relpath(p, root)] = (st.st_size, st.st_mtime_ns)
    for f in (os.path.join('port', '.lifted'),):
        try:
            st = os.stat(os.path.join(root, f))
            out[f] = (st.st_size, st.st_mtime_ns)
        except OSError:
            pass
    return out


def verify_image_free(root, run_steps):
    """run_steps() runs every install step as a no-op and returns [(step, 'skip'|'done'|...)]. It runs with
    DS_IMAGE_FORBIDDEN=1: get_image() and iso_extract.open_image() raise, so a step that tries to read the image fails
    instead of succeeding. Requires every step to skip and the trees to be unchanged. Returns {'ok', 'problems', 'steps'}
    and records the result in the manifest."""
    problems = []
    before = tree_snapshot(root)
    old = os.environ.get('DS_IMAGE_FORBIDDEN')
    os.environ['DS_IMAGE_FORBIDDEN'] = '1'
    steps = []
    try:
        steps = list(run_steps())
    except SystemExit as e:
        problems.append(f'a step stopped (exit {e.code}) with the image forbidden')
    except Exception as e:   # noqa: BLE001 -- a step that touched the image raises; any failure is "not proven"
        problems.append(f'a step failed with the image forbidden: {type(e).__name__}: {e}')
    finally:
        if old is None:
            os.environ.pop('DS_IMAGE_FORBIDDEN', None)
        else:
            os.environ['DS_IMAGE_FORBIDDEN'] = old
    problems += [f'step {s} reported {r!r}, not skip' for s, r in steps if r != 'skip']
    after = tree_snapshot(root)
    changed = sorted(k for k in set(before) | set(after) if before.get(k) != after.get(k))
    if changed:
        problems.append(f'{len(changed)} file(s) changed during the dry run, e.g. {changed[0]}')
    problems += check_final(root)
    res = {'ok': not problems, 'problems': problems, 'steps': steps}
    m = load_manifest(root)
    if m:
        m['verified'] = {'when': utc_now(), 'ok': res['ok'], 'manifest_id': m.get('id'), 'problems': problems[:20]}
        try:
            save_manifest(root, m)
        except OSError as e:   # antivirus / indexer holding the file: the install is fine, only no delete offer
            res = {'ok': False, 'problems': problems + [f'could not write the install record: {e}'], 'steps': steps}
    return res


# --- the dry run of this kit's own setup ------------------------------------------------------------------------

# What a step prints (a line's start) when it had nothing to do / did work (setup.py's own words), to tell skip from done.
SKIP_LINES = {'game': ('already extracted',), 'toolkit': ('already set up',), 'lift': ('already done',),
              'decrypt': ('EBOOT.elf OK (matches the tested build)',)}
WORK_LINES = {'game': ('extracting all', 'installing update', 'downloading it', 'copying the game files'),
              'decrypt': ('decrypted without', 'running rpcs3', 'downloading'),
              'toolkit': ('patched', 'cloning', 'setting it up again'), 'lift': ('lifting', 'recompiling')}


def classify(name, lines):
    """'skip' when the step said its 'already ...' line and no line that says it worked, else 'done'."""
    ls = [str(x).strip() for x in lines]
    skip = any(l.startswith(x) for l in ls for x in SKIP_LINES.get(name, ()))
    work = any(l.startswith(x) for l in ls for x in WORK_LINES.get(name, ()))
    return 'skip' if skip and not work else 'done'


def capture(setup, fn):
    """Runs fn() and returns the lines setup.say printed meanwhile (they still reach the log)."""
    said, orig = [], setup.say

    def tee(msg=''):
        said.append(str(msg))
        orig(msg)
    setup.say = tee
    try:
        fn()
    finally:
        setup.say = orig
    return said


def exe_path(setup):
    if os.environ.get('DS_NATIVE') == '1':   # the native Linux build (linux/native/build.sh)
        return os.path.join(setup.ROOT, 'port', 'build_linux', 'DemonsSoulsRecomp')
    return os.path.join(setup.build.BUILD, 'DemonsSoulsRecomp' + ('' if sys.platform == 'darwin' else '.exe'))   # Linux too: the Windows program


def verify_steps(setup):
    """The later steps as no-ops: [(name, function)]; each must print its 'already ...' line, and a step that needs the
    image fails (DS_IMAGE_FORBIDDEN=1 makes get_image() and iso_extract.open_image() raise)."""
    def game():
        cfg = setup.load_config()
        cfg.pop('image', None)
        setup.step_game({}, cfg)   # DS_NO_UPDATE=1 is set: no download, and no game/.no_update is written

    def decrypt():
        if not setup.find_eboot_elf():
            raise RuntimeError('game/PS3_GAME/USRDIR/EBOOT.elf is missing')
        setup.step_decrypt({}, setup.load_config())

    return [('game', game), ('decrypt', decrypt), ('toolkit', setup.step_ps3recomp), ('lift', setup.step_lift)]


def verify(setup=None):
    """After an install: {'ok', 'problems', 'steps'}, recorded in the manifest. setup: setup/setup.py (tests)."""
    if setup is None:
        import setup
    root = setup.ROOT
    m = load_manifest(root)
    if not m:
        return {'ok': False, 'problems': [REASON_TEXT['no_manifest']], 'steps': []}
    if 'final' not in m and os.path.isfile(exe_path(setup)):   # built by a later run (BUILD.bat): phase B now
        try:
            write_phase_b(root, {'eboot_bin_sha256': setup.EBOOT_BIN_SHA256,
                                 'eboot_elf_sha256': setup.EBOOT_ELF_SHA256}, exe_path(setup))
        except OSError as e:
            print(f'  verify: could not write the install record: {e}', flush=True)
    old = os.environ.get('DS_NO_UPDATE')
    os.environ['DS_NO_UPDATE'] = '1'   # the update is an answer from Sony's server, not from the image: not now

    def go():
        out = [(name, classify(name, capture(setup, fn))) for name, fn in verify_steps(setup)]
        out.append(('build', 'skip' if os.path.isfile(exe_path(setup)) else 'done'))
        return out
    try:
        return verify_image_free(root, go)
    finally:
        if old is None:
            os.environ.pop('DS_NO_UPDATE', None)
        else:
            os.environ['DS_NO_UPDATE'] = old


def needs_verify(m):
    """An install that could be offered but has not been checked yet."""
    if not m or not isinstance(m.get('source'), dict) or m['source'].get('deleted'):
        return False
    v = m.get('verified') or {}
    return m['source'].get('kind') in ('iso', 'zip') and not (v.get('ok') and v.get('manifest_id') == m.get('id'))


# --- eligibility (pure) ---------------------------------------------------------------------------------------

def _norm(p):
    return os.path.normcase(os.path.abspath(p))


def is_inside(path, parent):
    a, b = _norm(path), _norm(parent)
    if a == b:
        return True
    try:
        return os.path.commonpath([a, b]) == b
    except ValueError:   # another drive
        return False


def is_drive_root(path):
    p = os.path.abspath(path)
    return os.path.dirname(p) == p


def observe(path):
    """What the file system says about path now (the input of delete_eligible)."""
    s = {'path': path, 'exists': False, 'is_file': False, 'is_symlink': False, 'is_reparse': False, 'size': None,
         'mtime_ns': None, 'dev': 0, 'ino': 0, 'realpath': None, 'locked': False, 'mounted': False, 'network': False,
         'readonly': False}
    try:
        st = os.lstat(path)
    except OSError:
        return s
    s['exists'] = True
    s['is_symlink'] = os.path.islink(path)
    s['is_reparse'] = bool(getattr(st, 'st_file_attributes', 0) & 0x400) or (
        hasattr(os.path, 'isjunction') and os.path.isjunction(path))
    s['is_file'] = os.path.isfile(path) and not s['is_symlink']
    s['size'], s['mtime_ns'] = st.st_size, st.st_mtime_ns
    s['dev'], s['ino'] = file_id(st)
    s['realpath'] = os.path.realpath(path)
    if os.name == 'nt':
        s['locked'] = _win_locked(path)
        s['network'] = path.startswith('\\\\') or _win_drive_type(path) == 4
    else:
        s['mounted'] = _loop_mounted(s['realpath'])
        fstype, opts = _mount_of(path)
        s['network'] = fstype in ('nfs', 'nfs4', 'cifs', 'smb3', 'smbfs', 'sshfs', 'fuse.sshfs', '9p', 'afs')
        s['readonly'] = 'ro' in opts.split(',') or not os.access(os.path.dirname(os.path.abspath(path)), os.W_OK)
    return s


def delete_eligible(m, state, kit_root, verified=None, game_ok=True):
    """May the recorded disc image be offered for deletion right now? m: the manifest (or None), state: observe() of the
    recorded path, kit_root: the kit folder, verified: override of m['verified']['ok'] (tests),
    game_ok: False when the installed game tree no longer matches what was verified (game_intact(); the callers that
    touch the file system compute it). The vectors do not cover zip_other / game_changed.
    Returns {'eligible': bool, 'reasons': [codes of REASON_TEXT], 'kind': ...}. Pure: no file system access."""
    r = []
    if not m or not isinstance(m.get('source'), dict):
        return {'eligible': False, 'reasons': ['no_manifest'], 'kind': None}
    src = m['source']
    kind = src.get('kind')
    path = src.get('path') or ''
    if src.get('deleted'):
        return {'eligible': False, 'reasons': ['already_deleted'], 'kind': kind}
    if kind == 'folder':
        return {'eligible': False, 'reasons': ['kind_folder'], 'kind': kind}
    if kind not in ('iso', 'zip'):
        return {'eligible': False, 'reasons': ['kind_unsupported'], 'kind': kind}
    ok = verified if verified is not None else bool((m.get('verified') or {}).get('ok')
                                                    and m['verified'].get('manifest_id') == m.get('id'))
    if not ok:
        r.append('not_verified')
    if not game_ok:
        r.append('game_changed')
    if kind == 'zip' and int(src.get('zip_other_members') or 0) > 0:
        r.append('zip_other')   # one click must never bin a whole collection archive
    if not path.lower().endswith('.iso' if kind == 'iso' else '.zip'):
        r.append('ext')
    if not state or not state.get('exists'):
        r.append('gone')
    else:
        if state.get('is_symlink'):
            r.append('symlink')
        if state.get('is_reparse'):
            r.append('reparse')
        if not state.get('is_file') and not state.get('is_symlink') and not state.get('is_reparse'):
            r.append('not_file')
        if state.get('size') != src.get('size'):
            r.append('size_changed')
        if state.get('mtime_ns') != src.get('mtime_ns'):
            r.append('mtime_changed')
        rd, ri = src.get('dev') or 0, src.get('ino') or 0
        ident = bool(rd and ri and state.get('dev') and state.get('ino') and (rd, ri) != (state['dev'], state['ino']))
        rp = src.get('realpath')
        if ident or (rp and state.get('realpath') and _norm(rp) != _norm(state['realpath'])):
            r.append('identity_changed')
        for flag in ('locked', 'mounted', 'network', 'readonly'):
            if state.get(flag):
                r.append(flag)
    if is_drive_root(path):
        r.append('drive_root')
    if kit_root and (is_inside(path, kit_root) or any(is_inside(path, os.path.join(kit_root, d)) for d in PROTECTED_DIRS)
                     or any(is_inside(path, os.path.join(kit_root, x)) for x in _hdd_like(kit_root))):
        r.append('inside_kit')
    return {'eligible': not r, 'reasons': r, 'kind': kind}


def _hdd_like(kit_root):
    try:
        return [n for n in os.listdir(kit_root) if re.match(r'(game|hdd)', n, re.I)]
    except OSError:
        return []


# --- the offer's text -----------------------------------------------------------------------------------------

def human_gb(n):
    return f'{n / 2**30:.1f} GB'


def offer_texts(m, bin_word='Recycle Bin'):
    """The dialog text for an eligible image (the Windows launcher shows its own copy of these words)."""
    src = m['source']
    name = os.path.basename(src['path'])
    folder = os.path.dirname(src['path'])
    size = human_gb(src.get('size', 0))
    final = m.get('final') or {}
    n = len(final.get('files', {}))
    body = (f'Everything the game needs was copied into this folder (the game files and the version that was built from '
            f'them), and the installer just checked it: {n} files' + (', the EBOOT is the one this port is made for. ' if final.get('eboot_bin_tested') else '. ') +
            f'The disc image you installed from, {name} ({size}, in {folder}), is no longer used. '
            f'You can move it to the {bin_word} now. Keep it if you want to install on another PC or in another folder '
            f'later, or if you ever delete this game folder: installing again needs the disc image (and, for a Redump '
            f'image, its disc key). If the image was your only copy of the disc, keep it somewhere safe. '
            f'Saves, settings and mods stay and are not affected.')
    if src.get('kind') == 'zip':
        k = src.get('zip_other_members', 0)
        body += f' This is a .zip: the whole zip file is moved' + (f', including its {k} other file(s).' if k else '.')
    return {'title': f'Free up {size}: delete your disc image?', 'body': body, 'keep_label': 'Keep it',
            'delete_label': f'Move the image to the {bin_word}',
            'note_bin': f'The {bin_word} does not free the space until it is emptied.'}


# --- the Recycle Bin / trash ---------------------------------------------------------------------------------

def recycle_decision(file_size, drive_type, max_capacity_bytes, nuke_on_delete, volume_bytes):
    """Will the Recycle Bin take this file, or does Windows delete it for good? Pure.
    drive_type: GetDriveTypeW (3 fixed; 2 removable and 4 network have no bin). max_capacity_bytes: the volume's
    BitBucket MaxCapacity or None (not set: a RECYCLE_DEFAULT_FRACTION share of the volume is assumed). Windows empties
    older items to make room, so only the file against the limit matters. Returns 'recycle' | 'permanent' | 'unknown'."""
    if drive_type != 3 or nuke_on_delete:
        return 'permanent'
    if max_capacity_bytes is not None:
        return 'recycle' if file_size <= max_capacity_bytes else 'permanent'
    if not volume_bytes:
        return 'unknown'
    return 'recycle' if file_size <= int(volume_bytes * RECYCLE_DEFAULT_FRACTION) else 'unknown'


def _win_drive_type(path):
    import ctypes
    root = os.path.splitdrive(os.path.abspath(path))[0] + '\\'
    return ctypes.windll.kernel32.GetDriveTypeW(root)


def _win_locked(path):
    try:
        import ctypes
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        k.CreateFileW.restype = ctypes.c_void_p
        h = k.CreateFileW(path, 0x80000000, 0, None, 3, 0x80, None)   # GENERIC_READ, share nothing, OPEN_EXISTING
        if h in (None, ctypes.c_void_p(-1).value):
            return ctypes.get_last_error() == 32   # ERROR_SHARING_VIOLATION
        k.CloseHandle(ctypes.c_void_p(h))
        return False
    except (OSError, AttributeError):
        return False


def _win_recycle_facts(path):
    """(drive type, MaxCapacity bytes or None, NukeOnDelete, volume size) for path's volume."""
    import ctypes
    from ctypes import wintypes
    k = ctypes.windll.kernel32
    root = os.path.splitdrive(os.path.abspath(path))[0] + '\\'
    dtype = k.GetDriveTypeW(root)
    cap, nuke = None, False
    try:
        import winreg
        guid = ctypes.create_unicode_buffer(64)
        if k.GetVolumeNameForVolumeMountPointW(root, guid, 64) and '{' in guid.value and '}' in guid.value:
            # '\\?\Volume{GUID}\' -> '{GUID}': that is the name of the BitBucket\Volume subkey
            g = '{' + guid.value.split('{', 1)[1].split('}', 1)[0] + '}'
            key = r'Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket\Volume' + '\\' + g
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as hk:
                for name in ('MaxCapacity', 'NukeOnDelete'):
                    try:
                        v = winreg.QueryValueEx(hk, name)[0]
                    except OSError:
                        continue
                    if name == 'MaxCapacity':
                        cap = int(v) * 1024 * 1024
                    else:
                        nuke = bool(v)
    except OSError:
        pass

    try:
        vol = shutil.disk_usage(root).total
    except OSError:
        vol = 0
    return dtype, cap, nuke, vol


def _win_shfileop(path, confirmed=False):
    """FO_DELETE into the Recycle Bin, with no window of its own (this runs hidden, with no owner): FOF_SILENT and
    FOF_NOERRORUI. Without `confirmed`, FOF_WANTNUKEWARNING stays so that the shell, not a silent permanent delete, has the
    last word if the pre-check was wrong; with it (the person already answered the second confirmation) the shell is
    not asked again. True only when the shell reports no error and no abort."""
    import ctypes
    from ctypes import wintypes

    class SHFILEOPSTRUCTW(ctypes.Structure):
        _pack_ = 8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 1   # shellapi.h packs it so
        _fields_ = [('hwnd', wintypes.HWND), ('wFunc', wintypes.UINT), ('pFrom', wintypes.LPCWSTR),
                    ('pTo', wintypes.LPCWSTR), ('fFlags', ctypes.c_ushort), ('fAnyOperationsAborted', wintypes.BOOL),
                    ('hNameMappings', ctypes.c_void_p), ('lpszProgressTitle', wintypes.LPCWSTR)]
    FO_DELETE, FOF_SILENT, FOF_NOCONFIRMATION, FOF_ALLOWUNDO, FOF_NOERRORUI, FOF_WANTNUKEWARNING = 3, 0x4, 0x10, 0x40, 0x400, 0x4000
    flags = FOF_ALLOWUNDO | FOF_SILENT | FOF_NOERRORUI | (FOF_NOCONFIRMATION if confirmed else FOF_WANTNUKEWARNING)
    op = SHFILEOPSTRUCTW(None, FO_DELETE, os.path.abspath(path) + '\0', None, flags, False, None, None)
    rc = ctypes.windll.shell32.SHFileOperationW(ctypes.byref(op))
    return rc == 0 and not op.fAnyOperationsAborted


def win_trash(path, allow_permanent=False):
    """Windows. {'ok', 'how': 'recycle'|'permanent', 'need_permanent': bool, 'message'}. Never deletes for good unless
    allow_permanent (the second confirmation) is set, and never falls back to it silently."""
    dec = recycle_decision(os.path.getsize(path), *_win_recycle_facts(path))
    if dec != 'recycle' and not allow_permanent:
        return {'ok': False, 'how': None, 'need_permanent': True,
                'message': 'The Recycle Bin cannot take this file (too big for its size limit, or on a drive without a '
                           'bin): Windows would delete it permanently. Nothing was deleted.'}
    if dec != 'permanent':
        done = _win_shfileop(path, confirmed=(dec != 'recycle' and allow_permanent)) and not os.path.exists(path)
        if done:
            return {'ok': True, 'how': 'recycle' if dec == 'recycle' else 'recycle_or_permanent', 'need_permanent': False,
                    'message': 'Moved to the Recycle Bin.' if dec == 'recycle' else 'Deleted.'}
        # the shell refused, the person said No in its own dialog, or it failed: that ends it. Only a pre-check that
        # already said 'permanent' (and a second confirmation) may reach DeleteFileW below.
        return {'ok': False, 'how': None, 'need_permanent': False,
                'message': 'The Recycle Bin did not take the file. Nothing was deleted.'}
    import ctypes
    if ctypes.windll.kernel32.DeleteFileW(os.path.abspath(path)) and not os.path.exists(path):
        return {'ok': True, 'how': 'permanent', 'need_permanent': False, 'message': 'Deleted permanently.'}
    return {'ok': False, 'how': None, 'need_permanent': False, 'message': 'The file could not be deleted.'}


def _mount_of(path):
    """(fstype, options) of the mount that holds path, from /proc/mounts; ('', '') when unknown."""
    try:
        real = os.path.realpath(path)
        best = ('', '', -1)
        with open('/proc/mounts', encoding='utf-8', errors='replace') as f:
            for ln in f:
                p = ln.split()
                if len(p) < 4:
                    continue
                mp = p[1].replace('\\040', ' ')
                if (real == mp or real.startswith(mp.rstrip('/') + '/')) and len(mp) > best[2]:
                    best = (p[2], p[3], len(mp))
        return best[0], best[1]
    except OSError:
        return '', ''


def _loop_mounted(realpath):
    """Linux: is this file the backing file of a loop device (an ISO mounted with mount -o loop / gnome-disks)?"""
    try:
        for d in os.listdir('/sys/block'):
            if d.startswith('loop'):
                try:
                    with open(f'/sys/block/{d}/loop/backing_file', encoding='utf-8', errors='replace') as f:
                        if os.path.realpath(f.read().strip()) == realpath:
                            return True
                except OSError:
                    continue
    except OSError:
        pass
    return False


def _pct_encode(p):
    from urllib.parse import quote
    return quote(p, safe='/')


def _topdir(path):
    p = os.path.abspath(path)
    dev = os.lstat(p).st_dev
    while not os.path.ismount(p) and os.lstat(os.path.dirname(p)).st_dev == dev:
        p = os.path.dirname(p)
    return p


def xdg_trash(path, data_home=None):
    """The freedesktop.org trash specification, in Python: into the home trash when the file is on its file system,
    else into $topdir/.Trash/$uid or $topdir/.Trash-$uid on the file's own mount. Never copies across file systems.
    {'ok', 'where', 'message'}; ok False when this mount has no usable trash."""
    path = os.path.abspath(path)
    try:
        dev = os.lstat(path).st_dev
    except OSError as e:
        return {'ok': False, 'where': None, 'message': f'{path}: {e}'}
    data_home = data_home or os.environ.get('XDG_DATA_HOME') or os.path.join(os.path.expanduser('~'), '.local', 'share')
    cands = [(os.path.join(data_home, 'Trash'), None)]
    top = _topdir(path)
    uid = os.getuid()
    shared = os.path.join(top, '.Trash')
    if os.path.isdir(shared) and not os.path.islink(shared) and os.stat(shared).st_mode & 0o1000:
        cands.append((os.path.join(shared, str(uid)), top))
    cands.append((os.path.join(top, f'.Trash-{uid}'), top))
    for trash, base in cands:
        try:
            os.makedirs(os.path.join(trash, 'files'), mode=0o700, exist_ok=True)
            os.makedirs(os.path.join(trash, 'info'), mode=0o700, exist_ok=True)
            if os.stat(os.path.join(trash, 'files')).st_dev != dev:
                continue
        except OSError:
            continue
        name = os.path.basename(path)
        for n in range(1000):
            cand = name if n == 0 else f'{name}.{n}'
            info = os.path.join(trash, 'info', cand + '.trashinfo')
            try:
                fd = os.open(info, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            except FileExistsError:
                continue
            except OSError:
                break
            target = os.path.join(trash, 'files', cand)
            if os.path.lexists(target):
                os.close(fd)
                os.remove(info)
                continue
            rec = path if base is None else os.path.relpath(path, base)
            with os.fdopen(fd, 'w', encoding='utf-8') as f:
                f.write(f'[Trash Info]\nPath={_pct_encode(rec)}\nDeletionDate={time.strftime("%Y-%m-%dT%H:%M:%S")}\n')
            try:
                os.rename(path, target)
            except OSError as e:
                os.remove(info)
                return {'ok': False, 'where': None, 'message': f'could not move {path} to {trash}: {e}'}
            return {'ok': True, 'where': target, 'message': f'Moved to the trash ({trash}).'}
    return {'ok': False, 'where': None,
            'message': 'This place has no trash (a network share, a read-only or unusual mount). '
                       f'Nothing was deleted: delete the file yourself in your file manager: {path}'}


def linux_trash(path):
    """gio trash, trash-put, kioclient5, then the built-in implementation. DS_TRASH_BACKEND=builtin: only the last."""
    if os.environ.get('DS_TRASH_BACKEND') != 'builtin':
        for cmd in (['gio', 'trash', '--', path], ['trash-put', '--', path], ['kioclient5', 'move', path, 'trash:/']):
            if not shutil.which(cmd[0]):
                continue
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, timeout=300, stdin=subprocess.DEVNULL)
            except (OSError, subprocess.TimeoutExpired):
                continue
            if r.returncode == 0 and not os.path.lexists(path):
                return {'ok': True, 'how': 'trash', 'message': f'Moved to the trash ({cmd[0]}).'}
    r = xdg_trash(path)
    return {'ok': r['ok'], 'how': 'trash' if r['ok'] else None, 'message': r['message']}


def move_to_bin(path, allow_permanent=False):
    """The OS's bin. {'ok', 'how', 'need_permanent', 'message'}."""
    if os.name == 'nt':
        return win_trash(path, allow_permanent)
    r = linux_trash(path)
    r['need_permanent'] = False
    return r


# --- the commands ---------------------------------------------------------------------------------------------

def game_intact(root, m):
    """Is the installed game still what was verified? Recomputed on every status / trash (the verification is stored
    once, the tree can change later: an update, a partial clean-up, deleted files). True without a final snapshot only
    when there is no verification either (delete_eligible says not_verified then)."""
    if not m or not (m.get('verified') or {}).get('ok'):
        return True
    return not check_final(root)


def status(root):
    m = load_manifest(root)
    state = observe(m['source']['path']) if m and isinstance(m.get('source'), dict) and m['source'].get('path') else None
    el = delete_eligible(m, state, root, game_ok=game_intact(root, m))
    out = {'ok': True, 'token': m.get('id') if m else None, 'eligible': el['eligible'], 'reasons': el['reasons'],
           'reason_text': [REASON_TEXT[x] for x in el['reasons'] if x in REASON_TEXT], 'kind': el['kind'],
           'bin_word': 'Recycle Bin' if os.name == 'nt' else 'trash'}
    if m and m.get('source'):
        s = m['source']
        out.update({'path': s.get('path'), 'name': os.path.basename(s.get('path') or ''), 'size': s.get('size'),
                    'zip_other_members': s.get('zip_other_members', 0)})
    if el['eligible']:
        out['offer'] = offer_texts(m, out['bin_word'])
        # (a key inside the kit, the launcher's remembered game.dkey, is never offered: trash() keeps it)
        sc = [x for x in m.get('sidecars', []) if x.get('role') == 'dkey' and not is_inside(x['path'], root)]
        out['sidecar'] = {'path': sc[0]['path'], 'default_checked': False} if sc else None
        if os.name == 'nt':
            try:
                f = _win_recycle_facts(s['path'])
                out['bin_will_take_it'] = recycle_decision(s['size'], *f)
            except OSError:
                out['bin_will_take_it'] = 'unknown'
            if out['bin_will_take_it'] != 'recycle':
                out['second_confirm_text'] = ('The Recycle Bin cannot be promised to take a file this big: if it does not fit, '
                                              'Windows deletes it permanently. Delete it permanently if it does not fit?')
    return out


def _drop_cfg_image(root, path):
    p = os.path.join(root, 'setup', 'local_config.json')
    try:
        with open(p, encoding='utf-8') as f:
            cfg = json.load(f)
        if cfg.get('image') and _norm(cfg['image']) == _norm(path):
            del cfg['image']
            with open(p, 'w', encoding='utf-8') as f:
                json.dump(cfg, f, indent=2)
    except (OSError, ValueError):
        pass


def trash(root, token, allow_permanent=False, with_key=False):
    """Move exactly the recorded image (and, only with_key, the recorded .dkey) to the bin. Re-checks everything now."""
    m = load_manifest(root)
    if not m or not token or token != m.get('id'):
        return {'ok': False, 'code': 'token', 'message': 'The install changed since this offer: nothing was deleted.'}
    path = m['source']['path']
    el = delete_eligible(m, observe(path), root, game_ok=game_intact(root, m))
    if not el['eligible']:
        return {'ok': False, 'code': el['reasons'][0],
                'message': ' '.join(REASON_TEXT.get(x, x) for x in el['reasons']) + ' Nothing was deleted.'}
    r = move_to_bin(path, allow_permanent)
    if not r['ok']:
        return {'ok': False, 'code': 'need_permanent' if r.get('need_permanent') else 'failed', 'message': r['message']}
    m['source']['deleted'] = {'when': utc_now(), 'how': r['how']}
    out = {'ok': True, 'how': r['how'], 'message': r['message'], 'key_moved': False}
    if with_key:
        for sc in m.get('sidecars', []):
            st = observe(sc['path'])
            if (sc.get('role') == 'dkey' and st['exists'] and st['is_file'] and st['size'] == sc.get('size')
                    and st['mtime_ns'] == sc.get('mtime_ns') and not st['is_symlink'] and not is_inside(sc['path'], root)):
                k = move_to_bin(sc['path'])
                if k['ok']:
                    sc['deleted'] = {'when': utc_now(), 'how': k['how']}
                    out['key_moved'] = True
    save_manifest(root, m)
    _drop_cfg_image(root, path)
    return out


def main(argv):
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    a = list(argv)
    if '--root' in a:
        i = a.index('--root')
        root = os.path.abspath(a[i + 1])
        del a[i:i + 2]
    if not a or a[0] not in ('verify', 'status', 'trash'):
        print(__doc__)
        return 2
    if a[0] == 'verify':   # this kit's own setup (--root does not apply)
        res = verify()
        for p in res['problems']:
            print('  verify: ' + p, flush=True)
        return 0 if res['ok'] else 1
    if a[0] == 'status':
        print(json.dumps(status(root), ensure_ascii=False))
        return 0
    token = a[a.index('--token') + 1] if '--token' in a else None
    r = trash(root, token, '--allow-permanent' in a, '--with-key' in a)
    print(json.dumps(r, ensure_ascii=False))
    return 0 if r['ok'] else (EXIT_NEED_PERMANENT if r.get('code') == 'need_permanent' else 1)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
