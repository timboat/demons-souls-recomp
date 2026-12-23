// Exactness check of the SIMD float compares in runtime/ppu/ppu_vmx.h (NOTES fix 372): vcmpeqfp, vcmpgefp, vcmpgtfp
// and vcmpbfp against their scalar *_ref forms and against a model written on the bits. Result vector and CR6 value.
// Usage: vmx_cmp_check [millions of random vectors, default 10] [seed]. Prints "OK ..." and returns 0, or the first
// differences and 1. test_vmx_cmp.py builds and runs it.
#include "ppu_vmx.h"
#include <stdio.h>
#include <stdlib.h>
#include <chrono>

int ppu_vmx_fma = 1;

static uint64_t rng_s = 88172645463325252ull;
static uint64_t rnd() { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17; return rng_s; }

// order key of a float that is not a NaN: -0 and +0 are both 0
static int64_t key(uint32_t x) { int64_t m = x & 0x7FFFFFFFu; return (x >> 31) ? -m : m; }
static uint32_t model_lane(int op, uint32_t x, uint32_t y) {
    const bool nan = vmx_isnan(x) || vmx_isnan(y);
    const int64_t a = nan ? 0 : key(x), b = nan ? 0 : key(y);
    switch (op) {
    case 0: return (!nan && a == b) ? ~0u : 0;
    case 1: return (!nan && a >= b) ? ~0u : 0;
    case 2: return (!nan && a > b) ? ~0u : 0;
    default: return ((nan || a > b) ? 0x80000000u : 0) | ((nan || a < -b) ? 0x40000000u : 0);
    }
}

typedef uint32_t (*fn_t)(void*, const void*, const void*);
static uint32_t eq_n(void* d, const void* a, const void* b) { return vmx_vcmpeqfp(d, a, b); }
static uint32_t ge_n(void* d, const void* a, const void* b) { return vmx_vcmpgefp(d, a, b); }
static uint32_t gt_n(void* d, const void* a, const void* b) { return vmx_vcmpgtfp(d, a, b); }
static uint32_t bf_n(void* d, const void* a, const void* b) { return vmx_vcmpbfp(d, a, b); }
static uint32_t eq_r(void* d, const void* a, const void* b) { return vmx_vcmpeqfp_ref(d, a, b); }
static uint32_t ge_r(void* d, const void* a, const void* b) { return vmx_vcmpgefp_ref(d, a, b); }
static uint32_t gt_r(void* d, const void* a, const void* b) { return vmx_vcmpgtfp_ref(d, a, b); }
static uint32_t bf_r(void* d, const void* a, const void* b) { return vmx_vcmpbfp_ref(d, a, b); }
static const fn_t NEW[4] = { eq_n, ge_n, gt_n, bf_n }, REF[4] = { eq_r, ge_r, gt_r, bf_r };
static const char* NAME[4] = { "vcmpeqfp", "vcmpgefp", "vcmpgtfp", "vcmpbfp" };

static long bad = 0, checks = 0;
static void report(const char* what, int op, const uint8_t* a, const uint8_t* b, const uint8_t* got, const uint8_t* want,
                   uint32_t cg, uint32_t cw) {
    if (bad++ >= 10) return;
    printf("DIFF %s %s a", NAME[op], what);
    for (int i = 0; i < 4; i++) printf(" %08X", vmx_w(a, i));
    printf(" b"); for (int i = 0; i < 4; i++) printf(" %08X", vmx_w(b, i));
    printf(" got"); for (int i = 0; i < 4; i++) printf(" %08X", vmx_w(got, i));
    printf(" want"); for (int i = 0; i < 4; i++) printf(" %08X", vmx_w(want, i));
    printf(" cr6 %X want %X\n", cg, cw);
}
static void check(const uint32_t* aw, const uint32_t* bw, bool alias) {
    uint8_t a[16], b[16], n[16], r[16], m[16];
    for (int i = 0; i < 4; i++) { vmx_sw(a, i, aw[i]); vmx_sw(b, i, bw[i]); }
    for (int op = 0; op < 4; op++) {
        int all = 1, none = 1;
        for (int i = 0; i < 4; i++) {
            const uint32_t v = model_lane(op, aw[i], bw[i]);
            vmx_sw(m, i, v); all &= v == ~0u; none &= v == 0;
        }
        const uint32_t cm = op == 3 ? (uint32_t)(none << 1) : (uint32_t)(all << 3 | none << 1);
        const uint32_t cr = REF[op](r, a, b), cn = NEW[op](n, a, b);
        checks++;
        if (cr != cm || memcmp(r, m, 16)) report("scalar against the model", op, a, b, r, m, cr, cm);
        if (cn != cr || memcmp(n, r, 16)) report("SIMD against scalar", op, a, b, n, r, cn, cr);
        if (alias) {
            uint8_t t[16];
            memcpy(t, a, 16); const uint32_t c1 = NEW[op](t, t, b);
            if (c1 != cr || memcmp(t, r, 16)) report("result over A", op, a, b, t, r, c1, cr);
            memcpy(t, b, 16); const uint32_t c2 = NEW[op](t, a, t);
            if (c2 != cr || memcmp(t, r, 16)) report("result over B", op, a, b, t, r, c2, cr);
            const uint32_t c3 = NEW[op](t, a, a), c4 = REF[op](m, a, a);
            if (c3 != c4 || memcmp(t, m, 16)) report("A against itself", op, a, a, t, m, c3, c4);
        }
    }
}

static const uint32_t SPECIAL[] = {
    0x00000000, 0x80000000, 0x00000001, 0x80000001, 0x007FFFFF, 0x807FFFFF, 0x00800000, 0x80800000,
    0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000, 0x7FC12345, 0x7F800001, 0xFF800001, 0x7FBFFFFF,
    0x3F800000, 0xBF800000, 0x3F800001, 0x3F7FFFFF, 0x7F7FFFFF, 0xFF7FFFFF, 0x7FFFFFFF, 0xFFFFFFFF,
};
static const int NSP = (int)(sizeof SPECIAL / sizeof SPECIAL[0]);
static uint32_t word(int kind, uint32_t near_to) {
    const uint64_t r = rnd();
    switch (kind) {
    case 0: return (uint32_t)r;
    case 1: return SPECIAL[(r >> 8) % NSP];
    case 2: return near_to;                                       // equal
    case 3: return near_to ^ 0x80000000u;                         // the other sign
    case 4: return near_to + (uint32_t)(r % 5) - 2;               // a neighbour
    default: return 0x3F000000u + (uint32_t)(r & 0x01FFFFFF);     // 0.5 .. 8
    }
}

int main(int argc, char** argv) {
    const long millions = argc > 1 ? atol(argv[1]) : 10;
    if (argc > 2) rng_s ^= (uint64_t)strtoull(argv[2], 0, 0) * 0x9E3779B97F4A7C15ull;
#ifdef VMX_HAVE_FAST
    const char* form = "SIMD";
#else
    const char* form = "scalar only";
#endif
    // every pair of special values in every lane, the other lanes holding (1) an equal pair, (2) a pair in order, (3) NaN
    static const uint32_t FILL[3][2] = { { 0x3F800000, 0x3F800000 }, { 0x40000000, 0x3F800000 }, { 0x7FC00000, 0x3F800000 } };
    for (int x = 0; x < NSP; x++) for (int y = 0; y < NSP; y++) for (int l = 0; l < 4; l++) for (int f = 0; f < 3; f++) {
        uint32_t a[4], b[4];
        for (int i = 0; i < 4; i++) { a[i] = FILL[f][0]; b[i] = FILL[f][1]; }
        a[l] = SPECIAL[x]; b[l] = SPECIAL[y];
        check(a, b, true);
        for (int i = 0; i < 4; i++) { a[i] = SPECIAL[x]; b[i] = SPECIAL[y]; }
        check(a, b, true);
    }
    const long pairs = checks;
    for (long k = 0; k < millions * 1000000L; k++) {
        uint32_t a[4], b[4];
        const uint64_t r = rnd();
        const int mode = (int)(r % 4);
        for (int i = 0; i < 4; i++) {
            const int q = (int)((r >> (8 + 8 * i)) & 0xFF);
            a[i] = word(q % 3 == 0 ? 1 : q % 3 == 1 ? 0 : 5, 0);
            b[i] = word(mode == 0 ? 2 : mode == 1 ? (q >> 4) % 6 : mode == 2 ? 0 : 2 + (q >> 5) % 4, a[i]);
        }
        check(a, b, (k & 15) == 0);
    }
    if (bad) { printf("%ld differences\n", bad); return 1; }
    // the switch: PPU_VMX_FAST=0 means the scalar form
    ppu_vmx_fma = 0;
    { uint32_t a[4] = { 0x80000000u, 0x7FC00000u, 0x3F800000u, 1 }, b[4] = { 0, 0x7FC00000u, 0x3F800000u, 1 }; check(a, b, true); }
    ppu_vmx_fma = 1;
    if (bad) { printf("%ld differences with the fast path off\n", bad); return 1; }
    // time of one compare, both forms (a rough number, one core)
    uint8_t v[64 * 16]; for (int i = 0; i < 64 * 16; i++) v[i] = (uint8_t)rnd();
    double ns[2]; volatile uint32_t sink = 0;
    for (int form_i = 0; form_i < 2; form_i++) {
        ppu_vmx_fma = form_i;
        const auto t0 = std::chrono::steady_clock::now(); uint32_t s = 0; uint8_t d[16];
        for (int k = 0; k < 4000000; k++) s += vmx_vcmpeqfp(d, v + 16 * (k & 63), v + 16 * ((k + (k >> 6)) & 63));
        sink = sink + s;
        ns[form_i] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 4e6;
    }
    printf("OK %s: %ld special and %ld random compares, 0 differences; vcmpeqfp %.2f ns scalar, %.2f ns fast\n",
           form, pairs, checks - pairs, ns[0], ns[1]);
    return 0;
}
