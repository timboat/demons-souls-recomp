"""The launcher's step runner: the install of setup/setup.py without a console. Stdlib only, so it runs under the plain
portable Python before the .venv exists. Everything it prints for the launcher is the '@@' protocol (setup/progress.py);
the rest of the output is plain log text. stdin is never read: a question the setup would ask becomes '@@need <what>' and
exit code 10, and running `install` again with the answer resumes (every step skips what is already done).

  python setup/steps.py probe <image.iso | image.zip | disc folder | .pkg>   JSON on stdout: what is this, no extraction
  python setup/steps.py install [source] [--key HEX|file.dkey] [--no-update | --with-update] [--jobs N]
                        [--accept-license] [--continue-anyway] [--use-vs]
  python setup/steps.py verify                  prove that nothing needs the image any more (setup/disc_cleanup.py)
  python setup/steps.py status                  JSON: fresh | partial | installed, and which steps are done

Exit codes: 0 done, 1 error (@@error was printed), 2 usage, 10 stopped on an @@need.
Steps and weights (see STEPS): the weights are GUESSES until the timings of real installs are in (the launcher logs them).
"""
import json
import os
import shutil
import sys
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import progress  # noqa: E402

# (name, weight, what the launcher says). WEIGHTS ARE GUESSES (docs/NOTES.md, one-click install): calibrate with the
# '@@step ... done <secs>' lines of real installs.
STEPS = [
    ('boot', 3, 'Checking this PC'),
    ('game', 12, 'Copying the game files from your disc image'),
    ('decrypt', 2, 'Unlocking the game program'),
    ('toolkit', 3, 'Getting the recompiler'),
    ('lift', 15, 'Recompiling the game code'),
    ('sdk', 12, 'Getting the compiler and the Windows SDK'),
    ('build', 52, 'Building the game'),
    ('verify', 1, 'Checking the install'),
]
WEIGHTS = {n: w for n, w, _ in STEPS}
# One honest disk figure for every installer (it was 14 in setup.py and 30 in linux/native/installer.py): measured on
# a finished install: game/ 8.0 GB + recompiled code 0.45 + one build 1.0-1.4 + LLVM 0.25 + Windows SDK 0.7 + .venv 0.2
# = about 11 GB; the peak is higher while the SDK downloads (about 1 GB of packages are kept until it is unpacked) and
# while the lift stages its output. A distrobox container (SteamOS) adds NEED_GB_CONTAINER on top.
NEED_GB = 14
NEED_GB_CONTAINER = 8
KNOWN_EXTRACTED_GB = 8   # game/ is there already: the image's part of NEED_GB is not needed any more
NATIVE = os.environ.get('DS_NATIVE') == '1'   # the native Linux build (linux/native/build.sh): no xwin SDK, port/build_linux
LICENSE_URL = 'https://go.microsoft.com/fwlink/?LinkId=2086102'
LICENSE_TEXT = ("I accept Microsoft's license for the C runtime and Windows SDK "
                '(they are downloaded from Microsoft to this PC; nothing of them is part of this game kit).')

# What a step prints (a line's start) when it had nothing to do / did work (setup.py's own words), to tell skip from done.
SKIP_LINES = {'game': ('already extracted',), 'toolkit': ('already set up',), 'lift': ('already done',),
              'decrypt': ('EBOOT.elf OK (matches the tested build)',), 'sdk': ('already done',),
              'build': ('already done',)}
WORK_LINES = {'game': ('extracting all', 'installing update', 'downloading it', 'copying the game files'),
              'decrypt': ('decrypted without', 'running rpcs3', 'downloading'),
              'toolkit': ('patched', 'cloning', 'setting it up again'), 'lift': ('lifting', 'recompiling')}


def classify(name, lines):
    """'skip' when the step said its 'already ...' line and no line that says it worked, else 'done'."""
    ls = [str(x).strip() for x in lines]
    skip = any(l.startswith(x) for l in ls for x in SKIP_LINES.get(name, ()))
    work = any(l.startswith(x) for l in ls for x in WORK_LINES.get(name, ()))
    return 'skip' if skip and not work else 'done'


# --- probe --------------------------------------------------------------------------------------------------

def path_problem(path, windows=None):
    """Why the build cannot live in this folder (README: [ ] & and UNC are known problems), or None."""
    nt = (os.name == 'nt') if windows is None else windows
    if not nt:
        return None
    if path.startswith('\\\\') or path.startswith('//'):
        return 'a network path (\\\\server\\share): the build tools cannot use it. Choose a folder on a local drive.'
    bad = [c for c in '[]&' if c in path]
    if bad:
        return f'{path}: the build tools cannot handle {" ".join(bad)} in a path. Choose another folder.'
    return None


def _key_candidates(image):
    """The key files next to the image, in disc_key()'s order (the file named like the image first)."""
    out = []
    stem = os.path.splitext(image)[0]
    for ext in ('.dkey', '.key', '.txt'):
        if os.path.isfile(stem + ext):
            out.append(stem + ext)
    d = os.path.dirname(os.path.abspath(image))
    try:
        out += [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.lower().endswith('.dkey')
                and os.path.join(d, f) not in out]
    except OSError:
        pass
    return out


def probe(path):
    """Identifies a source without extracting anything. The disc image's metadata is read (a few MB), not its files."""
    import iso_extract
    import region
    out = {'path': os.path.abspath(path), 'kind': 'unknown', 'supported': False, 'reason': None, 'region': None,
           'name': None, 'serial': None, 'title_id': None, 'encrypted': None, 'key_found': None, 'size': None,
           'update_available': False, 'need_bytes': NEED_GB * 2**30}
    p = out['path']
    if not os.path.exists(p):
        out['reason'] = 'not found'
        return out
    tid = None
    try:
        if os.path.isdir(p):
            out['kind'] = 'folder'
            sfo = os.path.join(p, 'PS3_GAME', 'PARAM.SFO')
            if not os.path.isfile(sfo):
                out['reason'] = 'this folder has no PS3_GAME folder: choose the dumped disc folder that contains it'
                return out
            with open(sfo, 'rb') as f:
                tid = region.sfo_title_id(f.read())
            total = 0
            for d, _, fs in os.walk(p):
                if os.path.relpath(d, p).split(os.sep)[0] != 'PS3_UPDATE':
                    total += sum(os.path.getsize(os.path.join(d, x)) for x in fs)
            out['size'] = total
            out['encrypted'] = False
        elif p.lower().endswith('.pkg'):
            out['kind'] = 'pkg'
            out['reason'] = ('a PKG is not supported yet: choose the disc image (.iso or Redump .zip) or the dumped disc '
                             'folder')
            return out
        else:
            out['size'] = os.path.getsize(p)
            if zipfile.is_zipfile(p):
                zi = iso_extract.zip_info(p)
                if not zi:
                    out['kind'] = 'zip'
                    out['reason'] = 'this zip has no .iso inside'
                    return out
                out['kind'], out['zip_member'], out['zip_other_members'] = 'zip', zi[0], zi[2]
            elif p.lower().endswith('.iso'):
                out['kind'] = 'iso'
            else:
                out['reason'] = 'not a .iso, a Redump .zip or a disc folder'
                return out
            with iso_extract.open_image(p) as f:
                s0 = f.read(iso_extract.SECT)
            n = int.from_bytes(s0[:4], 'big')
            # a Redump image keeps the disc's encryption: its sector 0 lists several plain regions; an image made
            # decrypted (makeps3iso, ManaGunZ) lists none or one. A hint: the install checks the key for real.
            out['encrypted'] = 1 < n < 256
            tid = iso_extract.title_id(p)
            keys = _key_candidates(p)
            for k in keys:
                try:
                    iso_extract.parse_key(k)
                except (ValueError, OSError):
                    continue
                out['key_found'] = k
                break
    except (OSError, SystemExit, zipfile.BadZipFile, ValueError, RuntimeError) as e:
        out['reason'] = f'could not read it: {e}'
        return out
    key = region.from_title_id(tid) if tid else None
    out['title_id'] = tid
    if not key:
        out['reason'] = (f'this is {tid or "not a PS3 game disc"}; this port supports Demon\'s Souls USA (BLUS-30443), '
                         'Europe (BLES-00932), Asia (BCAS-20071) and Japan (BCJS-30022)')
        return out
    r = region.REGIONS[key]
    out.update({'supported': True, 'region': key, 'name': r['name'], 'serial': r['serial'],
                'update_available': bool(r.get('update')), 'redump_page': r['redump_page']})
    return out


# --- the steps ----------------------------------------------------------------------------------------------

class Run:
    """One run of the install: the parsed arguments and the lines the step functions print (to tell skip from done)."""
    def __init__(self, args):
        self.args = args
        self.said = []
        self.setup = None


def parse_args(argv):
    a = {}
    rest = list(argv)
    while rest:
        x = rest.pop(0)
        if x in ('--key', '--jobs', '--update', '--rpcs3') and rest:
            a[x[2:]] = rest.pop(0)
        elif x == '--no-update':
            a['no_update'] = True
        elif x == '--with-update':
            a['with_update'] = True
        elif x in ('--accept-license', '--continue-anyway', '--use-vs'):
            a[x[2:].replace('-', '_')] = True
        elif x.startswith('--'):
            raise SystemExit(f'unknown option {x}')
        else:
            a['image'] = x
    return a


def load_setup(args):
    """setup/setup.py, with the environment of a hidden run."""
    os.environ['DS_PROGRESS'] = '1'
    os.environ.setdefault('DS_NO_BROWSER', '1')
    os.environ.setdefault('DS_SETUP_NAME', 'the installer')
    if args.get('continue_anyway'):
        os.environ['DS_CONTINUE_ANYWAY'] = '1'
    if args.get('accept_license'):
        os.environ['DS_XWIN_ACCEPT'] = '1'
    if os.name == 'nt' and not args.get('use_vs'):
        os.environ.setdefault('DS_XWIN', '1')   # one answer instead of the Visual Studio question: the portable compiler
    import setup
    return setup


def free_gb(d):
    while d and not os.path.isdir(d):
        nd = os.path.dirname(d)
        if nd == d:
            return None
        d = nd
    try:
        return shutil.disk_usage(d).free / 2**30
    except OSError:
        return None


def need_gb(setup):
    extracted = os.path.isfile(os.path.join(setup.GAME, '.extracted'))
    return max(2, NEED_GB - (KNOWN_EXTRACTED_GB if extracted else 0))


def step_boot(run):
    s = run.setup
    problem = path_problem(s.ROOT)
    if problem:
        progress.emit('error', 'boot', 1, problem)
        sys.exit(1)
    for mod, why in (('cryptography', 'decrypting the game'),):
        try:
            __import__(mod)
        except ImportError:
            if not s.find_eboot_elf():
                progress.emit('error', 'boot', 1, f'the Python package {mod} is missing ({why}): the launcher installs it '
                              f'from setup/requirements.txt; run it again')
                sys.exit(1)
    gb = free_gb(s.ROOT)
    need = need_gb(s)
    if gb is not None and gb < need:
        progress.emit('need', 'disk', f'only {gb:.0f} GB are free on this drive; about {need} GB are needed')
        sys.exit(progress.NEED_EXIT)
    s.long_path_warning()   # Windows, a path over 100 characters: '@@need confirm' once, then --continue-anyway
    for d in ('hdd0', 'hdd1', 'no_flash', 'logs'):
        os.makedirs(os.path.join(s.ROOT, d), exist_ok=True)
    sdk_todo = (s.build.use_xwin() and not os.path.isfile(os.path.join(s.build.XWIN_DIR, '.ds_done'))
                and not os.environ.get('DS_XWIN_DIR'))
    if sdk_todo and os.name == 'nt' and not run.args.get('accept_license'):
        # asked up front, not twenty minutes in: xwin must be told that the license was accepted (build.xwin_sdk)
        progress.emit('need', 'license', LICENSE_TEXT + ' ' + LICENSE_URL)
        sys.exit(progress.NEED_EXIT)
    if sdk_todo and run.args.get('accept_license'):
        cfg = s.load_config()
        cfg.setdefault('xwin_license_accepted', time.strftime('%Y-%m-%d'))
        s.save_config(cfg)
    if os.name == 'nt' and not run.args.get('use_vs') and not os.path.isfile(s.build.PORTABLE_MARK):
        os.makedirs(os.path.dirname(s.build.PORTABLE_MARK), exist_ok=True)
        with open(s.build.PORTABLE_MARK, 'w') as f:
            f.write('Build with the portable compiler: LLVM in deps/llvm + xwin in deps/xwin (setup/build.py).\n')


def step_game(run):
    run.setup.step_game(run.args, run.setup.load_config())


def step_decrypt(run):
    run.setup.step_decrypt(run.args, run.setup.load_config())


def step_toolkit(run):
    run.setup.step_ps3recomp()


def step_lift(run):
    run.setup.step_lift()


def sdk_done(setup):
    b = setup.build
    return NATIVE or (not b.use_xwin()) or bool(os.environ.get('DS_XWIN_DIR')) or os.path.isfile(os.path.join(b.XWIN_DIR, '.ds_done'))


def step_sdk(run):
    s = run.setup
    b = s.build
    if sdk_done(s):
        s.say('  already done (the compiler and the SDK are there)')
        return
    llvm = b.find_llvm_cross()
    if (not llvm or llvm[0] < b.MIN_CLANG) and os.name == 'nt' and not b.download_llvm():
        s.fail('the compiler (LLVM) could not be downloaded: check the internet connection and try again')
    if not b.xwin_sdk():
        s.fail('the Microsoft C runtime and Windows SDK could not be set up: see the messages above, then try again')


def exe_path(setup):
    if NATIVE:
        return os.path.join(setup.ROOT, 'port', 'build_linux', 'DemonsSoulsRecomp')
    return os.path.join(setup.build.BUILD, 'DemonsSoulsRecomp' + setup.build.EXE)


def step_build(run):
    s = run.setup
    exe = exe_path(s)
    before = os.stat(exe).st_mtime_ns if os.path.isfile(exe) else None
    if s.build.build(jobs=run.args.get('jobs')):
        s.fail('the build failed -- see logs/build_last.txt')
    after = os.stat(exe).st_mtime_ns if os.path.isfile(exe) else None
    if before is not None and before == after:
        s.say('  already done (nothing to rebuild)')


def build_steps():
    """[(name, function(run))] in order; tests replace this."""
    return [('boot', step_boot), ('game', step_game), ('decrypt', step_decrypt), ('toolkit', step_toolkit),
            ('lift', step_lift), ('sdk', step_sdk), ('build', step_build)]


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


def run_step(name, fn, run):
    """Runs one step with '@@step' lines around it. Returns 'done' or 'skip'. A step that stops on an @@need, or fails,
    ends the whole run (SystemExit)."""
    progress.emit('step', name, 'start', 0)
    t0 = time.time()
    state = classify(name, capture(run.setup, lambda: fn(run)))
    progress.emit('step', name, state, int(time.time() - t0))
    return state


def guard(fn):
    """Exit codes and the closing '@@error' for whatever a step does: SystemExit(10) is an @@need already printed; any
    other exit or exception becomes an '@@error' if the step has not printed one."""
    try:
        return fn()
    except SystemExit as e:
        if e.code == progress.NEED_EXIT:
            raise
        if progress.LAST[0] != 'error':
            progress.emit('error', 'install', 1, e.code if isinstance(e.code, str) else f'a step stopped (exit {e.code})')
        raise SystemExit(1 if not isinstance(e.code, int) or e.code == 0 else e.code)
    except Exception as e:   # noqa: BLE001
        import traceback
        sys.stderr.write(traceback.format_exc())
        progress.emit('error', 'install', 1, f'{type(e).__name__}: {e}')
        raise SystemExit(1)


_LOCK = []   # the open lock file lives as long as the process


def take_install_lock(root):
    """One install per kit folder: an exclusive lock on logs/.install.lock (released by the OS when the process ends, even
    if it crashes). A second launcher window or SETUP.bat on the same folder gets a clear error instead of two
    extractions into one game/. Returns None when taken, else the text of the problem."""
    try:
        os.makedirs(os.path.join(root, 'logs'), exist_ok=True)
        f = open(os.path.join(root, 'logs', '.install.lock'), 'a+b')
    except OSError:
        return None   # cannot even create it: do not block the install on bookkeeping
    try:
        if os.name == 'nt':
            import msvcrt
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return 'another install is already running in this folder: wait for it to finish (or close it) and try again'
    _LOCK.append(f)
    return None


def cmd_install(argv, steps=None):
    args = parse_args(argv)
    setup = load_setup(args)
    run = Run(args)
    run.setup = setup

    def work():
        busy = take_install_lock(setup.ROOT)
        if busy:
            progress.emit('error', 'install', 1, busy)
            return 1
        for name, fn in (steps or build_steps()):
            run_step(name, fn, run)
        try:
            res = cmd_verify_inner(run)
        except OSError as e:   # the manifest could not be written (antivirus, indexer): the game is installed, no offer
            print(f'  verify: could not write the install record: {e}', flush=True)
            res = {'ok': False, 'problems': ['could not write the install record'], 'steps': []}
        for p in res['problems']:
            print('  verify: ' + p, flush=True)   # not an error: the game is installed, only the delete offer stays off
        for n in ('.pending_confirm', '.accepted_confirms'):   # the answers to this install's warnings are not for the next
            try:
                os.remove(os.path.join(setup.ROOT, 'logs', n))
            except OSError:
                pass
        progress.emit('done', 'installed', "Demon's Souls %s is ready" % (setup.R['name'] if setup.R else ''))
        return 0
    try:
        return guard(work)
    finally:
        while _LOCK:   # the OS would release it at exit; in-process callers (tests) need it released now
            _LOCK.pop().close()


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


def cmd_verify_inner(run, root=None):
    import disc_cleanup
    setup = run.setup
    progress.emit('step', 'verify', 'start', 0)
    progress.emit('progress', 'verify', -1, 'checking that the game does not need your disc image any more')
    m = disc_cleanup.load_manifest(root or setup.ROOT)
    if m and 'final' not in m:   # phase B: what the finished game/ looks like (once; a later verify checks against it)
        try:
            disc_cleanup.write_phase_b(root or setup.ROOT, {'eboot_bin_sha256': setup.EBOOT_BIN_SHA256,
                                                       'eboot_elf_sha256': setup.EBOOT_ELF_SHA256}, exe_path(setup))
        except OSError as e:
            print(f'  verify: could not write the install record: {e}', flush=True)
    os.environ['DS_NO_UPDATE'] = '1'   # the update is an answer from Sony's server, not from the image: not now

    def go():
        out = []
        for name, fn in verify_steps(setup):
            out.append((name, classify(name, capture(setup, fn))))
        out.append(('sdk', 'skip' if sdk_done(setup) else 'done'))
        out.append(('build', 'skip' if os.path.isfile(exe_path(setup)) else 'done'))
        return out
    progress.MUTED.update(('error', 'need'))   # a step that fails in the dry run says so in 'problems', not as an install error
    try:
        res = disc_cleanup.verify_image_free(root or setup.ROOT, go)
    finally:
        progress.MUTED.difference_update(('error', 'need'))
    progress.emit('step', 'verify', 'done' if res['ok'] else 'skip', 0)
    return res


def cmd_verify(argv):
    args = parse_args(argv)
    setup = load_setup(args)
    run = Run(args)
    run.setup = setup

    def work():
        res = cmd_verify_inner(run)
        for p in res['problems']:
            print('  verify: ' + p, flush=True)
        if not res['ok']:
            progress.emit('error', 'verify', 1, '; '.join(res['problems'])[:300])
            return 1
        progress.emit('done', 'installed', 'verified: nothing needs the disc image')
        return 0
    return guard(work)


def install_state(root=None):
    """fresh | partial | installed, and the flags it comes from (launcher_install.h computes the same)."""
    root = root or ROOT
    usr = os.path.join(root, 'game', 'PS3_GAME', 'USRDIR')
    exe_dir = 'build_linux' if NATIVE else 'build_opt'
    exe_names = ('DemonsSoulsRecomp.exe', 'DemonsSoulsRecomp')
    flags = {
        'extracted': os.path.isfile(os.path.join(root, 'game', '.extracted')) and os.path.isfile(os.path.join(usr, 'EBOOT.BIN')),
        'elf': any(os.path.isfile(os.path.join(usr, n)) for n in ('EBOOT.elf', 'EBOOT.ELF')),
        'toolkit': os.path.isfile(os.path.join(root, 'deps', 'ps3recomp', '.ds_patched')),
        'lifted': os.path.isfile(os.path.join(root, 'port', '.lifted')),
        'exe': any(os.path.isfile(os.path.join(root, 'port', exe_dir, n)) for n in exe_names),
    }
    touched = any(os.path.exists(os.path.join(root, p)) for p in (os.path.join('game', 'PS3_GAME'), os.path.join('port', 'recompiled'),
                                                                  os.path.join('deps', 'ps3recomp')))
    if all(flags.values()):
        st = 'installed'
    elif any(flags.values()) or touched:
        st = 'partial'
    else:
        st = 'fresh'
    return st, flags


def cmd_status(argv):
    st, flags = install_state()
    out = {'state': st, 'steps': flags, 'need_gb': need_gb_plain(flags), 'free_gb': free_gb(ROOT)}
    try:
        import disc_cleanup
        m = disc_cleanup.load_manifest(ROOT)
        out['manifest'] = bool(m)
        out['verified'] = bool(m and (m.get('verified') or {}).get('ok'))
        out['image_deleted'] = bool(m and (m.get('source') or {}).get('deleted'))
    except ImportError:
        pass
    print(json.dumps(out))
    return 0


def need_gb_plain(flags):
    return max(2, NEED_GB - (KNOWN_EXTRACTED_GB if flags.get('extracted') else 0))


def main(argv):
    if not argv or argv[0] not in ('probe', 'install', 'verify', 'status'):
        print(__doc__)
        return 2
    cmd, rest = argv[0], argv[1:]
    if cmd == 'probe':
        if not rest:
            print(__doc__)
            return 2
        print(json.dumps(probe(rest[0]), ensure_ascii=False))
        return 0
    if cmd == 'status':
        return cmd_status(rest)
    if cmd == 'verify':
        return cmd_verify(rest)
    return cmd_install(rest)


if __name__ == '__main__':
    try:
        sys.stdout.reconfigure(encoding='utf-8')
    except (AttributeError, ValueError):
        pass
    sys.exit(main(sys.argv[1:]))
