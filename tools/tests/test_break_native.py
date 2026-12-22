"""Tests for the native code of a big break (project/ds_break_native.cpp, NOTES fix 373): made-up data only, no game runs.

  python3 tools/tests/test_break_native.py

Needs a C++ compiler (clang++, clang-cl or g++, or $CXX) and a build folder: the lifted functions the native code must match are
taken from port/recompiled, or from the folder in DES_TEST_PORT. Without either it is skipped. Everything runs twice: with the
lifter's own text, and with what tools/lift_opt.py makes of it, which is what Windows, Mac and Android build (another ppu_recomp.h).
"""
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
# the functions under test and what they call; the test itself has stand-ins for the rest
LIFTED = ('01242970', '01238160', '015C1CD0', '001CAD70', '001CAD78', '001DCE40', '001E19F8', '001DCFD0',
          '0102F478', '0102F480', '0131A590', '011A6D00', '011A6C50')


def compiler():
    c = os.environ.get('CXX')
    if c:
        return c
    for n in ('clang++', 'clang-cl', 'g++'):
        if shutil.which(n):
            return n
    for g in (os.path.join(ROOT, 'deps/llvm*/bin/clang-cl*'), os.path.join(ROOT, 'deps/llvm*/*/bin/clang++*'),
              'C:/Program Files/LLVM/bin/clang-cl.exe'):
        for p in glob.glob(g):
            return p
    return None


def port():
    d = os.environ.get('DES_TEST_PORT') or os.path.join(ROOT, 'port', 'recompiled')
    return d if os.path.isfile(os.path.join(d, 'ppu_recomp_105.cpp')) else None


def lifted(folder):
    """The text of our functions, without the hooks that lead to the native code, behind the opening lines of a unit."""
    out, head = {}, None
    for f in sorted(glob.glob(os.path.join(folder, 'ppu_recomp_*.cpp'))):
        with open(f, encoding='utf-8', errors='replace') as h:
            text = h.read()
        for a in LIFTED:
            i = text.find('\nvoid func_%s(ppu_context* ctx) {' % a)
            if i >= 0:
                out[a] = re.sub(r'(?m)^.*\bds_brk_\w+\(.*\n', '', text[i:text.index('\n}\n', i) + 3])
                if a == LIFTED[0]:
                    head = text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]
        if len(out) == len(LIFTED):
            break
    assert head and len(out) == len(LIFTED), 'not found: %s' % [a for a in LIFTED if a not in out]
    rest = '\nvoid func_011BE2B0(ppu_context* ctx) {}\nvoid func_00011FD0(ppu_context* ctx) {}\n'       # a phantom's update: never reached
    return head + ''.join(out[a] for a in LIFTED) + rest


CXX, PORT = compiler(), port()


@unittest.skipUnless(CXX and PORT, 'needs a C++ compiler and a build folder (DES_TEST_PORT=<port/recompiled>)')
class BreakNative(unittest.TestCase):
    PASSES = None

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_break.exe')
        src = os.path.join(cls.tmp.name, 'src')
        os.mkdir(src)
        shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='utf-8') as f:
            f.write(lifted(PORT))
        define = []
        if cls.PASSES:
            opt = os.path.join(cls.tmp.name, 'opt')
            r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'],
                               capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])
            src, define = opt, ['-DLIFT_OPT']
        unit, test = os.path.join(src, 'ppu_recomp_900.cpp'), os.path.join(HERE, 'test_break_native.cpp')
        deps = os.environ.get('DES_TEST_DEPS') or next(
            d for d in (os.path.join(ROOT, 'deps', 'ps3recomp'), os.path.join(PORT, '..', '..', 'deps', 'ps3recomp')) if os.path.isdir(d))
        inc = ['-I' + src] + ['-I' + os.path.join(deps, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'))]
        x86 = sys.platform == 'win32' or os.uname().machine in ('x86_64', 'i686')
        simd = ['-msse4.1', '-mavx2', '-mfma'] if x86 else []
        if 'clang-cl' in os.path.basename(CXX):
            base = [CXX, '/nologo', '/EHsc', '-std:c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '/clang:-ffp-contract=off'] + inc + define
            objs = [os.path.join(cls.tmp.name, 'a.obj'), os.path.join(cls.tmp.name, 'b.obj')]
            jobs = [base + ['-O1'] + simd + ['/c', unit, '/Fo' + objs[0]], base + ['-O2', '/c', test, '/Fo' + objs[1]],
                    [CXX, '/nologo'] + objs + ['/Fe' + cls.exe]]
        else:
            base = [CXX, '-std=c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off'] + inc + define
            objs = [os.path.join(cls.tmp.name, 'a.o'), os.path.join(cls.tmp.name, 'b.o')]
            jobs = [base + ['-O1'] + simd + ['-c', unit, '-o', objs[0]], base + ['-O2', '-c', test, '-o', objs[1]],
                    [CXX] + objs + ['-pthread', '-o', cls.exe]]
        for j in jobs:
            r = subprocess.run(j, capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_BREAK')}
        r = subprocess.run([self.exe, str(what)], capture_output=True, text=True, env=dict(e, **env), timeout=300)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return r.stderr

    def test_native_is_the_same(self):
        self.go(1, DES_BREAK_NATIVE='1')

    def test_compare_finds_faults(self):
        self.assertIn('compare broadphase batch add:', self.go(2, DES_BREAK_NATIVE='2'))

    def test_queue(self):
        self.go(3, DES_BREAK_SPREAD='200')


class BreakNativeLiftOpt(BreakNative):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows


if __name__ == '__main__':
    unittest.main()
