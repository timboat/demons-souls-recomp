"""Tests for the native code of Havok's PPU thread (project/ds_phys_native.cpp, NOTES fix 376): made-up data only, no game runs.

  python3 tools/tests/test_phys_native.py

Needs a C++ compiler and a build folder, like test_break_native.py next to it: the lifted functions the native code must match are
taken from port/recompiled, or from the folder in DES_TEST_PORT; the runtime's headers from deps/ps3recomp or DES_TEST_DEPS. Without
them it is skipped. Everything runs with the lifter's own text and with what tools/lift_opt.py makes of it (Windows, Mac, Android).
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
sys.path.insert(0, HERE)
import neon_forms                                                                                   # noqa: E402
from test_break_native import ROOT, compiler, port                                                   # noqa: E402

LIFTED = ('0123DB40', '011DC480', '011DDB58')
CXX, PORT = compiler(), port()


def lifted(folder):
    """The text of our functions without the hooks, behind the opening lines of a unit; the two sorts that func_011DE908 has in line
    as functions of their own, 0FFF0001 and 0FFF0002."""
    out, head, caller = {}, None, None
    for f in sorted(glob.glob(os.path.join(folder, 'ppu_recomp_*.cpp'))):
        with open(f, encoding='utf-8', errors='replace') as h:
            text = h.read()
        for a in LIFTED + ('011DE908',):
            i = text.find('\nvoid func_%s(ppu_context* ctx) {' % a)
            if i >= 0:
                out[a] = re.sub(r'(?m)^.*\bds_phys_\w+\(.*\n', '', text[i:text.index('\n}\n', i) + 3])
                if a == LIFTED[0]:
                    head = text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]
        if len(out) == len(LIFTED) + 1:
            break
    assert head and len(out) == len(LIFTED) + 1, 'not found'
    caller = out.pop('011DE908')
    for n, off, end in ((1, '0xD78', 'loc_011DF228'), (2, '0xD70', 'loc_011DF3FC')):
        i = caller.index('        ctx->gpr[11] = vm_read64(ctx->gpr[1] + %s);\n        ctx->gpr[9] = vm_read32(ctx->gpr[11] + 0x4);\n' % off)
        body = caller[i:caller.index('\n' + end + ':', i) + 1]
        out[n] = '\nvoid func_0FFF000%d(ppu_context* ctx) {\n    PPU_MM_SNAP\n%s%s: ;\n}\n' % (n, body, end)
    return head + ''.join(out[a] for a in LIFTED) + out[1] + out[2] + hooked(out)


def hooked(out):
    """The same three once more, with the hooks of patches/lifted-code.patch in their places: 0FFF0011, 0FFF0012 and 0FFF0013."""
    with open(os.path.join(ROOT, 'patches', 'lifted-code.patch'), encoding='utf-8') as h:
        hooks = re.findall(r'(?m)^ (.*\n)\+( +if \(ds_phys_(?:sort|sweep)\(.*\n)', h.read())                     # the line in front, the hook
    assert len(hooks) == 3, 'hooks in the patch: %d' % len(hooks)
    text = 'extern "C" int ds_phys_sort(ppu_context* ctx, uint32_t data, int n, uint32_t cmp);\n' \
           'extern "C" int ds_phys_sweep(ppu_context* ctx, void (*self)(ppu_context*));\n'
    for (front, hook), (name, new) in zip(hooks, ((1, '0FFF0011'), (2, '0FFF0012'), ('0123DB40', '0FFF0013'))):
        body = out[name]
        assert front in body, 'the line in front of a hook is not there: ' + front
        text += re.sub(r'\bfunc_(0123DB40|0FFF0001|0FFF0002)\b', 'func_' + new, body.replace(front, front + hook, 1))
    return text


@unittest.skipUnless(CXX and PORT, 'needs a C++ compiler and a build folder (DES_TEST_PORT=<port/recompiled>)')
class PhysNative(unittest.TestCase):
    PASSES = None
    FLAGS = []

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_phys.exe')
        src = os.path.join(cls.tmp.name, 'src')
        os.mkdir(src)
        with open(os.path.join(PORT, 'ppu_recomp.h'), encoding='utf-8', errors='replace') as f:
            h = f.read()
        with open(os.path.join(src, 'ppu_recomp.h'), 'w', encoding='utf-8') as f:
            f.write(h.replace('void func_0123DB40(ppu_context* ctx);', 'void func_0123DB40(ppu_context* ctx);\n' + ''.join(
                'void func_0FFF00%s(ppu_context* ctx);\n' % n for n in ('01', '02', '11', '12', '13'))))
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='utf-8') as f:
            f.write(lifted(PORT))
        define = list(cls.FLAGS)
        if cls.PASSES:
            opt = os.path.join(cls.tmp.name, 'opt')
            r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'],
                               capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])
            src, define = opt, define + ['-DLIFT_OPT']
        unit, test = os.path.join(src, 'ppu_recomp_900.cpp'), os.path.join(HERE, 'test_phys_native.cpp')
        deps = os.environ.get('DES_TEST_DEPS') or next(
            d for d in (os.path.join(ROOT, 'deps', 'ps3recomp'), os.path.join(PORT, '..', '..', 'deps', 'ps3recomp')) if os.path.isdir(d))
        inc = ['-I' + src] + ['-I' + os.path.join(deps, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'))]
        objs = [os.path.join(cls.tmp.name, n) for n in ('a.obj', 'b.obj')]
        if 'clang-cl' in os.path.basename(CXX):
            base = [CXX, '/nologo', '/EHsc', '-std:c++20', '-w', '-fno-strict-aliasing', '-fwrapv'] + inc + define
            jobs = [base + ['-O1', '/c', unit, '/Fo' + objs[0]], base + ['-O2', '/c', test, '/Fo' + objs[1]], [CXX, '/nologo'] + objs + ['/Fe' + cls.exe]]
        else:
            base = [CXX, '-std=c++20', '-w', '-fno-strict-aliasing', '-fwrapv'] + inc + define
            jobs = [base + ['-O1', '-c', unit, '-o', objs[0]], base + ['-O2', '-c', test, '-o', objs[1]], [CXX] + objs + ['-pthread', '-o', cls.exe]]
        for j in jobs:
            r = subprocess.run(j, capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_PHYS')}
        r = subprocess.run([self.exe, str(what)], capture_output=True, text=True, env=dict(e, **env), timeout=300)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return r.stderr

    def test_native_is_the_same(self):
        self.assertNotIn('left to the lifted code', self.go(1, DES_PHYS_NATIVE='1'))

    def test_through_the_hooks(self):
        for mode in '12':                                # as in the game: the lifted functions with the patch's lines in them
            log = self.go(6, DES_PHYS_NATIVE=mode)
            self.assertNotIn('left to the lifted code', log.replace(', 0 left to the lifted code', ''))
            self.assertNotIn('differ (', log)

    def test_what_it_leaves(self):
        self.assertIn('left to the lifted code', self.go(3, DES_PHYS_NATIVE='1'))

    def test_compare_finds_faults(self):
        log = self.go(2, DES_PHYS_NATIVE='2')
        self.assertIn('compare broadphase update:', log)
        self.assertIn('compare sort of the new and lost pairs:', log)

    def test_switches(self):
        self.assertNotIn('[phys]', self.go(4))
        self.assertIn('broadphase update: native', self.go(5, DES_PHYS_NATIVE='0', DES_PHYS_SWEEP='1'))


class PhysNativeLiftOpt(PhysNative):
    PASSES = 'drain,mem,so,cs,cr'                    # project/CMakeLists.txt's for Windows


class PhysNativeLiftOptAndroid(PhysNative):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'


class PhysNativePlain(PhysNative):
    FLAGS = ['-DPHYS_TEST_PLAIN']                    # the overlap test without SIMD


class PhysNativeNeon(PhysNative):
    # the arm64 form; on an x86 PC through neon_shim/arm_neon.h, which checks its logic and not an arm64 compiler
    FLAGS = ['-DPHYS_TEST_NEON'] + (['-I' + os.path.join(HERE, 'neon_shim')] if neon_forms.X86 else [])


if __name__ == '__main__':
    unittest.main()
