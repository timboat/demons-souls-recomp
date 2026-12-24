"""Tests for the rounds of time of impact and the scratch memory of Havok's first thread (project/ds_phys_native.cpp, NOTES fix 459).

  python3 tools/tests/test_phys_rounds.py

Made-up jobs only, no game runs. Needs a C++ compiler (clang++, clang-cl or g++, or $CXX), the runtime's folder (deps/ps3recomp, or
$DES_TEST_DEPS) and port/recompiled (or $DES_TEST_PORT) with the hooks of fix 459 in it, else skipped. The program's own queue code runs with the
lifter's text and with what tools/lift_opt.py makes of it for Windows and for Android, at the lowest priority on four cores.
"""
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
from test_lock_native import CXX, DEPS, IDLE, PORT    # noqa: E402

LIFTED = {'093': ('010A6900', '010CE738', '010CE848', '010CF7A8', '010CFEE0', '010D0EB8', '010D3A78', '010D43E8', '010D4808'), '107': ('0129CB38', '0129CBD8')}
ROUNDS = int(os.environ.get('DES_TEST_ROUNDS', '4000'))


def lifted():
    out = ''
    for unit, names in LIFTED.items():
        with open(os.path.join(PORT, 'ppu_recomp_%s.cpp' % unit), encoding='latin-1') as h:
            text = h.read()
        if not out:
            out = text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]
            out += ''.join(l + '\n' for l in dict.fromkeys(re.findall(r'(?m)^extern "C" \w+ ds_(?:jobs|phys)_.*;.*', text)))
        for a in names:
            i = text.index('\nvoid func_%s(ppu_context* ctx) {' % a)
            out += text[i:text.index('\n}\n', i) + 3]
    return out


def hooked():
    if not (CXX and DEPS and PORT):
        return False
    with open(os.path.join(PORT, 'ppu_recomp_093.cpp'), encoding='latin-1') as h:
        return 'ds_phys_quiet' in h.read()


@unittest.skipUnless(hooked(), 'needs a C++ compiler and a build folder with the hooks of fix 459')
class Rounds(unittest.TestCase):
    PASSES = None
    FLAGS = []

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = cls.tmp.name
        cls.exe = os.path.join(t, 'test_rounds.exe')
        src, define = os.path.join(t, 'src'), ['-DLIFTED']
        os.mkdir(src)
        shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='latin-1') as f:
            f.write(lifted())
        if cls.PASSES:
            opt = os.path.join(t, 'opt')
            cls.check([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'])
            src = opt
            define.append('-DLIFT_OPT')
        unit = os.path.join(src, 'ppu_recomp_900.cpp')
        with open(unit, encoding='latin-1') as h:
            text = h.read()
        assert text.count('if (ds_phys_quiet(') == 3 and text.count(' ds_phys_spin((') == 1, 'the hooks'
        spu = text[text.index('\nloc_010CF9D8:'):text.index('\nloc_010CFA04:')]
        assert 'ds_phys_quiet' not in spu, 'the wake of an SPU thread must stay: with policy 2 nobody else takes from queue 4'
        inc = ['-I' + src] + ['-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'), ('libs', 'sync'))]
        files = [os.path.join(DEPS, 'libs', 'sync', 'cellSync.c'), os.path.join(HERE, 'test_phys_rounds.cpp'), os.path.join(ROOT, 'project', 'ds_phys_native.cpp'), unit]
        obj = [os.path.join(t, '%d.o' % i) for i in range(4)]
        if 'clang-cl' in os.path.basename(CXX):
            cc, cxx, arg = [CXX, '/nologo', '-w', '-std:c11'], [CXX, '/nologo', '-w', '/EHsc', '-std:c++20', '-fno-strict-aliasing', '-fwrapv'], lambda o: ['/Fo' + o]
            link = [CXX, '/nologo'] + obj + ['/Fe' + cls.exe]
        else:
            cc = [CXX.replace('clang++', 'clang').replace('g++', 'gcc'), '-w', '-std=c11', '-D_GNU_SOURCE']
            cxx, arg = [CXX, '-w', '-std=c++20', '-fno-strict-aliasing', '-fwrapv'], lambda o: ['-o', o]
            link = [CXX] + obj + ['-pthread', '-o', cls.exe]
        for i, f in enumerate(files):
            cls.check((cc if i == 0 else cxx + cls.FLAGS + define) + inc + ['-O1' if i == 3 else '-O2', '-c', f] + arg(obj[i]))
        cls.check(link)

    @staticmethod
    def check(cmd):
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', **IDLE)
        if r.returncode:
            raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, *args, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith(('DES_LOCK', 'DES_JOBS', 'DES_PHYS', 'PS3_FTRACE'))}
        e.update({k: str(v) for k, v in env.items()})
        r = subprocess.run([self.exe] + [str(a) for a in args], capture_output=True, text=True, env=e, timeout=100, **IDLE)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-3000:])
        return r.stdout, r.stderr

    def test_cases(self):
        self.go('cases', DES_PHYS_QUIET=3)

    def test_scratch(self):
        out, err = self.go('scratch', DES_PHYS_SCRATCH=1)
        print(out, end='')
        self.assertIn('256 KB', err)

    def test_rounds(self):
        want = None
        runs = [(2, 1, 1), (2, 1, 3), (2, 2, 2), (2, 3, 1), (0, 1, 0), (0, 3, 0), (0, 2, 2)]     # policy (the game's step has 2), PPU and SPU threads
        if os.environ.get('DES_TEST_WIDE'):
            runs += [(2, 3, 3), (2, 6, 5)]
        for policy, ppus, spus in runs:
            for quiet, spin in ((0, 0), (1, 0), (3, 0), (1000, 0), (0, 30), (0, 300), (2, 100)):
                out, err = self.go(policy, ppus, spus, ROUNDS, 11, 4, DES_PHYS_QUIET=quiet, DES_PHYS_SPIN=spin, DES_PHYS_PAIRS_LOG=1)
                print('quiet=%-4d spin=%-3d %s' % (quiet, spin, out), end='')
                m = re.search(r'\(first thread (\d+), helpers (\d+), SPU (\d+)\), \d+ sleeps, (\d+) wakes, .* result (\w+)', out)
                want = want or m[5]
                self.assertEqual(m[5], want)                     # every task once, put together in the same order
                if quiet == 1000:                                # no PPU thread was woken: only who was still awake at the start or came late took some
                    self.assertLess(int(m[2]), 64 * ppus)


class RoundsLiftOpt(Rounds):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows
    FLAGS = ['-msse4.1'] if sys.platform == 'win32' or os.uname().machine in ('x86_64', 'i686') else []


class RoundsAndroid(RoundsLiftOpt):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'       # Android's, built for this machine


if __name__ == '__main__':
    unittest.main()
