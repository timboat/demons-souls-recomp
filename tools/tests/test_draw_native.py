#!/usr/bin/env python3
"""project/ds_draw_native.cpp does what the lifted functions do (NOTES fixes 372, 380 and 396), on made-up data, without the game.

    python3 tools/tests/test_draw_native.py            (under a minute, one core, two for a second)

Takes func_0006DF60 (with 0006DC48 and 000840C8), func_000EF3A8, func_00CFEC70, func_00A43718, func_0094FB58, 0094FCA8 and 01666594 out of the lifted, patched tree
(port/recompiled, or DS_RECOMP_DIR), builds them with draw_native_check.cpp and runs the cases: once with the lifter's
text, once after tools/lift_opt.py as the Windows build has it, once with all its passes, and that
once more with the NEON forms (neon_shim/arm_neon.h). The lifted text stays in a temporary folder. Skipped when there is no lifted tree, no patched runtime or no clang.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import neon_forms   # noqa: E402

RECOMP = os.environ.get('DS_RECOMP_DIR') or os.path.join(ROOT, 'port', 'recompiled')
DEPS = os.environ.get('PS3RECOMP_DIR') or os.path.join(ROOT, 'deps', 'ps3recomp')
FUNCS = (('013', '000840C8'), ('013', '0006DC48'), ('013', '0006DF60'), ('015', '000EF3A8'), ('075', '00CFEC70'),
         ('061', '00A43718'), ('056', '0094FCA8'), ('056', '0094FB58'), ('126', '01666594'))
HOOKS = {'0006DF60': 'ds_palette_set', '000EF3A8': 'ds_model_bones', '00CFEC70': 'ds_const_upload',
         '00A43718': 'ds_box_visible', '0094FB58': 'ds_draw_sin', '0094FCA8': 'ds_draw_cos', '01666594': 'ds_draw_copy'}
ALL_PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'
CASES = os.environ.get('DS_DRAW_CASES', '20000')


def read(p):
    with open(p, 'rb') as f:
        return f.read().replace(b'\r\n', b'\n').decode('utf-8', 'surrogateescape')


def clang():
    for c in (os.environ.get('CXX'), 'clang++', r'C:\Program Files\LLVM\bin\clang++.exe'):
        p = c and shutil.which(c)
        if p:
            return p
    return None


class DrawNative(unittest.TestCase):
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
        cls.tmp = tempfile.TemporaryDirectory()
        src = os.path.join(cls.tmp.name, 'raw')
        os.mkdir(src)
        units = {u: read(os.path.join(RECOMP, 'ppu_recomp_%s.cpp' % u)) for u, _ in FUNCS}
        first = units['075']
        out = [first[:first.index('\nvoid func_') + 1]]                       # the lifter's preamble
        for u, a in FUNCS:
            m = re.search(r'(?:^extern "C" int \w+\(ppu_context\* ctx\);[^\n]*\n)?^void func_%s\(ppu_context\* ctx\) \{\n.*?^\}\n' % a,
                          units[u], re.M | re.S)
            assert m, 'func_' + a
            if a in HOOKS and HOOKS[a] + '(ctx)) return;' not in m.group(0):
                raise unittest.SkipTest('func_%s has no hook: patches/lifted-code.patch is not in %s' % (a, RECOMP))
            out.append(m.group(0) + '\n')
        for n, t in (('ppu_recomp_900.cpp', ''.join(out)), ('ppu_recomp.h', read(os.path.join(RECOMP, 'ppu_recomp.h')))):
            with open(os.path.join(src, n), 'w', encoding='utf-8', errors='surrogateescape', newline='\n') as f:
                f.write(t)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_with(self, name, passes, extra=(), neon=False):
        d = os.path.join(self.tmp.name, 'raw')
        if passes:
            o = os.path.join(self.tmp.name, name)
            subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), d, o, '--passes', passes, '-j', '1'],
                           check=True, stdout=subprocess.DEVNULL)
            d = o
            for h in HOOKS.values():
                self.assertIn(h + '(ctx)) return;', read(os.path.join(d, 'ppu_recomp_900.cpp')))
        exe = os.path.join(self.tmp.name, name + '.exe')
        ppu = os.path.join(DEPS, 'runtime', 'ppu')
        inc, tests = neon_forms.make(ppu, os.path.join(self.tmp.name, name + '_src')) if neon else (['-I', ppu], HERE)
        flags = ['-std=c++20', '-O2', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-w', '-D_CRT_SECURE_NO_WARNINGS', *extra,
                 '-I', d, *inc, '-I', os.path.join(DEPS, 'include')]
        if os.name != 'nt':
            flags.append('-pthread')
        subprocess.run([self.cxx, *flags, os.path.join(d, 'ppu_recomp_900.cpp'), os.path.join(tests, 'draw_native_check.cpp'), '-o', exe], check=True)
        r = subprocess.run([exe, CASES], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
        sys.stderr.write('%s: %s' % (name, r.stdout))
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


if __name__ == '__main__':
    unittest.main()
