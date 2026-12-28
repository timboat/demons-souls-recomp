"""What is done in this kit, read from disk (never from a state file), and who is working in it.

  state(root)          {step id: 'done' | 'todo'} from the done markers each step writes only after success
  stale(root)          PLAY.bat's test: the patches differ from the ones the last full build was made from, or
                       update_pending.txt is there (an update applied, not built yet)
  game_running(root)   DemonsSoulsRecomp.exe of this kit is running
  acquire / release    logs/setup.lock = {"op", "pid", "start"}, created exclusively; stale when the pid is gone
  status(root)         the payload of run.py status (docs/LAUNCHER.md)
  load_state / save_state   logs/setup_state.json, for the launcher's Resume only (never a typed disc key)

Standard library only: run.py status / check run before the Python environment exists.
"""
import json, os, sys, time

EXE_NAME = 'DemonsSoulsRecomp.exe'
# PLAY.bat's :stale compares exactly these (setup/build.py copies all of build.PATCHES into built/)
PLAY_STALE_PATCHES = ('ps3recomp-local.patch', 'lifted-code.patch', 'lifted-code-eu.patch',
                      'lifted-code-asia.patch', 'lifted-code-japan.patch', 'lifted-code-asia104.patch', 'lifted-code-japan104.patch')
INSTALL_STEPS = ('venv', 'game', 'decrypt', 'toolkit', 'lift', 'patch', 'compiler', 'build', 'launcher', 'cleanup')


def _p(root, *a):
    return os.path.join(root, *a)


def venv_python(root):
    return _p(root, '.venv', 'Scripts', 'python.exe') if os.name == 'nt' else _p(root, '.venv', 'bin', 'python')


def portable_compiler_ready(root):
    llvm = any(os.path.isfile(os.path.join(root, 'deps', 'llvm', d, 'bin', 'clang-cl' + ('.exe' if os.name == 'nt' else '')))
               for d in _ls(_p(root, 'deps', 'llvm')))
    return llvm and os.path.isfile(_p(root, 'deps', 'xwin', '.ds_done'))


def _ls(d):
    try:
        return sorted(os.listdir(d))
    except OSError:
        return []


# written by setup/build.py when xwin finished: the player accepted Microsoft's licence in this folder once (kept by
# cleanup --deep, which deletes deps/xwin: the next build fetches it again without asking)
LICENCE_MARK = ('deps', '.ms_licence_accepted')


def compiler_state(root, look_for_vs=True):
    """('portable' | 'vs' | 'none', needs_licence). 'vs': Visual Studio 2022's C++ tools + an LLVM are installed
    (used as they are; nothing installed). needs_licence: the portable compiler's Microsoft CRT + SDK is not
    there yet, so xwin must download it, which needs the player's yes to Microsoft's licence."""
    portable_mark = os.path.isfile(_p(root, 'deps', '.portable_compiler'))
    if portable_compiler_ready(root):
        return 'portable', False
    if os.name == 'nt' and look_for_vs and not portable_mark and os.environ.get('DS_XWIN', '').strip() != '1':
        if _vs_and_llvm():
            return 'vs', False
    accepted = os.path.isfile(_p(root, 'deps', 'xwin', '.ds_done')) or os.path.isfile(_p(root, *LICENCE_MARK))
    return 'none', not accepted


def _vs_and_llvm():
    if os.environ.get('DS_TEST_NO_VS') == '1':
        return False
    pf86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
    vswhere = os.path.join(pf86, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.isfile(vswhere):
        return False
    import subprocess
    try:
        r = subprocess.run([vswhere, '-latest', '-products', '*', '-requires',
                            'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'],
                           capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL)
    except (OSError, subprocess.SubprocessError):
        return False
    vs = (r.stdout or '').strip().splitlines()
    if not vs:
        return False
    cands = [os.path.join(os.environ.get('ProgramFiles', r'C:\Program Files'), 'LLVM', 'bin'),
             os.path.join(vs[0].strip(), 'VC', 'Tools', 'Llvm', 'x64', 'bin')]
    if os.environ.get('LLVM_DIR'):
        cands += [os.environ['LLVM_DIR'], os.path.join(os.environ['LLVM_DIR'], 'bin')]
    return any(os.path.isfile(os.path.join(c, 'clang-cl.exe')) for c in cands)


def built_exe(root):
    return _p(root, 'port', 'build_opt', 'DemonsSoulsRecomp' if sys.platform == 'darwin' else EXE_NAME)   # Linux builds the Windows program too


def _same_file(a, b):
    try:
        if os.path.getsize(a) != os.path.getsize(b):
            return False
        with open(a, 'rb') as f, open(b, 'rb') as g:
            return f.read() == g.read()
    except OSError:
        return False


PENDING = 'update_pending.txt'


def update_pending(root):
    """update_pending.txt (an update applied, its build not finished) is there and newer than the exe (an
    exe built after it means it was built by hand since)."""
    m = _p(root, PENDING)
    if not os.path.isfile(m):
        return False
    try:
        return os.path.getmtime(built_exe(root)) <= os.path.getmtime(m)
    except OSError:
        return True


def set_update_pending(root, on):
    """Written by run.py update when a build must follow, removed by a good full build: a build stopped
    half-way is still offered after a restart."""
    m = _p(root, PENDING)
    try:
        if on:
            with open(m, 'w', encoding='utf-8') as f:
                f.write('An update was applied and has not finished building yet.\n')
        elif os.path.isfile(m):
            os.remove(m)
    except OSError:
        pass


def stale(root):
    """True when the kit's files are newer than its build (PLAY.bat's :stale, plus update_pending.txt)."""
    if update_pending(root):
        return True
    for n in PLAY_STALE_PATCHES:
        if not _same_file(_p(root, 'patches', n), _p(root, 'port', 'build_opt', 'built', n)):
            return True
    return False


def is_tauri_launcher(path):
    """The Tauri launcher has "WebView2" in it; the classic Win32 one (gone since NOTES
    fix 347, still in older folders) does not."""
    try:
        with open(path, 'rb') as f:
            prev = b''
            while True:
                b = f.read(1 << 20)
                if not b:
                    return False
                if b'webview2' in (prev + b).lower():
                    return True
                prev = b[-16:]
    except OSError:
        return False


def state(root, look_for_vs=True):
    """{step: 'done' | 'todo'} from the markers each step writes after it succeeded."""
    usr = _p(root, 'game', 'PS3_GAME', 'USRDIR')
    s = {}
    vp = venv_python(root)
    s['venv'] = 'done' if os.path.isfile(vp) and os.path.isfile(_p(root, '.venv', 'ds_requirements.sha256')) else 'todo'
    s['game'] = 'done' if (os.path.isfile(_p(usr, 'EBOOT.BIN')) and os.path.isfile(_p(root, 'game', '.extracted'))) else 'todo'
    s['decrypt'] = 'done' if any(os.path.isfile(_p(usr, n)) for n in ('EBOOT.elf', 'EBOOT.ELF')) else 'todo'
    s['toolkit'] = 'done' if os.path.isfile(_p(root, 'deps', 'ps3recomp', '.ds_patched')) else 'todo'
    s['lift'] = s['patch'] = 'done' if os.path.isfile(_p(root, 'port', '.lifted')) else 'todo'
    s['compiler'] = 'todo' if compiler_state(root, look_for_vs)[0] == 'none' else 'done'
    s['build'] = 'done' if os.path.isfile(built_exe(root)) and not stale(root) else 'todo'
    if os.name == 'nt':
        s['launcher'] = 'done' if is_tauri_launcher(_p(root, 'DemonsSoulsLauncher.exe')) else 'todo'
    else:
        s['launcher'] = 'done'
    s['cleanup'] = 'todo'
    return s


# --- processes ----------------------------------------------------------------------------------------------------

def _win_proc(pid):
    import ctypes
    from ctypes import wintypes
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = wintypes.HANDLE
    h = k.OpenProcess(0x1000, False, int(pid))   # PROCESS_QUERY_LIMITED_INFORMATION
    return k, h


def pid_alive(pid, start=None):
    """The process is running (and, when start is given, was created no later than that: a reused pid is not the
    owner of a lock)."""
    try:
        pid = int(pid)
    except (TypeError, ValueError):
        return False
    if pid <= 0:
        return False
    if pid == os.getpid():
        return True
    if os.name == 'nt':
        try:
            import ctypes
            from ctypes import wintypes
            k, h = _win_proc(pid)
            if not h:
                # access denied means it exists (another user's process); anything else: gone
                return k.GetLastError() == 5
            try:
                code = wintypes.DWORD()
                if not k.GetExitCodeProcess(h, ctypes.byref(code)) or code.value != 259:   # STILL_ACTIVE
                    return False
                if start:
                    ft = [wintypes.FILETIME() for _ in range(4)]
                    if k.GetProcessTimes(h, *[ctypes.byref(f) for f in ft]):
                        created = ((ft[0].dwHighDateTime << 32) | ft[0].dwLowDateTime) / 1e7 - 11644473600
                        if created > float(start) + 2:
                            return False
                return True
            finally:
                k.CloseHandle(h)
        except (OSError, AttributeError, ValueError):
            return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        pass
    except OSError:
        return False
    if start:
        created = _mac_proc_start(pid) if sys.platform == 'darwin' else _linux_proc_start(pid)
        if created is not None and created > float(start) + 2:
            return False   # created after the lock: the pid was reused
    return True


def _etime_seconds(text):
    """ps's etime, [[dd-]hh:]mm:ss, as seconds; None when it is not that."""
    try:
        days, _, rest = text.strip().rpartition('-')
        if '-' in text and not days.isdigit():
            return None
        parts = [int(x) for x in rest.split(':')]
        if not 2 <= len(parts) <= 3 or any(x < 0 for x in parts):
            return None
        secs = 0
        for x in parts:
            secs = secs * 60 + x
        return secs + (int(days) * 86400 if days else 0)
    except ValueError:
        return None


def _mac_proc_start(pid):
    """macOS has no /proc: when the process was created (epoch seconds) from `ps -o etime=`, None when ps does not
    say."""
    try:
        import subprocess
        r = subprocess.run(['/bin/ps', '-o', 'etime=', '-p', str(int(pid))], capture_output=True, text=True, timeout=5)
        elapsed = _etime_seconds(r.stdout) if r.returncode == 0 else None
        return None if elapsed is None else time.time() - elapsed
    except (OSError, ValueError, subprocess.SubprocessError):
        return None


def _linux_proc_start(pid):
    """When the process was created (epoch seconds, from /proc), None where /proc does not say (macOS)."""
    try:
        with open(f'/proc/{pid}/stat') as f:
            stat = f.read()
        ticks = int(stat[stat.rindex(')') + 2:].split()[19])   # field 22; the name (field 2) may hold spaces
        with open('/proc/stat') as f:
            btime = next(int(l.split()[1]) for l in f if l.startswith('btime '))
        return btime + ticks / os.sysconf('SC_CLK_TCK')
    except (OSError, ValueError, IndexError, StopIteration):
        return None


def _win_exe_paths(name):
    """Full paths of running processes with this exe name ('' when Windows does not say: counted anyway)."""
    import ctypes
    from ctypes import wintypes

    class PE(ctypes.Structure):
        _fields_ = [('dwSize', wintypes.DWORD), ('cntUsage', wintypes.DWORD), ('th32ProcessID', wintypes.DWORD),
                    ('th32DefaultHeapID', ctypes.c_size_t), ('th32ModuleID', wintypes.DWORD),
                    ('cntThreads', wintypes.DWORD), ('th32ParentProcessID', wintypes.DWORD),
                    ('pcPriClassBase', ctypes.c_long), ('dwFlags', wintypes.DWORD),
                    ('szExeFile', ctypes.c_wchar * 260)]
    k = ctypes.windll.kernel32
    k.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    snap = k.CreateToolhelp32Snapshot(2, 0)   # TH32CS_SNAPPROCESS
    if not snap or snap == wintypes.HANDLE(-1).value:
        return []
    out = []
    try:
        e = PE()
        e.dwSize = ctypes.sizeof(PE)
        ok = k.Process32FirstW(snap, ctypes.byref(e))
        while ok:
            if e.szExeFile.lower() == name.lower():
                path = ''
                _, h = _win_proc(e.th32ProcessID)
                if h:
                    buf = ctypes.create_unicode_buffer(32768)
                    n = wintypes.DWORD(32768)
                    if k.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n)):
                        path = buf.value
                    k.CloseHandle(h)
                out.append(path)
            ok = k.Process32NextW(snap, ctypes.byref(e))
    finally:
        k.CloseHandle(snap)
    return out


def game_running(root):
    """This kit's game is running (an update must not replace PLAY.bat or relink the exe under it). A game of
    another folder does not count; one whose path Windows will not tell counts, to be safe."""
    t = os.environ.get('DS_TEST_GAME_RUNNING')
    if t in ('0', '1'):
        return t == '1'
    want = os.path.normcase(os.path.abspath(root)) + os.sep
    if os.name == 'nt':
        try:
            paths = _win_exe_paths(EXE_NAME)
        except (OSError, AttributeError, ValueError):
            return False
        return any(not p or os.path.normcase(os.path.abspath(p)).startswith(want) for p in paths)
    try:
        for pid in os.listdir('/proc'):
            if not pid.isdigit():
                continue
            try:
                with open(f'/proc/{pid}/cmdline', 'rb') as f:
                    cmd = f.read().decode('utf-8', 'replace')
            except OSError:
                continue
            if 'DemonsSoulsRecomp' in cmd and os.path.abspath(root) in cmd:
                return True
    except OSError:
        pass
    return False


# --- the lock -----------------------------------------------------------------------------------------------------

def lock_path(root):
    return _p(root, 'logs', 'setup.lock')


def read_lock(root):
    """The lock's {op, pid, start} when its owner is alive, else None."""
    try:
        with open(lock_path(root), encoding='utf-8') as f:
            info = json.load(f)
    except (OSError, ValueError):
        return None
    if not isinstance(info, dict) or not pid_alive(info.get('pid'), info.get('start')):
        return None
    return info


class Locked(Exception):
    def __init__(self, info):
        super().__init__(f'another setup or build is running in this folder (pid {info.get("pid")}, {info.get("op")})')
        self.info = info


def acquire(root, op, pid=None):
    """Take logs/setup.lock for this process (O_EXCL). A lock whose pid is gone is stale and taken over.
    Raises Locked when a live process holds it."""
    os.makedirs(_p(root, 'logs'), exist_ok=True)
    p = lock_path(root)
    me = {'op': op, 'pid': pid or os.getpid(), 'start': round(time.time(), 3)}
    for _ in range(3):
        try:
            fd = os.open(p, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            live = read_lock(root)
            if live:
                raise Locked(live)
            try:
                os.remove(p)
            except FileNotFoundError:
                pass
            except OSError:
                time.sleep(0.2)
            continue
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            # one line, no spaces: PLAY.bat reads the pid as the 4th token split on : , }
            f.write(json.dumps(me, separators=(',', ':')))
        return me
    live = read_lock(root)
    raise Locked(live or {'op': '?', 'pid': None})


def release(root, pid=None):
    pid = pid or os.getpid()
    try:
        with open(lock_path(root), encoding='utf-8') as f:
            info = json.load(f)
        if int(info.get('pid', -1)) == int(pid):
            os.remove(lock_path(root))
    except (OSError, ValueError, TypeError, AttributeError):
        pass


def lock_held_by_other(root):
    """A live lock that is not this run's own (the run's supervisor is DS_LOCK_PID)."""
    info = read_lock(root)
    if not info:
        return None
    mine = {os.getpid(), os.getppid()}
    try:
        mine.add(int(os.environ.get('DS_LOCK_PID', '0')))
    except ValueError:
        pass
    return None if int(info.get('pid') or 0) in mine else info


# --- logs/setup_state.json ----------------------------------------------------------------------------------------

def state_path(root):
    return _p(root, 'logs', 'setup_state.json')


def load_state(root):
    try:
        with open(state_path(root), encoding='utf-8') as f:
            d = json.load(f)
        return d if isinstance(d, dict) else {}
    except (OSError, ValueError):
        return {}


def save_state(root, **fields):
    """Merge fields into logs/setup_state.json (written through a temp file). Never a disc key."""
    fields.pop('key', None)
    d = load_state(root)
    d.update(fields)
    os.makedirs(_p(root, 'logs'), exist_ok=True)
    tmp = state_path(root) + '.tmp'
    try:
        with open(tmp, 'w', encoding='utf-8') as f:
            json.dump(d, f, indent=1)
        os.replace(tmp, state_path(root))
    except OSError:
        pass
    return d


# --- versions + status --------------------------------------------------------------------------------------------

def kit_version(root):
    try:
        with open(_p(root, 'VERSION'), encoding='utf-8') as f:
            v = f.read().strip()
            if v:
                return v
    except OSError:
        pass
    if os.path.isdir(_p(root, '.git')):
        import subprocess
        try:
            r = subprocess.run(['git', '-c', 'safe.directory=*', 'describe', '--tags', '--always', '--dirty'],
                               cwd=root, capture_output=True, text=True, timeout=20, stdin=subprocess.DEVNULL)
            if r.returncode == 0 and r.stdout.strip():
                return r.stdout.strip()
        except (OSError, subprocess.SubprocessError):
            pass
    return 'unknown'


def built_version(root):
    try:
        with open(_p(root, 'port', 'build_opt', 'built', 'VERSION'), encoding='utf-8') as f:
            return f.read().strip() or None
    except OSError:
        return None


def region_key(root):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import region
    return region.detect(_p(root, 'game'))


def status(root, look_for_vs=True):
    st = state(root, look_for_vs)
    built = os.path.isfile(built_exe(root))
    last = load_state(root)
    lock = read_lock(root)
    return {
        'kit': kit_version(root),
        'built': built_version(root) if built else None,
        'has_build': built,
        'stale': bool(built and stale(root)),
        'region': region_key(root),
        'state': st,
        'lock': {'op': lock.get('op'), 'pid': lock.get('pid')} if lock else None,
        'game_running': game_running(root),
        'last': {k: last.get(k) for k in ('op', 'ok', 'step', 'code')} if last.get('op') else None,
        'no_rebuild': os.environ.get('DES_NO_REBUILD') == '1',
    }
