#!/usr/bin/env python3
"""lift_opt.py's vsse pass (NOTES fix 390) gives the bits of the lifter's own text, and leaves none of its forms behind.

    python3 tools/tests/test_lift_vsse.py          (about 20 s, one core)

One statement of every form is written as the lifter writes it, sent through the pass and compared on random and special
values, at -O1 with AVX2 and without SSSE3. With a port (DS_RECOMP_DIR=<port/recompiled>, of any disc, or port/recompiled here) the
lifted code is searched for vector statements the pass does not know, and one of each real form is compared too.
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
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import lift_opt as L   # noqa: E402

PPU = os.path.join(os.environ.get('PS3RECOMP_DIR') or os.path.join(ROOT, 'deps', 'ps3recomp'), 'runtime', 'ppu')
PORT = os.environ.get('DS_RECOMP_DIR') or os.environ.get('DES_TEST_PORT') or os.path.join(ROOT, 'port', 'recompiled')
V = '&ctx->vr[%d]'


def forms():
    """the lifter's text (tools/ppu_lifter.py) with registers d, a, b, c"""
    q = '{ uint64_t* d = (uint64_t*)&ctx->vr[%d]; uint64_t* a = (uint64_t*)&ctx->vr[%d]; uint64_t* b = (uint64_t*)&ctx->vr[%d]; '
    n = q.replace(' = (', '=(')
    w = n.replace('uint64_t', 'uint32_t')
    for d, a, b, c in ((4, 1, 2, 3), (1, 1, 2, 3), (2, 1, 2, 3), (3, 1, 2, 3), (4, 1, 1, 1)):
        yield (q + 'd[0] = a[0] ^ b[0]; d[1] = a[1] ^ b[1]; }') % (d, a, b)
        yield (q + 'd[0] = a[0] | b[0]; d[1] = a[1] | b[1]; }') % (d, a, b)
        yield (n + 'for(int i=0;i<2;i++) d[i]=a[i]&b[i]; }') % (d, a, b)
        yield (n + 'd[0]=a[0]&~b[0]; d[1]=a[1]&~b[1]; }') % (d, a, b)
        yield (n + 'd[0]=~(a[0]|b[0]); d[1]=~(a[1]|b[1]); }') % (d, a, b)
        yield (n + 'uint64_t* c=(uint64_t*)&ctx->vr[%d]; d[0]=(a[0]&~c[0])|(b[0]&c[0]); d[1]=(a[1]&~c[1])|(b[1]&c[1]); }') % (d, a, b, c)
        yield (w + 'uint32_t t[4]; t[0]=a[0]; t[1]=b[0]; t[2]=a[1]; t[3]=b[1]; memcpy(d, t, 16); }') % (d, a, b)
        yield (w + 'uint32_t t[4]; t[0]=a[2]; t[1]=b[2]; t[2]=a[3]; t[3]=b[3]; memcpy(d, t, 16); }') % (d, a, b)
        yield ('{ uint8_t* a = (uint8_t*)&ctx->vr[%d]; uint8_t* b = (uint8_t*)&ctx->vr[%d]; uint8_t* c = (uint8_t*)&ctx->vr[%d]; uint8_t* d = (uint8_t*)&ctx->vr[%d]; '
               'uint8_t tmp[16]; for (int i = 0; i < 16; i++) { uint8_t sel = c[i] & 0x1F; tmp[i] = (sel < 16) ? a[sel] : b[sel - 16]; } memcpy(d, tmp, 16); }') % (a, b, c, d)
        for k in range(4):
            yield '{ uint32_t* d = (uint32_t*)&ctx->vr[%d]; uint32_t val = ((uint32_t*)&ctx->vr[%d])[%d]; d[0] = d[1] = d[2] = d[3] = val; }' % (d, a, k)
        for k in range(16):
            yield '{ uint8_t tmp[32]; memcpy(tmp, &ctx->vr[%d], 16); memcpy(tmp+16, &ctx->vr[%d], 16); memcpy(&ctx->vr[%d], tmp + %d, 16); }' % (a, b, d, k)
    for k in range(-16, 16):
        yield '{ uint32_t v[4]; for(int i=0;i<4;i++) v[i]=(uint32_t)(int32_t)%d; ppu_vstu4(&ctx->vr[4],v); }' % k
    m = '{ uint64_t ea = ctx->gpr[3]; uint32_t sh = (uint32_t)(ea & 0xF); uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); uint8_t* d = (uint8_t*)&ctx->vr[4]; for (int i = 0; i < 16; i++) '
    yield m + 'd[i] = (sh + (uint32_t)i < 16) ? m[sh + i] : 0; }'
    yield m + 'd[i] = ((uint32_t)i >= 16u - sh) ? m[i - (int)(16u - sh)] : 0; }'
    yield '{ uint8_t b = (uint8_t)((ctx->gpr[3]) & 0xF); for (int i = 0; i < 16; i++) ((uint8_t*)&ctx->vr[4])[i] = b + i; }'
    for bits, cnt, by in ((32, 4, 4), (16, 8, 2)):
        yield ('{ const uint8_t* a=(const uint8_t*)&ctx->vr[1]; const uint8_t* b=(const uint8_t*)&ctx->vr[2]; uint8_t d[16]; for(int i=0;i<%d;i++){ uint%d_t x=0,y=0; for(int k=0;k<%d;k++){ '
               'x=(uint%d_t)((x<<8)|a[i*%d+k]); y=(uint%d_t)((y<<8)|b[i*%d+k]); } uint%d_t r=(uint%d_t)(x+y); for(int k=0;k<%d;k++) d[i*%d+k]=(uint8_t)(r>>(8*(%d-1-k))); } '
               'memcpy(&ctx->vr[4], d, 16); }') % (cnt, bits, by, bits, by, bits, by, bits, bits, by, by, by)


def change(line):
    for rx, rep in L.VBYTE_RES + L.VSSE_RES:
        line = rx.sub(rep, line)
    return line


def clang():
    for c in (os.environ.get('CXX'), 'clang++', r'C:\Program Files\LLVM\bin\clang++.exe'):
        if c and shutil.which(c):
            return shutil.which(c)
    return None


class Vsse(unittest.TestCase):
    def test_every_form_is_taken(self):
        for f in forms():
            self.assertRegex(change(f), r'^(VX_|ppu_)\w+\(.*\);$', f)

    def real(self):
        """one statement of each form in the lifted code, registers as they come"""
        seen = {}
        for p in sorted(glob.glob(os.path.join(PORT, 'ppu_recomp_*.cpp'))):
            with open(p, encoding='utf-8', errors='replace') as f:
                for line in f:
                    if 'ctx->vr[' in line and 'vm_raw_' not in line and 'vmx_v' not in line and line.lstrip().startswith('{ '):
                        seen.setdefault(re.sub(r'vr\[\d+\]|gpr\[\d+\]', 'R', line.strip()), line.strip())
        return seen

    def test_nothing_common_is_left(self):
        seen = self.real()
        if not seen:
            self.skipTest('no lifted code')
        left = [t for t in seen.values() if change(t) == t]
        # words in and out of a vector, a halfword subtraction, lvsr: rare, left as they are
        rest = [t for t in left if 'VM_RAW_' not in t and '(x-y)' not in t and '(uint8_t)(16 - (' not in t]
        self.assertEqual(rest, [])

    def run_one(self, flags, count):
        cxx = clang()
        if not cxx or not os.path.exists(os.path.join(PPU, 'ppu_vmx.h')) or not os.path.exists(os.path.join(PORT, 'ppu_recomp.h')):
            self.skipTest('no clang++, runtime or lifted code')
        with tempfile.TemporaryDirectory() as t:
            with open(os.path.join(PORT, 'ppu_recomp.h'), encoding='utf-8') as f:
                h = L.VSSE_DEF + L.opt_header(f.read())
            with open(os.path.join(t, 'ppu_recomp.h'), 'w', encoding='utf-8', newline='\n') as f:
                f.write(h)
            with open(os.path.join(HERE, 'lift_vsse_check.cpp'), encoding='utf-8') as f:
                c = f.read().replace('HELPERS\n', L.VBYTE_HELPERS + L.VSSE_HELPERS, 1)
            with open(os.path.join(t, 'check.cpp'), 'w', encoding='utf-8', newline='\n') as f:
                f.write(c)
            with open(os.path.join(t, 'lines.inc'), 'w', encoding='utf-8', newline='\n') as f:
                for k, x in enumerate(forms()):
                    f.write('ONE(%d, SOLO(%s), SOLO(%s))\n' % (k, x, change(x)))
            exe = os.path.join(t, 'check.exe')
            subprocess.run([cxx, '-std=c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-DSOLO(...)=__VA_ARGS__', *flags,
                            '-I', t, '-I', PPU, '-I', os.path.join(PPU, '..', '..', 'include'), os.path.join(t, 'check.cpp'), '-o', exe], check=True)
            r = subprocess.run([exe, str(count)], stdout=subprocess.PIPE, text=True)
        sys.stderr.write(' '.join(flags) + ': ' + r.stdout)
        self.assertEqual(r.returncode, 0, r.stdout[:3000])

    def test_avx2(self):
        self.run_one(['-O1', '-mavx2', '-mfma'], 100000)

    def test_o2(self):
        self.run_one(['-O2', '-mavx2', '-mfma'], 20000)

    def test_without_ssse3(self):
        self.run_one(['-O1'], 20000)


if __name__ == '__main__':
    unittest.main()
