/* Demon's Souls: a native form of the drawing thread's particle loop (docs/NOTES.md fix 377). Off unless asked for.
 *
 *   ds_fx_billboards   func_01458358: the four vertices of every particle of an emitter (smoke, fire, dust), for the
 *                      emitters the drawing thread HighGraphics does itself. Its curves over the particle's age (frame
 *                      of the texture sheet, width, height, colour, turning speed) are calls of virtual functions there
 *                      and are worked out here; a curve of an unknown class is still called.
 *   ds_fx_billboards_own   func_014553A8 (fix 395): the same for an emitter with a matrix of its own, which every
 *                      particle's place goes through first; the two functions differ in nothing else. DES_FX_OWN=0 = lifted.
 *
 *  - DES_FX_NATIVE=0 off (default), 1 on, 2 compare: the native form runs, its result is kept and the memory put back,
 *    the lifted function runs, and the vertices, the angles and the time are compared byte for byte; the lifted result
 *    stays. Every 10 s one line with the counts, and the first 10 differences.
 *
 * The same arithmetic in the same order as the lifted code: float operations round to nearest; "fmadd" is one double sum
 * rounded to a float; the vector ones follow runtime/ppu/ppu_vmx.h, VSCR[NJ] included. What could differ is the bits of
 * a NaN only: when a result is no ordinary number, the angles are put back and the lifted function does it all. The same
 * for more than MOST particles, memory a plain store may not touch, and lists that overlap.
 *
 * The SPU's form of the same loop is in ds_fx_spu.cpp; its rounding is another, so the two share no code.
 * The addresses are those of the disc (ds_disc.h). Asia and Japan 1.00 have the two functions with other registers and their
 * numbers in another place (FX_NUMBERS), and nothing else that counts. Another TOC than the disc's leaves the lifted code alone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include "ppu_recomp.h"
#include "ds_disc.h"
#include "ppu_vmx.h"

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_indirect_call(ppu_context* ctx);
int ds_fx_billboards(ppu_context* ctx);
int ds_fx_billboards_own(ppu_context* ctx);
}

#ifdef VMX_HAVE_FAST

namespace {
#define FN_ANY static inline __attribute__((always_inline))

/* ---- four lanes, host order, element 0 in lane 0 ---- */
#if defined(__aarch64__)
#define FN_INL static inline __attribute__((always_inline))
#define FN_FN  static __attribute__((noinline))
typedef uint32x4_t fnv;
FN_INL fnv v_add(fnv a, fnv b) { return vreinterpretq_u32_f32(vaddq_f32(VMXQ_F(a), VMXQ_F(b))); }
FN_INL fnv v_sub(fnv a, fnv b) { return vreinterpretq_u32_f32(vsubq_f32(VMXQ_F(a), VMXQ_F(b))); }
FN_INL fnv v_fma(fnv x, fnv z, fnv y) { return vreinterpretq_u32_f32(vfmaq_f32(VMXQ_F(y), VMXQ_F(x), VMXQ_F(z))); }    /* x * z + y */
FN_INL fnv v_setu(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { const uint32_t t[4] = { a, b, c, d }; return vld1q_u32(t); }
FN_INL fnv v_loadh(const float* p) { fnv v; memcpy(&v, p, 16); return v; }
FN_INL uint32_t v_wild3(fnv a)                         /* an infinity or NaN in x, y or z */
{
    const uint32x4_t e = vdupq_n_u32(0x7F800000u), m = vceqq_u32(vandq_u32(a, e), e);
    return vgetq_lane_u32(m, 0) | vgetq_lane_u32(m, 1) | vgetq_lane_u32(m, 2);
}
#else
#define FN_INL static inline __attribute__((always_inline, target("ssse3,sse4.1,fma")))
#define FN_FN  static __attribute__((noinline, target("ssse3,sse4.1,fma")))
typedef __m128 fnv;
FN_INL fnv v_add(fnv a, fnv b) { return _mm_add_ps(a, b); }
FN_INL fnv v_sub(fnv a, fnv b) { return _mm_sub_ps(a, b); }
FN_INL fnv v_fma(fnv x, fnv z, fnv y) { return _mm_fmadd_ps(x, z, y); }                                               /* x * z + y */
FN_INL fnv v_setu(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return _mm_castsi128_ps(_mm_setr_epi32((int)a, (int)b, (int)c, (int)d)); }
FN_INL fnv v_loadh(const float* p) { return _mm_loadu_ps(p); }
FN_INL uint32_t v_wild3(fnv a)
{
    const __m128i e = _mm_set1_epi32(0x7F800000);
    return (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(a), e), e))) & 7;
}
#endif
FN_ANY uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
FN_ANY float ffrom(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
FN_INL fnv v_flush(fnv v, uint32_t vscr) { return vmxq_flush(v, vscr); }
FN_INL fnv v_set1(float f) { const uint32_t u = bits(f); return v_setu(u, u, u, u); }
FN_INL void v_storeh(float* p, fnv v) { memcpy(p, &v, 16); }
FN_ANY uint32_t wild(float f) { return (bits(f) & 0x7F800000u) == 0x7F800000u; }

/* ---- the PPU's scalar operations on floats that never meet a NaN whose bits matter ---- */
FN_ANY float madd(float a, float c, float b) { return (float)((double)a * (double)c + (double)b); }     /* the product is exact in double */
FN_ANY int32_t to_i32(float v)
{
    if (v != v) return INT32_MIN;
    if (v >= 2147483648.0f) return INT32_MAX;
    if (v <= -2147483648.0f) return INT32_MIN;
    return (int32_t)v;
}
FN_ANY uint32_t low_byte(float v)                      /* fctidz, the low byte */
{
    if (v != v) return 0;
    if (v >= 9223372036854775808.0f) return 255;
    if (v <= -9223372036854775808.0f) return 0;
    return (uint32_t)(int64_t)v & 255;
}

/* ---- guest memory ---- */
FN_ANY uint32_t rd(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
FN_ANY float rdf(uint32_t ea) { return ffrom(rd(ea)); }
FN_INL fnv rdv(uint32_t ea) { return vmxq_ld(vm_base + (ea & ~15u)); }

bool in_memory(uint32_t ea, uint64_t n)                /* may it be read with plain host loads? */
{
    const uint32_t top = ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u ? ppu_vm_size : 0xE0000000u;
    return ea >= 0x10000u && ea + n <= top && vm_inline_ok;
}
/* May [ea, ea+n) be written with plain host stores? The questions vm_write32 asks for one word (see plain() in
 * ds_break_native.cpp): the mapping, no memory diagnostic armed, no line an SPU holds a reservation on. */
bool plain(uint32_t ea, uint64_t n)
{
    if (!in_memory(ea, n) || !vm_inline_st_ok || (g_barrier_sync_watch | g_null_sweep_hi)) return false;
    const uint32_t poll = ppu_hle_inject_base + 0x2008u;           /* the gcm ref-poll word */
    if (poll >= ea && poll < ea + n) return false;
    if (const unsigned char* b = g_spu_coh_bits) {
        uint32_t line = ea >> 7;
        const uint32_t end = (uint32_t)((ea + n - 1) >> 7) + 1;
        for (; line < end; line++) {
            if (!(line & 7) && line + 8 <= end && !b[line >> 3]) { line += 7; continue; }
            if (b[line >> 3] >> (line & 7) & 1) return false;
        }
    }
    return true;
}
struct Range { uint32_t lo; uint64_t hi; };
bool apart(const Range& a, const Range& b) { return a.hi <= b.lo || b.hi <= a.lo; }

void drain(ppu_context* ctx)
{
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
}

/* ---- a curve over time: { class, times, values, number of them }. The class says what the values are and what lies
 * between two of them; its function 8 works a value out. With "modulo" the time runs again from 0 after the last one, in
 * whole milliseconds. ---- */
enum { NUMBER, WHOLE, COLOUR };
struct Curve {
    enum { MAX = 32 };
    uint32_t obj;
    bool known, line, modulo;
    int32_t n, last_ms;
    float t[MAX];
    union { float f[MAX]; uint32_t u[MAX]; };
    float g[MAX];                                      /* WHOLE: the integer as a float */
};
constexpr auto& CURVE_FN = DS.curve;                   /* steps, lines, steps modulo, lines modulo */
FN_ANY int32_t to_ms(float t) { return to_i32(t >= 0.0f ? madd(t, 1000.0f, 0.5f) : madd(t, 1000.0f, -0.5f)); }

FN_FN void curve_read(Curve& c, uint32_t obj, int what)
{
    c.obj = obj; c.known = false;
    if (!in_memory(obj, 16)) return;
    const uint32_t cls = rd(obj);
    if (!in_memory(cls, 0x24)) return;
    const uint32_t opd = rd(cls + 0x20);
    if (!in_memory(opd, 8)) return;
    const uint32_t fn = rd(opd);
    int kind = 0;
    while (kind < 4 && CURVE_FN[what][kind] != fn) kind++;
    if (kind == 4) return;
    const uint32_t t = rd(obj + 4), v = rd(obj + 8);
    c.n = (int32_t)rd(obj + 12); c.line = kind & 1; c.modulo = kind > 1 && c.n > 1;
    if (c.n < 1 || c.n > Curve::MAX || !in_memory(t, 4 * (uint32_t)c.n) || !in_memory(v, (what == COLOUR ? 16 : 4) * (uint32_t)c.n)) return;
    for (int i = 0; i < c.n; i++) {
        c.t[i] = rdf(t + 4 * (uint32_t)i);
        if (what != COLOUR) c.u[i] = rd(v + 4 * (uint32_t)i);
        if (what == WHOLE) c.g[i] = (float)(int32_t)c.u[i];
    }
    if (c.modulo) c.last_ms = to_ms(c.t[c.n - 1]);
    c.known = true;
}
/* the number of the value for time x, and x after the modulo; below 0: before the first time */
FN_INL int curve_find(const Curve& c, float& x)
{
    if (c.modulo) {
        const int32_t a = to_ms(x), b = c.last_ms;
        const int32_t q = b == 0 || (a == INT32_MIN && b == -1) ? 0 : a / b;
        x = (float)(int32_t)((uint32_t)a - (uint32_t)q * (uint32_t)b) / 1000.0f;
    }
    int i = c.n - 1;
    while (i >= 0 && !(x >= c.t[i])) i--;
    return i;
}
FN_INL float curve_part(const Curve& c, int i, float x) { return (x - c.t[i]) / (c.t[i + 1] - c.t[i]); }

struct Out { float f; uint32_t u; fnv v; };
/* the curve's own function, as the lifted loop calls it: a frame below the caller's, the time in it */
FN_FN void curve_call(ppu_context* ctx, uint32_t obj, int what, float x, Out& o)
{
    const uint64_t r1 = ctx->gpr[1], r2 = ctx->gpr[2], lr = ctx->lr;
    const uint32_t sp = ((uint32_t)r1 - 0x100u) & ~15u, opd = vm_read32(vm_read32(obj) + 0x20);
    ctx->gpr[1] = sp;
    vm_write64(sp, r1);
    vm_write32(sp + 0x80, bits(x));
    if (what == COLOUR) { ctx->gpr[3] = sp + 0x90; ctx->gpr[4] = obj; ctx->gpr[5] = 0; ctx->gpr[6] = sp + 0x80; }
    else { ctx->gpr[3] = obj; ctx->gpr[4] = 0; ctx->gpr[5] = sp + 0x80; }
    ctx->ctr = vm_read32(opd); ctx->gpr[2] = vm_read32(opd + 4); ctx->lr = DS.fx_lr;
    ps3_indirect_call(ctx);
    drain(ctx);
    o.f = (float)ctx->fpr[1]; o.u = (uint32_t)ctx->gpr[3];
    if (what == COLOUR) o.v = rdv(sp + 0x90);
    ctx->gpr[1] = r1; ctx->gpr[2] = r2; ctx->lr = lr;
}
FN_INL float curve_number(ppu_context* ctx, const Curve& c, float age)
{
    if (__builtin_expect(c.known, 1)) {
        float x = age;
        const int i = curve_find(c, x);
        if (__builtin_expect(i >= 0, 1)) {
            if (!c.line || i + 1 >= c.n) return c.f[i];
            const float p = curve_part(c, i, x);
            return madd(1.0f - p, c.f[i], p * c.f[i + 1]);
        }
    }
    Out o; curve_call(ctx, c.obj, NUMBER, age, o);
    return o.f;
}
FN_INL uint32_t curve_whole(ppu_context* ctx, const Curve& c, float age)
{
    if (__builtin_expect(c.known, 1)) {
        float x = age;
        const int i = curve_find(c, x);
        if (__builtin_expect(i >= 0, 1)) {
            if (!c.line || i + 1 >= c.n) return c.u[i];
            const float p = curve_part(c, i, x);
            return (uint32_t)to_i32(madd(1.0f - p, c.g[i], p * c.g[i + 1]));
        }
    }
    Out o; curve_call(ctx, c.obj, WHOLE, age, o);
    return o.u;
}
FN_INL fnv curve_colour(ppu_context* ctx, const Curve& c, float age, uint32_t vscr)
{
    if (__builtin_expect(c.known, 1)) {
        float x = age;
        const int i = curve_find(c, x);
        if (__builtin_expect(i >= 0, 1)) {
            const uint32_t v = rd(c.obj + 8) + 16 * (uint32_t)i;
            const fnv a = rdv(v);
            if (!c.line || i + 1 >= c.n) return a;
            const fnv a1 = v_flush(a, vscr), d = v_flush(v_sub(v_flush(rdv(v + 16), vscr), a1), vscr);
            return v_flush(v_fma(d, v_flush(v_set1(curve_part(c, i, x)), vscr), a1), vscr);
        }
    }
    Out o; curve_call(ctx, c.obj, COLOUR, age, o);
    return o.v;
}

/* ======================================================================
 * func_01458358 and func_014553A8(emitter, vertices, a matrix, the axes, first, last, 1 = in the order of the sorted list)
 * ==================================================================== */
enum { MOST = 4096, VERTS = 0xB0 };                    /* four vertices of 0x2C bytes a particle */
struct Job {
    uint32_t self, dst, n, first, list;                /* list: 0, or behind the last pair { particle, depth }, read backwards */
    uint32_t lo, top;                                  /* the lowest particle number, and one more than the highest */
    uint32_t pos, birth, start, wide, high, angle, sign;
    uint32_t own;                                      /* 0, or where the matrix is that the places go through */
    float row0[4], row1[4];                            /* the two axes a particle lies in */
};
struct Work {                                          /* one per thread */
    uint32_t undo[MOST];                               /* the angles as they were, in order */
    uint8_t before[MOST * VERTS], native[MOST * VERTS];                /* compare mode */
    uint32_t angles[2][0x10000];
};
enum { ANGLES = 0x10000 };
FN_ANY uint32_t particle(const Job& j, uint32_t i) { return j.list ? rd(j.list - 8 * (i + 1)) : j.first + i; }

const uint32_t FX_TOC = DS.toc_fx, FN_ADDR = DS.fx_addr, FN_OWN = DS.fx_own;    /* the second of the game's three TOCs, in these functions' descriptors */
/* The numbers of the two functions lie at a fixed distance below the word r2 + 0x2434 points to; on Asia and Japan 1.00 0x2C nearer,
 * in the same order. */
constexpr uint32_t FX_NUMBERS = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN ? 0x2C : 0;
FN_ANY uint32_t pack_axis(float x, float y, float z)   /* x and y in 11 bits, z in 10 */
{
    return (uint32_t)to_i32(x * 1023.0f) + ((uint32_t)to_i32(y * 1023.0f) << 11) + ((uint32_t)to_i32(z * 511.0f) << 22);
}

/* reads and checks the whole job; false = the lifted code's */
bool job_read(Job& j, ppu_context* ctx, bool own)
{
    const uint32_t self = j.self = (uint32_t)ctx->gpr[3], ma = (uint32_t)ctx->gpr[5] & ~15u, mb = (uint32_t)ctx->gpr[6] & ~15u;
    const int32_t first = (int32_t)ctx->gpr[7], last = (int32_t)ctx->gpr[8];
    j.dst = (uint32_t)ctx->gpr[4]; j.first = (uint32_t)first; j.own = own ? ma : 0; j.list = 0; j.n = 0; j.lo = 0; j.top = 0;
    if (!in_memory(self, 0x140) || !in_memory(ma, 64) || !in_memory(mb, 64) || (self & 3) || (j.dst & 3)) return false;
    Range list = { 0, 0 };
    if ((uint32_t)ctx->gpr[9]) {
        const uint32_t m = rd(self + 0x20) + 0x50000u;
        if (!in_memory(m, 0x302C)) return false;
        const uint32_t begin = rd(m + 0x3024), end = rd(m + 0x3028);
        if (end < begin || (end - begin & 7) || (end - begin) / 8 > MOST) return false;
        j.n = (end - begin) / 8; j.list = end; j.lo = ~0u;
        if (j.n && !in_memory(begin, end - begin)) return false;
        for (uint32_t i = 0; i < j.n; i++) { const uint32_t p = rd(begin + 8 * i); if (p < j.lo) j.lo = p; if (p >= ANGLES) return false; if (p >= j.top) j.top = p + 1; }
        list = Range{ begin, end };
    } else if (first <= last) {
        if (first < 0 || last >= ANGLES || last - first >= MOST) return false;
        j.n = (uint32_t)(last - first) + 1; j.lo = (uint32_t)first; j.top = (uint32_t)last + 1;
    }
    if (!plain(self + 0x130, 4)) return false;
    if (!j.n) return true;
    j.pos = rd(self + 0xB0) & ~15u; j.birth = rd(self + 0xB4); j.start = rd(self + 0x104); j.wide = rd(self + 0x110); j.high = rd(self + 0x11C);
    j.angle = rd(self + 0x138); j.sign = rd(self + 0x13C);
    if (!plain(j.dst, (uint64_t)j.n * VERTS) || !plain(j.angle + 4 * j.lo, 4 * (j.top - j.lo))) return false;
    const Range wr[2] = { { j.dst, (uint64_t)j.dst + (uint64_t)j.n * VERTS }, { j.angle + 4 * j.lo, (uint64_t)j.angle + 4 * j.top } };
    if (!apart(wr[0], wr[1])) return false;
    const struct { uint32_t at, size; } in[] = { { j.pos, 16 }, { j.birth, 4 }, { j.start, 4 }, { j.wide, 4 }, { j.high, 4 }, { j.sign, 1 } };
    for (const auto& a : in) {
        const Range r = { a.at + a.size * j.lo, (uint64_t)a.at + a.size * j.top };
        if (!in_memory(a.at, (uint64_t)a.size * j.top) || !apart(wr[0], r) || !apart(wr[1], r)) return false;
    }
    const Range self_r = { self, (uint64_t)self + 0x140 }, own_r = { ma, (uint64_t)ma + 64 };      /* read anew for every particle */
    for (const Range& w : wr) if (!apart(w, self_r) || (own && !apart(w, own_r)) || (list.hi && !apart(w, list))) return false;

    const uint32_t rows = vm_read8(self + 0xDC) ? mb : ma;
    for (uint32_t i = 0; i < 4; i++) { j.row0[i] = rdf(rows + 4 * i); j.row1[i] = rdf(rows + 16 + 4 * i); }
    if (rows == mb && vm_read8(self + 0x34)) { j.row1[0] = 0.0f; j.row1[1] = 1.0f; j.row1[2] = 0.0f; }
    return true;
}

/* one vertex, 0x2C bytes: x y z, three packed axes, the colour, u, v, a number for all of them, the size */
FN_INL void vertex(uint8_t* to, fnv xyz, const uint32_t mid[4], uint32_t u, uint32_t v, const uint32_t tail[2])
{
    uint8_t head[16];
    vmxq_st(head, xyz);
    memcpy(to, head, 12); memcpy(to + 0xC, mid, 16); memcpy(to + 0x1C, &u, 4); memcpy(to + 0x20, &v, 4); memcpy(to + 0x24, tail, 8);
}
/* 1 = done; 0 = the lifted code has to do it, and nothing has changed but the vertices */
template <bool OWN> FN_FN int job_run(ppu_context* ctx, const Job& j, Work& w)
{
    const uint32_t self = j.self, k = rd((uint32_t)ctx->gpr[2] + 0x2434u) + FX_NUMBERS, vscr = ctx->vscr;
    const uint32_t now_w = rd(self + 0x70);
    if (!j.n) { vm_write32(self + 0x130, now_w); return 1; }
    const float now = ffrom(now_w), dt = now - rdf(self + 0x130), sw = rdf(self + 0x74), sh = rdf(self + 0x78);
    const float uw = rdf(self + 0xF0), vh = rdf(self + 0xF4);
    const uint32_t cols = rd(self + 0xF8), frames = rd(self + 0x100);
    const float half = rdf(rd(k - 0x7E10u)), young = rdf(rd(k - 0x7E04u));     /* 0.5; the age of what is not born yet */
    const float PI = rdf(k - 0x7DF0u), MINUS_PI = rdf(k - 0x7E00u), TAU = rdf(k - 0x7DF8u);
    const fnv COS = v_flush(rdv(rd(k - 0x7E0Cu)), vscr), SIN = v_flush(rdv(rd(k - 0x7E08u)), vscr), MZERO = v_setu(0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u);
    uint32_t alpha = rd(self + 0xD8);
    if (ffrom(alpha) < 0.0f) alpha = 0;
    uint32_t bad = wild(ffrom(alpha)), undo = 0;
    float base[4];
    for (uint32_t i = 0; i < 4; i++) base[i] = (float)vm_base[self + 0x7C + i] / 255.0f;
    const fnv vbase = v_flush(v_loadh(base), vscr);
    const float ax = j.row0[0], ay = j.row0[1], az = j.row0[2], bx = j.row1[0], by = j.row1[1], bz = j.row1[2];
    uint32_t ax0 = 0, ax1 = 0, ax2 = 0;
    if (rd(self + 0x28)) {
        ax0 = pack_axis(ax, ay, az); ax1 = pack_axis(bx, by, bz);
        ax2 = pack_axis(madd(by, az, -(bz * ay)), madd(bz, ax, -(az * bx)), madd(ay, bx, -(by * ax)));
    }
    Curve frame, width, height, colour, turn;
    curve_read(frame, rd(self + 0xEC), WHOLE);
    curve_read(width, rd(self + 0x10C), NUMBER);
    curve_read(height, rd(self + 0x118), NUMBER);
    curve_read(colour, rd(self + 0x108), COLOUR);
    curve_read(turn, rd(self + 0x124), NUMBER);

    fnv m[4];
    if (OWN) for (uint32_t i = 0; i < 4; i++) m[i] = v_flush(rdv(j.own + 16 * i), vscr);

    uint8_t* d = vm_base + j.dst;
    for (uint32_t i = 0; i < j.n && !bad; i++, d += VERTS) {
        const uint32_t p = particle(j, i), o = 4 * p;
        const float born = rdf(j.birth + o), age = now > born ? now - born : young;
        uint32_t f = curve_whole(ctx, frame, age) + rd(j.start + o);
        f -= (frames ? f / frames : 0) * frames;
        const uint32_t line = cols ? f / cols : 0, col = f - line * cols;
        const float v0 = vh * (float)line, u0 = uw * (float)col, v1 = vh + v0, u1 = uw + u0;
        const float W = sw * (rdf(j.wide + o) * curve_number(ctx, width, age));
        const float H = sh * (rdf(j.high + o) * curve_number(ctx, height, age));
        float c[4];
        v_storeh(c, v_flush(v_fma(v_flush(curve_colour(ctx, colour, age, vscr), vscr), vbase, MZERO), vscr));
        const uint32_t rgba = low_byte(c[0] * 255.0f) << 24 | low_byte(c[1] * 255.0f) << 16 | low_byte(c[2] * 255.0f) << 8 | low_byte(c[3] * 255.0f);
        const float size = (W + H) * half;

        const uint32_t was = rd(j.angle + o);
        w.undo[undo++] = was;
        float a = ffrom(was);
        if (dt != 0.0f) a = madd(vm_base[j.sign + p] ? -dt : dt, curve_number(ctx, turn, age), a);
        if (wild(a)) { bad = 1; break; }
        for (int loops = 0; a < MINUS_PI && !bad; a = a + TAU) bad = ++loops > 1000;
        for (int loops = 0; a > PI && !bad; a = a - TAU) bad = ++loops > 1000;
        a = a - (a == PI ? TAU : 0.0f);
        { const uint32_t be = __builtin_bswap32(bits(a)); memcpy(vm_base + j.angle + o, &be, 4); }

        /* sine and cosine: (1, a, a^2, a^3)^2 = the even powers up to 6, once as they are and once times a; an exponent
         * of 0 counts as 0 with VSCR[NJ] set, before and after every step */
        const float a2 = a * a;
        const float pw[4] = { 1.0f, a, a2, a * a2 };
        const fnv q = v_flush(v_loadh(pw), vscr), q2 = v_flush(v_fma(q, q, MZERO), vscr);
        float ct[4], st[4];
        v_storeh(ct, v_flush(v_fma(q2, COS, MZERO), vscr));
        v_storeh(st, v_flush(v_fma(v_flush(v_fma(q2, v_flush(v_set1(a), vscr), MZERO), vscr), SIN, MZERO), vscr));
        const float cs = (ct[0] + ct[2]) + (ct[1] + ct[3]), sn = (st[0] + st[2]) + (st[1] + st[3]);

        const double C = (double)cs * 0.5, S = (double)-sn * 0.5;
        const float x1 = (float)((double)W * ((double)(cs * -0.5f) + S)), y1 = (float)((double)H * ((double)(sn * -0.5f) + C));
        const float x2 = (float)((double)W * (S + (double)(cs * 0.5f))), y2 = (float)((double)H * (C + (double)(sn * 0.5f)));
        const float d1[4] = { madd(x1, ax, y1 * bx), madd(x1, ay, y1 * by), madd(x1, az, y1 * bz), 1.0f };
        const float d2[4] = { madd(x2, ax, y2 * bx), madd(x2, ay, y2 * by), madd(x2, az, y2 * bz), 1.0f };
        fnv at;
        if (OWN) {                                     /* (z * row 2 + x * row 0) + (w * row 3 + y * row 1) */
            const uint32_t q0 = j.pos + 16 * p;
            const fnv x = v_flush(v_set1(rdf(q0)), vscr), y = v_flush(v_set1(rdf(q0 + 4)), vscr), z = v_flush(v_set1(rdf(q0 + 8)), vscr), u = v_flush(v_set1(rdf(q0 + 12)), vscr);
            const fnv xz = v_flush(v_fma(z, m[2], v_flush(v_fma(x, m[0], MZERO), vscr)), vscr);
            const fnv yw = v_flush(v_fma(u, m[3], v_flush(v_fma(y, m[1], MZERO), vscr)), vscr);
            at = v_flush(v_add(xz, yw), vscr);
        } else at = v_flush(rdv(j.pos + 16 * p), vscr);
        const fnv e1 = v_flush(v_loadh(d1), vscr), e2 = v_flush(v_loadh(d2), vscr);
        const fnv c0 = v_flush(v_add(at, e1), vscr), c1 = v_flush(v_add(at, e2), vscr), c2 = v_flush(v_sub(at, e2), vscr), c3 = v_flush(v_sub(at, e1), vscr);
        bad |= v_wild3(c0) | v_wild3(c1) | v_wild3(c2) | v_wild3(c3) | wild(u0) | wild(u1) | wild(v0) | wild(v1) | wild(size);

        const uint32_t U0 = __builtin_bswap32(bits(u0)), U1 = __builtin_bswap32(bits(u1)), V0 = __builtin_bswap32(bits(v0)), V1 = __builtin_bswap32(bits(v1));
        const uint32_t tail[2] = { __builtin_bswap32(alpha), __builtin_bswap32(bits(size)) };
        const uint32_t mid[4] = { __builtin_bswap32(ax2), __builtin_bswap32(ax1), __builtin_bswap32(ax0), __builtin_bswap32(rgba) };
        vertex(d, c0, mid, U0, V0, tail); vertex(d + 0x2C, c1, mid, U1, V0, tail); vertex(d + 0x58, c2, mid, U0, V1, tail); vertex(d + 0x84, c3, mid, U1, V1, tail);
    }
    if (bad) {
        while (undo) { undo--; vm_write32(j.angle + 4 * particle(j, undo), w.undo[undo]); }
        return 0;
    }
    vm_write32(self + 0x130, now_w);
    return 1;
}

int job_run(ppu_context* ctx, const Job& j, Work& w) { return j.own ? job_run<true>(ctx, j, w) : job_run<false>(ctx, j, w); }

/* ---- the switch, the compare mode ---- */
std::atomic<int> g_mode{ -1 };                         /* -1 not read yet, 0 off, 1 on, 2 compare */
PPU_THREAD_LOCAL int t_lifted;                         /* compare: the lifted form is running on this thread */
std::atomic<uint64_t> g_calls{ 0 }, g_left{ 0 }, g_differ{ 0 }, g_particles{ 0 }, g_own{ 0 };
std::atomic<int> g_shown{ 0 };
std::atomic<unsigned long long> g_next_line{ 0 };

int mode_init()
{
    const char* e = getenv("DES_FX_NATIVE");
    int m = e ? atoi(e) : 0;
    if (m < 0 || m > 2) m = 0;
    if (m && !ppu_vmx_fma) {
        fprintf(stderr, "[fx] DES_FX_NATIVE ignored: PPU_VMX_FAST=0 or a CPU without FMA\n");
        m = 0;
    }
    if (g_mode.exchange(m) < 0 && m) fprintf(stderr, "[fx] DES_FX_NATIVE=%d%s\n", m, m == 2 ? " (compare, slow)" : "");
    return m;
}
void lines()
{
    const unsigned long long now = ps3_qpc_us();
    unsigned long long at = g_next_line.load();
    if (now < at || !g_next_line.compare_exchange_strong(at, now + 10000000ull) || !at) return;
    fprintf(stderr, "[fx] compare billboards: %llu calls, %llu particles (%llu with a matrix of their own), %llu left to the lifted code, %llu with differences\n",
            (unsigned long long)g_calls, (unsigned long long)g_particles, (unsigned long long)g_own, (unsigned long long)g_left, (unsigned long long)g_differ);
}
uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

void compare(ppu_context* ctx, const Job& j, Work& w)
{
    const uint32_t verts = j.n * VERTS, turns = 4 * (j.top - j.lo), turn_ea = j.angle + 4 * j.lo, time_ea = j.self + 0x130;
    const uint32_t time_was = vm_read32(time_ea);
    if (j.n) { memcpy(w.before, vm_base + j.dst, verts); memcpy(w.angles[0], vm_base + turn_ea, turns); }
    const ppu_context save = *ctx;
    const int did = job_run(ctx, j, w);
    const uint32_t time_native = vm_read32(time_ea);
    if (j.n) {
        memcpy(w.native, vm_base + j.dst, verts); memcpy(w.angles[1], vm_base + turn_ea, turns);
        memcpy(vm_base + j.dst, w.before, verts); memcpy(vm_base + turn_ea, w.angles[0], turns);
    }
    vm_write32(time_ea, time_was);
    *ctx = save;
    t_lifted = 1;
    ctx->ctr = j.own ? FN_OWN : FN_ADDR;
    ps3_indirect_call(ctx);
    drain(ctx);
    t_lifted = 0;
    g_calls++; g_particles += j.n; if (j.own) g_own += j.n;
    if (!did) { g_left++; return; }
    const char* what = nullptr; uint32_t at = 0, n = 0, l = 0;
    const auto look = [&](const char* name, const uint8_t* native, uint32_t ea, uint32_t size) {
        for (uint32_t i = 0; !what && i < size; i += 4) if (memcmp(native + i, vm_base + ea + i, 4)) { what = name; at = i; n = be32(native + i); l = vm_read32(ea + i); }
    };
    if (j.n) { look("vertices", w.native, j.dst, verts); look("angles", (const uint8_t*)w.angles[1], turn_ea, turns); }
    if (!what && time_native != vm_read32(time_ea)) { what = "time"; n = time_native; l = vm_read32(time_ea); }
    if (!what) return;
    g_differ++;
    if (g_shown.fetch_add(1) < 10)
        fprintf(stderr, "[fx] DIFFERENCE billboards%s, %s + 0x%X: native %08X, lifted %08X (emitter 0x%08X, %u particles)\n", j.own ? " with a matrix" : "", what, at, n, l, j.self, j.n);
}

int billboards(ppu_context* ctx, int m, bool own)
{
    if (__builtin_expect((uint32_t)ctx->gpr[2] != FX_TOC, 0)) {
        static std::atomic<int> said{ 0 };
        if (!said.exchange(1)) fprintf(stderr, "[fx] TOC 0x%08X is not the game's, the lifted code stays\n", (uint32_t)ctx->gpr[2]);
        return 0;
    }
    static PPU_THREAD_LOCAL Work* w;
    if (!w && !(w = (Work*)malloc(sizeof(Work)))) return 0;
    Job j;
    if (!job_read(j, ctx, own)) { if (m == 2) { g_calls++; g_left++; lines(); } return 0; }
    if (m == 2) { compare(ctx, j, *w); lines(); }
    else {
        uint64_t args[8];                              /* r3 to r10: a curve's own function may have used them */
        memcpy(args, &ctx->gpr[3], sizeof args);
        if (!job_run(ctx, j, *w)) { memcpy(&ctx->gpr[3], args, sizeof args); return 0; }
    }
    ctx->gpr[3] = 1;
    return 1;
}
}  /* namespace */

extern "C" int ds_fx_billboards(ppu_context* ctx)
{
    int m = g_mode.load(std::memory_order_relaxed);
    if (__builtin_expect(m == 0, 1)) return 0;
    if (m < 0) m = mode_init();
    return m && !t_lifted ? billboards(ctx, m, false) : 0;
}
extern "C" int ds_fx_billboards_own(ppu_context* ctx)
{
    static const bool on = [] { const char* e = getenv("DES_FX_OWN"); return !e || atoi(e); }();
    int m = g_mode.load(std::memory_order_relaxed);
    if (__builtin_expect(m == 0, 1)) return 0;
    if (m < 0) m = mode_init();
    return m && on && !t_lifted ? billboards(ctx, m, true) : 0;
}

#else   /* a build without the vector intrinsics */
extern "C" int ds_fx_billboards(ppu_context*) { return 0; }
extern "C" int ds_fx_billboards_own(ppu_context*) { return 0; }
#endif
