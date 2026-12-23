#!/usr/bin/env python3
"""The render thread's runs of plain commands (NOTES fix 391) store what the word-by-word way stores, and the vertex constants written part by
part (fix 392) leave what a full copy leaves; and the vertex reading of fix 393 gives the plain form's bytes.

    python3 tools/tests/test_rsx_runs.py           (about 15 s, one core)

Builds libs/video/tests/test_rsx_run_bulk.c of the runtime (deps/ps3recomp, patched; or PS3RECOMP_DIR), and counts the two "how many words
until one that matters" functions of cellGcmSys.c and rsx_live_draw.c for every method and count. Skipped without clang.
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
VIDEO = os.path.join(os.environ.get('PS3RECOMP_DIR') or os.path.join(os.path.dirname(os.path.dirname(HERE)), 'deps', 'ps3recomp'), 'libs', 'video')
CC = next((shutil.which(c) for c in (os.environ.get('CC'), 'clang', r'C:\Program Files\LLVM\bin\clang.exe') if c and shutil.which(c)), None)


def text(name):
    with open(os.path.join(VIDEO, name), encoding='utf-8') as f:
        return f.read()


def function(src, head):
    i = src.index(head)
    return src[i:src.index('\n}\n', i) + 3]


@unittest.skipUnless(CC and os.path.exists(os.path.join(VIDEO, 'tests', 'test_rsx_run_bulk.c')), 'no clang or no patched runtime')
class Runs(unittest.TestCase):
    def go(self, src, *flags, env=None, args=()):
        with tempfile.TemporaryDirectory() as t:
            exe = os.path.join(t, 'a.exe')
            subprocess.run([CC, '-w', '-D_CRT_SECURE_NO_WARNINGS', *flags, '-I', VIDEO, '-I', os.path.join(VIDEO, '..', '..', 'include'), src, '-o', exe], check=True)
            r = subprocess.run([exe, *args], stdout=subprocess.PIPE, text=True, env={**os.environ, **(env or {})})
        sys.stderr.write(' '.join(flags) + ' %s: ' % (env or '') + r.stdout)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_store(self):
        self.go(os.path.join(VIDEO, 'tests', 'test_rsx_run_bulk.c'), '-O2')

    def test_store_other_seed(self):
        self.go(os.path.join(VIDEO, 'tests', 'test_rsx_run_bulk.c'), '-O1', args=('200000', '7'))

    def test_old_way(self):
        self.go(os.path.join(VIDEO, 'tests', 'test_rsx_run_bulk.c'), '-O2', env={'RSX_RUN_BULK': '0'}, args=('100000',))

    def test_constants(self):
        self.go(os.path.join(VIDEO, 'tests', 'test_const_ring.c'), '-O2')

    def test_vertices(self):
        src = [os.path.join(VIDEO, f) for f in ('rsx_vertex_compact.c', 'rsx_dispatch.c')]
        for flags, env in ((['-O2', '-msse4.2'], None), (['-O2', '-mavx2'], None), (['-O2'], {'RSX_VERTEX_RUNS': '0'}), (['-O1'], {'RSX_FETCH_SIMD': '0'})):
            if platform.machine().lower() not in ('amd64', 'x86_64'):
                flags = flags[:1]
            self.go(os.path.join(VIDEO, 'tests', 'test_vertex_runs.c'), '-std=gnu17', *flags, *src, env=env)

    def test_quiet(self):
        g, d = text('cellGcmSys.c'), text('rsx_live_draw.c')
        c = ('#include <stdint.h>\n#include <stdio.h>\ntypedef uint32_t u32; typedef uint16_t u16;\n'
             + function(g, 'static int gcm_legacy_method_has_effect(u32 m)\n{') + function(g, 'static inline int gcm_3d_acts(') + function(g, 'static inline u32 gcm_3d_quiet(')
             + function(d, 'static inline int ld_occ_wants(') + function(d, 'static inline u32 ld_occ_quiet(') + '''
int main(void) {
    long n = 0;
    for (u32 sb = 0; sb < 0x4000; sb += 0x2000) for (u32 m = 0; m < 0x2000; m += 4) for (u32 c = 1; c <= 2047; c = c < 40 ? c + 1 : c + 13) {
        u32 j = 0, k = 0; while (j < c && !gcm_3d_acts(m + 4 * j)) j++; while (k < c && !ld_occ_wants((sb | m) + 4 * k)) k++; n++;
        if (gcm_3d_quiet(m, c) != j || ld_occ_quiet(sb | m, c) != k) { printf("DIFF %X %u: %u %u, %u %u\\n", m, c, gcm_3d_quiet(m, c), j, ld_occ_quiet(sb | m, c), k); return 1; }
    }
    printf("OK %ld\\n", n); return 0; }
''')
        with tempfile.TemporaryDirectory() as t:
            p = os.path.join(t, 'q.c')
            with open(p, 'w', encoding='utf-8') as f:
                f.write(c)
            self.go(p, '-O2')


if __name__ == '__main__':
    unittest.main()
