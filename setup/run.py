"""The one entry point for setup, build, update, status and cleanup -- the launcher's and the console's.

  run.py check   --image P [--target D]                       read-only: the disc, space, compiler, what is done
  run.py install [--image P] [--key-env] [--key-file F] [--update yes|no] [--jobs N] [--low-priority]
                 [--target D] [--accept-microsoft-license] [--dry-run]
                 (SETUP.bat's own arguments work too: image, --key, --rpcs3, --no-update, --with-update)
  run.py build   [--plan-only] [--jobs N] [--accept-microsoft-license] [--dry-run] [ninja targets...]
  run.py update  --check | --install [--dry-run]                 never builds: the launcher starts build next
  run.py status                                                  done/todo, stale, versions, lock, game running
  run.py cleanup [--deep] [--dry-run]
  run.py image   [--trash --token ID [--with-key] [--allow-permanent]]    may the disc image be deleted? (then: do it)
  run.py android [--accept-android-licence] [--serial S] [--replace-app]   the app on the phone (setup/android_op.py)
  every op: [--progress jsonl]  (or DS_PROGRESS=jsonl)          the protocol on stdout (docs/LAUNCHER.md)

The launcher starts it as  deps\\python\\tools\\python.exe -I -X utf8 -u setup\\run.py <op> ... --progress jsonl
with DS_GUI=1 (never a question: every one is an option above or an error code), stdin closed, no window.
SETUP.bat and BUILD.bat start it without --progress: the console sees what it always saw.

How it runs: this process (the supervisor) sends hello, takes logs/setup.lock, refuses while the game runs, makes
.venv (the 'venv' step) and then runs the op in a new process under .venv's Python (the worker), forwarding its
output -- with the protocol, each text line also goes to logs/setup_<op>.log (the last 3 are kept). The worker
sends exactly one done; when it dies without one, the supervisor sends crashed + done. Cancel: the launcher
creates logs/cancel.request; the worker stops its tools and ends with cancelled (exit 2).

Exit codes: 0 ok, 1 error (an error event was sent), 2 cancelled, 3 bad arguments.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)   # python -I does not put the script's folder on sys.path
ROOT = os.path.dirname(HERE)
import progress  # noqa: E402
import runstate  # noqa: E402

OPS = ('check', 'install', 'build', 'update', 'status', 'cleanup', 'image', 'android')
MUTATING = ('install', 'build', 'update', 'cleanup', 'android')
TITLES = {
    'venv': 'Python packages', 'game': 'Game files', 'decrypt': 'Decrypt the game', 'toolkit': 'Recompiler',
    'lift': 'Recompile the game code', 'patch': 'Apply the port\'s edits', 'compiler': 'Compiler',
    'build': 'Build the game', 'launcher': 'Launcher', 'cleanup': 'Clean up', 'patches': 'Apply the update\'s patches',
    'download': 'Download the update', 'apply': 'Install the update', 'plan': 'Plan the build',
}
WEIGHTS = {'venv': 2, 'game': 12, 'decrypt': 1, 'toolkit': 3, 'lift': 15, 'patch': 1, 'compiler': 8, 'build': 55,
           'launcher': 1, 'cleanup': 1, 'patches': 5, 'download': 5, 'apply': 2, 'plan': 2}
CRASH_CODES = {0, 1, 2, 3}


class BadArgs(Exception):
    pass


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise BadArgs(message)


def parser():
    p = Parser(prog='run.py', add_help=True)
    p.add_argument('op', choices=OPS)
    p.add_argument('rest', nargs='*', help='install: the disc image (SETUP.bat); build: ninja targets')
    p.add_argument('--progress', choices=('jsonl', 'text'))
    p.add_argument('--dry-run', action='store_true')
    p.add_argument('--image')
    p.add_argument('--target')
    p.add_argument('--key-env', action='store_true', help='the disc key is in DS_DISC_KEY (never on the command line)')
    p.add_argument('--key-file')
    p.add_argument('--key', help='SETUP.bat: 32 hex digits or a .dkey file')
    p.add_argument('--rpcs3')
    p.add_argument('--update', help='yes | no (Asia/Japan update 1.04); SETUP.bat: a .pkg')
    p.add_argument('--no-update', action='store_true')
    p.add_argument('--with-update', action='store_true')
    p.add_argument('--jobs', type=int)
    p.add_argument('--low-priority', action='store_true')
    p.add_argument('--accept-microsoft-license', action='store_true')
    p.add_argument('--plan-only', action='store_true')
    p.add_argument('--check', action='store_true')
    p.add_argument('--install', action='store_true')
    p.add_argument('--deep', action='store_true')
    p.add_argument('--trash', action='store_true')
    p.add_argument('--token')
    p.add_argument('--with-key', action='store_true')
    p.add_argument('--allow-permanent', action='store_true')
    p.add_argument('--accept-android-licence', action='store_true')
    p.add_argument('--serial')
    p.add_argument('--replace-app', action='store_true')
    return p


def is_worker():
    return os.environ.get('DS_RUN_WORKER') == '1'


def say(msg=''):
    print(msg, flush=True)


# --- plans --------------------------------------------------------------------------------------------------------

def steps_for(a):
    if a.op == 'install':
        return ['venv', 'game', 'decrypt', 'toolkit', 'lift', 'patch', 'compiler', 'build', 'launcher', 'cleanup']
    if a.op == 'build':
        return ['venv', 'patches', 'compiler', 'plan'] if a.plan_only else ['venv', 'patches', 'compiler', 'build',
                                                                            'cleanup']
    if a.op == 'update' and a.install:
        return ['download', 'apply', 'patches', 'launcher']
    if a.op == 'cleanup':
        return ['cleanup']
    return []


def plan_event(a, root, override=None):
    ids = steps_for(a)
    if not ids:
        return
    st = runstate.state(root, look_for_vs=a.op in ('install', 'build'))
    st.update(override or {})
    steps = []
    for i in ids:
        s = st.get(i, 'todo')
        if a.op != 'install' and i not in ('venv', 'compiler'):
            s = 'todo'
        steps.append({'id': i, 'title': TITLES.get(i, i), 'weight': WEIGHTS.get(i, 1), 'state': s})
    progress.emit('plan', op=a.op, steps=steps)


# --- the venv step (supervisor) -----------------------------------------------------------------------------------

def requirements_hash(root):
    with open(os.path.join(root, 'setup', 'requirements.txt'), 'rb') as f:
        return hashlib.sha256(f.read().replace(b'\r\n', b'\n')).hexdigest()


def venv_ok(root):
    vp = runstate.venv_python(root)
    if not os.path.isfile(vp):
        return False
    try:
        return subprocess.run([vp, '-c', ''], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, timeout=60).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def base_python(root):
    """The Python .venv is made from: always the portable one when it is there (never a PATH python, which may be
    the Microsoft Store's alias), else the one running this."""
    p = os.path.join(root, 'deps', 'python', 'tools', 'python.exe')
    if os.name == 'nt' and os.path.isfile(p):
        return p
    return getattr(sys, '_base_executable', None) or sys.executable


def step_venv(root, log=None):
    """.venv from the portable Python and setup/requirements.txt in it (pip keeps no cache); remade when the Python
    that made it is gone. Skipped when the stamp says the requirements are installed."""
    stamp = os.path.join(root, '.venv', 'ds_requirements.sha256')
    want = requirements_hash(root)
    with progress.stage('venv', 'internal') as st:
        ok = venv_ok(root)
        if ok and os.path.isfile(stamp):
            try:
                with open(stamp, encoding='utf-8') as f:
                    if f.read().strip() == want:
                        st.skip('already set up')
                        return
            except OSError:
                pass
        if not ok:
            if os.path.isdir(os.path.join(root, '.venv')):
                say('The Python that made .venv is no longer there: making it again ...')
                shutil.rmtree(os.path.join(root, '.venv'), ignore_errors=True)
            say('Creating the Python environment in .venv ...')
            rc, _, _ = tee_run([base_python(root), '-m', 'venv', os.path.join(root, '.venv')], root, log)
            if rc or not os.path.isfile(runstate.venv_python(root)):
                progress.fail('internal', 'the Python environment (.venv) could not be made')
        progress.progress('venv', 1, 2, 'files', force=True)
        env = dict(os.environ, PIP_NO_CACHE_DIR='1', PIP_DISABLE_PIP_VERSION_CHECK='1')
        rc, _, _ = tee_run([runstate.venv_python(root), '-m', 'pip', 'install', '--no-cache-dir',
                            '--disable-pip-version-check', '-q', '-r',
                            os.path.join(root, 'setup', 'requirements.txt')], root, log, env)
        if rc == 2 and progress.cancelled():
            progress.check_cancel()
        if rc:
            progress.fail('network', 'the Python packages (setup/requirements.txt) could not be installed with pip',
                          host='pypi.org')
        with open(stamp, 'w', encoding='utf-8') as f:
            f.write(want + '\n')
        progress.progress('venv', 2, 2, 'files', force=True)


# --- the supervisor -----------------------------------------------------------------------------------------------

def worker_python(root, a):
    if a.op in ('install', 'build'):
        return runstate.venv_python(root)
    vp = runstate.venv_python(root)
    return vp if os.path.isfile(vp) else sys.executable


def child_env(root, a, extra=None):
    env = dict(os.environ)
    env.update({'DS_RUN_WORKER': '1', 'DS_HELLO_SENT': '1', 'DS_LOCK_PID': str(os.getpid()),
                'PYTHONUTF8': '1', 'PYTHONUNBUFFERED': '1', 'PIP_NO_CACHE_DIR': '1',
                'DS_KIT_ROOT': root})
    if a.progress == 'jsonl' or progress.jsonl():
        env['DS_PROGRESS'] = 'jsonl'
    if a.accept_microsoft_license:
        env['DS_ACCEPT_MS_LICENSE'] = '1'
    git = os.path.join(root, 'deps', 'mingit', 'cmd')
    if os.path.isfile(os.path.join(git, 'git.exe')):
        env['PATH'] = git + os.pathsep + env.get('PATH', '')
    env.update(extra or {})
    return env


def rotate_logs(root, op):
    """logs/setup_<op>.log, .1.log, .2.log: the last 3."""
    d = os.path.join(root, 'logs')
    os.makedirs(d, exist_ok=True)
    base = os.path.join(d, f'setup_{op}')
    for i in (2, 1):
        src = f'{base}.{i - 1}.log' if i > 1 else f'{base}.log'
        try:
            os.replace(src, f'{base}.{i}.log')
        except OSError:
            pass
    return f'{base}.log'


class Splitter:
    """Bytes -> lines, broken on \\n and on \\r (\\r\\n = one break): the build's old \\r progress line arrives as it is
    drawn. The launcher splits the same way (gui_design.md 4.2)."""

    def __init__(self):
        self.buf = b''
        self.cr = False

    def feed(self, data):
        out = []
        for ch in data:
            if self.cr and ch == 0x0A:
                self.cr = False
                continue
            self.cr = False
            if ch in (0x0A, 0x0D):
                out.append(self.buf)
                self.buf = b''
                self.cr = ch == 0x0D
            else:
                self.buf += bytes((ch,))
        return out

    def flush(self):
        rest, self.buf = self.buf, b''
        return [rest] if rest else []


def forward(p, log_path, seen):
    """The worker's stdout (stderr merged) to ours, line by line; text lines also to the log; notes the done event."""
    sp = Splitter()
    out = sys.stdout.buffer
    with open(log_path, 'ab') as log:
        while True:
            chunk = p.stdout.read1(65536) if hasattr(p.stdout, 'read1') else p.stdout.read(4096)
            lines = sp.feed(chunk) if chunk else sp.flush()
            for line in lines:
                if line.startswith(progress.PREFIX.encode()):
                    try:
                        ev = json.loads(line[len(progress.PREFIX):].decode('utf-8', 'replace'))
                        if ev.get('ev') == 'done':
                            seen['done'] = ev
                        elif ev.get('ev') == 'error':
                            seen['error'] = ev
                    except ValueError:
                        pass
                else:
                    log.write(line + b'\n')
                    log.flush()
                try:
                    out.write(line + b'\n')
                    out.flush()
                except (OSError, ValueError):
                    pass
            if not chunk:
                return


def watch_parent(p, done):
    """DS_PARENT_PID: when the launcher is gone, cancel (Unix; Windows kills the job with it anyway)."""
    try:
        parent = int(os.environ.get('DS_PARENT_PID', '0'))
    except ValueError:
        return
    if parent <= 0:
        return

    def loop():
        while not done.wait(2.0):
            if not runstate.pid_alive(parent):
                try:
                    os.makedirs(progress.logs_dir(), exist_ok=True)
                    open(os.path.join(progress.logs_dir(), 'cancel.request'), 'w').close()
                except OSError:
                    pass
                if not done.wait(15.0):
                    try:
                        p.kill()
                    except OSError:
                        pass
                return
    threading.Thread(target=loop, daemon=True).start()


def kill_tree(p):
    """End a child and everything it started (bash and its tools)."""
    if os.name == 'nt':
        subprocess.run(['taskkill', '/PID', str(p.pid), '/T', '/F'], stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        p.kill()


def tee_run(cmd, root, log, env=None, kill_on_cancel=False):
    """Run a process: in protocol mode its output is forwarded line by line (and the text lines go to the log);
    in a console it simply shares it. The launcher's Cancel stops it. Returns (exit code, done event, seen)."""
    seen = {}
    jsonl = progress.jsonl()
    kw = dict(cwd=root, env=env or dict(os.environ))
    if progress.gui():
        kw['stdin'] = subprocess.DEVNULL
    if jsonl:
        kw.update(stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    p = subprocess.Popen(cmd, **kw)
    done = threading.Event()
    watch_parent(p, done)
    th = None
    try:
        if jsonl:
            th = threading.Thread(target=forward, args=(p, log or os.devnull, seen), daemon=True)
            th.start()
        while True:
            try:
                rc = p.wait(timeout=0.5)
                break
            except subprocess.TimeoutExpired:
                if kill_on_cancel and progress.cancelled():   # a child that does not read cancel.request itself
                    kill_tree(p)
    except KeyboardInterrupt:
        rc = p.wait()
    finally:
        done.set()
        if th:
            th.join(30)
    return rc, seen.get('done'), seen


def run_child(cmd, root, a, env, log=None):
    """Run the worker (or a nested supervisor); returns (exit code, done event or None, seen)."""
    return tee_run(cmd, root, log or os.path.join(root, 'logs', f'setup_{a.op}.log'), env)


def finish_crash(root, a, rc):
    """The worker ended without its done event: crashed (+ a hint for crash codes), then done."""
    progress.emit('error', code='crashed', text=f'the setup stopped unexpectedly (exit code {rc & 0xFFFFFFFF:#x})',
                  hint=progress.crash_hint(rc), exit=rc)
    progress.emit('done', ok=False, exit=rc)
    runstate.save_state(root, op=a.op, ok=False, code='crashed', finished=time.time())


def set_low_priority():
    if os.name == 'nt':
        try:
            import ctypes
            k = ctypes.windll.kernel32
            k.GetCurrentProcess.restype = ctypes.c_void_p
            k.SetPriorityClass(ctypes.c_void_p(k.GetCurrentProcess()), 0x4000)   # BELOW_NORMAL_PRIORITY_CLASS
        except (OSError, AttributeError):
            pass
    else:
        try:
            os.nice(10)
        except (OSError, AttributeError):
            pass


def refuse(a, root, code, text, **extra):
    progress.emit('error', code=code, text=text, hint=progress.HINTS.get(code), **extra)
    progress.emit('done', ok=False, exit=1)
    if not progress.jsonl():
        say('\nERROR: ' + text)
    return 1


def preflight_install(a, root):
    """Under the launcher, before anything is downloaded or extracted: the folder, the image, space, the licence."""
    if not progress.gui():
        return
    import setup_checks
    setup_checks.install(a, root)


def supervise(a, root):
    """hello, the lock, the game-running refusal, the venv step, then the worker (or a nested run elsewhere)."""
    if not os.environ.get('DS_HELLO_SENT'):
        if a.op in MUTATING:
            progress.clear_cancel()   # a leftover request from an earlier run
        progress.emit('hello', op=a.op, kit=runstate.kit_version(root), pid=os.getpid(),
                      python='.'.join(map(str, sys.version_info[:3])), root=root,
                      **({'dry_run': True} if a.dry_run else {}))
        os.environ.setdefault('DS_CANCEL_FILE', os.path.join(root, 'logs', 'cancel.request'))
    if a.op == 'status':
        progress.emit('status', **runstate.status(root))
        progress.emit('done', ok=True, exit=0)
        return 0
    if a.op == 'check':
        import setup_checks
        rc = setup_checks.check(a, root)
        progress.emit('done', ok=rc == 0, exit=rc)
        return rc
    if a.op == 'android':
        return supervise_android(a, root)
    if a.op == 'update' and not (a.check or a.install):
        raise BadArgs('update needs --check or --install')
    if a.op == 'update' and a.check:
        return in_process(a, root)   # read-only, standard library (or git)
    if a.op == 'image':
        # standard library only, and no setup.lock: the finished screen asks right before the player presses Play,
        # which refuses while the lock is held
        return in_process(a, root)
    if a.dry_run:
        return in_process(a, root)
    if a.low_priority:
        set_low_priority()
    if a.op == 'install' and a.target:
        import setup as S
        if os.path.normcase(S.target_dir(a.target)) == os.path.normcase(root):
            a.target = None   # the kit's own folder: nothing to copy
    try:
        runstate.acquire(root, a.op)
    except runstate.Locked as e:
        return refuse(a, root, 'locked', str(e), pid=e.info.get('pid'), op=e.info.get('op'))
    log = rotate_logs(root, a.op) if progress.jsonl() else None
    try:
        needs_build = a.op in ('build', 'update') or (a.op == 'install' and os.path.isfile(runstate.built_exe(root)))
        if (needs_build or (a.op == 'cleanup' and a.deep)) and runstate.game_running(root):
            return refuse(a, root, 'game_running', 'the game is running from this folder: close it first')
        if a.op == 'install' and a.target:
            return install_elsewhere(a, root)
        try:
            if a.op == 'install':
                preflight_install(a, root)
            plan_event(a, root)
            if a.op in ('install', 'build'):
                step_venv(root, log)
        except SystemExit as e:
            rc = e.code if isinstance(e.code, int) else 1
            progress.emit('done', ok=False, exit=rc)
            runstate.save_state(root, op=a.op, ok=False, step=progress.current_step(),
                                code=(progress.error_sent() or {}).get('code'), finished=time.time())
            return rc
        cmd = [worker_python(root, a), '-X', 'utf8', '-u', os.path.join(root, 'setup', 'run.py')] + sys.argv[1:]
        rc, done, _ = run_child(cmd, root, a, child_env(root, a), log)
        if progress.jsonl():
            if done is None:
                finish_crash(root, a, rc)
                return rc if rc not in (0, 2) else 1
        elif rc not in CRASH_CODES:
            finish_crash(root, a, rc)
        return rc
    finally:
        runstate.release(root)


def supervise_android(a, root):
    """The Android page's run: the lock (one run in this folder at a time), then android/setup.sh in this process."""
    try:
        runstate.acquire(root, 'android')
    except runstate.Locked as e:
        return refuse(a, root, 'locked', str(e), pid=e.info.get('pid'), op=e.info.get('op'))
    try:
        if a.low_priority:
            set_low_priority()
        return in_process(a, root)
    finally:
        runstate.release(root)


def install_elsewhere(a, root):
    """install --target D: the kit is copied to D (MOVED_TO.txt here), and the install goes on there, in a new
    process of D's own Python (its 'moved' event tells the launcher the new folder)."""
    import setup as S
    dest = S.target_dir(a.target)
    import setup_checks
    try:
        setup_checks.target(dest, root)
        S.copy_kit(dest)
    except SystemExit as e:
        progress.emit('done', ok=False, exit=e.code or 1)
        return e.code or 1
    except OSError as e:
        code, extra = progress.classify(e)
        progress.emit('error', code=code if code != 'internal' else 'not_writable',
                      text=f'the kit could not be copied to {dest}: {e}', **extra)
        progress.emit('done', ok=False, exit=1)
        return 1
    progress.emit('moved', to=dest, text=f'The game is installed in {dest}; play from there.')
    py = os.path.join(dest, 'deps', 'python', 'tools', 'python.exe')
    py = py if os.path.isfile(py) else sys.executable
    cmd = [py, '-I', '-X', 'utf8', '-u', os.path.join(dest, 'setup', 'run.py')] + strip_target(sys.argv[1:])
    env = dict(os.environ, DS_HELLO_SENT='1', DS_KIT_ROOT=dest)
    env.pop('DS_RUN_WORKER', None)
    rc, done, _ = run_child(cmd, dest, a, env)
    if progress.jsonl() and done is None:
        finish_crash(dest, a, rc)
    return rc


def strip_target(argv):
    out, skip = [], False
    for x in argv:
        if skip:
            skip = False
            continue
        if x == '--target':
            skip = True
            continue
        if x.startswith('--target='):
            continue
        out.append(x)
    return out


# --- the worker ---------------------------------------------------------------------------------------------------

def in_process(a, root):
    """Run the op here, with exactly one done at the end whatever happens (the worker, and dry runs)."""
    rc, extra = 1, {}
    try:
        rc, extra = OPS_FN[a.op](a, root)
    except SystemExit as e:
        rc = e.code if isinstance(e.code, int) else (0 if e.code is None else 1)
        if rc not in (0, 2) and not progress.error_sent():
            progress.emit('error', step=progress.current_step(), code='internal',
                          text=str(e.code) if not isinstance(e.code, int) else f'stopped with exit code {rc}')
    except KeyboardInterrupt:
        rc = 2
        progress.emit('error', step=progress.current_step(), code='cancelled', text='Stopped.')
    except BaseException as e:   # noqa: BLE001 -- anything: the traceback goes to the log, the code to the GUI
        import traceback
        traceback.print_exc(file=sys.stdout)
        code, ext = progress.classify(e)
        progress.emit('error', step=progress.current_step(), code=code, text=f'{e.__class__.__name__}: {e}',
                      hint=progress.HINTS.get(code), **ext)
        rc = 1
    finally:
        sys.stdout.flush()
        err = progress.error_sent() or {}
        if a.op in ('install', 'build', 'update', 'cleanup') and not a.dry_run and not (a.op == 'update' and a.check):
            runstate.save_state(root, op=a.op if not (a.op == 'build' and a.plan_only) else 'plan', ok=rc == 0,
                                step=err.get('step') if rc else None, code=err.get('code') if rc else None,
                                finished=time.time())
        progress.emit('done', ok=rc == 0, exit=rc, **extra)
    return rc


def op_install(a, root):
    import setup as S
    args = {'image': a.image or (a.rest[0] if a.rest else None), 'jobs': a.jobs, 'rpcs3': a.rpcs3}
    if a.key_env and os.environ.get('DS_DISC_KEY'):
        args['key'] = os.environ['DS_DISC_KEY']
    elif a.key_file:
        args['key'] = a.key_file
    elif a.key:
        args['key'] = a.key
    u = (a.update or '').lower()
    if u == 'no' or a.no_update:
        args['no_update'] = True
    elif u == 'yes' or a.with_update:
        args['with_update'] = True
    elif a.update:
        args['update'] = a.update
    args = {k: v for k, v in args.items() if v is not None}
    runstate.save_state(root, op='install', started=time.time(), ok=None, step=None, code=None, finished=None,
                        inputs={'image': args.get('image'), 'key_file': a.key_file,
                                'update': 'no' if args.get('no_update') else 'yes',
                                'jobs': a.jobs, 'target': root})
    remember_licence(a, root)
    if not progress.gui():
        if S.choose_folder():
            return 0, {}
        S.long_path_warning()
    else:
        S.long_path_warning()
    S.install(args)
    return 0, {}


def remember_licence(a, root):
    """The Ready screen's tick (or the console's flag) stays true for a Continue after a closed window."""
    if not a.accept_microsoft_license:
        return
    try:
        os.makedirs(os.path.join(root, 'deps'), exist_ok=True)
        with open(os.path.join(root, *runstate.LICENCE_MARK), 'a', encoding='utf-8'):
            pass
    except OSError:
        pass


def op_build(a, root):
    import build
    import setup as S
    with progress.stage('patches', 'patch_failed'):
        if not build.sync_patches():
            progress.fail('internal', f'this setup must be brought up to date by {S.SETUP_NAME} (it keeps the game '
                          'files)')
    with progress.stage('compiler', 'compiler') as st:
        if a.plan_only and runstate.compiler_state(root)[0] == 'none':
            st.skip('the compiler is downloaded by the build')
            progress.emit('buildplan', compiles=None, compiler='missing', big=True,
                          text='The compiler is downloaded first (about 1.3 GB), then the whole game is built.')
            return 0, {}
        have = build.ensure_compiler()
        if have is None:
            progress.fail('compiler', 'the compiler could not be set up -- see the messages above')
        if have == 'vs':
            st.skip('Visual Studio 2022 + LLVM are installed')
    sid = 'plan' if a.plan_only else 'build'
    with progress.stage(sid, 'build_failed'):
        rc = build.build(a.jobs, a.rest, plan_only=a.plan_only)
        if rc:
            S.fail_build()
    if a.plan_only or a.rest:
        return 0, {}
    runstate.set_update_pending(root, False)   # the update's build is done
    S.refresh_item_catalog()   # the mod menu's item list, for a setup from before it (never fails the build)
    import update
    update.ensure_launcher(root)   # a folder with no launcher, or still the classic one (never fails the build)
    import cleanup
    with progress.stage('cleanup'):
        cleanup.safe_run(root=root)
    return 0, {}


def op_update(a, root):
    import update as U
    if a.check:
        return update_check(a, root, U)
    git = os.path.isdir(os.path.join(root, '.git'))
    before = runstate.stale(root)
    changed = 0
    # marked before any file changes: an update stopped half-way (cancel, crash, a closed window) is still
    # offered its build, although VERSION may already say the new one
    pending = runstate.update_pending(root)
    if git:
        with progress.stage('download'):
            git_run(root, 'fetch', '--quiet')
        with progress.stage('apply', 'internal'):
            head = git_out(root, 'rev-parse', 'HEAD')
            runstate.set_update_pending(root, True)
            try:
                git_run(root, 'merge', '--ff-only', '--quiet', '@{u}')
            except BaseException:   # a refused merge changes nothing
                runstate.set_update_pending(root, pending)
                raise
            changed = int(git_out(root, 'rev-parse', 'HEAD') != head)
    else:
        rel = U.release()
        tag, asset, _ = U.latest(rel)
        z = os.path.join(root, 'deps', 'update.zip')
        with progress.stage('download'):
            U.download(asset, z, 'download')
        with progress.stage('apply', 'internal'):
            runstate.set_update_pending(root, True)
            changed = U.apply(z, tag)
            try:
                os.remove(z)
            except OSError:
                pass
    with progress.stage('patches', 'patch_failed'):
        # the NEW build.py / patch_sync.py (this process still has the old ones loaded): a process of its own
        vp = runstate.venv_python(root)
        rc, _, seen = tee_run([vp if os.path.isfile(vp) else sys.executable, '-X', 'utf8', '-u',
                               os.path.join(root, 'setup', 'build.py'), '--sync-only'],
                              root, os.devnull, dict(os.environ, DS_HELLO_SENT='1'))
        if rc:
            if not seen.get('error'):   # it said nothing the launcher can show: say it here (one error only)
                progress.fail('patch_failed', 'the update\'s patches could not be applied -- see the log',
                              exit_code=rc if rc in (1, 2) else 1)
            progress._state['error'] = seen['error']   # sent by that process: not again by this one
            sys.exit(rc if rc in (1, 2) else 1)
    with progress.stage('launcher') as st:
        why = U.update_launcher(None if git else rel, root)
        if why:
            st.skip(why)
    rebuild = bool(changed) or before or runstate.stale(root) or not os.path.isfile(runstate.built_exe(root))
    # remembered until a build finishes (a closed window or Play the old build: still offered); nothing to build:
    # the mark set above goes
    runstate.set_update_pending(root, rebuild)
    return 0, {'rebuild': rebuild, 'changed': changed}


def git_run(root, *a):
    r = subprocess.run(['git', '-c', 'safe.directory=*', '-c', 'http.lowSpeedLimit=1000', '-c', 'http.lowSpeedTime=30',
                        *a], cwd=root, capture_output=True, text=True, stdin=subprocess.DEVNULL)
    sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        code = progress.classify_text(r.stderr) or ('network' if a[0] == 'fetch' else 'internal')
        progress.fail(code, f'git {a[0]} failed: {r.stderr.strip()[-400:]}',
                      **({'host': 'github.com'} if code in ('network', 'tls') else {}))
    return r


def git_out(root, *a):
    r = subprocess.run(['git', '-c', 'safe.directory=*', *a], cwd=root, capture_output=True, text=True,
                       stdin=subprocess.DEVNULL)
    return r.stdout.strip() if r.returncode == 0 else ''


def update_check(a, root, U):
    if a.dry_run:
        progress.emit('update', kind='zip', current=U.current(), latest=U.current(), notes='', size=0,
                      available=False, behind=0, dirty=False)
        return 0, {}
    if os.path.isdir(os.path.join(root, '.git')):
        git_run(root, 'fetch', '--quiet')
        behind = git_out(root, 'rev-list', '--count', 'HEAD..@{u}')
        dirty = bool(git_out(root, 'status', '--porcelain', '--untracked-files=no'))
        cur = git_out(root, 'describe', '--tags', '--always')
        latest = git_out(root, 'describe', '--tags', '--always', '@{u}')
        notes = git_out(root, 'log', '--format=- %s', '-n', '20', 'HEAD..@{u}')
        n = int(behind) if behind.isdigit() else 0
        progress.emit('update', kind='git', current=cur, latest=latest, notes=notes, size=None, behind=n,
                      available=n > 0, dirty=dirty)
        return 0, {}
    if U.check():
        err = progress.error_sent()
        if not err:
            progress.emit('error', code='network', text='could not ask GitHub for the newest release',
                          host='api.github.com')
        return 1, {}
    return 0, {}


def op_cleanup(a, root):
    import cleanup
    with progress.stage('cleanup'):
        cleanup.run(root=root, dry_run=a.dry_run, deep=a.deep)
    return 0, {}


def op_image(a, root):
    """The finished screen's offer (setup/disc_cleanup.py). Without --trash: the first time, prove that nothing
    needs the image any more, then the 'image' event says whether it may be offered. --trash moves exactly the
    recorded file to the Recycle Bin and says so in a 'trashed' event; a refusal is not an error of the setup."""
    import disc_cleanup
    if a.trash:
        r = disc_cleanup.trash(root, a.token, a.allow_permanent, a.with_key)
        progress.emit('trashed', **r)
        return 0, {}
    if disc_cleanup.needs_verify(disc_cleanup.load_manifest(root)):
        git = os.path.join(root, 'deps', 'mingit', 'cmd')   # this op has no worker (child_env): the toolkit check needs git
        if os.path.isfile(os.path.join(git, 'git.exe')):
            os.environ['PATH'] = git + os.pathsep + os.environ.get('PATH', '')
        import setup as S
        for p in disc_cleanup.verify(S)['problems']:
            say('  verify: ' + p)
        progress.clear_error()   # a step of the dry run that failed is in 'problems', not an error of this op
    st = disc_cleanup.status(root)
    st.pop('ok', None)
    progress.emit('image', **st)
    return 0, {}


def op_dry(a, root):
    """--dry-run: the op's plan walked with fake steps (real events, nothing changed): the launcher's fixtures are
    made from this, and mac/tests' no-prompt test runs every op this way under DS_GUI=1."""
    plan_event(a, root)
    for sid in steps_for(a):
        with progress.stage(sid):
            for i in range(1, 4):
                progress.progress(sid, i, 3, 'files', force=True)
            if sid in ('build', 'plan'):
                progress.emit('buildplan', compiles=322, chunks=129, spu=6, steps=330, total_chunks=129,
                              minutes=45, jobs=a.jobs or 8, big=True, first=True, text='(dry run)')
            if sid == 'cleanup':
                import cleanup
                cleanup.run(root=root, dry_run=True, deep=a.deep)
            if sid == 'download':
                progress.download(sid, 'DemonsSoulsRecomp (dry run)', 'github.com', 1, 1, force=True)
    return 0, ({'rebuild': False} if a.op == 'update' else {})


def op_android(a, root):
    import android_op
    return android_op.op_android(a, root, tee_run)


OPS_FN = {'android': op_android, 'install': op_install, 'build': op_build, 'update': op_update, 'cleanup': op_cleanup, 'image': op_image}


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--progress=jsonl' in argv or any(x == '--progress' and argv[i + 1:i + 2] == ['jsonl']
                                         for i, x in enumerate(argv)):
        os.environ['DS_PROGRESS'] = 'jsonl'   # before parsing: bad arguments are reported as events too
    try:
        a = parser().parse_intermixed_args(argv)   # SETUP.bat: the image after --key etc., on Python < 3.12.7 too
    except BadArgs as e:
        progress.emit('error', code='internal', text=f'bad arguments: {e}', detail_code='bad_arguments')
        progress.emit('done', ok=False, exit=3)
        print(f'run.py: {e}', file=sys.stderr)
        return 3
    except SystemExit as e:   # --help
        return e.code or 0
    if a.progress == 'jsonl':
        os.environ['DS_PROGRESS'] = 'jsonl'
    if progress.gui():
        # no window to answer in: git (fetch, the recompiler's clone) must fail rather than wait for credentials
        # in a hidden prompt or a Git Credential Manager dialog behind the launcher
        os.environ['GIT_TERMINAL_PROMPT'] = '0'
        os.environ['GCM_INTERACTIVE'] = 'never'
    if not progress.gui() and not progress.jsonl() and a.op in ('install', 'build'):
        import build
        build.no_quickedit()   # a console: a click in the window must not pause the setup or the build
    root = os.environ.get('DS_KIT_ROOT') if is_worker() and os.environ.get('DS_KIT_ROOT') else ROOT
    progress.set_root(root)
    if a.op == 'update' and a.check and a.install:
        a.install = False
    try:
        if a.dry_run and a.op in OPS_FN:
            sys.stdout.flush()
            orig = OPS_FN[a.op]
            OPS_FN[a.op] = op_dry if a.op != 'update' or a.install else op_update
            try:
                if not os.environ.get('DS_HELLO_SENT'):
                    progress.emit('hello', op=a.op, kit=runstate.kit_version(root), pid=os.getpid(),
                                  python='.'.join(map(str, sys.version_info[:3])), root=root, dry_run=True)
                return in_process(a, root)
            finally:
                OPS_FN[a.op] = orig
        if is_worker():
            if os.environ.get('DS_TEST_WORKER_EXIT'):   # tests: a worker that dies without its done event
                sys.stdout.write('worker dies\n')
                sys.stdout.flush()
                code = int(os.environ['DS_TEST_WORKER_EXIT'], 0)
                if os.name == 'nt':   # an NTSTATUS such as 0xC0000409 is beyond os._exit's int
                    import ctypes
                    ctypes.windll.kernel32.ExitProcess(ctypes.c_uint(code))
                os._exit(code & 0xFF)
            plan_event(a, root, {'venv': 'done'})
            return in_process(a, root)
        return supervise(a, root)
    except BadArgs as e:
        progress.emit('error', code='internal', text=f'bad arguments: {e}', detail_code='bad_arguments')
        progress.emit('done', ok=False, exit=3)
        return 3


if __name__ == '__main__':
    sys.exit(main())
