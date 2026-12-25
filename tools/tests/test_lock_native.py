"""Tests for the job queue's lock and wake-ups (project/ds_lock_native.cpp, NOTES fix 375): made-up data only, no game runs.

  python3 tools/tests/test_lock_native.py

Needs a C++ compiler (clang++, clang-cl or g++, or $CXX) and the runtime's folder (deps/ps3recomp, or $DES_TEST_DEPS). The lock itself
is tested with that alone. The job queue part takes the program's own addJob and finishAddJobAndGetNextJob, with our hooks in
them, from port/recompiled or from the folder in DES_TEST_PORT, with the lifter's own text and with what
tools/lift_opt.py makes of it for Windows and for Android; without a build folder it is skipped. It runs at the lowest priority on two cores.
"""
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from test_break_native import compiler, port    # noqa: E402

LIFTED = ('010CE738', '010CF7A8', '010CFEE0', '010D4808')
PATCH = os.path.join(ROOT, 'patches', 'lifted-code.patch')
IDLE = {'creationflags': 0x40} if sys.platform == 'win32' else {'preexec_fn': lambda: os.nice(19)}
CXX, PORT = compiler(), port()
DEPS = os.environ.get('DES_TEST_DEPS') or next((d for d in (os.path.join(ROOT, 'deps', 'ps3recomp'), os.path.join(PORT or ROOT, '..', '..', 'deps', 'ps3recomp'))
                                                if os.path.isdir(d)), None)


def hooks(text):
    """The hooks of patches/lifted-code.patch put into a unit that does not have them yet: the lines it adds, behind the line before."""
    if 'ds_jobs_wake' in text:
        return text
    with open(PATCH, encoding='utf-8') as h:
        part = h.read().split('diff -ruN a/recompiled/ppu_recomp_093.cpp', 1)[1].split('\ndiff -ruN', 1)[0].split('\n')
    before = None
    for l in part:
        if l.startswith('+') and 'ds_jobs_' in l and l[1:].startswith('        '):
            key = '\n%s\n' % before
            if 'ds_jobs_order' in l:
                key = '\nvoid func_010CE738(ppu_context* ctx) {' + key
            assert text.count(key) == 1, before
            text = text.replace(key, key + l[1:] + '\n')
        elif l.startswith('+') and 'ds_jobs_' in l:
            text = text.replace('\nvoid func_010CE738(', '\n' + l[1:] + '\nvoid func_010CE738(', 1)
        elif l[:1] in ' +':
            before = l[1:]
    assert text.count('ds_jobs_') == 5
    return text


def lifted():
    with open(os.path.join(PORT, 'ppu_recomp_093.cpp'), encoding='latin-1') as h:
        text = hooks(h.read())
    head = text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]
    decl = ''.join(l + '\n' for l in dict.fromkeys(re.findall(r'(?m)^extern "C" (?:void ds_jobs|int ds_phys)_.*;', text)))
    out = ''
    for a in LIFTED:
        i = text.find('\nvoid func_%s(ppu_context* ctx) {' % a)
        if i < 0:                                   # the semaphore is in the next unit on some lifts
            for f in sorted(glob.glob(os.path.join(PORT, 'ppu_recomp_09*.cpp'))):
                with open(f, encoding='latin-1') as h:
                    other = h.read()
                i = other.find('\nvoid func_%s(ppu_context* ctx) {' % a)
                if i >= 0:
                    out += other[i:other.index('\n}\n', i) + 3]
                    break
            assert i >= 0, a
        else:
            out += text[i:text.index('\n}\n', i) + 3]
    return head + decl + out


class Base(unittest.TestCase):
    PASSES = None
    FLAGS = []

    @classmethod
    def build(cls, unit_text):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_lock.exe')
        src, define = os.path.join(HERE, 'lock_shim'), []
        unit = None
        if unit_text:
            src, define = os.path.join(cls.tmp.name, 'src'), ['-DLIFTED']
            os.mkdir(src)
            shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
            with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='latin-1') as f:
                f.write(unit_text)
            if cls.PASSES:
                opt = os.path.join(cls.tmp.name, 'opt')
                r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'],
                                   capture_output=True, text=True, errors='replace', **IDLE)
                if r.returncode:
                    raise AssertionError((r.stdout + r.stderr)[-4000:])
                src = opt
                define.append('-DLIFT_OPT')
            unit = os.path.join(src, 'ppu_recomp_900.cpp')
        inc = ['-I' + src] + ['-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'), ('libs', 'sync'))]
        sync, test = os.path.join(DEPS, 'libs', 'sync', 'cellSync.c'), os.path.join(HERE, 'test_lock_native.cpp')
        obj = [os.path.join(cls.tmp.name, n) for n in ('sync.o', 'test.o', 'unit.o')][:3 if unit else 2]
        if 'clang-cl' in os.path.basename(CXX):
            cc, cxx, out = [CXX, '/nologo', '-w', '-std:c11', '-O2'] + inc, [CXX, '/nologo', '-w', '/EHsc', '-std:c++20', '-fno-strict-aliasing', '-fwrapv'] + inc + define, '/Fo'
            link = [CXX, '/nologo'] + obj + ['/Fe' + cls.exe]
        else:
            c = CXX.replace('clang++', 'clang').replace('g++', 'gcc')
            cc, cxx, out = [c, '-w', '-std=c11', '-D_GNU_SOURCE', '-O2'] + inc, [CXX, '-w', '-std=c++20', '-fno-strict-aliasing', '-fwrapv'] + inc + define, '-o'
            link = [CXX] + obj + ['-pthread', '-o', cls.exe]
        arg = (lambda o: ['/Fo' + o]) if out == '/Fo' else (lambda o: ['-o', o])
        jobs = [cc + ['-c', sync] + arg(obj[0]), cxx + cls.FLAGS + ['-O2', '-c', test] + arg(obj[1])]
        if unit:
            jobs.append(cxx + cls.FLAGS + ['-O1', '-c', unit] + arg(obj[2]))
        for j in jobs + [link]:
            r = subprocess.run(j, capture_output=True, text=True, errors='replace', **IDLE)
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what):
        e = {k: v for k, v in os.environ.items() if not k.startswith(('DES_LOCK', 'DES_JOBS', 'PS3_FTRACE'))}
        r = subprocess.run([self.exe, str(what)], capture_output=True, text=True, env=e, timeout=200, **IDLE)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return r.stderr


@unittest.skipUnless(CXX and DEPS, 'needs a C++ compiler and the runtime (deps/ps3recomp or DES_TEST_DEPS)')
class TicketLock(Base):
    @classmethod
    def setUpClass(cls):
        cls.build(None)

    def test_lock(self):
        self.assertIn('WRONG TURN', self.go(1))     # the fault made on purpose; every other one fails the program

    def test_room(self):
        self.assertIn('is made longer', self.go(3))


@unittest.skipUnless(CXX and DEPS and PORT, 'needs a C++ compiler and a build folder (DES_TEST_PORT=<port/recompiled>)')
class JobQueue(Base):
    @classmethod
    def setUpClass(cls):
        cls.build(lifted())

    def test_queue(self):
        self.go(2)


class JobQueueLiftOpt(JobQueue):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows
    FLAGS = ['-msse4.1'] if sys.platform == 'win32' or os.uname().machine in ('x86_64', 'i686') else []


class JobQueueAndroid(JobQueueLiftOpt):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'       # Android's (built for this machine here); Mac's are these but noalias


if __name__ == '__main__':
    unittest.main()
