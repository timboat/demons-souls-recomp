#!/usr/bin/env python3
"""The native particle code does what the lifted functions do (NOTES fix 377), on made-up data, without the game.

    python3 tools/tests/test_fx_native.py            (one to two minutes, one core)

project/ds_fx_native.cpp: takes the two billboard functions and their twelve curve functions out of the lifted, patched tree
(port/recompiled, or DS_RECOMP_DIR), whichever disc it is of (project/ds_disc.h has the addresses), builds them with fx_native_check.cpp and runs the cases: with the lifter's text, after
tools/lift_opt.py as the Windows build has it, with all its passes, and that once more with the NEON forms.
project/ds_fx_spu.cpp: builds fx_spu_check.c with the lifted images 2, 3, 4 and 5 (port/spu) as the default and as the
RZ-only build compile them, and compares; the NEON forms for images 3 and 5. The kernel itself never needs AVX2.
The lifted text stays in a temporary folder. Skipped when there is no lifted tree, no patched runtime or no clang, and when the tree has none
of the hooks: its disc's patch is not in it. A tree with some of them has lost a piece of the patch, and that fails.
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
from test_draw_native import ALL_PASSES, DEPS, PATCHES, RECOMP, ROOT, Lifted, clang, disc_by_functions, read, scan, which_disc   # noqa: E402

HOOKS = {'fx_addr': 'ds_fx_billboards', 'fx_own': 'ds_fx_billboards_own'}      # field of ds_disc.h -> its native form; the second: fix 395
CURVES = ['curve%d%d' % (w, k) for w in range(3) for k in range(4)]
CASES = os.environ.get('DS_FX_CASES', '20000')
IMAGES = (2, 3, 4, 5)
SPU_HOOK = re.compile(r'\(ds_fx_spu_\w+\(ctx, spu_\w+_spu_func_([0-9A-F]{8})')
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
        cls.lifted = t = Lifted(HOOKS)
        name = {f: t.func(f) for f in (*HOOKS, *CURVES)}
        text = {a: t.text(a, HOOKS.get(f)) for f, a in name.items()}
        assert 'ctx->lr = 0x%08X; ps3_indirect_call(ctx);' % t.at['fx_lr'] in text[name['fx_addr']], t.name + ': fx_lr'
        cls.names = ['-DFN_%s=func_%s' % ({'fx_addr': 'PLAIN', 'fx_own': 'OWN_MATRIX'}.get(f) or 'CURVE_' + f[5:], a) for f, a in name.items()]
        cls.tmp = tempfile.TemporaryDirectory()
        cls.src = os.path.join(cls.tmp.name, 'raw')
        t.write(cls.src, t.preamble(name['fx_addr']) + '\n'.join(text[a] for a in sorted(text)))

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_with(self, name, passes, extra=(), neon=False):
        d = self.src
        if passes:
            d = os.path.join(self.tmp.name, name)
            subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), self.src, d, '--passes', passes, '-j', '1'],
                           check=True, stdout=subprocess.DEVNULL)
            for h in HOOKS.values():
                self.assertIn(h + '(ctx)) return;', read(os.path.join(d, 'ppu_recomp_900.cpp')))
        exe = os.path.join(self.tmp.name, name + '.exe')
        ppu = os.path.join(DEPS, 'runtime', 'ppu')
        inc, tests = neon_forms.make(ppu, os.path.join(self.tmp.name, name + '_src')) if neon else (['-I', ppu], HERE)
        flags = ['-std=c++20', '-O2', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-w', '-D_CRT_SECURE_NO_WARNINGS', *extra, *self.names,
                 '-I', d, *inc, '-I', os.path.join(DEPS, 'include'), '-I', os.path.join(ROOT, 'project')]      # the last one: ds_disc.h
        subprocess.run([self.cxx, *flags, os.path.join(d, 'ppu_recomp_900.cpp'), os.path.join(tests, 'fx_native_check.cpp'), '-o', exe], check=True)
        r = run_exe('%s, %s' % (self.lifted.name, name), [exe, CASES])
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
        header = os.path.join(RECOMP, 'ppu_recomp.h')               # it says whose program this is (project/ds_disc.h)
        if not os.path.exists(header):
            raise unittest.SkipTest('no lifted tree in ' + RECOMP)
        n = which_disc(read(header))
        text = {i: glob.glob(os.path.join(SPU_DIR, 'spu_%04d_at_*' % i, 'spu_recomp.c')) for i in IMAGES}
        if not any(text.values()):
            raise unittest.SkipTest('no lifted images in ' + SPU_DIR)
        cls.entry = {i: SPU_HOOK.search(read(p[0])) for i, p in text.items() if p}
        lost = [i for i in cls.entry if not cls.entry[i]]
        if len(lost) == len(cls.entry):
            raise unittest.SkipTest('no hook ds_fx_spu_... in %s: %s with them is not applied there' % (SPU_DIR, PATCHES[disc_by_functions(scan()[0], HOOKS, n)]))
        assert not lost, 'no hook ds_fx_spu_... in image %s of %s, but in the others: a piece of %s is missing' % (' and '.join(map(str, lost)), SPU_DIR, PATCHES[n])
        cls.tmp = tempfile.TemporaryDirectory()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def image(self, n, name, simd, neon=False):
        d = glob.glob(os.path.join(SPU_DIR, 'spu_%04d_at_*' % n))
        elf = glob.glob(os.path.join(SPU_DIR, 'images', 'spu_%04d_at_*.elf' % n))
        if n not in self.entry or not elf:
            self.skipTest('no lifted image %d with its .elf in %s' % (n, SPU_DIR))
        entry = self.entry[n][1]
        o = os.path.join(self.tmp.name, '%s_%d' % (name, n))
        flags = ['-O2', '-w', '-D_CRT_SECURE_NO_WARNINGS', '-ffp-contract=off', '-fno-strict-aliasing', '-fwrapv',
                 '-DSPU_USE_DISPATCH_MT', '-I', self.rt, '-I', os.path.join(DEPS, 'include'), '-I', DEPS]
        cc = [self.cxx, '-x', 'c', '-std=c11']
        subprocess.run([*cc, *flags, *simd, '-DIMAGE=%d' % n, '-DENTRY=0x' + entry, '-I', d[0], '-c', os.path.join(HERE, 'fx_spu_check.c'), '-o', o + '_a.o'], check=True)
        subprocess.run([*cc, '-w', '-c', os.path.join(HERE, 'fx_spu_stubs.c'), '-o', o + '_b.o'], check=True)
        k = ['-DDS_FX_NEON_TEST', '-mfma', '-I', os.path.join(HERE, 'neon_shim')] if neon else []   # as the game builds it: no SIMD flag
        subprocess.run([self.cxx, '-std=c++20', *flags, *k, '-I', RECOMP, '-I', os.path.join(DEPS, 'runtime', 'ppu'), '-c', os.path.join(ROOT, 'project', 'ds_fx_spu.cpp'), '-o', o + '_c.o'], check=True)
        subprocess.run([self.cxx, o + '_a.o', o + '_b.o', o + '_c.o', '-o', o + '.exe'], check=True)
        for mode, args in (('1', [CASES, 'time']), ('2', ['2000'])):
            r = run_exe('%s, image %d' % (name, n), [o + '.exe', elf[0], *args], dict(os.environ, DES_FX_SPU=mode))
            self.assertEqual(r.returncode, 0, r.stdout)
            self.assertNotIn('DIFFERENCE', r.stdout)

    X86 = unittest.skipUnless(neon_forms.X86, 'an x86 test')

    def test_images(self):
        for n in IMAGES:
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
