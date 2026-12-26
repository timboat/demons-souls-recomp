#!/usr/bin/env python3
"""The command dispatcher with DES_DISPQ_FAST does what its chain does (NOTES fixes 381 and 397), on a made-up queue, without the game.

    python3 tools/tests/test_dispq_fast.py          (ten seconds, one core)

Builds port/spu's image 1 (DS_SPU_DIR = another lifted, patched spu folder) with dispq_fast_check.c. Skipped when it is not there.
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
from test_fx_native import DEPS, SPU_DIR, clang, read   # noqa: E402

NEVER = '''#include <stdio.h>
#include <stdlib.h>
#define NEVER(name) void name(void) { fprintf(stderr, "dispq_fast_check: %s was called\\n", #name); exit(3); }
NEVER(spu_getllar_poll_wait) NEVER(spu_halt) NEVER(spu_rchcnt) NEVER(spu_rdch_lr_wait)
NEVER(spu_register_function) NEVER(spu_stop)
void ps3_hot_thread(int k) { (void)k; }
unsigned long long g_spu_mfc_cache_gen, g_spu_stack_reset_count; int g_spu_wrch_diag, g_yz_lockstep_on;
'''


class Dispatcher(unittest.TestCase):
    def test_same_as_the_chain(self):
        cxx, rt = clang(), os.path.join(DEPS, 'runtime', 'spu')
        d = glob.glob(os.path.join(SPU_DIR, 'spu_0001_at_*'))
        if not cxx or not d or not os.path.exists(os.path.join(rt, 'spu_helpers.h')) or 'des_dqf_run' not in read(os.path.join(d[0], 'spu_recomp.c')):
            self.skipTest('no clang, runtime or lifted image 1 with the fast run')
        with tempfile.TemporaryDirectory() as t:
            cc = [cxx, '-x', 'c', '-std=c11', '-O2', '-w', '-D_CRT_SECURE_NO_WARNINGS', '-fno-strict-aliasing', '-fwrapv']
            with open(os.path.join(t, 'never.c'), 'w') as f:
                f.write(NEVER)
            inc = ['-I', rt, '-I', os.path.join(DEPS, 'include'), '-I', DEPS, '-I', d[0]]
            if 'spu_func_00004808(' not in read(os.path.join(d[0], 'spu_recomp.c')):          # the 1.00 discs of Asia and Japan
                inc.append('-DIMAGE_OLD')
            inc.append('-DIMG=' + os.path.basename(d[0]))
            simd = [] if 'arm64' in sys.version.lower() else ['-msse4.1']
            subprocess.run([*cc, *simd, *inc, '-DSPU_USE_DISPATCH_MT', '-c', os.path.join(HERE, 'dispq_fast_check.c'), '-o', os.path.join(t, 'check.o')], check=True)
            subprocess.run([*cc, '-c', os.path.join(t, 'never.c'), '-o', os.path.join(t, 'never.o')], check=True)
            exe = os.path.join(t, 'check.exe')
            subprocess.run([cxx, os.path.join(t, 'check.o'), os.path.join(t, 'never.o'), '-o', exe], check=True)
            for seed in ('1', '2', '3', '4'):
                want = None
                for batch, fast in (('0', '0'), ('1', '0'), ('1', '2'), ('1', '1')):
                    r = subprocess.run([exe, os.environ.get('DS_DISPQ_COMMANDS', '400000'), seed], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=300,
                                       env=dict(os.environ, DES_DISPQ_BATCH=batch, DES_DISPQ_FAST=fast))
                    sys.stderr.write('batch %s fast %s: %s' % (batch, fast, r.stdout))
                    self.assertEqual(r.returncode, 0, r.stdout)
                    h = re.search(r'hash (.*)', r.stdout)[1]
                    want = want or h
                    self.assertEqual(h, want)
            for seed in ('5', '6'):                                   # the lifted functions alone, the chain; every register and the local store
                want = None
                for native in '01':
                    r = subprocess.run([exe, os.environ.get('DS_DISPQ_COMMANDS', '400000'), seed, 'driveall'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=300,
                                       env=dict(os.environ, DES_DISPQ_NATIVE=native, DES_DISPQ_BATCH='0', DES_DISPQ_FAST='0'))
                    sys.stderr.write('native %s: %s' % (native, r.stdout))
                    self.assertEqual(r.returncode, 0, r.stdout)
                    h = re.search(r'hash (.*)', r.stdout)[1]
                    want = want or h
                    self.assertEqual(h, want)
            for seed in ('1', '2', '3'):                              # fix 397: two loops, lifted, compared and native
                want = None
                for fast, on in (('1', '0'), ('2', '1'), ('1', '1')):
                    r = subprocess.run([exe, os.environ.get('DS_DISPQ_LOOP_CASES', '6000'), seed, 'loops'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=300,
                                       env=dict(os.environ, DES_DISPQ_BATCH='1', DES_DISPQ_FAST=fast, DES_DISPQ_LOOPS=on))
                    sys.stderr.write('loops %s fast %s: %s' % (on, fast, r.stdout))
                    self.assertEqual(r.returncode, 0, r.stdout)
                    h = re.search(r'hash (.*)', r.stdout)[1]
                    want = want or h
                    self.assertEqual(h, want)


if __name__ == '__main__':
    unittest.main()
