"""tools/spu_regions.py (NOTES fix 374): what it takes, what it leaves alone, and, when a clang is there, that the
compare build of a small made-up image finds nothing in a right rewrite and something in a wrong one.

Run: python -m unittest discover -s tools/tests   (from the repository root). No game data is used.
"""
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import spu_regions as rg  # noqa: E402

P = 'img_spu_func_'
HEAD = '#include "spu_recomp.h"\n#include "spu_context.h"\n#include "spu_helpers.h"\n\n'


def fn(pc, *body):
    return 'void %s%08X(spu_context* ctx) {\n%s\n}\n' % (P, pc, '\n'.join(b if b.endswith(':') else '        ' + b for b in body))


def to(pc):
    return '{ SPU_DIRECT(ctx, 0x%X, %s%08X); }' % (pc, P, pc)


LOOP = (fn(0x100, 'ctx->gpr[3] = spu_ai(ctx->gpr[3], -1);', 'ctx->gpr[4] = spu_fma(ctx->gpr[5], ctx->gpr[6], ctx->gpr[4]);',
           'if (ctx->gpr[3]._u32[0] == 0) ' + to(0x300), to(0x200))
        + fn(0x200, 'ctx->gpr[7] = spu_ls_read128(ctx, ctx->gpr[8]._u32[0] + 0x10);', '/* branch hint (ignored) */;',
             'spu_ls_write128(ctx, ctx->gpr[8]._u32[0] + ctx->gpr[3]._u32[0], ctx->gpr[4]);', to(0x100)))
SELF = fn(0x400, 'loc_00000400:', 'ctx->gpr[9] = spu_fs(ctx->gpr[9], ctx->gpr[10]);', 'ctx->gpr[3] = spu_ai(ctx->gpr[3], -1);',
          'if (ctx->gpr[3]._u32[0] != 0) goto loc_00000400;', 'SPU_RET(ctx);')
SPAN = fn(0x500, 'spu_wrch(ctx, MFC_LSA, ctx->gpr[2]);', 'loc_00000510:', 'ctx->gpr[11] = spu_a(ctx->gpr[11], ctx->gpr[3]);',
          'ctx->gpr[3] = spu_ai(ctx->gpr[3], -1);', 'if (ctx->gpr[3]._u32[0] != 0) goto loc_00000510;',
          'ctx->gpr[12] = spu_rdch(ctx, SPU_RdDec);', 'SPU_RET(ctx);')
LINE = fn(0x300, 'ctx->gpr[20] = spu_shufb(ctx->gpr[4], ctx->gpr[7], ctx->gpr[13]);', 'SPU_RET(ctx);')
IMAGE = HEAD + LOOP + LINE + SELF + SPAN


def tree(d):
    out = {}
    for f in glob.glob(d + '/*/*'):
        with open(f, 'rb') as i:
            out[f] = i.read()
    return out


class Shapes(unittest.TestCase):
    def test_sets_loops_and_spans(self):
        text, log = rg.convert(IMAGE)
        self.assertEqual(sorted(log), ['loop 00000400', 'loop 00000510 inside 00000500',
                                       'loop of 2 blocks 00000100, entered at 00000100'])
        self.assertIn('u128 r3, r4, r5, r6, r7, r8;', text)
        self.assertIn(LINE, text)                                    # an ordinary block is as lifted
        self.assertIn('spu_wrch(ctx, MFC_LSA, ctx->gpr[2]);', text)  # so is what stands around a span
        self.assertEqual(text.count('void %s' % P), IMAGE.count('void %s' % P))
        self.assertTrue(text.startswith('#define SPU_LS_NODIAG 1\n'))
        self.assertNotIn('SPU_RG_CHECK', text)

    def test_every_backward_edge_reads_memory_again(self):
        text, _ = rg.convert(IMAGE)
        self.assertEqual(len(re.findall(r'RG_FRESH\(\); goto ', text)), 3)

    def test_long_blocks_only_when_asked(self):
        self.assertNotIn('block 00000300', rg.convert(IMAGE)[1])
        self.assertIn('block 00000300', rg.convert(IMAGE, blocks=2)[1])

    def test_leaves_what_it_does_not_know(self):
        for bad in ('ctx->gpr[7] = spu_rdch(ctx, MFC_RdAtomicStat);', 'spu_arch_fence();', 'ctx->gpr[7]._u32[1] += 4;',
                    'memcpy(&ctx->gpr[7], x, 16);', 'if (g_flag) ctx->gpr[7] = spu_il(0);', 'some_call(ctx->gpr[7]);',
                    'ctx->pc = ctx->gpr[3]._u32[0]; g_spu_trampoline_fn = spu_indirect_branch; return;', 'uint32_t t = 0;',
                    'spu_unsupported(0x1234, ".word");'):
            text, log = rg.convert(HEAD + LOOP.replace('/* branch hint (ignored) */;', bad) + LINE)
            self.assertEqual(log, [], bad)
            self.assertIn(bad, text)

    def test_refuses_a_second_pass(self):
        with self.assertRaises(ValueError):
            rg.convert(rg.convert(IMAGE)[0])

    def test_files(self):
        with tempfile.TemporaryDirectory() as d:
            src, dst = os.path.join(d, 'spu'), os.path.join(d, 'out')
            for n in (6, 7):
                os.makedirs(os.path.join(src, 'spu_%04d_at_0000%d000' % (n, n)))
                for f, t in (('spu_recomp.c', IMAGE), ('spu_recomp.h', '')):
                    with open(os.path.join(src, 'spu_%04d_at_0000%d000' % (n, n), f), 'w', newline='\n') as o:
                        o.write(t)
            before = tree(src)
            quiet = open(os.devnull, 'w')
            old, sys.stdout = sys.stdout, quiet
            try:
                rg.main([src, dst, '--images', '6,7'])
                out = os.path.join(dst, 'spu_0006_at_00006000', 'spu_recomp.c')
                os.utime(out, (1, 1))
                rg.main([src, dst, '--images', '6'])
            finally:
                sys.stdout = old
                quiet.close()
            self.assertEqual(int(os.stat(out).st_mtime), 1)          # unchanged, so not built again
            self.assertEqual(before, tree(src))
            self.assertFalse(os.path.exists(os.path.join(dst, 'spu_0007_at_00007000', 'spu_recomp.c')))
            with self.assertRaises(SystemExit):
                rg.main([src, dst, '--images', '9'])


def clang():
    for c in (shutil.which('clang'), 'C:/Program Files/LLVM/bin/clang.exe'):
        if c and os.path.isfile(c):
            return c


PROTOS = '#include "spu_context.h"\n#define spu_functions_done 1\n' + ''.join(
    'void %s%08X(spu_context* ctx);\n' % (P, x) for x in (0x100, 0x200, 0x300, 0x400, 0x500)) + \
    'void spu_wrch(spu_context*, uint32_t, u128); u128 spu_rdch(spu_context*, uint32_t);\nvoid spu_indirect_branch(spu_context*);\n'
# test_the_ways_through_the_game_code: calls the public functions the way spu_drain.c does
WAYS = r"""
#include "spu_recomp.c"
#include <stdio.h>
#include <stdlib.h>
#include "tests/spu_ls_watch_fixture.h"
volatile int g_spu_direct = 1; uint8_t g_spu_stack_reset_hint[1024];
SPU_THREAD_LOCAL void (*g_spu_trampoline_fn)(spu_context*);
void spu_indirect_branch(spu_context* ctx) { exit(5); }
static void (*const entry[4])(spu_context*) = { img_spu_func_00000100, img_spu_func_00000200, img_spu_func_00000400, img_spu_func_00000500 };
int main(void)
{
    spu_context* c = (spu_context*)calloc(1, sizeof *c);
    for (int way = 0; way < 4; way++) for (int e = 0; e < 4; e++) for (int again = 0; again < 2; again++) {
        g_spu_direct = way != 1;
        g_spu_stack_reset_hint[0x200 >> 2] = way == 2;
        memset(c, 0, sizeof *c); c->ls = c->ls_store;
        c->int_enable = way == 3; c->event_mask = 1; c->event_status = again;
        for (int i = 0; i < SPU_LS_SIZE; i++) c->ls_store[i] = (uint8_t)(i * 7 + (i >> 8));
        for (int r = 0; r < 128; r++) for (int l = 0; l < 4; l++) c->gpr[r]._u32[l] = 0x3F800000u + (uint32_t)(r * 0x11111 + l * 0x777);
        for (int l = 0; l < 4; l++) c->gpr[3]._u32[l] = 37;
        c->gpr[8]._u32[0] = 0x1000;
        g_spu_trampoline_fn = entry[e];
        for (int n = 0; g_spu_trampoline_fn && g_spu_trampoline_fn != spu_indirect_branch; n++) {
            void (*f)(spu_context*) = g_spu_trampoline_fn;
            if (n > 1000) return 6;
            c->steps++; g_spu_trampoline_fn = 0; f(c);
        }
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < sizeof c->gpr; i++) h = (h ^ ((uint8_t*)c->gpr)[i]) * 1099511628211ull;
        for (int i = 0; i < SPU_LS_SIZE; i++) h = (h ^ c->ls_store[i]) * 1099511628211ull;
        printf("%d %d %d %016llX %X %d\n", way, e, again, (unsigned long long)h, (unsigned)c->pc, g_spu_trampoline_fn != 0);
    }
    return 0;
}
"""

RT = os.path.join(ROOT, 'deps', 'ps3recomp', 'runtime', 'spu')


@unittest.skipUnless(clang() and os.path.isfile(os.path.join(RT, 'spu_regions_rt.h')), 'needs clang and deps/ps3recomp')
class Compare(unittest.TestCase):
    def compile(self, d, exe, *files):
        x86 = ['-mavx2'] if os.environ.get('PROCESSOR_ARCHITECTURE', os.uname().machine if hasattr(os, 'uname') else '') in ('AMD64', 'x86_64') else []
        subprocess.run([clang(), '-O1', *x86, '-w', '-D_CRT_SECURE_NO_WARNINGS', '-DSPU_USE_DISPATCH_MT', '-fno-strict-aliasing', '-fwrapv',
                        '-ffp-contract=off', '-I', d, '-I', RT, '-I', os.path.join(RT, '..', '..', 'include'), '-I', os.path.join(RT, '..', '..'),
                        *files, *([] if os.name == 'nt' else ['-lm', '-lpthread']), '-o', exe], check=True)

    def run_image(self, spoil=None):
        text, _ = rg.convert(IMAGE, blocks=2, check=True)
        if spoil:
            new = re.sub(spoil[0], spoil[1], text, count=1)
            self.assertNotEqual(new, text)
            text = new
        with tempfile.TemporaryDirectory() as d:
            for f, t in (('spu_recomp.c', text), ('spu_recomp.h', PROTOS)):
                with open(os.path.join(d, f), 'w', newline='\n') as o:
                    o.write(t)
            exe = os.path.join(d, 't.exe')
            self.compile(d, exe, os.path.join(RT, 'tests', 'spu_regions_main.c'), os.path.join(RT, 'tests', 'spu_regions_stubs.c'))
            return subprocess.run([exe, '20', '500'], capture_output=True, text=True)

    def test_the_ways_through_the_game_code(self):
        """The public functions as the runtime calls them: a drain loop, tail calls on and off, a stack reset hint inside
        the loop, a pending interrupt. Lifted, rewritten and compare build must leave the same state."""
        flat = IMAGE.replace('spu_wrch(ctx, MFC_LSA, ctx->gpr[2]);', 'ctx->gpr[2] = spu_a(ctx->gpr[2], ctx->gpr[3]); /* c */').replace(
            'ctx->gpr[12] = spu_rdch(ctx, SPU_RdDec);', 'if (ctx->steps) ctx->gpr[12] = ctx->gpr[3];')
        runs = []
        for text in (flat, rg.convert(flat)[0], rg.convert(flat, blocks=2, check=True)[0]):
            with tempfile.TemporaryDirectory() as d:
                for f, t in (('spu_recomp.c', text), ('spu_recomp.h', PROTOS), ('main.c', WAYS)):
                    with open(os.path.join(d, f), 'w', newline='\n') as o:
                        o.write(t)
                exe = os.path.join(d, 't.exe')
                self.compile(d, exe, os.path.join(d, 'main.c'))
                r = subprocess.run([exe], capture_output=True, text=True, env=dict(os.environ, SPU_RG_CHECK='2'))
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertNotIn('DIFFERENT', r.stderr)
                runs.append(r.stdout)
        self.assertEqual(len(runs[0].splitlines()), 32)
        self.assertEqual(runs[0], runs[1])
        self.assertEqual(runs[0], runs[2])

    def test_right(self):
        r = self.run_image()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('4 regions x 20 seeds = 80 runs, 0 different', r.stdout)

    def test_a_wrong_register_is_found(self):
        r = self.run_image((r'r4 = spu_fma\(r5, r6, r4\)', 'r4 = spu_fma(r5, r6, r5)'))
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn('DIFFERENT 00000100', r.stderr)

    def test_a_store_left_out_at_the_end_is_found(self):
        r = self.run_image((r'ctx->gpr\[9\] = r9; SPU_RET', 'SPU_RET'))
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
