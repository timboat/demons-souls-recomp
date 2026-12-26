#!/usr/bin/env python3
"""project/ds_draw_native.cpp does what the lifted functions do (NOTES fixes 372, 380 and 396), on made-up data, without the game.

    python3 tools/tests/test_draw_native.py            (under a minute, one core, two for a second)

Takes the bone palette with its two steps, the bones of a pose, the shader constants, the box, the sine, the cosine and the copy out of the
lifted, patched tree (port/recompiled, or DS_RECOMP_DIR), whichever disc it is of: DS_DISC in its ppu_recomp.h says so, and
project/ds_disc.h has the addresses. Builds them with draw_native_check.cpp and runs the cases: once with the lifter's text, once after
tools/lift_opt.py as the Windows build has it, once with all its passes, and that once more with the NEON forms (neon_shim/arm_neon.h).
The lifted text stays in a temporary folder. Skipped when there is no lifted tree, no patched runtime or no clang, and when the tree has none
of the hooks: its disc's patch is not in it. A tree with some of them has lost a piece of the patch, and that fails.
"""
import functools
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
sys.path.insert(0, HERE)
import neon_forms   # noqa: E402

RECOMP = os.environ.get('DS_RECOMP_DIR') or os.path.join(ROOT, 'port', 'recompiled')
DEPS = os.environ.get('PS3RECOMP_DIR') or os.path.join(ROOT, 'deps', 'ps3recomp')
DISCS = ('US', 'Europe', 'Asia 1.00', 'Japan 1.00', 'Asia 1.04', 'Japan 1.04')      # DS_DISC, in the order of ds_disc.h
PATCHES = tuple('patches/lifted-code%s.patch' % d for d in ('', '-eu', '-asia', '-japan', '-asia104', '-japan104'))          # in the same order
HOOKS = {'palette': 'ds_palette_set', 'bones': 'ds_model_bones', 'consts': 'ds_const_upload', 'box': 'ds_box_visible',
         'cosine': 'ds_draw_cos', 'sine': 'ds_draw_sin', 'copy': 'ds_draw_copy'}              # field of ds_disc.h -> its native form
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


def disc_table():
    """The rows of project/ds_disc.h, as tools/disc_check.py reads them; here without numpy."""
    t = read(os.path.join(ROOT, 'project', 'ds_disc.h'))
    t = t[t.index('struct DsDisc {'):]
    names = re.findall(r'(?m)^    u?int32_t +(\w+);', t[:t.index('};')]) + ['curve%d%d' % (w, k) for w in range(3) for k in range(4)]
    rows = [[int(x, 0) for x in re.findall(r'-?\b(?:0x[0-9A-F]+|\d+)\b', r)] for r in re.findall(r'(?s)    \{   /\* .*?\n(.*?)\n    \},', t)]
    assert len(rows) == len(DISCS) and all(len(r) == len(names) for r in rows), 'project/ds_disc.h looks different now'
    return [dict(zip(names, r)) for r in rows]


def which_disc(header):
    """DS_DISC of a lifted tree, out of the text of its ppu_recomp.h: every patch but the US one puts it there."""
    m = re.search(r'(?m)^#define DS_DISC +(\d+)', header)
    n = int(m[1]) if m else 0
    if n >= len(DISCS):
        raise unittest.SkipTest('DS_DISC %d in %s: project/ds_disc.h does not know that disc' % (n, RECOMP))
    return n


def scan(hooks=()):
    """({function: file} of the lifted tree, those of the hooks that are in it); the files are cut elsewhere on every disc."""
    unit, there = {}, set()
    for p in sorted(glob.glob(os.path.join(RECOMP, 'ppu_recomp_*.cpp'))):
        with open(p, 'rb') as f:
            b = f.read()
        there |= {h for h in hooks if h.encode() + b'(ctx)) return;' in b}
        unit.update((a.decode(), p) for a in re.findall(rb'(?m)^void func_([0-9A-F]{8})\(ppu_context\* ctx\) \{', b))
    return unit, there


def disc_by_functions(unit, fields, n):
    """Whose program the tree is by its functions, for a tree without a patch does not say so. n: what it says, kept if in doubt."""
    fits = [i for i, r in enumerate(disc_table()) if any(r[f] for f in fields) and all('%08X' % r[f] in unit for f in fields if r[f])]
    return fits[0] if len(fits) == 1 else n


class Lifted:
    """The lifted tree in RECOMP: whose program it is, and its functions by the names of ds_disc.h. hooks: field of ds_disc.h -> native form.
    SkipTest if the tree cannot be used, or has none of the hooks. A failure: some of them are there and others are not, one is there
    for which ds_disc.h has a 0, or one is not where ds_disc.h says."""

    def __init__(self, hooks):
        header = os.path.join(RECOMP, 'ppu_recomp.h')
        if not os.path.exists(os.path.join(DEPS, 'runtime', 'ppu', 'ppu_vmx.h')):
            raise unittest.SkipTest('no runtime in ' + DEPS)
        if not os.path.exists(header) or not glob.glob(os.path.join(RECOMP, 'ppu_recomp_*.cpp')):
            raise unittest.SkipTest('no lifted tree in ' + RECOMP)
        self.header = read(header)
        says = which_disc(self.header)
        self.unit, there = scan(hooks.values())
        n = disc_by_functions(self.unit, hooks, says)
        assert n == says or not there, '%s: ppu_recomp.h says it is of %s (DS_DISC %d), but the functions are those of %s: a piece of %s is missing' % (
            RECOMP, DISCS[says], says, DISCS[n], PATCHES[n])
        self.name, self.at = DISCS[n], disc_table()[n]
        strange = sorted(h for f, h in hooks.items() if h in there and not self.at[f])
        assert not strange, '%s: %s in %s, but project/ds_disc.h has a 0 for it (a function without a native form)' % (self.name, ', '.join(strange), RECOMP)
        lost = sorted(h for f, h in hooks.items() if h not in there and self.at[f])
        if lost and not there:
            raise unittest.SkipTest('%s: none of the hooks (%s) in %s: %s with them is not applied there' % (self.name, ', '.join(lost), RECOMP, PATCHES[n]))
        assert not lost, '%s: no hook %s in %s, but %s: a piece of %s is missing' % (self.name, ', '.join(lost), RECOMP, ', '.join(sorted(there)), PATCHES[n])
        for f in hooks:
            if not self.at[f]:
                raise unittest.SkipTest('%s: %s is a different function there and has no native form (0 in project/ds_disc.h)' % (self.name, f))
        self.source = functools.lru_cache(None)(read)

    def func(self, field):
        """The name, without "func_", of the function a field of ds_disc.h has the address of."""
        return '%08X' % self.at[field]

    def text(self, a, hook=None):
        assert a in self.unit, '%s: no func_%s in %s' % (self.name, a, RECOMP)
        t = re.search(r'(?:^extern "C" int \w+\(ppu_context\* ctx\);[^\n]*\n)?^void func_%s\(ppu_context\* ctx\) \{\n.*?^\}\n' % a,
                      self.source(self.unit[a]), re.M | re.S)[0]
        assert not hook or hook + '(ctx)) return;' in t, '%s: %s is not in func_%s, but elsewhere in %s' % (self.name, hook, a, RECOMP)
        return t

    def preamble(self, a):
        """What the lifter puts before the first function of a unit."""
        t = self.source(self.unit[a])
        return t[:t.index('\nvoid func_') + 1]

    def write(self, folder, text):
        os.mkdir(folder)
        for n, t in (('ppu_recomp_900.cpp', text), ('ppu_recomp.h', self.header)):
            with open(os.path.join(folder, n), 'w', encoding='utf-8', errors='surrogateescape', newline='\n') as f:
                f.write(t)


def calls(text):
    """The functions a lifted one calls by name, in order. Its last line may go on in the next function; behind a return, that is dead."""
    return list(dict.fromkeys(re.findall(r'\bfunc_([0-9A-F]{8})\(ctx\);', text)))


class DrawNative(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cxx = clang()
        if not cls.cxx:
            raise unittest.SkipTest('no clang++')
        cls.lifted = t = Lifted(HOOKS)
        name = {f: t.func(f) for f in (*HOOKS, 'usleep')}
        text = {name[f]: t.text(name[f], h) for f, h in HOOKS.items()}
        # the palette's own steps: one for a bone, the changed ones to the constants, a question of the options
        todo = calls(text[name['palette']])
        while todo:
            a = todo.pop()
            if a not in text:
                text[a] = t.text(a)
                todo += calls(text[a])
        assert len(text) == len(HOOKS) + 3, '%s: the palette has other steps: %s' % (t.name, ' '.join(text))
        # the constants call usleep and the stub that ends in the game's memcpy; the check has its own for both
        stub = [a for a in calls(text[name['consts']]) if a != name['usleep']]
        assert len(stub) == 1 and re.search(r'g_trampoline_fn = \(void\(\*\)\(void\*\)\)func_(\w+)', t.text(stub[0]))[1] == name['copy'], \
            '%s: the constants call something else: %s' % (t.name, stub)
        assert 'ctx->lr = 0x%08X; func_%s(ctx);' % (t.at['usleep_lr'], name['usleep']) in text[name['consts']], t.name + ': usleep_lr'
        cls.names = ['-DFN_%s=func_%s' % (f.upper(), a) for f, a in (*name.items(), ('memcpy', stub[0]))]
        cls.tmp = tempfile.TemporaryDirectory()
        t.write(os.path.join(cls.tmp.name, 'raw'), t.preamble(name['consts']) + '\n'.join(text[a] for a in sorted(text)))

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
        flags = ['-std=c++20', '-O2', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-w', '-D_CRT_SECURE_NO_WARNINGS', *extra, *self.names,
                 '-I', d, *inc, '-I', os.path.join(DEPS, 'include'), '-I', os.path.join(ROOT, 'project')]      # the last one: ds_disc.h
        if os.name != 'nt':
            flags.append('-pthread')
        subprocess.run([self.cxx, *flags, os.path.join(d, 'ppu_recomp_900.cpp'), os.path.join(tests, 'draw_native_check.cpp'), '-o', exe], check=True)
        r = subprocess.run([exe, CASES], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
        sys.stderr.write('%s, %s: %s' % (self.lifted.name, name, r.stdout))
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
