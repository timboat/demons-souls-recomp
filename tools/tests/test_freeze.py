"""Tests for the freeze recorder (project/ds_freeze.cpp): made-up guest threads and memory only, no game runs.

  python3 tools/tests/test_freeze.py

Needs a C++ compiler (clang++, clang-cl or g++, or $CXX) and the runtime's folder (deps/ps3recomp, or $DES_TEST_DEPS). About 25
seconds, at the lowest priority. The part about the host's threads (/proc) is only there on Linux.
"""
import os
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
CXX = compiler()
DEPS = os.environ.get('DES_TEST_DEPS') or os.path.join(ROOT, 'deps', 'ps3recomp')


@unittest.skipUnless(CXX and os.path.isfile(os.path.join(DEPS, 'runtime', 'spu', 'spu_live.h')), 'needs a C++ compiler and the runtime')
class Freeze(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_freeze.exe')
        inc = ['-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'), ('runtime', 'syscalls'), ('runtime', 'platform'))]
        cond, test = os.path.join(DEPS, 'runtime', 'syscalls', 'sys_cond.c'), os.path.join(HERE, 'test_freeze.cpp')
        obj = [os.path.join(cls.tmp.name, n) for n in ('cond.o', 'test.o')]
        if 'clang-cl' in os.path.basename(CXX):
            jobs = [[CXX, '/nologo', '-w', '-std:c17', '-O2'] + inc + ['-c', cond, '/Fo' + obj[0]],
                    [CXX, '/nologo', '-w', '/EHsc', '-std:c++20', '-O2', '-msse4.1'] + inc + ['-c', test, '/Fo' + obj[1]],
                    [CXX, '/nologo'] + obj + ['/Fe' + cls.exe]]
        else:
            c = CXX.replace('clang++', 'clang').replace('g++', 'gcc')
            jobs = [[c, '-w', '-std=gnu17', '-D_GNU_SOURCE', '-O2'] + inc + ['-c', cond, '-o', obj[0]],
                    [CXX, '-w', '-std=gnu++20', '-O2'] + inc + ['-c', test, '-o', obj[1]],
                    [CXX] + obj + ['-pthread', '-o', cls.exe]]
        for j in jobs:
            r = subprocess.run(j, capture_output=True, text=True, errors='replace', **IDLE)
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what, **more):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_FREEZE')}
        e.update(more)
        r = subprocess.run([self.exe, str(what), self.tmp.name], capture_output=True, text=True, errors='replace', env=e, timeout=60, **IDLE)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-6000:])
        return r.stderr

    def test_1_when(self):
        self.go(1)

    def test_2_report(self):
        e = self.go(2)
        self.assertIn('RING OF WAITS', e)                  # the log has the whole text too
        if os.environ.get('DES_FREEZE_SHOW'):
            print(e)

    def test_3_kick(self):
        self.go(3)

    def test_4_false_alarm(self):
        self.go(4, DES_FREEZE_TEST='2', DES_FREEZE_KICK='1')

    def test_5_off(self):
        self.go(5, DES_FREEZE_LOG='0')

    def test_6_cost(self):
        self.go(6)


if __name__ == '__main__':
    unittest.main()
