"""Tests for the native query of a mesh (project/ds_mopp_native.cpp, NOTES fix 462): made-up trees, no game runs.

  python3 tools/tests/test_mopp_native.py
  python3 tools/tests/test_mopp_native.py --maps <folder of the player's own game with M*/h*.hkx>     also with the trees of its maps
  python3 tools/tests/test_mopp_native.py --time [--maps <folder>]                                      ns per query, both ways

Needs a C++ compiler and a build folder, like test_break_native.py next to it: the lifted functions the native code must match are
taken from port/recompiled, or from the folder in DES_TEST_PORT; the runtime's headers from deps/ps3recomp or DES_TEST_DEPS. Without
them it is skipped. Everything runs with the lifter's own text and with what tools/lift_opt.py makes of it (Windows, Mac, Android).
"""
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_break_native import ROOT, compiler, port                                                   # noqa: E402

LIFTED = ('01286120', '01285458', '0103D810', '01099730')                                             # the last one makes the list longer
HOOK = '        if (ds_mopp_query(ctx, func_01286120, func_0117F548)) return;'
FRONT = '        uint64_t _cs_31 = ctx->gpr[31];\n'
TABLES = {'01285458': (0x012854D4, 'a'), '01286120': (0x0128631C, 'b')}                              # where the jump table stood
CXX, PORT = compiler(), port()
MAPS = None
QUIET = {'creationflags': 0x40} if sys.platform == 'win32' else {}                                   # idle priority


def run(cmd, **k):
    return subprocess.run(cmd, capture_output=True, text=True, errors='replace', **QUIET, **k)


def lifted(folder):
    """The text of our functions without the hook, func_01286120 once more with it as 0FFF0021, and the two jump tables."""
    out, head = {}, None
    for f in sorted(glob.glob(os.path.join(folder, 'ppu_recomp_*.cpp'))):
        with open(f, encoding='utf-8', errors='replace') as h:
            text = h.read()
        for a in LIFTED:
            i = text.find('\nvoid func_%s(ppu_context* ctx) {' % a)
            if i >= 0:
                out[a] = re.sub(r'(?m)^.*\bds_mopp_query\(.*\n', '', text[i:text.index('\n}\n', i) + 3])
                if a == LIFTED[0]:
                    head = text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]
        if len(out) == len(LIFTED):
            break
    assert head and len(out) == len(LIFTED), 'not found: %s' % [a for a in LIFTED if a not in out]
    top = out[LIFTED[0]]
    assert top.count(FRONT) == 1
    text = head + ''.join(out[a] for a in LIFTED)
    text += '\nextern "C" int ds_mopp_query(ppu_context* ctx, void (*self)(ppu_context*), void (*grow)(ppu_context*));'
    text += top.replace('func_01286120', 'func_0FFF0021').replace(FRONT, FRONT + HOOK + '\n')
    for a, (at, name) in TABLES.items():
        words = [int(w, 16) for w in re.findall(r'\.word 0x([0-9A-F]{8})', out[a])]
        cases = {int(c, 16) for c in re.findall(r'case 0x([0-9A-F]{8})u', out[a])}
        assert len(words) == 108 and {at + w for w in words} == cases, 'jump table of ' + a
        text += '\nextern const uint32_t mopp_table_%s[108] = { %s };\n' % (name, ', '.join('0x%08Xu' % (at + w) for w in words))
    return text


def map_trees(folder, to):
    """The trees out of the player's own collision files (Havok packfiles, big endian), for this run only."""
    n = 0
    with open(to, 'wb') as out:
        for f in sorted(glob.glob(os.path.join(folder, '[Mm]*', '[Hh]*.hkx'))):
            with open(f, 'rb') as h:
                b = h.read()
            if b[:4] != b'\x57\xe0\xe0\x57':
                continue
            names = struct.unpack('>I', b[0x54:0x58])[0]
            base, loc, glo, vir, exp = struct.unpack('>5I', b[0xB4:0xC8])
            local = dict(struct.unpack('>II', b[p:p + 8]) for p in range(base + loc, base + glo - 7, 8))
            for p in range(base + vir, min(base + exp, len(b)) - 11, 12):
                o, _, name = struct.unpack('>3I', b[p:p + 12])
                if o != 0xFFFFFFFF and b[names + name:].startswith(b'hkpMoppCode\0'):
                    size = struct.unpack('>I', b[base + o + 0x24:base + o + 0x28])[0]
                    at = base + local[o + 0x20]
                    out.write(struct.pack('<I', size) + b[base + o + 0x10:base + o + 0x20] + b[at:at + size])
                    n += 1
    return n


@unittest.skipUnless(CXX and PORT, 'needs a C++ compiler and a build folder (DES_TEST_PORT=<port/recompiled>)')
class MoppNative(unittest.TestCase):
    PASSES = None

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_mopp.exe')
        cls.trees = '-'
        if MAPS:
            cls.trees = os.path.join(cls.tmp.name, 'trees.bin')
            print('%d trees from the maps' % map_trees(MAPS, cls.trees))
        src = os.path.join(cls.tmp.name, 'src')
        os.mkdir(src)
        with open(os.path.join(PORT, 'ppu_recomp.h'), encoding='utf-8', errors='replace') as f:
            h = f.read()
        with open(os.path.join(src, 'ppu_recomp.h'), 'w', encoding='utf-8') as f:
            f.write(h.replace('void func_01286120(ppu_context* ctx);', 'void func_01286120(ppu_context* ctx);\nvoid func_0FFF0021(ppu_context* ctx);'))
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='utf-8') as f:
            f.write(lifted(PORT))
        define = []
        if cls.PASSES:
            opt = os.path.join(cls.tmp.name, 'opt')
            r = run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'])
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])
            src, define = opt, ['-DLIFT_OPT']
        unit, test = os.path.join(src, 'ppu_recomp_900.cpp'), os.path.join(HERE, 'test_mopp_native.cpp')
        deps = os.environ.get('DES_TEST_DEPS') or next(
            d for d in (os.path.join(ROOT, 'deps', 'ps3recomp'), os.path.join(PORT, '..', '..', 'deps', 'ps3recomp')) if os.path.isdir(d))
        inc = ['-I' + src] + ['-I' + os.path.join(deps, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'))]
        x86 = sys.platform == 'win32' or os.uname().machine in ('x86_64', 'i686')
        simd = ['-msse4.1', '-mavx2', '-mfma'] if x86 else []
        objs = [os.path.join(cls.tmp.name, n) for n in ('a.obj', 'b.obj')]
        if 'clang-cl' in os.path.basename(CXX):
            base = [CXX, '/nologo', '/EHsc', '-std:c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '/clang:-ffp-contract=off'] + inc + define
            jobs = [base + ['-O1'] + simd + ['/c', unit, '/Fo' + objs[0]], base + ['-O2', '/c', test, '/Fo' + objs[1]], [CXX, '/nologo'] + objs + ['/Fe' + cls.exe]]
        else:
            base = [CXX, '-std=c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off'] + inc + define
            jobs = [base + ['-O1'] + simd + ['-c', unit, '-o', objs[0]], base + ['-O2', '-c', test, '-o', objs[1]], [CXX] + objs + ['-pthread', '-o', cls.exe]]
        for j in jobs:
            r = run(j)
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what, seed=0, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_PHYS')}
        r = run([self.exe, str(what), self.trees, str(seed)], env=dict(e, **env), timeout=300)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return r.stderr


class Same(MoppNative):
    def test_native_is_the_same(self):
        for seed in range(3):
            log = self.go(1, seed, DES_PHYS_MOPP='1')
            self.assertIn('mesh query: native', log)

    def test_what_it_leaves(self):
        self.assertIn('left to the lifted code', self.go(3, DES_PHYS_MOPP='1'))

    def test_compare_finds_faults(self):
        log = self.go(2, DES_PHYS_MOPP='2')
        for w in ('the number of keys differs', 'a key differs', 'the box differs', 'queries, ', 'no hit '):
            self.assertIn(w, log)

    def test_switched_off(self):
        self.assertEqual('', self.go(5))
        self.assertEqual('', self.go(5, DES_PHYS_MOPP='0'))

    def test_the_hook_is_in_the_patch(self):
        with open(os.path.join(ROOT, 'patches', 'lifted-code.patch'), encoding='utf-8') as h:
            text = h.read()
        if 'ds_mopp_query' not in text:
            self.skipTest('the patch has no hook yet')
        self.assertIn('\n ' + FRONT + '+' + HOOK, text)


class SameLiftOpt(Same):
    PASSES = 'drain,mem,so,cs,cr'                    # project/CMakeLists.txt's for Windows


class SameLiftOptAndroid(Same):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'


class Time(MoppNative):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'

    def test_time(self):
        self.go(4, DES_PHYS_MOPP='1')


if __name__ == '__main__':
    if '--maps' in sys.argv:
        i = sys.argv.index('--maps')
        MAPS = sys.argv[i + 1]
        del sys.argv[i:i + 2]
    if '--time' in sys.argv:
        sys.argv.remove('--time')
        del Same, SameLiftOpt, SameLiftOptAndroid
    else:
        del Time
    del MoppNative
    unittest.main()
