"""Build DemonsSoulsRecomp.exe (port/build_opt) with clang-cl, CMake and Ninja.

Finds the tools by itself: Visual Studio 2022 (or its Build Tools) with the C++ workload for the
Windows SDK and libraries, and clang-cl + lld-link from an LLVM install (LLVM_DIR, deps/llvm,
C:\\Program Files\\LLVM, Visual Studio's own Clang component, or PATH). CMake and Ninja come from
the Python environment SETUP.bat makes. Installs nothing on the PC: without Visual Studio's C++ tools or
LLVM it offers the portable compiler (LLVM + xwin's Microsoft CRT/SDK, all in deps/, NOTES fixes 82 and 242).

The configuration is the tested one: build type "Fast" (no CMake flag preset, so the project's own
-O1 / -O2 apply) and the boot harness runner (DS_BOOT_HARNESS=ON).

The lifted SPU code uses AVX2 when this CPU has it (DS_AVX2). On an older CPU it is built without,
and port/build_opt/no_avx2.txt tells PLAY.bat not to ask for it. "set DS_AVX2=0" before BUILD.bat
builds without AVX2 on any CPU (for a copy meant for an older PC).

On Linux (docs/LINUX.md) the same exe is cross-compiled: clang-cl + lld-link from LLVM, with the
Microsoft C runtime and Windows SDK fetched on this PC by xwin (Microsoft's license is shown and
accepted by you, nothing of it is shipped with this repo) and the C runtime linked statically so
Wine/Proton needs no Visual C++ DLLs (setup/clang-cl-xwin.cmake). "set DS_XWIN=1" before BUILD.bat
takes that path on Windows too, without Visual Studio.

usage: BUILD.bat [--jobs N] [ninja targets...]
       build.py --runtime-only [--jobs N]   (cross toolchain: ps3recomp's runtime alone, no game needed)
"""
import glob, hashlib, json, os, re, shutil, subprocess, sys, tarfile, tempfile, threading, time, urllib.request, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import netcert                                                   # noqa: E402
import progress                                                  # noqa: E402

# Every Python tool this runs (the lifter, patch tools) reads and writes UTF-8, whatever the Windows code page:
# with cp932 (Japanese) or similar the lift died writing an em dash (UnicodeEncodeError).
os.environ.setdefault('PYTHONUTF8', '1')
netcert.install()   # HTTPS on a fresh Windows: let Windows fetch missing root certificates (netcert.py)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'port', 'build_opt')
# Copies of the patches the last successful full build was made from. PLAY.bat compares them with
# patches/: a folder updated (git pull, a new ZIP) but not rebuilt -- or whose rebuild failed or was
# stopped -- would run the old exe with the new files (GitHub #4: a black screen at the title).
BUILT = os.path.join(BUILD, 'built')
PATCHES = ('ps3recomp-local.patch', 'lifted-code.patch', 'lifted-code-eu.patch',
           'lifted-code-asia.patch', 'lifted-code-japan.patch',
           'lifted-code-asia104.patch', 'lifted-code-japan104.patch')   # every release's code edits
MIN_CLANG = 17
EXE = '.exe' if os.name == 'nt' else ''
XWIN_DIR = os.environ.get('DS_XWIN_DIR') or os.path.join(ROOT, 'deps', 'xwin')

def load_deps():
    """setup/deps.json: every pinned portable download (the launcher and fetch.ps1 read the same file)."""
    with open(os.path.join(ROOT, 'setup', 'deps.json'), encoding='utf-8') as f:
        return json.load(f)


DEPS = load_deps()
XWIN_VERSION = DEPS['deps']['xwin']['version']
XWIN_LICENSE = DEPS['deps']['xwin']['licence']
# The portable compiler for a Windows PC without Visual Studio's C++ tools or LLVM: LLVM's own release
# (only clang-cl, lld-link, llvm-lib, llvm-rc, llvm-mt and clang's headers are unpacked, ~250 MB) with
# xwin's Microsoft CRT + SDK. Chosen once; deps/.portable_compiler remembers it (DS_XWIN=0 = Visual Studio).
LLVM_WIN_VERSION = DEPS['deps']['llvm']['version']
LLVM_WIN_URL = DEPS['deps']['llvm']['url']
LLVM_WIN_SHA256 = DEPS['deps']['llvm']['sha256']
LLVM_WIN_TOOLS = ('clang-cl', 'lld-link', 'llvm-lib', 'llvm-rc', 'llvm-mt')
PORTABLE_MARK = os.path.join(ROOT, 'deps', '.portable_compiler')


def no_quickedit():
    """Windows consoles with QuickEdit on (the default) pause any program that writes to them while text is selected
    -- one stray click in the window and the setup or the build seems to hang until a key or a right-click ends the
    selection. Turn it off for this window (the console's own setting, only this window)."""
    if os.name != 'nt':
        return
    try:
        import ctypes
        k = ctypes.windll.kernel32
        h = k.GetStdHandle(-10)   # STD_INPUT_HANDLE
        mode = ctypes.c_uint32()
        if h and k.GetConsoleMode(h, ctypes.byref(mode)):
            # ENABLE_EXTENDED_FLAGS (0x80) must be set for the QuickEdit bit (0x40) to be changed
            k.SetConsoleMode(h, (mode.value & ~0x40) | 0x80)
    except (OSError, AttributeError, ValueError):
        pass


_RAMP = {'job': None, 'cores': None, 'gen': 0, 'off': False}


def cpu_ramp(first=4, secs=6.0):
    """Start the next heavy step (the lift's 32 workers, the 32 parallel compiles) on a few cores and widen to all of
    them over `secs`, so the CPU's power draw rises over seconds instead of jumping from idle to full in an instant.
    A PC whose power supply trips on sudden load steps switched itself off at the start of a lift (the GPU then had
    the same problem: NOTES fix 203). Windows: this process and everything it starts are put in a job object once,
    and the job's CPU affinity (which also moves processes already running) is widened step by step; the work and
    its total time stay the same apart from the first seconds. DS_CPU_RAMP=0 turns it off; other systems: nothing."""
    if os.name != 'nt' or _RAMP['off'] or os.environ.get('DS_CPU_RAMP') == '0':
        return
    try:
        import ctypes
        from ctypes import wintypes
        k = ctypes.windll.kernel32

        class BASIC(ctypes.Structure):   # JOBOBJECT_BASIC_LIMIT_INFORMATION
            _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                        ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                        ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                        ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD),
                        ('SchedulingClass', wintypes.DWORD)]

        if _RAMP['job'] is None:
            proc, system = ctypes.c_size_t(), ctypes.c_size_t()
            k.GetCurrentProcess.restype = wintypes.HANDLE
            me = wintypes.HANDLE(k.GetCurrentProcess())
            if not k.GetProcessAffinityMask(me, ctypes.byref(proc), ctypes.byref(system)) or not proc.value:
                raise OSError('no affinity mask')
            cores = [1 << i for i in range(ctypes.sizeof(ctypes.c_size_t) * 8) if proc.value >> i & 1]
            if len(cores) <= first:
                _RAMP['off'] = True   # nothing to ramp on a small CPU
                return
            k.CreateJobObjectW.restype = wintypes.HANDLE
            job = k.CreateJobObjectW(None, None)
            if not job or not k.AssignProcessToJobObject(wintypes.HANDLE(job), me):
                raise OSError('job object refused')
            _RAMP['job'], _RAMP['cores'] = job, cores

        job, cores = _RAMP['job'], _RAMP['cores']
        _RAMP['gen'] += 1
        gen = _RAMP['gen']

        def set_cores(n):
            info = BASIC()
            info.LimitFlags = 0x10   # JOB_OBJECT_LIMIT_AFFINITY
            info.Affinity = sum(cores[:n])
            return k.SetInformationJobObject(wintypes.HANDLE(job), 2, ctypes.byref(info), ctypes.sizeof(info))

        if not set_cores(first):
            raise OSError('affinity refused')

        def widen():
            steps = 12
            for i in range(1, steps + 1):
                time.sleep(secs / steps)
                if _RAMP['gen'] != gen:
                    return   # a newer step started its own ramp
                set_cores(max(first, round(first + (len(cores) - first) * i / steps)))

        threading.Thread(target=widen, daemon=True).start()
    except (OSError, AttributeError, ValueError, ctypes.ArgumentError):
        _RAMP['off'] = True   # no job objects here (or nested jobs refused): run as before


def say(msg=''):
    print(msg, flush=True)


def ask(prompt):
    if progress.gui():   # the launcher: no question is ever asked (every one has an option or an error code)
        progress.fail('internal', f'the build needed an answer it cannot ask under the launcher: {prompt.strip()}')
    if os.environ.get('DS_ASSUME_YES') == '1' and '[Y/n]' in prompt:   # tests: take the default
        say(prompt + '(yes: DS_ASSUME_YES)')
        return ''
    try:
        return input(prompt).strip().lower()
    except EOFError:
        return ''


def kill_tree(p):
    """Stop a tool and everything it started (ninja's compiles, the lifter's workers)."""
    if p.poll() is not None:
        return
    if os.name == 'nt':
        subprocess.run(['taskkill', '/T', '/F', '/PID', str(p.pid)], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    else:
        p.kill()
    try:
        p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()


def wait_cancellable(p, watch=None):
    """p.wait(), but the launcher's Cancel (logs/cancel.request) stops the tool and its children, and then this
    run (progress.fail('cancelled'), exit 2). watch() is called twice a second (progress events)."""
    while True:
        try:
            return p.wait(timeout=0.5)
        except subprocess.TimeoutExpired:
            pass
        if watch:
            try:
                watch()
            except Exception:   # noqa: BLE001 -- progress is an extra
                pass
        if progress.cancelled():
            kill_tree(p)
            progress.check_cancel()


def fwd(p):
    return p.replace('\\', '/')


def find_vs():
    if os.environ.get('DS_TEST_NO_VS') == '1':   # tests: act as if Visual Studio were not installed
        return None, None
    pf86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
    vswhere = os.path.join(pf86, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if os.path.isfile(vswhere):
        r = subprocess.run([vswhere, '-latest', '-products', '*', '-requires',
                            'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'],
                           capture_output=True, text=True)
        for line in r.stdout.splitlines():
            bat = os.path.join(line.strip(), 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
            if os.path.isfile(bat):
                return line.strip(), bat
    return None, None


BLOCKED_WINERRORS = progress.BLOCKED_WINERRORS   # application control policy (Smart App Control / WDAC), group policy
# What the last run_quiet saw: the first compiler error line, a full disk, a blocked tool (setup.fail_build's code)
LAST_RUN = {}


def blocked(e, what):
    """True (and says why) when Windows refused to start `what` because of an application control policy.
    Under the launcher: its error app_control (never a setting changed)."""
    if getattr(e, 'winerror', None) not in BLOCKED_WINERRORS:
        return False
    LAST_RUN['blocked'] = True
    if progress.gui():
        progress.fail('app_control', f'Windows blocked {what}: Smart App Control (or another app control policy) does '
                      'not let unsigned programs run', path=what)
    say(f'  Windows blocked {what}: Smart App Control (or another app control policy) does not let unsigned')
    say('  programs run, and this port is built on your PC, so its tools and the game are unsigned. Turn it off')
    say('  in Windows Security -> App & browser control -> Smart App Control (Windows cannot turn it back on')
    say('  without a reinstall), then run the setup again.')
    return True


def clang_version(bindir):
    try:
        out = subprocess.run([os.path.join(bindir, 'clang-cl' + EXE), '--version'], capture_output=True,
                             text=True).stdout
    except OSError as e:
        if blocked(e, os.path.join(bindir, 'clang-cl' + EXE)):
            sys.exit(1)
        return 0, ''
    m = re.search(r'version (\d+)\.', out)
    return (int(m.group(1)) if m else 0), out.splitlines()[0] if out else ''


def find_llvm(vs_path):
    if os.environ.get('DS_TEST_NO_LLVM') == '1':   # tests: only a portable LLVM in deps/llvm counts
        return find_llvm_cross()
    cands = []
    if os.environ.get('LLVM_DIR'):
        cands += [os.environ['LLVM_DIR'], os.path.join(os.environ['LLVM_DIR'], 'bin')]
    cands += glob.glob(os.path.join(ROOT, 'deps', 'llvm', '**', 'bin'), recursive=True)
    cands.append(os.path.join(os.environ.get('ProgramFiles', r'C:\Program Files'), 'LLVM', 'bin'))
    if vs_path:
        cands.append(os.path.join(vs_path, 'VC', 'Tools', 'Llvm', 'x64', 'bin'))
    w = shutil.which('clang-cl')
    if w:
        cands.append(os.path.dirname(w))
    best = None
    for c in cands:
        if os.path.isfile(os.path.join(c, 'clang-cl.exe')) and os.path.isfile(os.path.join(c, 'lld-link.exe')):
            v, text = clang_version(c)
            if best is None or v > best[0]:
                best = (v, c, text)
    return best


def offer_portable(why):
    """Windows without Visual Studio's C++ tools or LLVM: build with the portable compiler instead
    (nothing installed, no administrator rights). True = chosen, remembered in deps/.portable_compiler."""
    if os.name != 'nt':
        return False
    say(f'  {why}')
    say('  This PC can build without installing anything: a portable LLVM (clang-cl; a 280 MB download,')
    say('  250 MB unpacked) and Microsoft\'s C runtime + Windows SDK (about 1 GB, downloaded from Microsoft')
    say(f'  by the open-source xwin tool; Microsoft\'s license applies: {XWIN_LICENSE}). It all stays in deps\\.')
    # the launcher: always yes (its Ready screen lists the downloads and asks for the licence instead)
    if not progress.gui() and ask('  Use the portable compiler? [Y/n] ') == 'n':
        return False
    os.makedirs(os.path.dirname(PORTABLE_MARK), exist_ok=True)
    with open(PORTABLE_MARK, 'w') as f:
        f.write('Build with the portable compiler: LLVM in deps/llvm + xwin in deps/xwin (setup/build.py).\n')
    return True


def tools():
    """Visual Studio's C++ tools + LLVM when this PC has both; else the portable compiler (asked once). Nothing is
    ever installed: a "no" to the portable compiler says what to install yourself."""
    vs_path, vcvars = find_vs()
    if not vcvars and offer_portable('Visual Studio 2022\'s C++ tools are not installed.'):
        return 'portable'
    if not vcvars:
        say('  Then Visual Studio 2022 with "Desktop development with C++" (or its free Build Tools) and LLVM')
        say(f'  {MIN_CLANG} or newer are needed: install them yourself and run this again, or run it again and')
        say('  choose the portable compiler (this setup installs nothing on your PC).')
        return None
    llvm = find_llvm(vs_path)
    if not llvm or llvm[0] < MIN_CLANG:
        if llvm:
            say(f'  clang-cl in {llvm[1]} is too old ({llvm[2]}); LLVM {MIN_CLANG} or newer is needed.')
        else:
            say('  clang-cl (LLVM) is needed -- the recompiled code is built with it, not with MSVC.')
        if offer_portable('No suitable LLVM is installed.'):
            return 'portable'
        say(f'  Then LLVM {MIN_CLANG} or newer is needed: install it yourself (https://github.com/llvm/llvm-project/'
            'releases) or set LLVM_DIR, and run this again (this setup installs nothing on your PC).')
        return None
    scripts = os.path.dirname(sys.executable)
    cmake = shutil.which('cmake', path=scripts) or shutil.which('cmake')
    ninja = shutil.which('ninja', path=scripts) or shutil.which('ninja')
    if not cmake or not ninja:
        say('  CMake / Ninja missing: run SETUP.bat (it installs them into .venv).')
        return None
    return vcvars, llvm, cmake, ninja


def want_avx2():
    e = os.environ.get('DS_AVX2', '').strip()
    if e in ('0', '1'):
        return e == '1'
    if os.name != 'nt':
        try:
            with open('/proc/cpuinfo') as f:
                return any(l.startswith('flags') and ' avx2' in l for l in f)
        except OSError:
            return True
    try:
        import ctypes
        return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))  # PF_AVX2_INSTRUCTIONS_AVAILABLE
    except Exception:
        return True


def cpu_has_v3():
    """True when this CPU has everything x86-64-v3 code may use: AVX2, BMI1, BMI2, FMA, F16C, LZCNT, MOVBE
    (and the OS saves the AVX state). Asked of CPUID itself, through a few bytes of machine code run from
    Python on Windows; when that cannot be done the answer is no, never a guess."""
    if os.name != 'nt':
        return False
    try:
        import ctypes
        k32 = ctypes.windll.kernel32
        if not k32.IsProcessorFeaturePresent(40):   # PF_AVX2_INSTRUCTIONS_AVAILABLE (also says the OS keeps the YMM state)
            return False
        # void cpuid(uint32 leaf, uint32 sub, uint32 out[4]):  push rbx; mov eax,ecx; mov ecx,edx; cpuid; store; pop rbx; ret
        code = bytes.fromhex('53' '89c8' '89d1' '0fa2' '418900' '41895804' '41894808' '4189500c' '5b' 'c3')
        k32.VirtualAlloc.restype = ctypes.c_void_p
        k32.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_uint32]
        mem = k32.VirtualAlloc(None, len(code), 0x3000, 0x40)   # MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE
        if not mem:
            return False
        try:
            ctypes.memmove(mem, code, len(code))
            fn = ctypes.CFUNCTYPE(None, ctypes.c_uint32, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32 * 4))(mem)

            def cpuid(leaf, sub=0):
                out = (ctypes.c_uint32 * 4)()
                fn(leaf, sub, ctypes.pointer(out))
                return tuple(out)
            top = cpuid(0)[0]
            if top < 7:
                return False
            _, _, ecx1, _ = cpuid(1)
            _, ebx7, _, _ = cpuid(7, 0)
            ecx_ext = cpuid(0x80000001)[2]
            return all((ecx1 >> b) & 1 for b in (12, 22, 29)) and all((ebx7 >> b) & 1 for b in (3, 5, 8)) \
                and bool((ecx_ext >> 5) & 1)   # FMA, MOVBE, F16C; BMI1, AVX2, BMI2; LZCNT
        finally:
            k32.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32]
            k32.VirtualFree(mem, 0, 0x8000)   # MEM_RELEASE
    except Exception:
        return False


def want_v3(avx2):
    """The lifted code for x86-64-v3 (NOTES fix 324): opt-in, DES_MARCH=1, on a Windows host. Off by default: it measured
    the same as the baseline build, and the exe then runs on any CPU the baseline runs on."""
    if os.name != 'nt' or not avx2:
        return False
    return os.environ.get('DES_MARCH', '').strip() == '1'


# Linux's set without noalias, which gained nothing (NOTES fix 394). vscr, vsse and nan: fixes 390 and 482.
WIN_LIFT_OPT_PASSES = 'drain,mem,so,cs,cr,vscr,vsse,nan'


def on_here(name):
    """NOTES fix 482: on for a Windows host unless NAME=0. The builds that were measured in the game had all of these."""
    return os.environ.get(name, '').strip() != '0'


def lift_opt_flags():
    """CMake switches for tools/lift_opt.py (NOTES fix 324): on for a Windows host (the default), DES_LIFT_OPT=0 turns it off.
    Passed on every configure, the pass list too, because CMake keeps the last value in its cache."""
    if os.name != 'nt':
        return []
    on = os.environ.get('DES_LIFT_OPT', '').strip() != '0'
    f = ['-DDS_LIFT_OPT=' + ('ON' if on else 'OFF')]
    if on:
        f.append('-DDS_LIFT_OPT_PASSES=' + (os.environ.get('DES_LIFT_OPT_PASSES') or WIN_LIFT_OPT_PASSES))
    return f


def perf_flags(avx2):
    """-D switches for the optimising steps, and the one line saying what was chosen (Windows; Linux has its own defaults)."""
    v3 = want_v3(avx2)
    f = lift_opt_flags() + ['-DDS_MARCH_V3=' + ('ON' if v3 else 'OFF')]
    if os.name == 'nt':
        # The busy PPU units at -O2 (fixes 363, 373, 382; on since fix 482). Always passed, because CMake keeps the last value.
        havok = on_here('DES_PPU_HAVOK_O2')
        f.append('-DDS_PPU_HAVOK_O2=' + ('ON' if havok else 'OFF'))
        brk = on_here('DES_PPU_BREAK_O2')
        f.append('-DDS_PPU_BREAK_O2=' + ('ON' if brk else 'OFF'))
        draw = on_here('DES_PPU_DRAW_O2')
        f.append('-DDS_PPU_DRAW_O2=' + ('ON' if draw else 'OFF'))
        off = [n for n, b in (('DES_PPU_HAVOK_O2', havok), ('DES_PPU_BREAK_O2', brk), ('DES_PPU_DRAW_O2', draw)) if not b]
        if off:
            say('  busy PPU units not at -O2: ' + ', '.join(n + '=0' for n in off))
        if v3 and not cpu_has_v3():
            say('  DES_MARCH=1: this CPU lacks part of x86-64-v3, so the exe built here will refuse to start on it')
        say('  lifted code: ' + ('lift_opt' if '-DDS_LIFT_OPT=ON' in f else 'as lifted')
            + (', x86-64-v3 (DES_MARCH=1)' if v3 else (', baseline x86-64 + AVX2' if avx2 else ', baseline x86-64')))
    return f + spu_perf_flags(avx2)


def spu_perf_flags(avx2):
    """fix 374, switches for the SPU code. Always passed: CMake keeps the last value. A Windows host with AVX2 gets
    DES_SPU_RZ=1, DES_SPU_REGIONS=1 and DES_SPU_REGIONS_BLOCKS=40 by default (fix 482), =0 turns one off; elsewhere all are off.
    DES_SPU_RZ=1 | select | check; DES_SPU_REGIONS=1 or a list of images (6,7,8); DES_SPU_REGIONS_BLOCKS=N;
    DES_SPU_REGIONS_CHECK=1."""
    env = lambda k: os.environ.get(k, '').strip().lower()
    std = os.name == 'nt' and avx2
    rz = env('DES_SPU_RZ') or ('1' if std else '')
    if rz not in ('', '0', '1', 'select', 'check'):
        sys.exit('DES_SPU_RZ=%s: 0, 1, select or check' % rz)
    rg = env('DES_SPU_REGIONS') or ('1' if std else '')
    rg = {'': 'OFF', '0': 'OFF', '1': 'ON'}.get(rg, rg)
    if rg not in ('OFF', 'ON') and not re.fullmatch(r'\d+(,\d+)*', rg):
        sys.exit('DES_SPU_REGIONS=%s: 0, 1 or image numbers like 6,7,8' % rg)
    blocks = env('DES_SPU_REGIONS_BLOCKS') or ('40' if std and rg != 'OFF' else '0')
    if not blocks.isdigit():
        sys.exit('DES_SPU_REGIONS_BLOCKS=%s: a number' % blocks)
    rg_check = env('DES_SPU_REGIONS_CHECK') == '1' and rg != 'OFF'
    if rz not in ('', '0') and not (std and rz == '1'):
        say('  SPU floats: round toward zero mode (DES_SPU_RZ=%s)%s' % (rz, '' if avx2 else ': ignored, it needs AVX2'))
        rz = rz if avx2 else ''
    if rg != 'OFF' and (rg_check or rg != 'ON' or not std):
        say('  SPU loops rewritten in images %s%s' % ('6,7,8' if rg == 'ON' else rg, ', compare build' if rg_check else ''))
    on = lambda b: 'ON' if b else 'OFF'
    return ['-DDS_SPU_RZ_ONLY=' + on(rz == '1'), '-DDS_SPU_RZ_SELECT=' + on(rz == 'select'),
            '-DDS_SPU_RZ_CHECK=' + on(rz == 'check'), '-DDS_SPU_REGIONS=' + rg, '-DDS_SPU_REGIONS_BLOCKS=' + blocks,
            '-DDS_SPU_REGIONS_CHECK=' + on(rg_check)]


# --- cross toolchain: clang-cl + lld-link + xwin (Linux; Windows with DS_XWIN=1) -----------------

def use_xwin():
    e = os.environ.get('DS_XWIN', '').strip()
    return os.name != 'nt' or e == '1' or (e != '0' and os.path.isfile(PORTABLE_MARK))


def find_llvm_cross():
    """An LLVM bin folder with clang-cl, lld-link and llvm-lib (Linux packages put them in
    /usr/lib/llvm-N/bin). Returns (version, folder, version text) or None."""
    cands = []
    for e in ('DS_LLVM_DIR', 'LLVM_DIR'):
        if os.environ.get(e):
            cands += [os.environ[e], os.path.join(os.environ[e], 'bin')]
    if os.environ.get('DS_TEST_NO_LLVM') == '1':   # tests: only a portable LLVM in deps/llvm counts
        cands = []
    cands += glob.glob(os.path.join(ROOT, 'deps', 'llvm', '**', 'bin'), recursive=True)
    if os.name != 'nt':
        cands += sorted(glob.glob('/usr/lib/llvm-*/bin'), reverse=True) + ['/usr/local/bin', '/usr/bin']
    w = None if os.environ.get('DS_TEST_NO_LLVM') == '1' else shutil.which('clang-cl')
    if w:
        cands.append(os.path.dirname(os.path.realpath(w)))
        cands.append(os.path.dirname(w))
    best = None
    for c in cands:
        if all(os.path.isfile(os.path.join(c, t + EXE)) for t in ('clang-cl', 'lld-link', 'llvm-lib')):
            v, text = clang_version(c)
            if best is None or v > best[0]:
                best = (v, c, text)
    return best


def download_llvm():
    """Windows: LLVM's own release (.tar.zst, checked against its pinned sha256); only the tools the build
    uses and clang's headers are unpacked, into deps/llvm/<release folder>."""
    try:
        import zstandard
    except ImportError:
        say('  the zstandard package is missing: run SETUP.bat (it installs it into .venv).')
        return False
    url = LLVM_WIN_URL
    say(f'  downloading LLVM {LLVM_WIN_VERSION} (open source, 280 MB): {url}')
    os.makedirs(os.path.join(ROOT, 'deps'), exist_ok=True)
    # deps/llvm.tar.zst through .part (resumed after a cut, setup/dl.py), deleted once unpacked
    part = os.path.join(ROOT, 'deps', 'llvm.tar.zst')
    import dl
    try:
        dl.fetch(url, part, LLVM_WIN_SHA256, f'LLVM {LLVM_WIN_VERSION}', 'compiler', timeout=120)
    except progress.Failure as e:
        if progress.gui():
            progress.fail_from(e)
        say(f'  download failed: {e}')
        return False
    say('  unpacking clang-cl, lld-link, llvm-lib, llvm-rc, llvm-mt and clang\'s headers ...')
    # into deps/llvm.part, renamed to deps/llvm only when complete: a stopped run leaves nothing half
    final = os.path.join(ROOT, 'deps', 'llvm')
    dest = final + '.part'
    shutil.rmtree(dest, ignore_errors=True)
    want = {f'bin/{t}.exe' for t in LLVM_WIN_TOOLS}
    n = 0
    try:
        with open(part, 'rb') as f:
            # LLVM's archives use zstd's long mode (a window of up to 2 GB)
            rd = zstandard.ZstdDecompressor(max_window_size=2 ** 31).stream_reader(f)
            with tarfile.open(fileobj=rd, mode='r|') as t:
                for m in t:
                    parts = m.name.replace('\\', '/').split('/')
                    if len(parts) < 2 or '..' in parts or m.name.startswith(('/', '\\')):
                        continue
                    rel = '/'.join(parts[1:])
                    if not (rel in want or rel.startswith('lib/clang/') or rel == 'LICENSE.TXT'):
                        continue
                    if '/finclude/' in rel:   # Fortran modules: unused, and the longest paths (MAX_PATH)
                        continue
                    out = os.path.join(dest, *parts)
                    progress.check_cancel()
                    if m.isdir():
                        os.makedirs(out, exist_ok=True)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(out), exist_ok=True)
                        with t.extractfile(m) as src, open(out, 'wb') as dst:
                            shutil.copyfileobj(src, dst, 1 << 20)
                        n += 1
    except (OSError, tarfile.TarError, zstandard.ZstdError) as e:
        say(f'  unpacking LLVM failed: {e}')
        if isinstance(e, FileNotFoundError) and len(ROOT) > 90:
            say(f'  The folder path is long ({len(ROOT)} characters) and Windows limits paths to 260: move the')
            say('  folder somewhere short, such as C:\\Games\\DemonsSouls, and run the setup again.')
            if progress.gui():
                progress.fail('path_long', f'unpacking LLVM failed: the folder path is long ({len(ROOT)} characters)')
        if progress.gui():
            c = progress.classify(e)[0]
            progress.fail(c if c != 'internal' else 'compiler', f'unpacking LLVM failed: {e}')
        return False
    finally:
        if os.path.isfile(part):
            os.remove(part)
    got = {os.path.basename(p)[:-4] for p in glob.glob(os.path.join(dest, '*', 'bin', '*.exe'))}
    if not set(LLVM_WIN_TOOLS) <= got:
        say('  the LLVM download lacks ' + ', '.join(sorted(set(LLVM_WIN_TOOLS) - got)))
        if progress.gui():   # unpacked complete a moment ago: an antivirus took them
            progress.fail('quarantined', 'the LLVM tools ' + ', '.join(sorted(set(LLVM_WIN_TOOLS) - got)) +
                          ' are gone right after unpacking')
        return False
    shutil.rmtree(final, ignore_errors=True)
    progress.replace_retry(dest, final)
    say(f'  LLVM {LLVM_WIN_VERSION}: {n} files in {final}')
    return True


def pip_tool(name):
    """cmake / ninja from their pip packages (the module knows where its binary is, which still holds
    when the Python environment was moved, as inside the Linux AppImage), else from PATH."""
    try:
        if name == 'cmake':
            import cmake
            p = os.path.join(cmake.CMAKE_BIN_DIR, 'cmake' + EXE)
        else:
            import ninja
            p = os.path.join(ninja.BIN_DIR, 'ninja' + EXE)
        if os.path.isfile(p):
            return p
    except (ImportError, AttributeError):
        pass
    return shutil.which(name, path=os.path.dirname(sys.executable)) or shutil.which(name)


def find_xwin():
    cands = [os.environ.get('XWIN'), shutil.which('xwin'), os.path.join(ROOT, 'deps', 'xwin-bin', 'xwin' + EXE)]
    return next((c for c in cands if c and os.path.isfile(c)), None)


def download_xwin():
    """The xwin release for this OS from its GitHub page, checked against the release's sha256."""
    url = DEPS['deps']['xwin']['url' if os.name == 'nt' else 'url_linux']
    say(f'  downloading xwin {XWIN_VERSION} (open source, ~3 MB): {url}')
    import dl
    try:
        want = dl.fetch_bytes(url + '.sha256', name='xwin checksum').decode().split()[0].lower()
        data = dl.fetch_bytes(url, want, f'xwin {XWIN_VERSION}', timeout=120)
    except (progress.Failure, IndexError, UnicodeDecodeError) as e:
        if progress.gui():
            progress.fail_from(e)
        say(f'  download failed: {e}' if not isinstance(e, progress.Failure) or e.code != 'download_hash'
            else '  xwin download does not match its sha256; not using it')
        return None
    out = os.path.join(ROOT, 'deps', 'xwin-bin')
    os.makedirs(out, exist_ok=True)
    fd, tgz = tempfile.mkstemp(suffix='.tar.gz')
    with os.fdopen(fd, 'wb') as f:
        f.write(data)
    try:
        with tarfile.open(tgz) as t:
            m = next(m for m in t.getmembers() if m.isfile() and os.path.basename(m.name) == 'xwin' + EXE)
            with t.extractfile(m) as src, open(os.path.join(out, 'xwin' + EXE), 'wb') as dst:
                shutil.copyfileobj(src, dst)
    finally:
        os.remove(tgz)
    exe = os.path.join(out, 'xwin' + EXE)
    os.chmod(exe, 0o755)
    try:
        progress.check_written(exe, 'xwin')
    except progress.Failure as e:
        if progress.gui():
            progress.fail_from(e)
        say(f'  {e}')
        return None
    return exe


VCRUNTIME_DLLS = ('vcruntime140.dll', 'vcruntime140_1.dll')


def xwin_vcruntime(xwin):
    """xwin.exe (Rust, built with Visual C++) needs VCRUNTIME140.dll, which a clean Windows lacks (Windows Sandbox:
    "VCRUNTIME140.dll was not found"). Nothing is installed for it (NOTES fix 242): the copy that comes with the
    setup's own Python (python.org ships Microsoft's redistributable DLLs next to python.exe) is put next to our
    xwin.exe, where Windows looks first. False (and says why) when xwin cannot start for want of it."""
    if os.name != 'nt':
        return True
    here = os.path.dirname(os.path.abspath(xwin))
    ours = os.path.normcase(here) == os.path.normcase(os.path.join(ROOT, 'deps', 'xwin-bin'))
    srcs = [sys.base_prefix, os.path.dirname(sys.executable), os.path.join(ROOT, 'deps', 'python', 'tools')]
    for n in VCRUNTIME_DLLS:
        if os.path.isfile(os.path.join(here, n)) or not ours:
            continue
        src = next((os.path.join(d, n) for d in srcs if os.path.isfile(os.path.join(d, n))), None)
        if src:
            try:
                shutil.copyfile(src, os.path.join(here, n))
            except OSError as e:
                say(f'  could not copy {n} next to xwin.exe: {e}')
    sysdir = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32')
    if os.environ.get('DS_TEST_NO_VCRT') != '1' and os.path.isfile(os.path.join(sysdir, VCRUNTIME_DLLS[0])):
        return True
    if os.path.isfile(os.path.join(here, VCRUNTIME_DLLS[0])):
        return True
    say('  xwin.exe needs VCRUNTIME140.dll, which this PC does not have and which was not found next to the')
    say(f'  setup\'s Python either. Put Microsoft\'s vcruntime140.dll next to {xwin} and run this again.')
    if progress.gui():
        progress.fail('compiler', 'xwin.exe needs VCRUNTIME140.dll, which is neither on this PC nor next to the '
                      'setup\'s portable Python (deps\\python\\tools); nothing is installed for it',
                      missing='vcruntime140.dll')
    return False


def xwin_paths(sdk):
    """Include and library folders of an "xwin splat --use-winsysroot-style --preserve-ms-arch-notation"
    folder (the Visual Studio layout: VC/Tools/MSVC/<ver>, Windows Kits/10/{Include,Lib}/<ver>), and the
    MSVC version clang-cl should imitate (CRT 14.44 -> 19.44)."""
    def newest(pattern):
        found = sorted(glob.glob(os.path.join(sdk, *pattern)),
                       key=lambda p: [int(x) for x in re.findall(r'\d+', os.path.basename(p))])
        return found[-1] if found else os.path.join(sdk, *pattern).replace('*', '?')
    vc = newest(('VC', 'Tools', 'MSVC', '*'))
    inc_kit = newest(('Windows Kits', '10', 'Include', '*'))
    lib_kit = newest(('Windows Kits', '10', 'Lib', '*'))
    inc = [os.path.join(vc, 'include')] + [os.path.join(inc_kit, d) for d in ('ucrt', 'um', 'shared', 'winrt')]
    lib = [os.path.join(vc, 'lib', 'x64')] + [os.path.join(lib_kit, d, 'x64') for d in ('um', 'ucrt')]
    m = re.match(r'14\.(\d+)', os.path.basename(vc))
    return inc, lib, f'19.{m.group(1)}' if m else '19.40'


def licence_accepted():
    """The player accepted Microsoft's licence for the CRT + SDK: the launcher's tick (run.py
    --accept-microsoft-license sets DS_ACCEPT_MS_LICENSE=1). Then xwin gets --accept-license and asks nothing."""
    if os.environ.get('DS_ACCEPT_MS_LICENSE', '').strip() == '1':
        return True
    # accepted once already (xwin finished in this folder): "Remove everything but the game" deletes deps/xwin,
    # and the next update's build fetches it again without a licence screen to tick (runstate.LICENCE_MARK)
    return os.path.isfile(os.path.join(ROOT, 'deps', '.ms_licence_accepted'))


def xwin_sdk():
    """The Microsoft CRT + Windows SDK in deps/xwin, fetched once by xwin (about 1 GB to download,
    700 MB on disk). xwin itself asks you to accept Microsoft's license (the launcher asks with its tick)."""
    mark = os.path.join(XWIN_DIR, '.ds_done')
    if os.path.isfile(mark):
        return XWIN_DIR
    if os.environ.get('DS_XWIN_DIR'):   # your own "xwin splat" output: used as it is
        inc, lib, _ = xwin_paths(XWIN_DIR)
        missing = [p for p in inc + lib if not os.path.isdir(p)]
        if missing:
            say('  DS_XWIN_DIR is not an xwin splat --use-winsysroot-style folder (no ' + ', '.join(missing) + ')')
            return None
        return XWIN_DIR
    say('  The exe is built against Microsoft\'s C runtime and Windows SDK. They are not part of this')
    say('  repo: xwin (an open-source tool) downloads them from Microsoft to this PC, once. Microsoft')
    say(f'  allows that under its license ({XWIN_LICENSE}); xwin asks you to accept it.')
    accepted = licence_accepted()
    if progress.gui() and not accepted:   # before anything is downloaded from Microsoft
        progress.fail('licence_needed', 'Microsoft\'s licence for its C runtime and Windows SDK was not accepted',
                      url=XWIN_LICENSE)
    xwin = find_xwin() or download_xwin()
    if not xwin:
        say('  xwin is needed: get it from https://github.com/Jake-Shadle/xwin/releases and put it in')
        say(f'  {os.path.join(ROOT, "deps", "xwin-bin")} (or set XWIN=/path/to/xwin).')
        return None
    cache = os.path.join(ROOT, 'deps', 'xwin-cache')
    # the Visual Studio folder layout on every OS; xwin's symlinks fix the case of header names that
    # Microsoft's own headers spell differently (Linux), and need rights Windows does not give by default
    cmd = [xwin] + (['--accept-license'] if accepted else []) + [
           '--cache-dir', cache, '--arch', 'x86_64', '--variant', 'desktop', '--http-retry', '3',
           'splat', '--output', XWIN_DIR, '--use-winsysroot-style', '--preserve-ms-arch-notation']
    if os.name == 'nt':
        cmd.append('--disable-symlinks')
    if not xwin_vcruntime(xwin):
        return None
    shutil.rmtree(XWIN_DIR, ignore_errors=True)
    say('  > xwin splat (downloading the Microsoft CRT + SDK, a few minutes)')
    progress.msg('Downloading Microsoft\'s C runtime + Windows SDK with xwin (about 1 GB; a few minutes)',
                 phase='xwin')
    try:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL if progress.gui() else None)
        rc = wait_cancellable(p)
    except OSError as e:
        if not blocked(e, xwin):
            say(f'  could not run {xwin}: {e}')
            if progress.gui():
                progress.fail('quarantined' if isinstance(e, FileNotFoundError) else 'compiler',
                              f'could not run {xwin}: {e}')
        return None
    if rc:
        say('  xwin failed (see above); run the setup again to retry.')
        if progress.gui():
            progress.fail('network', 'xwin could not download Microsoft\'s C runtime + Windows SDK (see the log)',
                          host='download.visualstudio.microsoft.com', exit=rc)
        return None
    progress.msg('Microsoft\'s C runtime + Windows SDK are in deps/xwin', phase='xwin')
    shutil.rmtree(cache, ignore_errors=True)   # the downloaded packages, no longer needed
    inc, lib, _ = xwin_paths(XWIN_DIR)
    missing = [p for p in inc + lib if not os.path.isdir(p)]
    if missing:
        say('  xwin output is missing ' + ', '.join(missing))
        return None
    with open(mark, 'w') as f:
        f.write(f'xwin {XWIN_VERSION}\n')
    try:   # xwin ran to its end: the player accepted the licence (the tick, or xwin's own question)
        with open(os.path.join(ROOT, 'deps', '.ms_licence_accepted'), 'w', encoding='utf-8') as f:
            f.write(f'{XWIN_LICENSE}\n')
    except OSError:
        pass
    return XWIN_DIR


def job_cap():
    """A per-PC limit on parallel work (compiles and the lift's workers): DS_MAX_JOBS, else "max_jobs" in
    setup/local_config.json (this PC's own file, never in git or a release). For a PC whose power supply switches it
    off under full CPU load: fewer threads at once means less power. None = no limit."""
    v = os.environ.get('DS_MAX_JOBS')
    if not v:
        try:
            with open(os.path.join(ROOT, 'setup', 'local_config.json')) as f:
                v = json.load(f).get('max_jobs')
        except (OSError, ValueError, AttributeError):
            v = None
    try:
        return max(1, int(v)) if v else None
    except (TypeError, ValueError):
        return None


def default_jobs():
    """One compile per core, but no more than ~1 per 2.5 GB of free memory: the biggest lifted files need
    about that much (a Steam Deck has 16 GB for 8 threads; Windows Sandbox gets every host thread but its own
    RAM). Windows: 1 per 2 GB of installed RAM; Linux: 1 per 2.5 GB of MemAvailable."""
    n = os.cpu_count() or 4
    if os.name == 'nt':
        try:
            import ctypes

            class MEMORYSTATUSEX(ctypes.Structure):
                _fields_ = [('dwLength', ctypes.c_ulong), ('dwMemoryLoad', ctypes.c_ulong),
                            ('ullTotalPhys', ctypes.c_ulonglong), ('ullAvailPhys', ctypes.c_ulonglong),
                            ('ullTotalPageFile', ctypes.c_ulonglong), ('ullAvailPageFile', ctypes.c_ulonglong),
                            ('ullTotalVirtual', ctypes.c_ulonglong), ('ullAvailVirtual', ctypes.c_ulonglong),
                            ('ullAvailExtendedVirtual', ctypes.c_ulonglong)]
            st = MEMORYSTATUSEX()
            st.dwLength = ctypes.sizeof(st)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(st)):
                # by installed RAM (2 GB per compile): the page file grows as needed and most files need far
                # less than the biggest, so free memory right now would be too strict (a 64 GB PC: 32 jobs)
                n = max(1, min(n, int(st.ullTotalPhys / (2 * 1024 ** 3))))
        except (OSError, AttributeError, ValueError):
            pass
    else:
        try:
            with open('/proc/meminfo') as f:
                kb = next(int(l.split()[1]) for l in f if l.startswith('MemAvailable:'))
            n = max(1, min(n, int(kb / (2.5 * 1024 * 1024))))
        except (OSError, StopIteration, ValueError):
            pass
    cap = job_cap()
    return min(n, cap) if cap else n


def ensure_compiler():
    """The protocol's 'compiler' step on its own: 'vs' (Visual Studio 2022 + LLVM are installed and used),
    'portable' (LLVM + xwin's CRT/SDK in deps/, downloaded now when missing) or None (could not; said why).
    build() checks the same again and finds it all there."""
    if not use_xwin():
        t = tools()
        if t is None:
            return None
        if t != 'portable':
            return 'vs'
    llvm = find_llvm_cross()
    if (not llvm or llvm[0] < MIN_CLANG) and os.name == 'nt':
        if progress.gui():   # under the launcher: the licence before the first byte from anywhere (LLVM is 280 MB)
            if not licence_accepted() and not os.path.isfile(os.path.join(XWIN_DIR, '.ds_done')):
                progress.fail('licence_needed', 'Microsoft\'s licence for its C runtime and Windows SDK was not '
                              'accepted', url=XWIN_LICENSE)
        if not download_llvm():
            return None
        llvm = find_llvm_cross()
    if not llvm or llvm[0] < MIN_CLANG:
        return None
    if not pip_tool('cmake') or not pip_tool('ninja'):
        say('  CMake / Ninja missing: pip install cmake ninja (the setup normally does).')
        return None
    return 'portable' if xwin_sdk() else None


def lost_tool(cache):
    """The ninja or compiler folder a CMakeCache.txt names that is no longer there: that build folder can only be
    configured afresh. (The AppImage's mount path of an earlier start, NOTES 489; a moved folder.)"""
    try:
        with open(cache, encoding='utf-8', errors='replace') as f:
            text = f.read()
    except OSError:
        return None
    for name in ('CMAKE_MAKE_PROGRAM', 'DS_LLVM_BIN'):
        m = re.search(r'(?m)^' + name + r':[A-Z]+=(.+?)\s*$', text)
        if m and os.path.isabs(m.group(1)) and not os.path.exists(m.group(1)):
            return m.group(1)
    return None


def configure_afresh(bdir):
    for f in ('CMakeCache.txt', 'build.ninja'):
        if os.path.isfile(os.path.join(bdir, f)):
            os.remove(os.path.join(bdir, f))
    shutil.rmtree(os.path.join(bdir, 'CMakeFiles'), ignore_errors=True)


def build_xwin(jobs=None, targets=(), runtime_only=False, plan_only=False):
    """runtime_only: just ps3recomp's runtime library (deps/ps3recomp on its own, port/build_runtime),
    no game code -- a quick check of the toolchain that needs no disc (the Linux CI job runs it)."""
    llvm = find_llvm_cross()
    if (not llvm or llvm[0] < MIN_CLANG) and os.name == 'nt' and download_llvm():
        llvm = find_llvm_cross()
    if not llvm or llvm[0] < MIN_CLANG:
        if os.name == 'nt':
            say(f'  clang-cl + lld-link (LLVM {MIN_CLANG} or newer) are needed. Run SETUP.bat again to retry the')
            say('  portable compiler download (check the internet connection), or set DS_LLVM_DIR to an LLVM you')
            say('  have (or DS_XWIN=0 with Visual Studio 2022\'s C++ tools + LLVM).')
            return 1
        say(f'  clang-cl + lld-link (LLVM {MIN_CLANG} or newer) are needed. The Linux AppImage brings them;')
        say('  from a git checkout install your distribution\'s clang and lld packages (Debian/Ubuntu:')
        say('  clang lld llvm, Fedora: clang lld llvm, Arch: clang lld llvm) or set DS_LLVM_DIR.')
        return 1
    ver, bindir, ver_text = llvm
    cmake, ninja = pip_tool('cmake'), pip_tool('ninja')
    if not cmake or not ninja:
        say('  CMake / Ninja missing: pip install cmake ninja (the setup normally does).')
        return 1
    sdk = xwin_sdk()
    if not sdk:
        return 1
    say(f'  compiler: {ver_text} ({bindir}), Microsoft CRT/SDK from xwin ({sdk})')
    inc, lib, msc = xwin_paths(sdk)
    env = dict(os.environ, INCLUDE=';'.join(inc), LIB=';'.join(lib))
    env.pop('EXTERNAL_INCLUDE', None)
    jobs = int(jobs or default_jobs())
    toolchain = fwd(os.path.join(ROOT, 'setup', 'clang-cl-xwin.cmake'))
    bdir = os.path.join(ROOT, 'port', 'build_runtime') if runtime_only else BUILD
    cache = os.path.join(bdir, 'CMakeCache.txt')
    if os.path.isfile(cache) and toolchain not in open(cache, errors='replace').read():
        if os.path.isfile(PORTABLE_MARK) and not runtime_only:
            # built with Visual Studio before, and the portable compiler chosen now: configure afresh
            say(f'  {bdir} was built with Visual Studio before: building it again with the portable compiler')
            configure_afresh(bdir)
        else:
            say(f'  {bdir} was configured with another toolchain (Visual Studio?). Delete that folder')
            say('  (or set DS_XWIN=0) and build again.')
            return 1
    lost = lost_tool(cache)
    if lost:
        say(f'  the last build used tools that are gone ({lost}): everything compiles once more')
        configure_afresh(bdir)
    avx2 = want_avx2()
    flag = '-DDS_AVX2=' + ('ON' if avx2 else 'OFF')
    if not avx2 and not runtime_only:
        say('  CPU without AVX2 (or DS_AVX2=0): building the SPU code without it')
    ps3recomp = fwd(os.path.join(ROOT, 'deps', 'ps3recomp'))
    first = not os.path.isfile(os.path.join(bdir, 'DemonsSoulsRecomp' + EXE))   # no program yet: the first build
    if not os.path.isfile(os.path.join(bdir, 'build.ninja')):
        cfg = [cmake, '-S', ps3recomp if runtime_only else fwd(os.path.join(ROOT, 'project')),
               '-B', fwd(bdir), '-G', 'Ninja',
               f'-DCMAKE_MAKE_PROGRAM={fwd(ninja)}', f'-DCMAKE_TOOLCHAIN_FILE={toolchain}',
               f'-DDS_LLVM_BIN={fwd(bindir)}', f'-DDS_MSVC_COMPAT={msc}',
               # static C runtime: Wine/Proton then needs none of the Visual C++ DLLs
               '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
               '-DCMAKE_BUILD_TYPE=Fast', f'-DPython3_EXECUTABLE={fwd(sys.executable)}']
        if not runtime_only:
            cfg += ['-DDS_BOOT_HARNESS=ON', f'-DPS3RECOMP_DIR={ps3recomp}',
                    f'-DRECOMP_DIR={fwd(os.path.join(ROOT, "port", "recompiled"))}',
                    f'-DSPU_DIR={fwd(os.path.join(ROOT, "port", "spu"))}', flag, *perf_flags(avx2)]
    elif runtime_only:
        cfg = None
    else:   # existing build: a quick CMake re-run; the SPU code rebuilds only when the choice changed
        cfg = [cmake, flag, *perf_flags(avx2), fwd(bdir)]
    if cfg and run_quiet(cfg, env=env, what='configuring'):
        return 5
    if runtime_only:
        targets = targets or ['ps3recomp_runtime']
    else:
        show_plan(ninja, bdir, env, targets, jobs, first, always=plan_only)
        if plan_only:
            return 0
    rc = run_quiet([ninja, '-C', bdir, '-j', str(jobs), *targets], env=env)
    if runtime_only:
        say('\n  runtime library built' if rc == 0 else '\n  runtime library build FAILED')
        return rc
    return finish(rc, avx2)


def fix_future_times():
    """Files dated in the future (a ZIP made in another time zone: ZIP times have no zone, so GitHub's
    UTC-made archives unpack hours ahead west of UTC) make CMake re-run itself until ninja gives up
    ("manifest 'build.ninja' still dirty after 100 tries"). Date them now. Only this repo's own files;
    game/, port/, deps/ and the rest are made on this PC."""
    now = time.time()
    skip = {'game', 'game_remaster', 'game_mod', 'game_bossrush', 'game_coop', 'updates', 'bossrush', 'port', 'deps', '.venv', '.git',
            'logs', 'perf', 'hdd0', 'hdd1', 'gamedata', 'captures', 'dev_flash', 'no_flash',
            'mods', 'game_mods', 'game_random', 'random'}
    n = 0
    for d, dirs, files in os.walk(ROOT):
        if d == ROOT:
            dirs[:] = [x for x in dirs if x not in skip]
        for f in files:
            p = os.path.join(d, f)
            try:
                if os.stat(p).st_mtime > now + 120:
                    os.utime(p, (now, now))
                    n += 1
            except OSError:
                pass
    if n:
        say(f'  {n} file(s) from the download were dated in the future (another time zone): dated now')
    return n


def run_quiet(cmd, env=None, what='compiling'):
    """Run a build command showing one progress line ("compiling 47/322 (15%) - 3:12", from ninja's [n/N] lines)
    instead of the compiler's warnings, which are harmless but scare people. A failed step (ninja's FAILED:, or an
    error line) is shown in full. Everything goes to logs/build_last.txt. DS_BUILD_VERBOSE=1: the old full output."""
    LAST_RUN.clear()
    if os.environ.get('DS_BUILD_VERBOSE') == '1' and not progress.jsonl():
        cpu_ramp()
        return subprocess.run(cmd, env=env).returncode
    os.makedirs(os.path.join(ROOT, 'logs'), exist_ok=True)
    logp = os.path.join(ROOT, 'logs', 'build_last.txt')
    LAST_RUN['log'] = logp
    t0 = time.time()
    state = {'line': f'  {what} ...', 'shown': False}
    lock = threading.Lock()
    # under the launcher: no \r progress line (it would arrive as one line per tick); ninja's [n/N] become
    # progress events of the current step ('build') instead, and the error lines stay plain lines
    events = progress.jsonl()
    sid = progress.current_step() or 'build'

    def show(final=False):
        if events:
            return
        el = int(time.time() - t0)
        text = f"{state['line']}  -  {el // 60}:{el % 60:02d}"
        sys.stdout.write('\r' + text.ljust(78) + ('\n' if final else ''))
        sys.stdout.flush()
        state['shown'] = not final

    def above(text):   # a line of its own, then the progress line again under it
        with lock:
            if events:
                sys.stdout.write(text.rstrip('\n') + '\n')
                sys.stdout.flush()
                return
            if state['shown']:
                sys.stdout.write('\r' + ' ' * 79 + '\r')
            sys.stdout.write(text.rstrip('\n') + '\n')
            show()

    done = threading.Event()

    def tick():   # the elapsed time keeps moving while one big file compiles for minutes
        while not done.wait(1.0):
            with lock:
                show()
            if progress.cancelled() and not state.get('killed'):   # the launcher's Cancel: stop ninja + compiles
                state['killed'] = True
                kill_tree(p)

    cpu_ramp()   # the compiles start on a few cores, all of them a few seconds later
    try:
        p = subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             stdin=subprocess.DEVNULL if progress.gui() else None)
    except OSError as e:
        if not blocked(e, cmd[0]):
            say(f'  could not run {cmd[0]}: {e}')
        return 1
    th = threading.Thread(target=tick, daemon=True)
    th.start()
    errors = 0
    loud = False   # inside a failed step's output (from FAILED: to the next [n/N] line)
    tail = []
    with open(logp, 'w', encoding='utf-8', errors='replace') as log:
        for b in p.stdout:
            line = b.decode('utf-8', 'replace').rstrip('\r\n')
            log.write(line + '\n')
            tail = (tail + [line])[-40:]
            m = re.match(r'\[(\d+)/(\d+)\]', line)
            if m:
                loud = False
                n, total = int(m.group(1)), int(m.group(2))
                if events and what == 'compiling':
                    progress.progress(sid, n, total, 'objects')
                with lock:
                    state['line'] = f'  {what} {n}/{total} ({100 * n // max(total, 1)}%)'
                    show()
                continue
            if progress.classify_text(line) == 'disk_space':
                LAST_RUN['disk_full'] = True
            if line.startswith('FAILED:') or line.startswith('ninja: error') or line.startswith('CMake Error'):
                loud = True
            is_err = re.search(r'(?:^|[\s:)])(?:fatal )?error(?: [A-Z]+\d+)?:', line)
            if is_err and 'first_error' not in LAST_RUN:
                LAST_RUN['first_error'] = line.strip()[:500]
            if loud or is_err:
                errors += 1
                above('  ' + line)
    rc = p.wait()
    done.set()
    th.join()
    with lock:
        show(final=True)
    if state.get('killed'):
        progress.check_cancel()   # exits 2 with the 'cancelled' error
    if rc and not errors:   # failed without an error line we recognised: show the end of the output
        for l in tail[-25:]:
            say('  ' + l)
    if rc:
        say(f'  the full build output is in {logp}')
    return rc


def build(jobs=None, targets=(), plan_only=False):
    """plan_only: configure and say what the build would compile (the buildplan event), compile nothing."""
    fix_future_times()
    if use_xwin():
        return build_xwin(jobs, targets, plan_only=plan_only)
    t = tools()
    if t == 'portable':
        return build_xwin(jobs, targets, plan_only=plan_only)
    if not t:
        say('  Missing build tools -- see README.md, "What you need".')
        return 1
    vcvars, (ver, llvm, ver_text), cmake, ninja = t
    say(f'  compiler: {ver_text} ({llvm})')
    jobs = int(jobs or default_jobs())
    L = fwd(llvm)
    lines = ['@echo off', f'call "{vcvars}" >nul || exit /b 4',
             f'set "PATH={os.path.dirname(cmake)};{os.path.dirname(ninja)};{llvm};%PATH%"']
    if not os.path.isfile(os.path.join(BUILD, 'build.ninja')):
        cfg = [f'"{cmake}"', '-S', f'"{fwd(os.path.join(ROOT, "project"))}"', '-B', f'"{fwd(BUILD)}"',
               '-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM="{fwd(ninja)}"',
               '-DCMAKE_BUILD_TYPE=Fast', '-DDS_BOOT_HARNESS=ON',
               f'-DPS3RECOMP_DIR="{fwd(os.path.join(ROOT, "deps", "ps3recomp"))}"',
               f'-DRECOMP_DIR="{fwd(os.path.join(ROOT, "port", "recompiled"))}"',
               f'-DSPU_DIR="{fwd(os.path.join(ROOT, "port", "spu"))}"',
               f'-DPython3_EXECUTABLE="{fwd(sys.executable)}"',
               f'-DCMAKE_C_COMPILER="{L}/clang-cl.exe"', f'-DCMAKE_CXX_COMPILER="{L}/clang-cl.exe"',
               f'-DCMAKE_LINKER="{L}/lld-link.exe"']
        if os.path.isfile(os.path.join(llvm, 'llvm-rc.exe')):
            cfg.append(f'-DCMAKE_RC_COMPILER="{L}/llvm-rc.exe"')
        if os.path.isfile(os.path.join(llvm, 'llvm-lib.exe')):
            cfg.append(f'-DCMAKE_AR="{L}/llvm-lib.exe"')
        lines.append(' '.join(cfg) + ' || exit /b 5')
    else:
        cfg = None
    avx2 = want_avx2()
    flag = '-DDS_AVX2=' + ('ON' if avx2 else 'OFF')
    perf = ' '.join(perf_flags(avx2))
    if cfg:
        lines[-1] = lines[-1].replace(' || exit /b 5', f' {flag} {perf} || exit /b 5')
    else:   # existing build: a quick CMake re-run; the SPU code rebuilds only when the choice changed
        lines.append(f'"{cmake}" {flag} {perf} "{fwd(BUILD)}" >nul || exit /b 5')
    if not avx2:
        say('  CPU without AVX2 (or DS_AVX2=0): building the SPU code without it')
    # two runs of the same environment: CMake (so that ninja's plan is the one the build will follow), then the
    # plan shown to the person waiting (ninja -n: big updates are announced before they start), then ninja
    prelude = lines[:3]
    first = not os.path.isfile(os.path.join(BUILD, 'DemonsSoulsRecomp' + EXE))
    rc = run_bat(lines + ['exit /b 0'], 'configuring')
    if rc:
        return finish(rc, avx2, full=not targets)
    show_plan(ninja, BUILD, None, targets, jobs, first, always=plan_only)
    if plan_only:
        return 0
    rc = run_bat(prelude + [f'"{ninja}" -C "{BUILD}" -j {jobs} {" ".join(targets)}', 'exit /b %errorlevel%'])
    return finish(rc, avx2, full=not targets)


def run_bat(lines, what='compiling'):
    """The lines as a temporary .bat (the Visual Studio environment is set by one of them), run like any build step."""
    fd, bat = tempfile.mkstemp(suffix='.bat', prefix='ds_build_')
    with os.fdopen(fd, 'w') as f:
        f.write('\r\n'.join(lines) + '\r\n')
    try:
        return run_quiet(['cmd', '/d', '/c', bat], what=what)
    finally:
        os.remove(bat)


def ninja_plan_text(ninja, bdir, targets=(), env=None):
    """What "ninja -n" says for this build folder, as text ('' when it cannot be asked).
    A plain "ninja -n" is useless here: the project's CMake globs its sources (CONFIGURE_DEPENDS), which adds an
    always-dirty "re-check the globs" step, and a dry run then stops after "re-running CMake" without listing a
    single compile. A copy of the manifest under another name has no such rule (ninja rebuilds only the file it
    was told to read), so the dry run walks the real graph. CMake has just run (the configure step before this),
    so the copy is current."""
    plan = os.path.join(bdir, 'plan.ninja')
    try:
        shutil.copyfile(os.path.join(bdir, 'build.ninja'), plan)
        r = subprocess.run([ninja, '-C', bdir, '-n', '-f', 'plan.ninja', *targets], env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=180, stdin=subprocess.DEVNULL)
        return r.stdout.decode('utf-8', 'replace') if r.returncode == 0 else ''
    except (OSError, subprocess.SubprocessError):
        return ''
    finally:
        try:
            os.remove(plan)
        except OSError:
            pass


def plan_event(plan, lines, jobs, first, total_chunks=None):
    """The protocol's buildplan event from build_plan's numbers (the launcher's "this build compiles ..." line)."""
    import build_plan
    return progress.emit('buildplan', compiles=plan['compiles'], chunks=plan['chunks'], spu=plan['spu'],
                         steps=plan['steps'], total_chunks=total_chunks,
                         minutes=int(round(build_plan.minutes(plan, jobs))), jobs=int(jobs),
                         big=build_plan.is_big(plan, jobs), first=bool(first),
                         text='\n'.join(l.strip() for l in lines))


def show_plan(ninja, bdir, env, targets, jobs, first, always=False):
    """What this build will compile, said before it starts (setup/build_plan.py), and the buildplan event. A big
    build gets a warning with a time guess. Only informs: any trouble here (an old ninja, a slow disk) is silent,
    and DS_BUILD_PLAN=0 turns it off (not for --plan-only, whose whole point it is: always)."""
    if os.environ.get('DS_BUILD_PLAN') == '0' and not always:
        return
    try:
        import build_plan
        text = ninja_plan_text(ninja, bdir, targets, env)
        if not text:
            if always:
                progress.emit('buildplan', compiles=None, text='The build plan could not be read (ninja -n).')
            return
        recomp = os.path.join(ROOT, 'port', 'recompiled')
        plan, lines = build_plan.preview(text, recomp, jobs, first)
        for l in lines:
            say(l)
        plan_event(plan, lines, jobs, first, build_plan.count_chunks(recomp))
    except Exception:   # noqa: BLE001 -- an extra, never a reason to stop the build
        if always:
            progress.emit('buildplan', compiles=None, text='The build plan could not be read.')


def finish(rc, avx2, full=True):
    if rc == 0:   # linked a moment ago: an antivirus may have taken it (protocol code quarantined)
        exe = os.path.join(BUILD, 'DemonsSoulsRecomp' + EXE)
        if os.path.exists(os.path.dirname(exe)) and full:
            try:
                progress.check_written(exe, 'DemonsSoulsRecomp' + EXE)
            except progress.Failure as e:
                if progress.gui():
                    progress.fail_from(e)
                say(f'  {e}')
                return 1
    if rc == 0 and full:   # only a whole build: "BUILD.bat <target>" may leave the exe as it was
        os.makedirs(BUILT, exist_ok=True)
        for n in PATCHES:
            shutil.copyfile(os.path.join(ROOT, 'patches', n), os.path.join(BUILT, n))
        # which release the build was made from (run.py status: "built")
        try:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import runstate
            with open(os.path.join(BUILT, 'VERSION'), 'w', encoding='utf-8') as f:
                f.write(runstate.kit_version(ROOT) + '\n')
        except OSError:
            pass
    if rc == 0:
        marker = os.path.join(BUILD, 'no_avx2.txt')
        if avx2:
            if os.path.isfile(marker):
                os.remove(marker)
        else:
            with open(marker, 'w') as f:
                f.write('Built without AVX2 (setup/build.py); PLAY.bat does not require it.\n')
        v3 = os.path.join(BUILD, 'v3.txt')   # which build this is (the exe itself checks the CPU: DS_REQUIRE_V3)
        if want_v3(avx2):
            with open(v3, 'w') as f:
                f.write('Built for x86-64-v3 (setup/build.py, NOTES fix 324, DES_MARCH=1); BUILD.bat without DES_MARCH builds without.\n')
        elif os.path.isfile(v3):
            os.remove(v3)
        say(f'\n  built {os.path.join(BUILD, "DemonsSoulsRecomp.exe")}')
        kbm_icons()
        sdl2_dll()
    return rc


def kbm_icons():
    """Keyboard / mouse button icons (docs/NOTES.md fix 91): tools/kbm_icons.py draws them into textures/kbm from
    this PC's copy of the game, once, and again when the script's art changes (its VERSION) or the key bindings
    (launcher.ini [controls], fix 103; the launcher also redraws them before Play). Never stops the build:
    without them the game shows the PS3 buttons as before."""
    out = os.path.join(ROOT, 'textures', 'kbm')
    usr = os.path.join(ROOT, 'game', 'PS3_GAME', 'USRDIR')
    try:
        if not os.path.isdir(usr):
            return
        try:
            import PIL  # noqa: F401
        except ImportError:   # a setup from before fix 91 (setup/requirements.txt has it now)
            say('  installing Pillow (draws the keyboard / mouse button icons) ...')
            subprocess.run([sys.executable, '-m', 'pip', 'install', '--no-cache-dir', '--disable-pip-version-check',
                            '-q', 'Pillow>=10'],
                           check=True, stdin=subprocess.DEVNULL)
        sys.path.insert(0, os.path.join(ROOT, 'tools'))
        import kbm_icons as k
        if not k.up_to_date(out):
            n = k.make(usr, out)
            say(f'  keyboard / mouse button icons: {n} of 3 made in {out}')
        xo = os.path.join(ROOT, 'textures', 'xbox')   # the Xbox pad's icons (fix 163), shown while one is used
        if not k.xbox_up_to_date(xo):
            n = k.make(usr, xo, xbox=True)
            say(f'  Xbox controller button icons: {n} of 3 made in {xo}')
        n = k.ui_font(usr)   # the trophy popup's letters (fix 227)
        if n:
            say(f'  trophy popup font: {n} letters')
    except Exception as e:   # noqa: BLE001 -- an optional extra
        say(f'  keyboard / mouse button icons not made ({e}); the game shows the PS3 buttons')


def sdl2_dll():
    """Windows: SDL2.dll beside the exe, for PlayStation pads without DS4Windows or Steam Input (docs/NOTES.md
    fix 332). SDL's own release, pinned in deps.json; SDL2.dll is kept in deps/sdl2. Optional: without it the
    game has XInput, keyboard and mouse, so a failed download never stops the build."""
    if os.name != 'nt' or not os.path.isdir(BUILD):   # the Proton kit built on Linux leaves pads to Steam
        return
    pin = DEPS['deps']['sdl2']
    kept = os.path.join(ROOT, *pin['dest'].split('/'), 'SDL2.dll')

    def good(path):
        if not os.path.isfile(path):
            return False
        with open(path, 'rb') as f:
            return hashlib.sha256(f.read()).hexdigest() == pin['dll_sha256']
    try:
        if not good(kept):
            import dl
            os.makedirs(os.path.dirname(kept), exist_ok=True)
            zipped = os.path.join(os.path.dirname(kept), 'SDL2.zip')
            say(f'  downloading {pin["name"]} (PlayStation pads, open source, 1 MB): {pin["url"]}')
            dl.fetch(pin['url'], zipped, pin['sha256'], pin['name'], tries=2, timeout=30)
            with zipfile.ZipFile(zipped) as z, open(kept + '.part', 'wb') as f:
                f.write(z.read('SDL2.dll'))
            os.replace(kept + '.part', kept)
            os.remove(zipped)
        if not good(kept):
            raise OSError('SDL2.dll does not match its checksum')
        out = os.path.join(BUILD, 'SDL2.dll')
        if not good(out):
            shutil.copyfile(kept, out)
    except Exception as e:   # noqa: BLE001 -- an optional extra
        if isinstance(e, progress.Failure) and e.code == 'cancelled':
            raise
        say(f'  SDL2.dll not set up ({e}); PlayStation pads then need DS4Windows or Steam Input')


def sync_patches():
    """An update of this repo since SETUP.bat: re-apply the patches that changed (setup/patch_sync.py).
    When one cannot be re-applied in place (a copy without git history, or an update that stopped
    halfway), redo that SETUP.bat step here: ps3recomp set up again (step 3), or the game code
    recompiled from the extracted EBOOT.elf (steps 4 + 5, a few minutes). Returns False only when that
    needs SETUP.bat itself (no extracted game)."""
    import patch_sync
    import setup as S
    if patch_sync.sync_runtime(S.PS3RECOMP_COMMIT) == 'redo':
        say('  setting up ps3recomp again (what SETUP.bat step 3 does) ...')
        mark = os.path.join(S.PS3RECOMP, '.ds_patched')
        if os.path.isfile(mark):
            os.remove(mark)
        S.step_ps3recomp()
    if patch_sync.sync_lifted(S.lift_inputs()) == 'relift':
        if S.find_eboot_elf() is None:
            say(f'  Run {os.environ.get("DS_SETUP_NAME") or "SETUP.bat"} to bring this setup up to date (it keeps the game files).')
            return False
        say('  recompiling the game code from your EBOOT.elf (what SETUP.bat steps 4 + 5 do) ...')
        mark = os.path.join(S.PORT, '.lifted')
        if os.path.isfile(mark):
            os.remove(mark)
        S.step_lift()
    return True


if __name__ == '__main__':
    no_quickedit()
    a = sys.argv[1:]
    jobs = None
    if '--jobs' in a:
        i = a.index('--jobs'); jobs = a[i + 1]; del a[i:i + 2]
    if '--runtime-only' in a:   # toolchain check without the game (cross toolchain only)
        a.remove('--runtime-only')
        sys.exit(build_xwin(jobs, a, runtime_only=True))
    if '--sync-only' in a:   # run.py update --install: the new patches applied by the new code, no build
        sys.exit(0 if sync_patches() else 1)
    if not sync_patches():
        sys.exit(1)
    rc = build(jobs, a)
    if rc == 0 and not a:   # a whole build (BUILD.bat, and so every update): what only the setup needed goes
        import cleanup
        cleanup.safe_run(root=ROOT)
    sys.exit(rc)
