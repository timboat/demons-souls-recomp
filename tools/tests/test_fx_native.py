#!/usr/bin/env python3
"""The native particle code does what the lifted functions do (NOTES fix 377), on made-up data, without the game.

    python3 tools/tests/test_fx_native.py            (one to two minutes, one core)

project/ds_fx_native.cpp: takes func_01458358, func_014553A8 and their twelve curve functions out of the lifted, patched tree
(port/recompiled, or DS_RECOMP_DIR), builds them with fx_native_check.cpp and runs the cases: with the lifter's text, after
tools/lift_opt.py as the Windows build has it, with all its passes, and that once more with the NEON forms.
project/ds_fx_spu.cpp: builds fx_spu_check.c with the lifted images 2, 3, 4 and 5 (port/spu) as the default and as the
RZ-only build compile them, and compares; the NEON forms for images 3 and 5. The kernel itself never needs AVX2.
The lifted text stays in a temporary folder. Skipped when there is no lifted tree, no patched runtime or no clang.
"""
import glob
import os
import re
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import neon_forms                                             # noqa: E402
from test_draw_native import ALL_PASSES, DEPS, RECOMP, ROOT, clang, read   # noqa: E402

FUNCS = (('115', '014553A8'), ('115', '01458358'), ('112', '013B3FD8'), *(('113', a) for a in (
    '013CDE80', '013D93D8', '013D9478', '013D95F0', '013D9670', '013DD6A0', '013DE2B0', '013DE4A8', '013DE620', '013DF580', '013DF6F0')))
HOOK = 'ds_fx_billboards(ctx)) return;'
HOOK_OWN = 'ds_fx_billboards_own(ctx)) return;'                # fix 395
CASES = os.environ.get('DS_FX_CASES', '20000')
SPU_DIR = os.environ.get('DS_SPU_DIR') or os.path.join(ROOT, 'port', 'spu')


def run_exe(name, cmd, env=None):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600, env=env)
    sys.stderr.write('%s: %s' % (name, r.stdout))
    return r


class Billboards(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cxx = clang()
        if not cls.cxx:
            raise unittest.SkipTest('no clang++')
        for u in ('ppu_recomp.h', *('ppu_recomp_%s.cpp' % u for u, _ in FUNCS)):
            if not os.path.exists(os.path.join(RECOMP, u)):
                raise unittest.SkipTest('no lifted tree with %s in %s' % (u, RECOMP))
        if not os.path.exists(os.path.join(DEPS, 'runtime', 'ppu', 'ppu_vmx.h')):
            raise unittest.SkipTest('no runtime in ' + DEPS)
        units = {u: read(os.path.join(RECOMP, 'ppu_recomp_%s.cpp' % u)) for u in dict(FUNCS)}
        if HOOK not in units['115'] or HOOK_OWN not in units['115']:
            raise unittest.SkipTest('no hook: patches/lifted-code.patch is not in ' + RECOMP)
        out = [units['115'][:units['115'].index('\nvoid func_') + 1]]          # the lifter's preamble
        for u, a in FUNCS:
            m = re.search(r'(?:^extern "C" int \w+\(ppu_context\* ctx\);[^\n]*\n)?^void func_%s\(ppu_context\* ctx\) \{\n.*?^\}\n' % a,
                          units[u], re.M | re.S)
            assert m, 'func_' + a
            out.append(m.group(0) + '\n')
        cls.tmp = tempfile.TemporaryDirectory()
        cls.src = os.path.join(cls.tmp.name, 'raw')
        os.mkdir(cls.src)
        for n, t in (('ppu_recomp_900.cpp', ''.join(out)), ('ppu_recomp.h', read(os.path.join(RECOMP, 'ppu_recomp.h')))):
            with open(os.path.join(cls.src, n), 'w', encoding='utf-8', errors='surrogateescape', newline='\n') as f:
                f.write(t)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_with(self, name, passes, extra=(), neon=False):
        d = self.src
        if passes:
            d = os.path.join(self.tmp.name, name)
            subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), self.src, d, '--passes', passes, '-j', '1'],
                           check=True, stdout=subprocess.DEVNULL)
            self.assertIn(HOOK, read(os.path.join(d, 'ppu_recomp_900.cpp')))
        exe = os.path.join(self.tmp.name, name + '.exe')
        ppu = os.path.join(DEPS, 'runtime', 'ppu')
        inc, tests = neon_forms.make(ppu, os.path.join(self.tmp.name, name + '_src')) if neon else (['-I', ppu], HERE)
        flags = ['-std=c++20', '-O2', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-w', '-D_CRT_SECURE_NO_WARNINGS', *extra,
                 '-I', d, *inc, '-I', os.path.join(DEPS, 'include')]
        subprocess.run([self.cxx, *flags, os.path.join(d, 'ppu_recomp_900.cpp'), os.path.join(tests, 'fx_native_check.cpp'), '-o', exe], check=True)
        r = run_exe(name, [exe, CASES])
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_lifter_text(self):
        self.run_with('lifter_text', '')

    def test_windows_passes(self):
        self.run_with('windows_passes', 'drain,mem,so,cs,cr')

    def test_all_passes(self):
        self.run_with('all_passes', ALL_PASSES, ['-DCHECK_NO_NJ'])

    @unittest.skipUnless(neon_forms.X86, 'an x86 test')
    def test_neon_forms(self):
        self.run_with('neon_forms', ALL_PASSES, ['-DCHECK_NO_NJ'], neon=True)


class Spu(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cxx = clang()
        cls.rt = os.path.join(DEPS, 'runtime', 'spu')
        if not cls.cxx:
            raise unittest.SkipTest('no clang++')
        if not os.path.exists(os.path.join(cls.rt, 'spu_helpers.h')):
            raise unittest.SkipTest('no runtime in ' + DEPS)
        cls.tmp = tempfile.TemporaryDirectory()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def image(self, n, name, simd, neon=False):
        d = glob.glob(os.path.join(SPU_DIR, 'spu_%04d_at_*' % n))
        elf = glob.glob(os.path.join(SPU_DIR, 'images', 'spu_%04d_at_*.elf' % n))
        if not d or not elf or 'ds_fx_spu_' not in read(os.path.join(d[0], 'spu_recomp.c')):
            self.skipTest('no lifted image %d with the hook in %s' % (n, SPU_DIR))
        o = os.path.join(self.tmp.name, '%s_%d' % (name, n))
        flags = ['-O2', '-w', '-D_CRT_SECURE_NO_WARNINGS', '-ffp-contract=off', '-fno-strict-aliasing', '-fwrapv',
                 '-DSPU_USE_DISPATCH_MT', '-I', self.rt, '-I', os.path.join(DEPS, 'include'), '-I', DEPS]
        cc = [self.cxx, '-x', 'c', '-std=c11']
        subprocess.run([*cc, *flags, *simd, '-DIMAGE=%d' % n, '-I', d[0], '-c', os.path.join(HERE, 'fx_spu_check.c'), '-o', o + '_a.o'], check=True)
        subprocess.run([*cc, '-w', '-c', os.path.join(HERE, 'fx_spu_stubs.c'), '-o', o + '_b.o'], check=True)
        k = ['-DDS_FX_NEON_TEST', '-mfma', '-I', os.path.join(HERE, 'neon_shim')] if neon else []   # as the game builds it: no SIMD flag
        subprocess.run([self.cxx, '-std=c++20', *flags, *k, '-c', os.path.join(ROOT, 'project', 'ds_fx_spu.cpp'), '-o', o + '_c.o'], check=True)
        subprocess.run([self.cxx, o + '_a.o', o + '_b.o', o + '_c.o', '-o', o + '.exe'], check=True)
        for mode, args in (('1', [CASES, 'time']), ('2', ['2000'])):
            r = run_exe('%s, image %d' % (name, n), [o + '.exe', elf[0], *args], dict(os.environ, DES_FX_SPU=mode))
            self.assertEqual(r.returncode, 0, r.stdout)
            self.assertNotIn('DIFFERENCE', r.stdout)

    X86 = unittest.skipUnless(neon_forms.X86, 'an x86 test')

    def test_images(self):
        for n in (2, 3, 4, 5):
            self.image(n, 'default', ['-mavx2'] if neon_forms.X86 else [])

    @X86
    def test_rz_only(self):
        for n in (3, 5):
            self.image(n, 'rz_only', ['-mavx2', '-mfma', '-DSPU_FLOAT_RZ_ONLY'])

    @X86
    def test_without_avx2(self):
        self.image(5, 'sse4', ['-msse4.1'])

    @X86
    def test_neon_forms(self):
        for n in (3, 5):
            self.image(n, 'neon', ['-mavx2'], neon=True)


if __name__ == '__main__':
    unittest.main()
