/* Demon's Souls: native forms of the two hot particle functions on the SPU (docs/NOTES.md fix 377). Off unless asked for.
 *
 *   ds_fx_spu_cluster   images 4 and 5 (functions 07DF8 and 08E48, the same source): the four vertices of every
 *                       particle of an emitter: the frame of its texture sheet, width, height, colour and turning speed
 *                       from curves over its age, a rotated quad around its place. Image 5 has the places in the
 *                       emitter's own space and puts them through a matrix first (space = 1), image 4 has not.
 *   ds_fx_spu_move      images 2 and 3 (function 03328): moves the particles of an emitter: place += speed * step, the
 *                       bounding box, speed += force * step, and braking.
 *
 * Each lifted function calls its native form at its top: if (ds_fx_spu_x(ctx, itself, ...)) return;
 *
 *  - DES_FX_SPU=0 off (default), 1 on, 2 compare: the native form runs, its local store is kept and the old one put
 *    back, the lifted function runs, and the two local stores are compared byte for byte (without the function's own
 *    dead stack); the lifted result stays. Every 10 s one line per function, and the first 10 differences.
 *  - DES_FX_SPU_PARTS=<sum of 1 cluster, 2 move>, default 3.
 *
 * Exact, not nearly the same. An SPU float operation truncates, has no denormals and no infinity. The host does the
 * same bits with its rounding set to "toward zero" and denormals off (as the build option of fix 374), except when a
 * number leaves the ordinary range. The CPU notes that in its sticky flags (overflow, invalid), and an infinity or NaN
 * that was in the data stays one down to the result, or to the next compare, where it is looked for: then nothing of
 * the native work is kept (the moves: nothing of that group of 32) and the lifted function does it, or the rest of it.
 * The same for everything the lifted code would assert on, for odd addresses and unknown curves. Compares are done on
 * the bits, the SPU's way. A zero may get another sign on the way here than there; every stored result is therefore made
 * +0, which is what the SPU always stores. The doubles of the rotation round to nearest there, so also here.
 *
 * Needs FMA on x86 (all CPUs with AVX2 have it); without it, and with PPU_VMX_FAST=0, the lifted code stays. NEON on
 * arm64.
 *
 * The images of the original Asian and Japanese discs (1.00) are an older source: there the functions are 08AA0 and 0A6C0, and 03C08
 * (docs/NOTES.md fix 486). The cluster does the same there to the bit; the moves round four products, see move_ma. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include "spu_context.h"
#include "ppu_recomp.h"                               /* DS_DISC */
#include "ds_disc.h"

typedef void (*fx_lifted)(spu_context*);
extern "C" {
unsigned long long ps3_qpc_us(void);
extern int ppu_vmx_fma;                               /* runtime/ppu/ppu_hle.cpp: this CPU has FMA (arm64: always) */
int ds_fx_spu_cluster(spu_context* ctx, fx_lifted lifted, int space);
int ds_fx_spu_move(spu_context* ctx, fx_lifted lifted);
}

#if defined(__aarch64__) || defined(DS_FX_NEON_TEST)
#include <arm_neon.h>
#define FX_NEON 1
#elif defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define FX_NEON 0
#endif

#ifdef FX_NEON

#if defined(__x86_64__) || defined(_M_X64)
#pragma clang attribute push(__attribute__((target("ssse3,sse4.1,fma"))), apply_to = function)
#endif

namespace {
#define FX_INL static inline __attribute__((always_inline))
#define FX_FN  static __attribute__((noinline))

/* ---- the host's float mode ---- */
#if defined(__aarch64__)
enum : uint32_t { FX_RZ = 0x01C00000u, FX_RN = 0, FX_BAD = 1 | 4 };       /* RMode = zero, FZ; IOC and OFC of FPSR */
FX_INL uint32_t fx_mode_get() { uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v) : : "memory"); return (uint32_t)v; }
FX_INL void fx_mode_set(uint32_t m) { const uint64_t v = m; __asm__ volatile("msr fpcr, %0" : : "r"(v) : "memory"); }
FX_INL void fx_flags_clear() { const uint64_t v = 0; __asm__ volatile("msr fpsr, %0" : : "r"(v) : "memory"); }
FX_INL uint32_t fx_flags() { uint64_t v; __asm__ volatile("mrs %0, fpsr" : "=r"(v) : : "memory"); return (uint32_t)v & FX_BAD; }
#define FX_REG "+w"
#else
enum : uint32_t { FX_RZ = 0xFFC0u, FX_RN = 0x1F80u, FX_BAD = 1 | 8 };     /* toward zero, FTZ, DAZ; invalid and overflow */
FX_INL uint32_t fx_mode_get() { uint32_t m; __asm__ volatile("stmxcsr %0" : "=m"(m) : : "memory"); return m; }
FX_INL void fx_mode_set(uint32_t m) { __asm__ volatile("ldmxcsr %0" : : "m"(m) : "memory"); }
FX_INL void fx_flags_clear() { }                      /* FX_RZ and FX_RN hold none, setting them clears them */
FX_INL uint32_t fx_flags() { return fx_mode_get() & FX_BAD; }
#define FX_REG "+x"
#endif

/* ---- one float. The compiler knows only round to nearest with denormals, so nothing here may let it work something
 * out itself: no two constants meet, and the "+ 0" gets its operand through an empty asm. ---- */
FX_INL uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
FX_INL float ffrom(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
FX_INL float fopq(float x) { __asm__("" : FX_REG(x)); return x; }
FX_INL float fz(float x) { return fopq(x) + 0.0f; }                       /* -0 to +0, a denormal to +0 */
FX_INL float fma_(float a, float b, float c) { return __builtin_fmaf(a, b, c); }     /* a * b + c */
FX_INL float fnms_(float a, float b, float c) { return __builtin_fmaf(-a, b, c); }   /* c - a * b */
/* the order of two SPU floats is the order of these numbers; every zero and denormal is 0 */
FX_INL int32_t fkey(uint32_t x) { const int32_t m = (int32_t)(x & 0x7FFFFFFFu); return !(x & 0x7F800000u) ? 0 : (int32_t)x < 0 ? -m : m; }
FX_INL uint32_t fwild(float x) { return (fbits(x) & 0x7F800000u) == 0x7F800000u; }        /* infinity or NaN to the host */
FX_INL int32_t f2i(float x)                                               /* out of range raises "invalid" */
{
#if defined(__aarch64__)
    return vcvts_s32_f32(x);
#else
    return _mm_cvttss_si32(_mm_set_ss(x));
#endif
}
/* frest, frsqest and fi of one word, on the bits; the tables and rules are those of runtime/spu/spu_helpers.h */
const uint32_t T_FREST[32] = {
    0x7FFBE0, 0x7F87A6, 0x70EF72, 0x708B40, 0x638B12, 0x633AEA, 0x5792C4, 0x574AA0,
    0x4CCA7E, 0x4C9262, 0x430A44, 0x42D62A, 0x3A2E12, 0x39FDFA, 0x3215E4, 0x31F1D2,
    0x2AA9BE, 0x2A85AC, 0x23D59A, 0x23BD8E, 0x1D8576, 0x1D8576, 0x17AD5A, 0x17AD5A,
    0x124543, 0x124543, 0x0D392D, 0x0D392D, 0x08851A, 0x08851A, 0x041D07, 0x041D07
};
const uint32_t T_FRSQEST[64] = {
    0x350160, 0x34E954, 0x2F993D, 0x2F993D, 0x2AA523, 0x2AA523, 0x26190D, 0x26190D,
    0x21E4F9, 0x21E4F9, 0x1E00E9, 0x1E00E9, 0x1A5CD9, 0x1A5CD9, 0x16F8CB, 0x16F8CB,
    0x13CCC0, 0x13CCC0, 0x10CCB3, 0x10CCB3, 0x0E00AA, 0x0E00AA, 0x0B58A1, 0x0B58A1,
    0x08D498, 0x08D498, 0x067491, 0x067491, 0x043089, 0x043089, 0x020C83, 0x020C83,
    0x7FFDF4, 0x7FD1DE, 0x7859C8, 0x783DBA, 0x71559C, 0x71559C, 0x6AE57C, 0x6AE57C,
    0x64F561, 0x64F561, 0x5F7149, 0x5F7149, 0x5A4D33, 0x5A4D33, 0x55811F, 0x55811F,
    0x51050F, 0x51050F, 0x4CC8FE, 0x4CC8FE, 0x48D0F0, 0x48D0F0, 0x4510E4, 0x4510E4,
    0x4180D7, 0x4180D7, 0x3E24CC, 0x3E24CC, 0x3AF4C3, 0x3AF4C3, 0x37E8BA, 0x37E8BA
};
FX_INL uint32_t e_frest(uint32_t a)
{
    const uint32_t e = a >> 23 & 0xFF, r = e == 0 ? 255u : e >= 253u ? 0u : 253u - e;
    return (a & 0x80000000u) | r << 23 | (T_FREST[a >> 18 & 0x1F] & 0x7FFFFF);
}
FX_INL uint32_t e_frsqest(uint32_t a)
{
    const uint32_t e = a >> 23 & 0xFF, r = e == 0 ? 255u : 190u - (e + 1) / 2;
    return r << 23 | (T_FRSQEST[a >> 18 & 0x3F] & 0x7FFFFF);
}
FX_INL uint32_t e_fi(uint32_t a, uint32_t est)
{
    const uint32_t e = est >> 23 & 0xFF, b = (est >> 10 & 0x1FFF) << 19, s = (est & 0x3FF) * (a & 0x7FFFF), d = b - s;
    const bool big = b >= s;
    const uint32_t e2 = big ? e : e - 1;
    if (!e || !e2) return 0;
    return (est & 0x80000000u) | e2 << 23 | ((big ? d >> 9 : d >> 8) & 0x7FFFFF);
}
FX_INL float e_recip(float a) { const uint32_t u = fbits(a); return ffrom(e_fi(u, e_frest(u))); }

/* ---- four floats, element 0 of the SPU register in lane 0 ---- */
#if FX_NEON
typedef float32x4_t fv;
#define FXV_F(x) vreinterpretq_f32_u32(x)
#define FXV_U(x) vreinterpretq_u32_f32(x)
FX_INL fv v_ld(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
FX_INL void v_st(uint8_t* p, fv v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
FX_INL void v_st12(uint8_t* p, fv v)
{
    uint8_t b[16]; vst1q_u8(b, vrev32q_u8(vreinterpretq_u8_f32(v))); memcpy(p, b, 12);
}
FX_INL fv v_add(fv a, fv b) { return vaddq_f32(a, b); }
FX_INL fv v_sub(fv a, fv b) { return vsubq_f32(a, b); }
FX_INL fv v_mul(fv a, fv b) { return vmulq_f32(a, b); }
FX_INL fv v_fma(fv a, fv b, fv c) { return vfmaq_f32(c, a, b); }
FX_INL fv v_set1(float f) { return vdupq_n_f32(f); }
FX_INL fv v_set(float a, float b, float c, float d) { const float t[4] = { a, b, c, d }; return vld1q_f32(t); }
template<int K> FX_INL fv v_sp(fv v) { return vdupq_laneq_f32(v, K); }
FX_INL float v_0(fv v) { return vgetq_lane_f32(v, 0); }
FX_INL fv v_rot8(fv v) { return vextq_f32(v, v, 2); }
FX_INL fv v_rot4(fv v) { return vextq_f32(v, v, 1); }
FX_INL uint32x4_t v_key(fv v)
{
    const uint32x4_t u = FXV_U(v), m = vandq_u32(u, vdupq_n_u32(0x7FFFFFFFu)), n = vcltzq_s32(vreinterpretq_s32_u32(u));
    const uint32x4_t z = vceqq_u32(vandq_u32(u, vdupq_n_u32(0x7F800000u)), vdupq_n_u32(0));
    return vbicq_u32(vsubq_u32(veorq_u32(m, n), n), z);
}
FX_INL fv v_sel_gt(fv a, fv b, fv x, fv y)            /* a > b ? x : y, the SPU's order */
{ return vbslq_f32(vcgtq_s32(vreinterpretq_s32_u32(v_key(a)), vreinterpretq_s32_u32(v_key(b))), x, y); }
FX_INL uint32_t v_wild3(fv a, fv b, fv c, fv d)       /* an infinity or NaN in x, y or z of one of them */
{
    const uint32x4_t e = vdupq_n_u32(0x7F800000u);
    uint32x4_t m = vorrq_u32(vceqq_u32(vandq_u32(FXV_U(a), e), e), vceqq_u32(vandq_u32(FXV_U(b), e), e));
    m = vorrq_u32(m, vorrq_u32(vceqq_u32(vandq_u32(FXV_U(c), e), e), vceqq_u32(vandq_u32(FXV_U(d), e), e)));
    return vgetq_lane_u32(m, 0) | vgetq_lane_u32(m, 1) | vgetq_lane_u32(m, 2);
}
FX_INL uint32_t v_wild4(fv a) { const uint32x4_t e = vdupq_n_u32(0x7F800000u); return vmaxvq_u32(vceqq_u32(vandq_u32(FXV_U(a), e), e)); }
FX_INL fv v_with_w(fv v, uint32_t w) { return FXV_F(vsetq_lane_u32(w, FXV_U(v), 3)); }
FX_INL fv v_setu(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { const uint32_t t[4] = { a, b, c, d }; return FXV_F(vld1q_u32(t)); }
FX_INL uint32_t v_rgba(fv c)                          /* cfltu, the low byte of each */
{
    const int32x4_t i = vmaxq_s32(vcvtq_s32_f32(c), vdupq_n_s32(0));
    return (uint32_t)(vgetq_lane_s32(i, 0) & 255) << 24 | (uint32_t)(vgetq_lane_s32(i, 1) & 255) << 16 |
           (uint32_t)(vgetq_lane_s32(i, 2) & 255) << 8 | (uint32_t)(vgetq_lane_s32(i, 3) & 255);
}
#if defined(__aarch64__)
FX_INL fv v_opq(fv v) { __asm__("" : FX_REG(v)); return v; }
#else                                                 /* the NEON forms on an x86 PC, for the test */
FX_INL fv v_opq(fv v) { return v_set(fopq(v_0(v)), fopq(v_0(v_rot4(v))), fopq(v_0(v_rot8(v))), fopq(v_0(v_rot4(v_rot8(v))))); }
#endif
#else
typedef __m128 fv;
FX_INL __m128i v_swap(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
FX_INL fv v_ld(const uint8_t* p) { return _mm_castsi128_ps(v_swap(_mm_loadu_si128((const __m128i*)p))); }
FX_INL void v_st(uint8_t* p, fv v) { _mm_storeu_si128((__m128i*)p, v_swap(_mm_castps_si128(v))); }
FX_INL void v_st12(uint8_t* p, fv v)
{
    const __m128i s = v_swap(_mm_castps_si128(v));
    const int w = _mm_extract_epi32(s, 2);
    _mm_storel_epi64((__m128i*)p, s); memcpy(p + 8, &w, 4);
}
FX_INL fv v_add(fv a, fv b) { return _mm_add_ps(a, b); }
FX_INL fv v_sub(fv a, fv b) { return _mm_sub_ps(a, b); }
FX_INL fv v_mul(fv a, fv b) { return _mm_mul_ps(a, b); }
FX_INL fv v_fma(fv a, fv b, fv c) { return _mm_fmadd_ps(a, b, c); }
FX_INL fv v_set1(float f) { return _mm_set1_ps(f); }
FX_INL fv v_set(float a, float b, float c, float d) { return _mm_setr_ps(a, b, c, d); }
template<int K> FX_INL fv v_sp(fv v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(K, K, K, K)); }
FX_INL float v_0(fv v) { return _mm_cvtss_f32(v); }
FX_INL fv v_rot8(fv v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 0, 3, 2)); }
FX_INL fv v_rot4(fv v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 3, 2, 1)); }
FX_INL __m128i v_key(fv v)
{
    const __m128i u = _mm_castps_si128(v), m = _mm_and_si128(u, _mm_set1_epi32(0x7FFFFFFF)), n = _mm_srai_epi32(u, 31);
    const __m128i z = _mm_cmpeq_epi32(_mm_and_si128(u, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    return _mm_andnot_si128(z, _mm_sub_epi32(_mm_xor_si128(m, n), n));
}
FX_INL fv v_sel_gt(fv a, fv b, fv x, fv y) { return _mm_blendv_ps(y, x, _mm_castsi128_ps(_mm_cmpgt_epi32(v_key(a), v_key(b)))); }
FX_INL __m128i v_wild(fv a) { const __m128i e = _mm_set1_epi32(0x7F800000); return _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(a), e), e); }
FX_INL uint32_t v_wild3(fv a, fv b, fv c, fv d)
{ return (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_or_si128(_mm_or_si128(v_wild(a), v_wild(b)), _mm_or_si128(v_wild(c), v_wild(d))))) & 7; }
FX_INL uint32_t v_wild4(fv a) { return (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(v_wild(a))); }
FX_INL fv v_with_w(fv v, uint32_t w) { return _mm_castsi128_ps(_mm_insert_epi32(_mm_castps_si128(v), (int)w, 3)); }
FX_INL fv v_setu(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return _mm_castsi128_ps(_mm_setr_epi32((int)a, (int)b, (int)c, (int)d)); }
FX_INL uint32_t v_rgba(fv c)
{
    const __m128i i = _mm_max_epi32(_mm_cvttps_epi32(c), _mm_setzero_si128());
    return (uint32_t)_mm_cvtsi128_si32(_mm_shuffle_epi8(i, _mm_setr_epi8(12, 8, 4, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1)));
}
FX_INL fv v_opq(fv v) { __asm__("" : FX_REG(v)); return v; }
#endif
FX_INL fv v_fz(fv v) { return v_add(v_opq(v), v_set1(0.0f)); }

/* ---- the local store ---- */
struct Ls {
    uint8_t* p;
    FX_INL uint32_t rd(const uint8_t* q) { uint32_t v; memcpy(&v, q, 4); return __builtin_bswap32(v); }
    __attribute__((always_inline)) uint32_t w(uint32_t a) const { return rd(p + (a & SPU_LS_MASK & ~3u)); }
    __attribute__((always_inline)) float f(uint32_t a) const { return ffrom(w(a)); }
    __attribute__((always_inline)) uint8_t b(uint32_t a) const { return p[a & SPU_LS_MASK]; }
    __attribute__((always_inline)) void wr(uint32_t a, uint32_t v) const { v = __builtin_bswap32(v); memcpy(p + (a & SPU_LS_MASK & ~3u), &v, 4); }
    __attribute__((always_inline)) fv q(uint32_t a) const { return v_ld(p + (a & SPU_LS_MASK & ~15u)); }
};
/* n bytes at a, inside the local store and at a multiple of align */
FX_INL bool ls_ok(uint32_t a, uint64_t n, uint32_t align) { return !(a & (align - 1)) && (uint64_t)a + n <= SPU_LS_SIZE; }
struct Range { uint32_t lo, hi; };
FX_INL bool apart(const Range& r, uint32_t a, uint32_t n) { return a + n <= r.lo || a >= r.hi; }

/* ---- a curve over time: { kind, times, values, number }. Kind 0 the last value whose time is not after ours, 1 the
 * line between two values; 2 and 3 the same with the time taken modulo the last one, in whole milliseconds. ---- */
enum { NUMBER, WHOLE, COLOUR };                       /* what the values are: floats, integers, four floats */
struct Curve {
    enum { MAX = 32 };
    uint32_t kind, n, mod;                            /* mod: the last time in ms, kinds 2 and 3 */
    int32_t key[MAX];
    float t[MAX], d[MAX], r[MAX];                     /* the time, the distance to the next one and about 1 / that */
    union { float f[MAX]; uint32_t u[MAX]; };
    float g[MAX];                                     /* WHOLE: the integer as a float */
    fv v[MAX];
};
FX_INL uint32_t to_ms(float x) { return (uint32_t)f2i(fkey(fbits(x)) < 0 ? fma_(x, 1000.0f, -0.5f) : fma_(x, 1000.0f, 0.5f)); }

FX_FN bool curve_read(Curve& c, const Ls& ls, uint32_t at, int what, const Range* wr, int nwr)
{
    if (!ls_ok(at, 16, 4) || !at) return false;
    c.kind = ls.w(at); c.n = ls.w(at + 12);
    const uint32_t t = ls.w(at + 4), v = ls.w(at + 8), size = what == COLOUR ? 16 : 4;
    if (c.kind > 3 || c.n - 1 >= Curve::MAX || !ls_ok(t, c.n * 4, 4) || !ls_ok(v, c.n * size, size)) return false;
    for (int i = 0; i < nwr; i++) if (!apart(wr[i], at, 16) || !apart(wr[i], t, c.n * 4) || !apart(wr[i], v, c.n * size)) return false;
    for (uint32_t i = 0; i < c.n; i++) {
        const uint32_t u = ls.w(t + 4 * i);
        c.key[i] = fkey(u); c.t[i] = ffrom(u);
        if (what == COLOUR) c.v[i] = ls.q(v + 16 * i); else c.u[i] = ls.w(v + 4 * i);
        if (what == WHOLE) c.g[i] = (float)(int32_t)c.u[i];
    }
    if (c.kind & 1) for (uint32_t i = 0; i + 1 < c.n; i++) { c.d[i] = c.t[i + 1] - c.t[i]; c.r[i] = e_recip(c.d[i]); }
    if (c.kind > 1 && c.n > 1) {
        const int32_t m = (int32_t)to_ms(c.t[c.n - 1]);
        if (!m) return false;                         /* the SPU halts on it */
        c.mod = m < 0 ? 0u - (uint32_t)m : (uint32_t)m;
    }
    return true;
}
/* the value's number for time x, and x itself after the modulo; below 0: before the first time */
FX_INL int curve_find(const Curve& c, float& x)
{
    if (c.kind > 1 && c.n > 1) {
        const int32_t a = (int32_t)to_ms(x);
        const uint32_t m = (a < 0 ? 0u - (uint32_t)a : (uint32_t)a) % c.mod;
        const float w = (float)(a < 0 ? (int32_t)(0u - m) : (int32_t)m), r = e_recip(1000.0f);
        const float q = w * r;
        x = fma_(fnms_(q, 1000.0f, w), r, q);
    }
    const int32_t k = fkey(fbits(x));
    int i = (int)c.n - 1;
    while (i >= 0 && c.key[i] > k) i--;
    return i;
}
FX_INL float curve_part(const Curve& c, int i, float x)                   /* how far between value i and the next */
{
    const float a = x - c.t[i], q = a * c.r[i];
    return fma_(fnms_(q, c.d[i], a), c.r[i], q);
}
#define CURVE_LINE(c, i) (((c).kind & 1) && (uint32_t)(i) + 1 < (c).n)
FX_INL float curve_number(const Curve& c, float x, uint32_t& bad)
{
    const int i = curve_find(c, x);
    if (__builtin_expect(i < 0, 0)) { bad = 1; return 0; }
    if (!CURVE_LINE(c, i)) return c.f[i];
    const float t = curve_part(c, i, x);
    return fma_(1.0f - t, c.f[i], t * c.f[i + 1]);
}
FX_INL uint32_t curve_whole(const Curve& c, float x, uint32_t& bad)
{
    const int i = curve_find(c, x);
    if (__builtin_expect(i < 0, 0)) { bad = 1; return 0; }
    if (!CURVE_LINE(c, i)) return c.u[i];
    const float t = curve_part(c, i, x);
    return (uint32_t)f2i(fma_(1.0f - t, c.g[i], t * c.g[i + 1]));
}
FX_INL fv curve_colour(const Curve& c, float x, uint32_t& bad)
{
    const int i = curve_find(c, x);
    if (__builtin_expect(i < 0, 0)) { bad = 1; return v_set1(0.0f); }
    if (!CURVE_LINE(c, i)) return c.v[i];
    return v_fma(v_sub(c.v[i + 1], c.v[i]), v_set1(curve_part(c, i, x)), c.v[i]);
}

/* ======================================================================
 * images 4 and 5: the vertices of a cluster of particles
 * r3 emitter, r4 vertices, r5 a matrix, r6 the axes, r7 first, r8 last, r9 1 = in the order of a sorted list
 * ==================================================================== */
enum { GROUP = 32, MOST = 1536 };                     /* more particles than MOST do not fit in the local store */
struct Quad {                                         /* one particle between the three steps */
    float c, s, hc, hs, w, h;                         /* cosine, sine, half of both, the size */
    float x1, y1, x2, y2;                             /* the two half diagonals */
    float u0, v0, u1, v1, size;
    uint32_t colour, at;
};
struct Cluster {
    Ls ls;
    uint32_t e, dst, n, first, list;                  /* list: 0 or the sorted pairs { particle, depth } */
    uint32_t pos, birth, start, wide, high, angle, sign;
    float now, dt, uw, vh, sw, sh;
    uint32_t cols, frames, alpha, ax0, ax1, ax2;
    fv base, m[4], row0, row1;
    Curve frame, width, height, colour, turn;
    Quad q[GROUP];
    uint32_t undo[MOST];                              /* the angles as they were, in order */
    uint32_t undo_n;
};
FX_INL uint32_t particle(const Cluster& k, uint32_t i) { return k.list ? k.ls.w(k.list + 8 * (k.n - 1 - i)) : k.first + i; }

FX_INL uint32_t pack_axis(fv a)                       /* x and y in 11 bits, z in 10 */
{
    const int32_t x = f2i(v_0(a) * 1023.0f), y = f2i(v_0(v_rot4(a)) * 1023.0f), z = f2i(v_0(v_rot8(a)) * 511.0f);
    return (uint32_t)x + ((uint32_t)y << 11) + ((uint32_t)z << 22);
}
FX_INL fv byte_colour(uint32_t w)                     /* four bytes / 255 the SPU's way */
{
    const fv b = v_set((float)(int)(w >> 24), (float)(int)(w >> 16 & 255), (float)(int)(w >> 8 & 255), (float)(int)(w & 255));
    const fv m = v_set1(255.0f), r = v_set1(e_recip(255.0f)), q = v_mul(b, r);
    return v_fma(v_fma(v_sub(v_set1(0.0f), q), m, b), r, q);
}

/* reads and checks the whole job; false = the lifted code's */
FX_FN bool cluster_read(Cluster& k, const spu_context* ctx)
{
    const Ls ls = k.ls;
    const uint32_t e = k.e = ctx->gpr[3]._u32[0], ma = ctx->gpr[5]._u32[0], mb = ctx->gpr[6]._u32[0];
    const uint32_t first = ctx->gpr[7]._u32[0], last = ctx->gpr[8]._u32[0];
    k.dst = ctx->gpr[4]._u32[0]; k.first = first;
    if (!e || !ls_ok(e, 0x140, 16) || !ls_ok(ma, 64, 16) || !ls_ok(mb, 48, 16)) return false;
    if ((int32_t)first < 0 || (int32_t)first > (int32_t)last || last > 9999 || !k.dst) return false;
    uint32_t top = last + 1;                          /* one more than the highest particle number */
    k.list = 0;
    k.n = last - first + 1;
    if (ctx->gpr[9]._u32[0] & 0xFF) {
        k.list = ls.w(e + 0x20);
        if (!k.list || !ls_ok(k.list, 0x970, 16)) return false;
        k.n = ls.w(k.list + 0x960);
        if (k.n - 1 >= MOST || !ls_ok(k.list, 8 * k.n, 16)) return false;
        top = 0;
        for (uint32_t i = 0; i < k.n; i++) { const uint32_t a = ls.w(k.list + 8 * i); if (a >= top) top = a + 1; if (a > 9999) return false; }
    }
    if (k.n - 1 >= MOST || !ls_ok(k.dst, (uint64_t)k.n * 0xB0, 4)) return false;
    k.pos = ls.w(e + 0xB0); k.birth = ls.w(e + 0xB4); k.start = ls.w(e + 0x104); k.wide = ls.w(e + 0x110); k.high = ls.w(e + 0x11C);
    k.angle = ls.w(e + 0x138); k.sign = ls.w(e + 0x13C);
    const uint32_t lists[] = { k.birth, k.start, k.wide, k.high, k.angle };
    const Range wr[2] = { { k.dst, k.dst + k.n * 0xB0 }, { k.angle, k.angle + top * 4 } };
    for (uint32_t a : lists) if (!a || !ls_ok(a, top * 4, 4) || !apart(wr[0], a, top * 4)) return false;
    if (!ls_ok(k.pos, top * 16, 16) || !ls_ok(k.sign, top, 1)) return false;
    for (const Range& r : wr) {
        if (!apart(r, e, 0x140) || !apart(r, ma, 64) || !apart(r, mb, 48) || !apart(r, k.pos, top * 16) || !apart(r, k.sign, top)) return false;
        if (k.list && !apart(r, k.list, 0x964 > 8 * k.n ? 0x964 : 8 * k.n)) return false;
    }
    for (int i = 0; i < 4; i++) if (!apart(wr[1], lists[i], top * 4)) return false;

    k.now = ls.f(e + 0x70); k.sw = ls.f(e + 0x74); k.sh = ls.f(e + 0x78);
    k.uw = ls.f(e + 0xF0); k.vh = ls.f(e + 0xF4); k.cols = ls.w(e + 0xF8); k.frames = ls.w(e + 0x100);
    if (!k.cols || !k.frames) return false;
    k.alpha = ls.w(e + 0xD8); if (fkey(k.alpha) < 0) k.alpha = 0;
    k.dt = k.now - ls.f(e + 0x130);
    k.base = byte_colour(ls.w(e + 0x7C));
    for (int i = 0; i < 4; i++) k.m[i] = ls.q(ma + 16 * i);
    if (ls.b(e + 0xDC)) {
        k.row0 = ls.q(mb);
        k.row1 = ls.b(e + 0x34) ? v_set(0.0f, 1.0f, 0.0f, 0.0f) : ls.q(mb + 16);
    } else {
        k.row0 = k.m[0]; k.row1 = k.m[1];
    }
    k.ax0 = k.ax1 = k.ax2 = 0;
    if (ls.w(e + 0x28)) {
        float a[4], b[4];
        memcpy(a, &k.row0, 16); memcpy(b, &k.row1, 16);
        k.ax0 = pack_axis(k.row0); k.ax1 = pack_axis(k.row1);
        k.ax2 = pack_axis(v_set(fnms_(b[2], a[1], b[1] * a[2]), fnms_(b[0], a[2], b[2] * a[0]), fnms_(b[1], a[0], b[0] * a[1]), 0.0f));
    }
    return curve_read(k.frame, ls, ls.w(e + 0xEC), WHOLE, wr, 2) && curve_read(k.width, ls, ls.w(e + 0x10C), NUMBER, wr, 2) &&
           curve_read(k.height, ls, ls.w(e + 0x118), NUMBER, wr, 2) && curve_read(k.colour, ls, ls.w(e + 0x108), COLOUR, wr, 2) &&
           curve_read(k.turn, ls, ls.w(e + 0x124), NUMBER, wr, 2);
}

/* step 1, toward zero: everything that hangs on the age, the angle, sine and cosine */
FX_FN uint32_t cluster_ages(Cluster& k, uint32_t from, uint32_t num)
{
    const Ls ls = k.ls;
    const int32_t now_key = fkey(fbits(k.now));
    const bool turns = fkey(fbits(k.dt)) != 0;
    const float PI = 0x1.921fb4p1f, TAU = 0x1.921fb4p2f;
    const fv COS = v_setu(0x3F800000u, 0xBEFD9E41u, 0x3D1EDA80u, 0xBA72600Cu), SIN = v_setu(0x3F800000u, 0xBE2A84B4u, 0x3C0658EDu, 0xB92951DDu);
    uint32_t bad = 0;
    for (uint32_t j = 0; j < num; j++) {
        Quad& q = k.q[j];
        const uint32_t p = q.at = particle(k, from + j), o = 4 * p;
        const uint32_t born = ls.w(k.birth + o);
        const float age = now_key > fkey(born) ? k.now - ffrom(born) : 0.0f;
        bad |= fwild(age);
        const uint32_t f = (curve_whole(k.frame, age, bad) + ls.w(k.start + o)) % k.frames, line = f / k.cols, col = f % k.cols;
        bad |= (line | col) >> 31;
        q.u0 = fz(k.uw * (float)(int32_t)col); q.u1 = fz(k.uw + q.u0);
        q.v0 = fz(k.vh * (float)(int32_t)line); q.v1 = fz(k.vh + q.v0);
        q.w = k.sw * (ls.f(k.wide + o) * curve_number(k.width, age, bad));
        q.h = k.sh * (ls.f(k.high + o) * curve_number(k.height, age, bad));
        q.size = fz((q.w + q.h) * 0.5f);
        q.colour = v_rgba(v_mul(v_mul(curve_colour(k.colour, age, bad), k.base), v_set1(255.0f)));

        const uint32_t was = ls.w(k.angle + o);
        k.undo[k.undo_n++] = was;
        float a = ffrom(was);
        if (turns) a = fma_(ls.b(k.sign + p) ? ffrom(fbits(k.dt) ^ 0x80000000u) : k.dt, curve_number(k.turn, age, bad), a);
        if (fwild(a)) return 1;
        const int32_t pi = fkey(fbits(PI));
        int32_t key = fkey(fbits(a));
        for (int loops = 0; key < -pi; key = fkey(fbits(a))) { if (++loops > 64) return 1; a = a + TAU; }
        for (int loops = 0; key > pi; key = fkey(fbits(a))) { if (++loops > 64) return 1; a = a - TAU; }
        a = fz(key == pi ? a - TAU : a);
        key = fkey(fbits(a));
        bad |= (key < -pi) | (key >= pi);             /* the lifted code asserts */
        ls.wr(k.angle + o, fbits(a));

        const float a2 = a * a;
        fv s = v_set(1.0f, a, a2, a * a2);
        s = v_mul(s, s);
        fv c = v_mul(s, COS);
        s = v_mul(v_mul(s, v_set1(a)), SIN);
        c = v_add(c, v_rot8(c)); s = v_add(s, v_rot8(s));
        q.c = v_0(v_add(c, v_rot4(c))); q.s = v_0(v_add(s, v_rot4(s)));
        q.hc = q.c * 0.5f; q.hs = q.s * 0.5f;
    }
    return bad;
}
/* step 2, to nearest: the half diagonals in double precision */
FX_FN void cluster_turn(Cluster& k, uint32_t num)
{
    for (uint32_t j = 0; j < num; j++) {
        Quad& q = k.q[j];
        const double c = (double)q.c * 0.5, s = -((double)q.s * 0.5), hc = q.hc, hs = q.hs, w = q.w, h = q.h;
        q.x1 = (float)(w * (s - hc)); q.y1 = (float)(h * (c - hs));
        q.x2 = (float)(w * (s + hc)); q.y2 = (float)(h * (c + hs));
    }
}
/* step 3, toward zero: the four corners, and the vertices (0x2C bytes each) */
template<bool SPACE> FX_FN uint32_t cluster_corners(Cluster& k, uint32_t from, uint32_t num)
{
    uint8_t* d = k.ls.p + k.dst + 0xB0 * from;
    uint32_t bad = 0;
    for (uint32_t j = 0; j < num; j++, d += 0xB0) {
        const Quad& q = k.q[j];
        const fv p = k.ls.q(k.pos + 16 * q.at);
        const fv at = !SPACE ? p : v_add(v_fma(v_sp<2>(p), k.m[2], v_mul(v_sp<0>(p), k.m[0])), v_fma(v_sp<3>(p), k.m[3], v_mul(v_sp<1>(p), k.m[1])));
        const fv d1 = v_add(v_mul(v_set1(q.x1), k.row0), v_mul(v_set1(q.y1), k.row1));
        const fv d2 = v_add(v_mul(v_set1(q.x2), k.row0), v_mul(v_set1(q.y2), k.row1));
        const fv c0 = v_fz(v_add(at, d1)), c1 = v_fz(v_add(at, d2)), c2 = v_fz(v_sub(at, d2)), c3 = v_fz(v_sub(at, d1));
        const fv uv = v_set(q.u0, q.v0, q.u1, q.v1);
        bad |= v_wild3(c0, c1, c2, c3) | v_wild4(uv) | fwild(q.size);
        const uint32_t u0 = fbits(q.u0), v0 = fbits(q.v0), u1 = fbits(q.u1), v1 = fbits(q.v1), size = fbits(q.size);
        v_st(d, v_with_w(c0, k.ax2));        v_st(d + 0x10, v_setu(k.ax1, k.ax0, q.colour, u0)); v_st12(d + 0x20, v_setu(v0, k.alpha, size, 0));
        v_st(d + 0x2C, v_with_w(c1, k.ax2)); v_st(d + 0x3C, v_setu(k.ax1, k.ax0, q.colour, u1)); v_st12(d + 0x4C, v_setu(v0, k.alpha, size, 0));
        v_st(d + 0x58, v_with_w(c2, k.ax2)); v_st(d + 0x68, v_setu(k.ax1, k.ax0, q.colour, u0)); v_st12(d + 0x78, v_setu(v1, k.alpha, size, 0));
        v_st(d + 0x84, v_with_w(c3, k.ax2)); v_st(d + 0x94, v_setu(k.ax1, k.ax0, q.colour, u1)); v_st12(d + 0xA4, v_setu(v1, k.alpha, size, 0));
    }
    return bad;
}

FX_FN int cluster_run(spu_context* ctx, int space)
{
    Cluster k;
    k.ls.p = ctx->ls; k.undo_n = 0; k.n = 0;             /* cluster_read may refuse before it knows n */
    const uint32_t host = fx_mode_get();
    fx_mode_set(FX_RZ); fx_flags_clear();
    uint32_t bad = !cluster_read(k, ctx);
    for (uint32_t i = 0; i < k.n && !bad; i += GROUP) {
        const uint32_t num = k.n - i < GROUP ? k.n - i : GROUP;
        bad = cluster_ages(k, i, num);
        bad |= fx_flags();
        if (bad) break;
        fx_mode_set(FX_RN); fx_flags_clear();
        cluster_turn(k, num);
        fx_mode_set(FX_RZ); fx_flags_clear();
        bad = space ? cluster_corners<true>(k, i, num) : cluster_corners<false>(k, i, num);
        bad |= fx_flags();
    }
    fx_mode_set(host);
    if (bad) {                                        /* the vertices need no undoing, all their bytes are written again */
        while (k.undo_n) { k.undo_n--; k.ls.wr(k.angle + 4 * particle(k, k.undo_n), k.undo[k.undo_n]); }
        return 0;
    }
    k.ls.wr(k.e + 0x130, fbits(k.now));
    for (int i = 0; i < 4; i++) ctx->gpr[3]._u32[i] = 1;
    return 1;
}

/* ======================================================================
 * images 2 and 3: the particles of an emitter move
 * r3 emitter, r4 places, r5 and r7 must be 0 (it asserts), r6 bytes from place to place, r8 first, r9 last, r10 the time,
 * r11 the step, r13 a matrix, r14 and r15 the box: the largest and the smallest place
 * ==================================================================== */
/* The images of the Asian and Japanese 1.00 discs come from an older source: where the US ones have a * b + c in one, these round
 * the product first (step, force, speed, brake). */
constexpr bool OLD = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN;
FX_INL fv move_ma(fv a, fv b, fv c) { return OLD ? v_add(v_mul(a, b), c) : v_fma(a, b, c); }
struct Move {
    Ls ls;
    uint32_t e, pos, stride, vel, birth, time, mat;
    float now, dt;
    Curve push, brake;
    fv step, force, lo, hi, np[GROUP], nv[GROUP];
};
FX_FN uint32_t move_begin(Move& k, const spu_context* ctx, uint32_t brake_ea, const Range* wr, int nwr)
{
    const Ls ls = k.ls;
    uint32_t bad = 0;
    k.now = ls.f(k.time); k.dt = ctx->gpr[11]._f32[0]; k.step = v_set1(k.dt);
    if (!curve_read(k.push, ls, ls.w(k.e + 0x10), NUMBER, wr, nwr) || (brake_ea && !curve_read(k.brake, ls, brake_ea, NUMBER, wr, nwr))) return 1;
    const float fall = curve_number(k.push, k.now, bad);
    const fv g = move_ma(v_set(0.0f, -1.0f, 0.0f, 0.0f), v_set1(fall), ls.q(k.e + 0x20));
    const fv m0 = ls.q(k.mat), m1 = ls.q(k.mat + 16), m2 = ls.q(k.mat + 32), m3 = ls.q(k.mat + 48);
    k.force = v_add(v_fma(v_sp<2>(g), m2, v_mul(v_sp<0>(g), m0)), v_fma(v_sp<3>(g), m3, v_mul(v_sp<1>(g), m1)));
    return bad;
}
/* num particles from i0 on: their new places, speeds and the box, not in the local store yet */
FX_FN uint32_t move_group(Move& k, uint32_t i0, uint32_t num)
{
    const Ls ls = k.ls;
    const fv step = k.step, force = k.force;
    fv lo = k.lo, hi = k.hi;
    uint32_t bad = 0;
    for (uint32_t j = 0; j < num; j++) {
        const fv v0 = ls.q(k.vel + 16 * (i0 + j));
        const fv p = k.np[j] = v_fz(move_ma(v0, step, ls.q(k.pos + k.stride * (i0 + j))));
        lo = v_sel_gt(p, lo, lo, p);
        hi = v_sel_gt(hi, p, hi, p);
        fv v = v_fz(move_ma(force, step, v0));
        bad |= v_wild4(p) | v_wild4(v);
        if (k.birth) {
            const float gone = k.now - ls.f(k.birth + 4 * (i0 + j));
            const float slow = curve_number(k.brake, fkey(fbits(gone)) < 0 ? 0.0f : gone, bad) * k.dt;
            bad |= fwild(gone) | fwild(slow);
            fv s = v_mul(v, v);
            s = v_add(s, v_rot8(s));
            const float len2 = v_0(v_add(s, v_rot4(s)));
            fv out = v_set1(0.0f);
            if (fkey(fbits(len2))) {                  /* 1 / length: the estimate and one step of Newton */
                const float r = ffrom(e_fi(fbits(len2), e_frsqest(fbits(len2))));
                const float r1 = fma_(r, fnms_(len2 * 0.5f, r * r, 0.5f), r), len = len2 * r1;
                if (fkey(fbits(len)) && fkey(fbits(slow)) <= fkey(fbits(len)))
                    out = v_fz(move_ma(v_mul(v, v_set1(r1)), v_set1(ffrom(fbits(slow) ^ 0x80000000u)), v));
            }
            bad |= v_wild4(out);
            v = out;
        }
        k.nv[j] = v;
    }
    k.lo = lo; k.hi = hi;
    return bad;
}

/* compare mode: which of the tests below sent a call back, counted from the top */
enum { WHYS = 10 };
SPU_THREAD_LOCAL int t_why;
FX_INL int why(int i) { t_why = i; return 0; }

FX_FN int move_run(spu_context* ctx)
{
    Move k;
    const Ls ls = k.ls = { ctx->ls };
    const uint32_t e = k.e = ctx->gpr[3]._u32[0], pos = k.pos = ctx->gpr[4]._u32[0], stride = k.stride = ctx->gpr[6]._u32[0], first = ctx->gpr[8]._u32[0],
                   last = ctx->gpr[9]._u32[0], t = k.time = ctx->gpr[10]._u32[0], mat = k.mat = ctx->gpr[13]._u32[0], hi_ea = ctx->gpr[14]._u32[0], lo_ea = ctx->gpr[15]._u32[0];
    if (!e || !pos || (ctx->gpr[5]._u32[0] | ctx->gpr[7]._u32[0]) || first > last || last > 9999) return why(1);
    if (!ls_ok(e, 0x50, 16) || !ls_ok(t, 4, 4) || !ls_ok(mat, 64, 16) || !ls_ok(hi_ea, 16, 16) || !ls_ok(lo_ea, 16, 16)) return why(2);
    if (stride < 16 || stride > 0x1000 || (stride & 15) || !ls_ok(pos, (uint64_t)stride * (last + 1), 16)) return why(3);
    if (fkey(ls.w(e + 0x30))) return why(4);               /* the push of a wind object: a virtual call, the lifted code's */
    const uint32_t vel = k.vel = ls.w(e + 4), brake_ea = ls.w(e + 0xC), birth = ls.w(e + 0x40);
    k.birth = brake_ea ? birth : 0;
    if (!ls_ok(vel, 16 * (last + 1), 16)) return why(5);
    if (brake_ea && (!birth || !ls_ok(birth, 4 * (last + 1), 4))) return why(6);
    const Range wr[4] = { { pos + stride * first, pos + stride * last + 16 }, { vel + 16 * first, vel + 16 * last + 16 }, { hi_ea, hi_ea + 16 }, { lo_ea, lo_ea + 16 } };
    for (int i = 0; i < 4; i++) {
        if (!apart(wr[i], e, 0x50) || !apart(wr[i], t, 4) || !apart(wr[i], mat, 64) || (brake_ea && !apart(wr[i], birth, 4 * (last + 1)))) return why(7);
        for (int j = 0; j < i; j++) if (!apart(wr[i], wr[j].lo, wr[j].hi - wr[j].lo)) return why(8);
    }
    k.lo = ls.q(lo_ea); k.hi = ls.q(hi_ea);
    const uint32_t host = fx_mode_get();
    fx_mode_set(FX_RZ); fx_flags_clear();
    uint32_t bad = move_begin(k, ctx, brake_ea, wr, 4), at = first;
    bad |= fx_flags();
    while (!bad && at <= last) {
        const uint32_t num = last - at + 1 < GROUP ? last - at + 1 : GROUP;
        const fv lo = k.lo, hi = k.hi;
        bad = move_group(k, at, num);
        bad |= fx_flags();
        if (bad) { k.lo = lo; k.hi = hi; break; }
        for (uint32_t j = 0; j < num; j++) {
            v_st(ls.p + pos + stride * (at + j), k.np[j]);
            v_st(ls.p + vel + 16 * (at + j), k.nv[j]);
        }
        at += num;
    }
    fx_mode_set(host);
    if (at != first) { v_st(ls.p + lo_ea, k.lo); v_st(ls.p + hi_ea, k.hi); }
    if (!bad) return 1;
    if (at == first) return why(9);
    for (int i = 0; i < 4; i++) ctx->gpr[8]._u32[i] = at;                /* the lifted code goes on from there */
    return 2;
}
}  /* namespace */

#if defined(__x86_64__) || defined(_M_X64)
#pragma clang attribute pop
#endif

/* ---- switches, the compare mode ---- */
namespace {
enum { CLUSTER = 0, MOVE = 1, PARTS = 2 };
const char* const PART_NAME[PARTS] = { "cluster", "move" };
std::atomic<int> g_mode{ -1 };                        /* -1 not read yet, 0 off, 1 on, 2 compare */
int g_parts = 3;
SPU_THREAD_LOCAL int t_lifted;                        /* compare: the lifted form is running on this thread */
struct Count { std::atomic<uint64_t> calls{ 0 }, left{ 0 }, differ{ 0 }; } g_count[PARTS];
std::atomic<uint64_t> g_why[WHYS];                    /* the moves left to the lifted code, by reason; 0 = the first groups only were native */
std::atomic<int> g_shown{ 0 };
std::atomic<unsigned long long> g_next_line{ 0 };

int mode_init()
{
    const char* e = getenv("DES_FX_SPU");
    int m = e ? atoi(e) : 0;
    if (m < 0 || m > 2) m = 0;
    if ((e = getenv("DES_FX_SPU_PARTS")) && *e) g_parts = atoi(e) & 3;
    if (m && !ppu_vmx_fma) {
        fprintf(stderr, "[fx] DES_FX_SPU ignored: PPU_VMX_FAST=0 or a CPU without FMA\n");
        m = 0;
    }
    if (g_mode.exchange(m) < 0 && m)
        fprintf(stderr, "[fx] DES_FX_SPU=%d%s:%s%s\n", m, m == 2 ? " (compare, slow)" : "", g_parts & 1 ? " cluster" : "", g_parts & 2 ? " move" : "");
    return m;
}
void lines()
{
    const unsigned long long now = ps3_qpc_us();
    unsigned long long at = g_next_line.load();
    if (now < at || !g_next_line.compare_exchange_strong(at, now + 10000000ull) || !at) return;
    for (int p = 0; p < PARTS; p++)
        if (g_parts >> p & 1)
            fprintf(stderr, "[fx] compare %s: %llu calls, %llu left to the lifted code, %llu with differences\n", PART_NAME[p],
                    (unsigned long long)g_count[p].calls, (unsigned long long)g_count[p].left, (unsigned long long)g_count[p].differ);
    char b[400]; int n = 0;
    for (int i = 0; i < WHYS; i++)
        if (g_why[i] && n < (int)sizeof b - 40) n += snprintf(b + n, sizeof b - (size_t)n, " %d: %llu", i, (unsigned long long)g_why[i]);
    if (n) fprintf(stderr, "[fx] moves left to the lifted code, by the test in move_run:%s\n", b);
}
uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
struct Kept { uint8_t before[SPU_LS_SIZE], native[SPU_LS_SIZE]; };
int run(spu_context* ctx, int part, int space) { return part == CLUSTER ? cluster_run(ctx, space) : move_run(ctx); }

/* false = no memory for the copies: nothing has run */
bool compare(spu_context* ctx, int part, fx_lifted lifted, int space)
{
    static SPU_THREAD_LOCAL Kept* k;                  /* one per thread, only in compare mode */
    if (!k && !(k = (Kept*)malloc(sizeof *k))) return false;
    const u128 r3 = ctx->gpr[3], r8 = ctx->gpr[8];
    const uint32_t ret = ctx->gpr[0]._u32[0], sp = ctx->gpr[1]._u32[0] & SPU_LS_MASK, r4 = ctx->gpr[4]._u32[0];
    memcpy(k->before, ctx->ls, SPU_LS_SIZE);
    t_why = 0;
    const int did = run(ctx, part, space);
    const u128 n3 = ctx->gpr[3];
    if (did == 1) memcpy(k->native, ctx->ls, SPU_LS_SIZE);
    memcpy(ctx->ls, k->before, SPU_LS_SIZE);
    ctx->gpr[3] = r3; ctx->gpr[8] = r8;
    t_lifted = 1;
    lifted(ctx);
    spu_drain_call(ctx, ret);
    t_lifted = 0;
    g_count[part].calls++;
    if (did != 1) { g_count[part].left++; if (part == MOVE) g_why[t_why]++; return true; }
    int bad = part == CLUSTER && memcmp(&n3, &ctx->gpr[3], 4);
    uint32_t a = 0;
    if (memcmp(k->native, ctx->ls, SPU_LS_SIZE))
        for (; a < SPU_LS_SIZE; a++) {
            if (a >= sp - 0x1000 && a < sp) { a = sp - 1; continue; }            /* the function's own frames, dead now */
            if (a >= sp + 0x10 && a < sp + 0x20) continue;                       /* its link register, as well */
            if (k->native[a] != ctx->ls[a]) { bad = 1; break; }
        }
    if (!bad) return true;
    g_count[part].differ++;
    if (g_shown.fetch_add(1) < 10) {
        a &= ~3u;
        fprintf(stderr, "[fx] DIFFERENCE %s, image %d, local store %05X: native %08X, lifted %08X, before %08X (r3 %05X r4 %05X)\n", PART_NAME[part],
                (int)ctx->image_id, a, be32(k->native + a), be32(ctx->ls + a), be32(k->before + a), r3._u32[0], r4);
    }
    return true;
}

int hook(spu_context* ctx, int part, fx_lifted lifted, int space)
{
    int m = g_mode.load(std::memory_order_relaxed);
    if (__builtin_expect(m == 0, 1)) return 0;
    if (m < 0) m = mode_init();
    if (!m || t_lifted || !(g_parts >> part & 1)) return 0;
    if (m == 2) { if (!compare(ctx, part, lifted, space)) return 0; lines(); }
    else if (run(ctx, part, space) != 1) return 0;
    ctx->pc = ctx->gpr[0]._u32[0];                    /* SPU_RET */
    if (ctx->host_depth == 0) g_spu_trampoline_fn = spu_indirect_branch;
    return 1;
}
}  /* namespace */

extern "C" int ds_fx_spu_cluster(spu_context* ctx, fx_lifted lifted, int space) { return hook(ctx, CLUSTER, lifted, space); }
extern "C" int ds_fx_spu_move(spu_context* ctx, fx_lifted lifted) { return hook(ctx, MOVE, lifted, 0); }

#else   /* neither x86-64 nor arm64 */
extern "C" int ds_fx_spu_cluster(spu_context*, fx_lifted, int) { return 0; }
extern "C" int ds_fx_spu_move(spu_context*, fx_lifted) { return 0; }
#endif
