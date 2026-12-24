"""Tests for the wakes between PPU and SPU threads on Linux and Android (DES_WAKE_FAST, NOTES fix 461): made-up data only, no game runs.

  python3 tools/tests/test_wake_fast.py

Needs a C++ compiler (clang++ or clang-cl, or $CXX) and the runtime's folder with the fix (deps/ps3recomp, or $DES_TEST_DEPS). The runtime's
own text is compiled: WaitOnAddress, the lock-line lock and the holder walk, the SPU waits, the PPU's stwcx., event queues
and semaphores. On Linux with the real kernel; on Windows its Linux side with a model of futex and pthread (test_wake_fast.h). Both ways
of the switch, four cores, lowest priority. Three faults are made on purpose and have to be found.
DES_TEST_BUILD=<file> only builds, with $CXX (say, the NDK's clang++ with its --target), for a run on a device by hand.
"""
import os
import re
import shlex
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from test_break_native import compiler    # noqa: E402

IDLE = {'creationflags': 0x40} if sys.platform == 'win32' else {'preexec_fn': lambda: os.nice(19)}
CXX = shlex.split(os.environ['CXX'], posix=os.name != 'nt') if os.environ.get('CXX') else [compiler()] if compiler() else None
DEPS = os.environ.get('DES_TEST_DEPS') or os.path.join(ROOT, 'deps', 'ps3recomp')
RT = os.path.join(DEPS, 'runtime')
EMPTY = ('pthread.h', 'sched.h', 'unistd.h', 'signal.h', 'sys/syscall.h', 'sys/mman.h', 'sys/auxv.h')
RELEASE = '__atomic_store_n(&g_lockline_word, 0, __ATOMIC_RELEASE);'
WAKES = '    for (int i = 0; i < n; i++) ps3_futex_wake(wake[i], INT_MAX);\n'
NO_LOADER = '__attribute__((weak)) void ppu_resv_break_line(uint32_t ea) { (void)ea; }'
SECONDS = os.environ.get('DES_TEST_SECONDS', '2')


def text(*p):
    with open(os.path.join(RT, *p), 'rb') as h:
        return h.read().decode('utf-8').replace('\r\n', '\n')


def cut(t, a, b):
    assert t.count(a) == 1, a
    i = t.index(a)
    return t[i:t.index(b, i)]


def resv():
    """The reservation list, ppu_stwcx32 and ppu_stdcx64 of ppu_loader.cpp, as C; the test sees when a reservation lock is held."""
    t = text('ppu', 'ppu_loader.cpp')
    r = cut(t, '#define PPU_RESV_MAX', '/* Where every guest thread is') + cut(t, 'extern "C" void ppu_resv_break_line(', '\n}\n') + '\n}\n'
    r += cut(t, 'static inline volatile LONG* resv_slot(', '/* ---- page-guard watchpoint')
    return r.replace('extern "C" ', '').replace('spu_lockline_lock();', '{ spu_lockline_lock(); test_lock_held(1); }').replace('resv_lock(L);', 'resv_lock(L); t_resv_lock = 1;') \
        .replace('resv_unlock(L);', '{ t_resv_lock = 0; resv_unlock(L); }')


def ready():
    return bool(CXX) and os.path.isfile(os.path.join(RT, 'platform', 'win32_compat.h')) and 'DES_WAKE_FAST' in text('platform', 'win32_compat.h')


def build(tmp, exe, fault=None):
    """The runtime's text, as it is or with one fault, and the test around it."""
    ch = text('spu', 'spu_channels.c')
    files = {
        'pl.inc': cut(text('platform', 'win32_compat.c'), '#define PL_BUCKETS 64', '/* ----'),
        # where the lock is given back the test notes it: a wake before that is one under the lock
        'spu_coherency_copy.inc': text('spu', 'spu_coherency.c').replace(RELEASE, 'test_lock_held(0); ' + RELEASE)
        .replace(WAKES, '    if (t_resv_lock) __atomic_fetch_add(&g_under_resv, n, __ATOMIC_RELAXED);\n' + WAKES)
        .replace(NO_LOADER, 'void ppu_resv_break_line(uint32_t ea);'),
        'resv.inc': resv(),
        'ch_wake.inc': cut(ch, '/* PS3_FTRACE_DETAIL (NOTES fix 371): the host thread whose store', '/* PS3_FTRACE: when this SPU thread last left'),
        'ch_wait.inc': cut(ch, 'static volatile int s_lrw_state;', '/* ===========================================================================\n * Channel read (returns'),
        'syscalls/sys_event_copy.c': text('syscalls', 'sys_event.c'),
        'syscalls/sys_semaphore_copy.c': text('syscalls', 'sys_semaphore.c'),
    }
    if fault:
        name, old, new = fault
        assert files[name].count(old) == 1, old
        files[name] = files[name].replace(old, new)
    win = sys.platform == 'win32' and not any('--target' in a for a in CXX)
    if win:
        files.update({'empty/' + n: '#pragma once\n' for n in EMPTY})
    for n, t in files.items():
        p = os.path.join(tmp, n)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'w', encoding='utf-8', newline='\n') as h:
            h.write(t)
    inc = ['-I' + tmp] + (['-I' + os.path.join(tmp, 'empty')] if win else []) + ['-I' + HERE] + [
        '-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'spu'), ('runtime', 'syscalls'), ('runtime', 'ppu'), ('runtime', 'platform'))]
    front = os.path.join(HERE, 'test_wake_fast.h')
    cl = 'clang-cl' in os.path.basename(CXX[0])
    if cl:
        cc = [CXX[0], '/nologo', '-w', '-O2', '-clang:-std=gnu17', '-D_CRT_SECURE_NO_WARNINGS', '-clang:-fno-strict-aliasing', '-FI' + front] + CXX[1:]
        cxx = [CXX[0], '/nologo', '-w', '-O2', '/EHsc', '-std:c++20', '-D_CRT_SECURE_NO_WARNINGS'] + CXX[1:]
        out, link = (lambda o: ['/Fo' + o]), (lambda objs: CXX + ['/nologo'] + objs + ['/Fe' + exe, '/link', '/FORCE:MULTIPLE'])   # weak data
    else:
        c = re.sub(r'clang\+\+', 'clang', CXX[0]).replace('g++', 'gcc')
        cc = [c] + CXX[1:] + ['-w', '-O2', '-std=gnu17', '-D_GNU_SOURCE', '-fno-strict-aliasing', '-pthread', '-include', front]
        cxx = CXX + ['-w', '-O2', '-std=gnu++20', '-pthread'] + (['-D_CRT_SECURE_NO_WARNINGS'] if win else [])
        out, link = (lambda o: ['-o', o]), (lambda objs: CXX + objs + ['-pthread', '-o', exe] + (['-static-libstdc++'] if not win else ['-lsynchronization', '-Wl,--allow-multiple-definition']))
    jobs = [(cxx, os.path.join(HERE, 'test_wake_fast.cpp')), (cc, os.path.join(HERE, 'test_wake_fast.c'))]
    jobs += [(cc, os.path.join(tmp, 'syscalls', n)) for n in ('sys_event_copy.c', 'sys_semaphore_copy.c')]
    objs = []
    for k, (tool, src) in enumerate(jobs):
        objs.append(os.path.join(tmp, '%d.o' % k))
        run(tool + inc + ['-c', src] + out(objs[-1]))
    run(link(objs))


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', **IDLE)
    if r.returncode:
        raise AssertionError((r.stdout + r.stderr)[-6000:])


ENV = {'SPU_LR_WAIT_POLL_MS': '1000', 'SPU_LR_WAIT_MAX_MS': '1000', 'SPU_LR_WAIT_SPIN_US': '0', 'SPU_POLL_WAIT': '1',
       'SPU_POLL_SPIN_US': '0', 'SPU_POLL_SPIN_NEXT_US': '0', 'SPU_WFE': '0', 'PS3_VERBOSE': '0', 'PS3_EVT_RECV': '99'}


def go(exe, what, fast, seconds=SECONDS):
    e = {k: v for k, v in os.environ.items() if not k.startswith(('DES_', 'SPU_', 'PS3_', 'EVT_', 'YDKJ_'))}
    e.update(ENV)
    if fast is not None:
        e['DES_WAKE_FAST'] = str(fast)
    r = subprocess.run([exe, what, seconds], capture_output=True, text=True, errors='replace', env=e, timeout=110, **IDLE)
    return r.returncode, r.stdout, r.stderr


@unittest.skipUnless(ready(), 'needs a C++ compiler and the runtime with the fix (deps/ps3recomp or DES_TEST_DEPS)')
class Wakes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_wake.exe')
        build(cls.tmp.name, cls.exe)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def both(self, what):
        for fast in (None, 1):
            code, out, err = go(self.exe, what, fast)
            print(out, end='')
            self.assertEqual(code, 0, err[-3000:])

    def test_wait_on_address(self):
        self.both('wait')

    def test_spu_waits(self):
        self.both('spu')

    def test_event_queue_and_semaphore(self):
        self.both('sys')


@unittest.skipUnless(ready(), 'needs a C++ compiler and the runtime with the fix (deps/ps3recomp or DES_TEST_DEPS)')
class Faults(unittest.TestCase):
    """The test finds what it is there for."""
    def fault(self, what, words, *fault):
        with tempfile.TemporaryDirectory() as tmp:
            exe = os.path.join(tmp, 'test_fault.exe')
            build(tmp, exe, fault)
            code, out, err = go(exe, what, 1)
            self.assertNotEqual(code, 0, out)
            self.assertIn(words, err)

    def test_forgotten_wake(self):
        self.fault('spu', 'LOST WAKE', 'spu_coherency_copy.inc', WAKES, '')

    @unittest.skipUnless(sys.platform == 'win32', 'only the model sees a signal to a destroyed condition variable')
    def test_destroy_does_not_wait(self):
        self.fault('sys', 'SIGNALS AFTER DESTROY', 'syscalls/sys_event_copy.c',
                   '    while (__atomic_load_n(&s_evt_signalling[queue_id - 1], __ATOMIC_ACQUIRE)) sched_yield();   /* fix 461 */\n', '')

    def test_whole_value(self):
        self.fault('wait', 'upper half without a wake', 'pl.inc', '#define PL_FUTEX_SLICE_MS 1000u', '#define PL_FUTEX_SLICE_MS 2500u')


if __name__ == '__main__':
    if os.environ.get('DES_TEST_BUILD'):
        with tempfile.TemporaryDirectory() as d:
            build(d, os.path.abspath(os.environ['DES_TEST_BUILD']))
    else:
        unittest.main()
