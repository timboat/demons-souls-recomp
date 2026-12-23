// vmx_neon_check.cpp: every float op of runtime/ppu/ppu_vmx.h with a NEON form (NOTES fix 447) against the scalar *_ref form, bit for bit.
// arm64 only:  clang++ --target=aarch64-linux-android29 -O1 -ffp-contract=off -I <ps3recomp>/runtime/ppu vmx_neon_check.cpp -o t && ./t [millions]
// Also prints the time of one op in a chain, scalar and NEON.
#include "ppu_vmx.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
extern "C" { __attribute__((visibility("hidden"))) int ppu_vmx_fma = 1; }
static uint64_t rs = 88172645463325252ull;
static uint64_t rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static const uint32_t S[] = { 0, 0x80000000u, 1, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u, 0x00800001u, 0x3F800000u, 0xBF800000u, 0x3F800001u, 0x34000000u,
    0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7F800001u, 0xFF800001u, 0x7FBFFFFFu, 0xFFA12345u, 0x7FC00000u, 0xFFC00000u, 0x7FC12345u, 0xFFFFFFFFu, 0x40000000u, 0x5F000000u, 0x20000000u };
enum { NS = sizeof S / sizeof *S };
static uint32_t word() { const uint64_t r = rnd(); return (r & 7) == 0 ? S[(r >> 8) % NS] : (r & 7) == 1 ? 0x3F000000u + ((uint32_t)(r >> 32) & 0x01FFFFFFu) : (uint32_t)(r >> 32); }
static long bad, n;
struct V { alignas(16) uint8_t b[16]; };
static void put(V& v, int i, uint32_t w) { vmx_sw(v.b, i, w); }
typedef uint32_t (*Op)(void*, const void*, const void*, const void*, uint32_t);
struct T { const char* name; Op f, ref; int cr; };
#define O2(op) { #op, [](void* d, const void* a, const void* b, const void*, uint32_t s) -> uint32_t { vmx_##op(d, a, b, s); return 0; }, [](void* d, const void* a, const void* b, const void*, uint32_t s) -> uint32_t { vmx_##op##_ref(d, a, b, s); return 0; }, 0 }
#define O3(op) { #op, [](void* d, const void* a, const void* b, const void* c, uint32_t s) -> uint32_t { vmx_##op(d, a, b, c, s); return 0; }, [](void* d, const void* a, const void* b, const void* c, uint32_t s) -> uint32_t { vmx_##op##_ref(d, a, b, c, s); return 0; }, 0 }
#define O1(op) { #op, [](void* d, const void* a, const void*, const void*, uint32_t s) -> uint32_t { vmx_##op(d, a, s); return 0; }, [](void* d, const void* a, const void*, const void*, uint32_t s) -> uint32_t { vmx_##op##_ref(d, a, s); return 0; }, 0 }
#define OC(op) { #op, [](void* d, const void* a, const void* b, const void*, uint32_t) -> uint32_t { return vmx_##op(d, a, b); }, [](void* d, const void* a, const void* b, const void*, uint32_t) -> uint32_t { return vmx_##op##_ref(d, a, b); }, 1 }
static const T ops[] = { O2(vaddfp), O2(vsubfp), O2(vmaxfp), O2(vminfp), O3(vmaddfp), O3(vnmsubfp), O1(vrefp), O1(vrsqrtefp), OC(vcmpeqfp), OC(vcmpgefp), OC(vcmpgtfp), OC(vcmpbfp), OC(vcmpequw),
    { "vslw", [](void* d, const void* a, const void* b, const void*, uint32_t) -> uint32_t { vmx_vslw(d, a, b); return 0; }, [](void* d, const void* a, const void* b, const void*, uint32_t) -> uint32_t { vmx_vslw_ref(d, a, b); return 0; }, 0 } };
static void one(const T& t, const V& a, const V& b, const V& c, uint32_t s)
{
    V x, y; const uint32_t p = t.f(&x, &a, &b, &c, s), q = t.ref(&y, &a, &b, &c, s); n++;
    if ((memcmp(&x, &y, 16) || p != q) && bad++ < 12)
        for (int i = 0; i < 4; i++) if (vmx_w(x.b, i) != vmx_w(y.b, i) || p != q)
            printf("DIFF %s vscr %05X a %08X b %08X c %08X: neon %08X scalar %08X cr6 %X %X\n", t.name, s, vmx_w(a.b, i), vmx_w(b.b, i), vmx_w(c.b, i), vmx_w(x.b, i), vmx_w(y.b, i), p, q);
}
int main(int argc, char** argv)
{
    const long m = (argc > 1 ? atol(argv[1]) : 4) * 1000000;
    for (const T& t : ops) for (uint32_t s = 0; s <= VMX_NJ; s += VMX_NJ) {
        for (int i = 0; i < NS; i++) for (int j = 0; j < NS; j++) for (int k = 0; k < NS; k += 4) {   /* every pair, and with every third word */
            V a, b, c; for (int l = 0; l < 4; l++) { put(a, l, S[(i + (l & 1)) % NS]); put(b, l, S[(j + (l >> 1)) % NS]); put(c, l, S[k + l]); }
            one(t, a, b, c, s);
        }
        for (long i = 0; i < m; i++) { V a, b, c; for (int l = 0; l < 4; l++) { put(a, l, word()); put(b, l, word()); put(c, l, word()); } if (!(i & 7)) b = a; one(t, a, b, c, s); }
    }
    printf("%s: %ld vectors, %ld differ\n", bad ? "FAIL" : "OK", n, bad);
    for (const T& t : ops) {
        double ns[2]; V a, b, c; for (int l = 0; l < 4; l++) { put(a, l, 0x3F800000u + l); put(b, l, 0x3F700000u + l); put(c, l, 0x3F000000u + l); }
        for (int w = 0; w < 2; w++) { const Op f = w ? t.f : t.ref; double best = 1e9;
            for (int r = 0; r < 10; r++) { timespec p, q; clock_gettime(CLOCK_MONOTONIC, &p); V d = a; for (int i = 0; i < 100000; i++) { f(&d, &d, &b, &c, 0); d.b[3] = a.b[3]; } clock_gettime(CLOCK_MONOTONIC, &q);
                const double x = ((q.tv_sec - p.tv_sec) * 1e9 + (q.tv_nsec - p.tv_nsec)) / 1e5; if (x < best) best = x; } ns[w] = best; }
        printf("  %-10s scalar %6.2f  neon %6.2f ns\n", t.name, ns[0], ns[1]);
    }
    return bad != 0;
}
