// lift_vsse_check.cpp: lift_opt.py's vsse pass and the fast forms of NOTES fix 390 against the lifter's own text and the scalar forms.
// test_lift_vsse.py writes lines.inc: ONE(k, old statement, new statement) for each form taken from the lifted code or made up,
// with registers 1, 2, 3 read, 4 written, and the ones where source and target are the same.
#include "ppu_recomp.h"
#include "ppu_vmx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
extern "C" { alignas(4096) uint8_t g_mem[65536]; uint8_t* vm_base = g_mem; int ppu_vmx_fma = 1; uint8_t ppu_pgcls[1u << 20]; }
#ifndef ppu_vstu4
static inline void ppu_vstu4(void* v, const uint32_t in[4]) { for (int i = 0; i < 4; i++) { const uint32_t x = __builtin_bswap32(in[i]); memcpy((uint8_t*)v + 4 * i, &x, 4); } }
#endif
HELPERS
static uint64_t rs = 88172645463325252ull;
static uint64_t rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static uint32_t word()
{
    static const uint32_t s[] = { 0, 0x80000000u, 1, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u, 0x3F800000u, 0xBF800000u, 0x7F7FFFFFu, 0xFF7FFFFFu,
        0x7F800000u, 0xFF800000u, 0x7F800001u, 0xFF800001u, 0x7FC00000u, 0xFFC00000u, 0x7FFFFFFFu, 0xFFFFFFFFu, 0x00010203u, 0x10111213u, 0x1F1E1D1Cu };
    const uint64_t r = rnd();
    return (r & 7) == 0 ? s[(r >> 8) % (sizeof s / 4)] : (uint32_t)(r >> 32);
}
static long bad = 0, checks = 0;
static ppu_context A, B;
static void fill()
{
    for (int k = 0; k < 8; k++) for (int i = 0; i < 4; i++) { const uint32_t w = __builtin_bswap32(word()); memcpy((uint8_t*)&A.vr[k] + 4 * i, &w, 4); }
    if (!(rnd() & 3)) memcpy(&A.vr[2], &A.vr[1], 16);
    if (!(rnd() & 3)) memcpy((uint8_t*)&A.vr[2] + 8, (uint8_t*)&A.vr[1] + 8, 8);
    for (int k = 0; k < 8; k++) A.gpr[k] = rnd() & 0xFFF0 & 0x7FFF;
    A.gpr[3] += rnd() & 15; A.vscr = rnd() & 1 ? 0x10000u : 0; memcpy(&B, &A, sizeof A);
}
static void same(int k, const char* what) { checks++; if (memcmp(&A, &B, sizeof A) && bad++ < 10) printf("DIFF %d %s\n", k, what); }
#define ONE(k, OLD, NEW) static void old_##k(ppu_context* ctx) { OLD } static void new_##k(ppu_context* ctx) { NEW }
#include "lines.inc"
#undef ONE
typedef void (*fn)(ppu_context*);
struct Pair { fn a, b; int k; const char* text; };
static const Pair P[] = {
#define ONE(k, OLD, NEW) { old_##k, new_##k, k, #NEW },
#include "lines.inc"
};
int main(int argc, char** argv)
{
    const long n = argc > 1 ? atol(argv[1]) : 200000;
    for (int i = 0; i < 65536; i++) g_mem[i] = (uint8_t)rnd();
    static uint8_t mem0[65536];
    for (const Pair& p : P) {
        for (long i = 0; i < n; i++) {
            fill(); if (strstr(p.text, "raw_st")) memcpy(mem0, g_mem, 65536 * (i < 64));
            p.a(&A); p.b(&B); same(p.k, p.text);
        }
    }
    uint8_t x[16], y[16]; uint32_t cx = 0, cy = 0;
#define FN(what, NEW, REF) for (long i = 0; i < 10 * n; i++) { fill(); uint8_t *a = (uint8_t*)&A.vr[1], *b = (uint8_t*)&A.vr[2]; const uint32_t v = A.vscr; (void)a; (void)v; \
        NEW; REF; checks++; if ((memcmp(x, y, 16) || cx != cy) && bad++ < 10) { printf("DIFF " what " a"); for (int j = 0; j < 4; j++) printf(" %08X", vmx_w(a, j)); printf(" b"); for (int j = 0; j < 4; j++) printf(" %08X", vmx_w(b, j)); \
        printf(" got"); for (int j = 0; j < 4; j++) printf(" %08X", vmx_w(x, j)); printf(" want"); for (int j = 0; j < 4; j++) printf(" %08X", vmx_w(y, j)); printf("\n"); } }
    FN("vmaxfp", vmx_vmaxfp(x, a, b, v), vmx_vmaxfp_ref(y, a, b, v))
    FN("vminfp", vmx_vminfp(x, a, b, v), vmx_vminfp_ref(y, a, b, v))
    FN("vrefp", vmx_vrefp(x, b, v), vmx_vrefp_ref(y, b, v))
    FN("vrsqrtefp", vmx_vrsqrtefp(x, b, v), vmx_vrsqrtefp_ref(y, b, v))
    FN("vslw", vmx_vslw(x, a, b), vmx_vslw_ref(y, a, b))
    FN("vcmpequw", cx = vmx_vcmpequw(x, a, b), cy = vmx_vcmpequw_ref(y, a, b))
    printf("%s %d forms, %ld checks, %ld differ\n", bad ? "FAIL" : "OK", (int)(sizeof P / sizeof *P), checks, bad);
    for (const Pair& p : P) {   /* time of 64 in a row, the result read by the next as 16 bytes */
        double t[2]; for (int w = 0; w < 2; w++) { fn f = w ? p.b : p.a; double best = 1e9; for (int r = 0; r < 20; r++) { auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 20000; i++) { f(&A); vmx_vaddfp(&A.vr[1], &A.vr[4], &A.vr[2], 0); } const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 20000; if (ns < best) best = ns; } t[w] = best; }
        printf("  %5.1f -> %5.1f ns  %.100s\n", t[0], t[1], p.text);
    }
    return bad ? 1 : 0;
}
