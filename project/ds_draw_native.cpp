/* Demon's Souls: native forms of some functions of the drawing thread HighGraphics (docs/NOTES.md fix 372). Off
 * unless asked for. Each lifted function calls its native form at its top: if (ds_x(ctx)) return;
 *
 *   ds_palette_set    func_0006DF60 with 0006DC48, 000840C8, 00023958: the bone palette of one part of a model. Up to
 *                     28 bones: matrix * bone (or the bone as it is), compared with the shader's shadow copy, and the
 *                     changed ones copied to the vertex constants, three dirty bits each.
 *   ds_model_bones    func_000EF3A8: once per draw entity whose pose came in: every bone times its inverse bind matrix.
 *   ds_const_upload   func_00CFEC70: before every draw: the dirty vertex constants, booleans and pixel constants as
 *                     commands 0x13, 0x14 and 0x15 in the ring the renderer thread reads.
 *
 *   ds_box_visible    func_00A43718: a box against the six planes of the view: 0 outside, 1 cut, 2 inside (fix 380).
 *   ds_draw_sin, ds_draw_cos   func_0094FB58, func_0094FCA8: the game's sine and cosine of one float (fix 380).
 *   ds_draw_copy      func_01666594: the game's memcpy, 48 bytes and more (fix 396; every thread, any of the game's TOCs).
 *
 *  - DES_DRAW_NATIVE=0 off (default), 1 on, 2 compare: the native form runs, its result is kept and the memory put
 *    back, the lifted function runs, the two are compared byte for byte and the lifted result stays. Every 10 s one
 *    line per function with the counts, and the first 10 differences in full.
 *  - DES_DRAW_NATIVE_PARTS=<sum of 1 palette, 2 bones, 4 constants, 8 box, 16 sine, 32 copy>, default 63.
 *
 * The arithmetic is that of vmx_vmaddfp / vmx_vaddfp / vmx_vcmpeqfp in runtime/ppu/ppu_vmx.h, bit for bit: one rounding,
 * the VSCR[NJ] flush of denormals, NaN results 0x7FC00000. The compare with the shadow is by value, as the game's:
 * -0 equals +0 and is not written again, a NaN never equals and always is.
 *
 * What the ring sees: the same commands at the same places with the same skips at its end. Only the moment differs: the
 * producer position is stored once, at the end, behind one full fence (the lifted form does both for every command), and
 * before any wait and at a wrap, so that the renderer never waits for something this thread holds back.
 *
 * The hooks are in every disc's patch, the addresses in ds_disc.h (NOTES fix 486); another TOC than the disc's leaves the lifted code alone. */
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
int ds_palette_set(ppu_context* ctx);
int ds_model_bones(ppu_context* ctx);
int ds_const_upload(ppu_context* ctx);
#ifdef __ANDROID__
void gcm_lf_queue(uint32_t ctl, uint32_t from);   /* GCM_LOST_FRAME (diagnostic), libs/video/cellGcmSys.c */
#endif
int ds_box_visible(ppu_context* ctx);
int ds_draw_sin(ppu_context* ctx);
int ds_draw_cos(ppu_context* ctx);
int ds_draw_copy(ppu_context* ctx);
}

#ifdef VMX_HAVE_FAST

namespace {

/* ---- four lanes, host order, element 0 in lane 0 ---- */
typedef float dnf4 __attribute__((vector_size(16)));
typedef int32_t dni4 __attribute__((vector_size(16)));
#if defined(__aarch64__)
#define DN_INL static inline __attribute__((always_inline))
#define DN_FN  static __attribute__((noinline))
typedef uint32x4_t dnv;
template<int K> DN_INL dnv dn_sp(dnv v) { return vdupq_laneq_u32(v, K); }
DN_INL dnv dn_fma(dnv x, dnv z, dnv y) { return vreinterpretq_u32_f32(vfmaq_f32(VMXQ_F(y), VMXQ_F(x), VMXQ_F(z))); }  /* x * z + y */
DN_INL dnv dn_fix(dnv r) { return vmxq_fix(VMXQ_F(r)); }
DN_INL dnv dn_add(dnv a, dnv b) { return VMXQ_U(vaddq_f32(VMXQ_F(a), vmxq_nanb(a, b))); }   /* the NaN rule: ppu_vmx.h */
DN_INL dnv dn_eq(dnv a, dnv b) { return vceqq_f32(VMXQ_F(a), VMXQ_F(b)); }
DN_INL dnv dn_and(dnv a, dnv b) { return vandq_u32(a, b); }
DN_INL bool dn_all(dnv m) { return vminvq_u32(m) != 0; }
DN_INL dnv dn_set1(uint32_t w) { return vdupq_n_u32(w); }
DN_INL bool dn_any(dni4 m) { uint32x4_t u; memcpy(&u, &m, 16); return vmaxvq_u32(u) != 0; }
#else
#define DN_INL static inline __attribute__((always_inline, target("ssse3,sse4.1,fma")))
#define DN_FN  static __attribute__((noinline, target("ssse3,sse4.1,fma")))
typedef __m128 dnv;
template<int K> DN_INL dnv dn_sp(dnv v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(K, K, K, K)); }
DN_INL dnv dn_fma(dnv x, dnv z, dnv y) { return _mm_fmadd_ps(x, z, y); }                                                   /* x * z + y */
DN_INL dnv dn_fix(dnv r) { return vmxq_fix(r); }
DN_INL dnv dn_add(dnv a, dnv b) { return vmxq_nan2(_mm_add_ps(a, b), a, b); }
DN_INL dnv dn_eq(dnv a, dnv b) { return _mm_cmpeq_ps(a, b); }
DN_INL dnv dn_and(dnv a, dnv b) { return _mm_and_ps(a, b); }
DN_INL bool dn_all(dnv m) { return _mm_movemask_ps(m) == 15; }
DN_INL dnv dn_set1(uint32_t w) { return _mm_castsi128_ps(_mm_set1_epi32((int)w)); }
DN_INL bool dn_any(dni4 m) { return _mm_movemask_ps((__m128)m) != 0; }
#endif
template<bool NJ> DN_INL dnv dn_flush(dnv v) { return NJ ? vmxq_flush(v, VMX_NJ) : v; }

struct Mat { dnv r[3]; };

/* lvx / stvx take the address & ~15; the rows of a matrix are at +0, +0x10 and +0x20, so the base alone is rounded */
DN_INL Mat dn_ld3(const uint8_t* vb, uint32_t ea) {
    const uint8_t* p = vb + (ea & ~15u);
    return Mat{ { vmxq_ld(p), vmxq_ld(p + 16), vmxq_ld(p + 32) } };
}
DN_INL void dn_st3(uint8_t* vb, uint32_t ea, const Mat& m) {
    uint8_t* p = vb + (ea & ~15u);
    vmxq_st(p, m.r[0]); vmxq_st(p + 16, m.r[1]); vmxq_st(p + 32, m.r[2]);
}
/* One row of m * b: k * b[3] + (m2 * b[2] + (m1 * b[1] + (m0 * b[0] + -0))), one rounding each, as the four vmaddfp do.
 * m and k are flushed already. A NaN stays a NaN through the rest of the chain, so its bits are fixed once at the end. */
template<bool NJ> DN_INL dnv dn_row(const Mat& m, dnv k, dnv b) {
    b = dn_flush<NJ>(b);
    dnv a = dn_flush<NJ>(dn_fma(m.r[0], dn_sp<0>(b), dn_set1(0x80000000u)));
    a = dn_flush<NJ>(dn_fma(m.r[1], dn_sp<1>(b), a));
    a = dn_flush<NJ>(dn_fma(m.r[2], dn_sp<2>(b), a));
    return dn_flush<NJ>(dn_fix(dn_fma(k, dn_sp<3>(b), a)));
}
template<bool NJ> DN_INL Mat dn_mul(const Mat& m, dnv k, const Mat& b) {
    return Mat{ { dn_row<NJ>(m, k, b.r[0]), dn_row<NJ>(m, k, b.r[1]), dn_row<NJ>(m, k, b.r[2]) } };
}
template<bool NJ> DN_INL Mat dn_flush3(Mat m) { return Mat{ { dn_flush<NJ>(m.r[0]), dn_flush<NJ>(m.r[1]), dn_flush<NJ>(m.r[2]) } }; }

/* ---- switches ---- */
enum { PALETTE = 0, BONES = 1, CONSTS = 2, BOX = 3, SINE = 4, COPY = 5, PARTS = 6 };
const char* const PART_NAME[PARTS] = { "palette", "bones", "constants", "box", "sine", "copy" };
const uint32_t PART_FN[PARTS] = { DS.palette, DS.bones, DS.consts, DS.box, DS.sine, DS.copy };
const uint32_t GAME_TOC = DS.toc;                     /* the TOC all of them run with (their descriptors in the EBOOT) */

std::atomic<int> g_mode{ -1 };                        /* -1 not read yet, 0 off, 1 on, 2 compare */
int g_parts = 63;
PPU_THREAD_LOCAL int t_lifted;                        /* compare: the lifted form is running on this thread */

int mode_init()
{
    const char* e = getenv("DES_DRAW_NATIVE");
    int m = e ? atoi(e) : 0;
    if (m < 0 || m > 2) m = 0;
    if ((e = getenv("DES_DRAW_NATIVE_PARTS")) && *e) g_parts = atoi(e) & 63;
    if (m && !ppu_vmx_fma) {
        fprintf(stderr, "[draw] DES_DRAW_NATIVE ignored: PPU_VMX_FAST=0 or a CPU without FMA\n");
        m = 0;
    }
    if (g_mode.exchange(m) < 0 && m)
        fprintf(stderr, "[draw] DES_DRAW_NATIVE=%d%s:%s%s%s%s%s%s\n", m, m == 2 ? " (compare, slow)" : "",
                g_parts & 1 ? " palette" : "", g_parts & 2 ? " bones" : "", g_parts & 4 ? " constants" : "",
                g_parts & 8 ? " box" : "", g_parts & 16 ? " sine" : "", g_parts & 32 ? " copy" : "");
    return m;
}
/* 0 = the lifted code does it */
inline int mode_of(ppu_context* ctx, int part)
{
    int m = g_mode.load(std::memory_order_relaxed);
    if (__builtin_expect(m == 0, 1)) return 0;
    if (m < 0) m = mode_init();
    if (!m || t_lifted || !(g_parts >> part & 1)) return 0;
    if (__builtin_expect((uint32_t)ctx->gpr[2] != GAME_TOC, 0)) {
        static std::atomic<int> said{ 0 };
        if (!said.exchange(1)) fprintf(stderr, "[draw] %s: TOC 0x%08X is not the game's, the lifted code stays\n",
                                       PART_NAME[part], (uint32_t)ctx->gpr[2]);
        return 0;
    }
    return m;
}

void drain(ppu_context* ctx)
{
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
}

/* ---- compare mode: what a native form may write, as it was and as it left it ---- */
struct Journal {
    enum { MAX_E = 700, MAX_B = 0x10000 };
    struct Entry { uint32_t ea, n, at; const char* what; } e[MAX_E];
    int n;
    uint32_t bytes;
    bool full;
    uint8_t old_[MAX_B], new_[MAX_B];
};
void jr_begin(Journal& j) { j.n = 0; j.bytes = 0; j.full = false; }
void jr_add(Journal& j, uint32_t ea, uint32_t n, const char* what)       /* call it before the write */
{
    if (!n) return;
    if (j.n == Journal::MAX_E || j.bytes + n > Journal::MAX_B) { j.full = true; return; }
    memcpy(j.old_ + j.bytes, vm_base + ea, n);
    j.e[j.n++] = Journal::Entry{ ea, n, j.bytes, what };
    j.bytes += n;
}
void jr_restore(Journal& j)                                              /* last first: entries may overlap */
{
    for (int i = 0; i < j.n; i++) memcpy(j.new_ + j.e[i].at, vm_base + j.e[i].ea, j.e[i].n);
    for (int i = j.n; i-- > 0; ) memcpy(vm_base + j.e[i].ea, j.old_ + j.e[i].at, j.e[i].n);
}

struct Count { std::atomic<uint64_t> calls{ 0 }, differ{ 0 }, skipped{ 0 }, bytes{ 0 }; } g_count[PARTS];
std::atomic<int> g_shown{ 0 };
std::atomic<unsigned long long> g_next_line{ 0 };

uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

bool jr_compare(Journal& j, int part, ppu_context* ctx)
{
    int bad = 0;
    for (int i = 0; i < j.n; i++) {
        const Journal::Entry& e = j.e[i];
        const uint8_t* want = vm_base + e.ea; const uint8_t* got = j.new_ + e.at;
        if (!memcmp(want, got, e.n)) continue;
        if (!bad++ && g_shown.fetch_add(1) < 10) {
            uint32_t o = 0; while (want[o] == got[o]) o++;
            o &= ~3u; if (o + 4 > e.n) o = e.n - 4;
            fprintf(stderr, "[draw] DIFFERENCE %s, %s at 0x%08X + 0x%X: native %08X, lifted %08X, before %08X (r3 0x%08X)\n",
                    PART_NAME[part], e.what, e.ea, o, be32(got + o), be32(want + o), be32(j.old_ + e.at + o), (uint32_t)ctx->gpr[3]);
        }
    }
    return bad == 0;
}
void count(int part, bool same, uint32_t bytes)
{
    g_count[part].calls++; g_count[part].bytes += bytes;
    if (!same) g_count[part].differ++;
}
void lines()
{
    const unsigned long long now = ps3_qpc_us();
    unsigned long long at = g_next_line.load();
    if (now < at || !g_next_line.compare_exchange_strong(at, now + 10000000ull) || !at) return;
    for (int p = 0; p < PARTS; p++)
        if (g_parts >> p & 1)
            fprintf(stderr, "[draw] compare %s: %llu calls, %llu with differences, %llu not compared, %.1f MB\n", PART_NAME[p],
                    (unsigned long long)g_count[p].calls, (unsigned long long)g_count[p].differ,
                    (unsigned long long)g_count[p].skipped, (double)g_count[p].bytes / 1e6);
}
/* the lifted function with this very state; its hook finds t_lifted and stays out of the way */
void run_lifted(ppu_context* ctx, int part, uint32_t fn = 0)
{
    t_lifted = 1;
    ctx->ctr = fn ? fn : PART_FN[part];
    ps3_indirect_call(ctx);
    drain(ctx);
    t_lifted = 0;
}
Journal* journal()
{
    static PPU_THREAD_LOCAL Journal* t;                                  /* one per thread, only in compare mode */
    if (!t) t = (Journal*)malloc(sizeof(Journal));
    return t;
}

/* ======================================================================
 * func_0006DF60(self, bones, parts, part index, remap or 0, flag, matrix or 0)
 * ==================================================================== */
struct Palette {
    uint32_t bones, list;                 /* 48 bytes a bone; up to 28 s16 bone numbers, a negative one ends it */
    uint32_t remap, remap_n;              /* s16 table the numbers go through first, or 0 */
    uint32_t matrix, k;                   /* 3 rows to multiply with, or 0; the constant 0 0 0 1 */
    uint32_t add;                         /* 3 rows to add, or 0 */
    uint32_t shadow, consts;              /* the shader's copy; its constant block (+0 dirty words, +0x40 values), or 0 */
};
enum { FIRST_BONE_CONST = 8 };            /* bone i is constants 8 + 3 i .. 10 + 3 i */

Palette palette_args(ppu_context* ctx)
{
    const uint32_t r2 = (uint32_t)ctx->gpr[2], self = (uint32_t)ctx->gpr[3];
    Palette a;
    a.bones = vm_read32((uint32_t)ctx->gpr[4] + 0xC);
    a.list = vm_read32((uint32_t)ctx->gpr[5] + 0x8) + (uint32_t)ctx->gpr[6] * 0x6Cu + 0x34;
    a.remap = a.remap_n = 0;
    if (ctx->gpr[7]) { a.remap_n = vm_read32((uint32_t)ctx->gpr[7] + 4); a.remap = vm_read32((uint32_t)ctx->gpr[7] + 8); }
    a.matrix = (uint32_t)ctx->gpr[9];
    a.k = vm_read32(vm_read32(r2 + ds_r2<-0x7EE0>()) - 0x7F94);
    a.add = 0;
    if ((uint8_t)ctx->gpr[8] && vm_read8(vm_read32(vm_read32(vm_read32(r2 + ds_r2<-0x7F78>()) - 0x8000)) + 0x6F0))    /* func_00023958 */
        a.add = vm_read32(self + 0x1C) + 0x1C0;
    const uint32_t c = vm_read32(self + 0x2C), b = c ? vm_read32(c + 0x10) : 0;
    a.shadow = c + 0x60;
    a.consts = b ? b + 0x10 : 0;
    return a;
}

template<bool NJ> DN_FN void palette_run(const Palette& a, bool remapped)
{
    uint8_t* const vb = vm_base;
    Mat m = {}, add = {};
    dnv k = dn_set1(0);
    if (a.matrix) { m = dn_flush3<NJ>(dn_ld3(vb, a.matrix)); k = dn_flush<NJ>(vmxq_ld(vb + (a.k & ~15u))); }
    if (a.add) add = dn_flush3<NJ>(dn_ld3(vb, a.add));
    uint32_t dirty[3] = { 0, 0, 0 };
    for (uint32_t i = 0; i < 28; i++) {
        int32_t n = (int16_t)vm_read16(a.list + 2 * i);
        if (n < 0) break;
        if (remapped) {
            if (n >= (int32_t)a.remap_n) break;
            n = (int16_t)vm_read16(a.remap + 2 * (uint32_t)n);
            if (n < 0) break;
        }
        Mat v = dn_ld3(vb, a.bones + (uint32_t)n * 48);
        if (a.matrix) v = dn_mul<NJ>(m, k, v);
        if (a.add) for (int r = 0; r < 3; r++) v.r[r] = dn_flush<NJ>(dn_add(dn_flush<NJ>(v.r[r]), add.r[r]));
        const uint32_t sh = a.shadow + i * 48;
        const Mat s = dn_ld3(vb, sh);
        if (dn_all(dn_and(dn_and(dn_eq(s.r[0], v.r[0]), dn_eq(s.r[1], v.r[1])), dn_eq(s.r[2], v.r[2])))) continue;
        dn_st3(vb, sh, v);
        if (!a.consts) continue;
        const uint32_t c = FIRST_BONE_CONST + 3 * i;
        dn_st3(vb, a.consts + 0x40 + 16 * c, v);
        for (uint32_t b = c; b < c + 3; b++) dirty[b >> 5] |= 0x80000000u >> (b & 31);
    }
    for (uint32_t w = 0; w < 3; w++)
        if (dirty[w]) vm_write32(a.consts + 4 * w, vm_read32(a.consts + 4 * w) | dirty[w]);
}
void palette_go(const Palette& a, bool remapped, uint32_t vscr)
{
    if (vscr & VMX_NJ) palette_run<true>(a, remapped); else palette_run<false>(a, remapped);
}

/* ======================================================================
 * func_000EF3A8(draw entity)
 * ==================================================================== */
/* The constant 0 0 0 1 behind the table of its source file: two words later on Asia and Japan 1.00, the one difference in meaning
 * between their func_000F27D0 / func_000F2A98 and the US one. */
constexpr uint32_t BONES_K = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN ? 0x7F98 : 0x7FA0;
template<bool NJ> DN_FN void bones_run(uint32_t n, uint32_t bones, uint32_t bind, uint32_t out, uint32_t k_ea)
{
    uint8_t* const vb = vm_base;
    const dnv k = dn_flush<NJ>(vmxq_ld(vb + (k_ea & ~15u)));
    for (uint32_t i = 0; i < n; i++)      /* a bone is stored before the next one is read, as in the lifted loop */
        dn_st3(vb, out + 48 * i, dn_mul<NJ>(dn_flush3<NJ>(dn_ld3(vb, bind + 48 * i)), k, dn_ld3(vb, bones + 48 * i)));
}

/* ======================================================================
 * func_00CFEC70(constant state): the ring to the renderer thread
 * ==================================================================== */
struct Ring {
    ppu_context* ctx;
    Journal* j;                           /* compare mode: no waiting, no publishing */
    uint32_t ctl;                         /* +0 consumer, +0x10 start, +0x14 end, +0x80 producer */
    uint32_t start, end, last_ea;         /* last_ea: the game's variable with the end of the last constant command */
    uint32_t p, c;                        /* our position; the consumer as last read (it only frees room) */
    uint32_t last;
    bool pending, last_set, stuck;
};
void ring_publish(Ring& r)
{
    if (r.last_set) { vm_write32(r.last_ea, r.last); r.last_set = false; }
    if (r.j || !r.pending) return;
    PPU_FENCE(seq_cst);
    vm_write32(r.ctl + 0x80, r.p);
    r.pending = false;
}
__attribute__((noinline, cold)) bool ring_wait(Ring& r)       /* the game's own usleep(30), then the consumer again */
{
    if (r.j) { r.stuck = true; return false; }
    ring_publish(r);
    ppu_context* ctx = r.ctx;
    const uint64_t r1 = ctx->gpr[1], r2 = ctx->gpr[2], lr = ctx->lr;     /* the rest: the callee keeps it, or nobody reads it */
    ctx->gpr[1] = r1 - 0x80;                                             /* a frame, so that it saves its LR in ours */
    vm_write64(ctx->gpr[1], r1);
    ctx->gpr[3] = 30;
    ctx->ctr = DS.usleep; ctx->lr = DS.usleep_lr;
    ps3_indirect_call(ctx);
    drain(ctx);
    ctx->gpr[1] = r1; ctx->gpr[2] = r2; ctx->lr = lr;
    r.c = vm_read32(r.ctl);
    return true;
}
__attribute__((noinline, cold)) bool ring_wrap(Ring& r)       /* a skip command, then go on at the start */
{
    r.c = vm_read32(r.ctl);
    while (r.p < r.c || r.start == r.c) if (!ring_wait(r)) return false;
    if (r.j) jr_add(*r.j, r.p, 4, "ring skip");
    vm_write32(r.p, 1);
    r.p = r.start; r.pending = true;
    ring_publish(r);
    return true;
}
/* The consumer position is read again only when the last one says there is no room: it only moves on, up to the producer,
 * so an old one can ask for a wait that is not needed but never allow a write that is not safe. */
inline bool ring_room(Ring& r, uint32_t size)
{
    if (__builtin_expect(r.end <= r.p + size, 0) && !ring_wrap(r)) return false;
    if (__builtin_expect(r.p < r.c && r.c <= r.p + size, 0)) {
        r.c = vm_read32(r.ctl);
        while (r.p < r.c && r.c <= r.p + size) if (!ring_wait(r)) return false;
    }
    return true;
}
/* n bytes (a multiple of 16) as the game's memcpy: plain, but not past the runtime's back on a line an SPU has reserved */
void ring_copy(uint32_t d, uint32_t s, uint32_t n)
{
    const ppu_mm mm = ppu_mm_take();
    while (n) {
        uint32_t k = 128 - (d & 127); if (k > n) k = n;
        bool plain = vm_mm_st_ok(&mm, d, k);
        if (!plain && vm_inline_st_ok && !(g_barrier_sync_watch | g_null_sweep_hi) && d - 0x10000u < 0xD0000000u) {
            const unsigned char* bits = g_spu_coh_bits;          /* the page has such a line; this one? */
            plain = bits && !((bits[d >> 10] >> ((d >> 7) & 7)) & 1u);
        }
        if (plain && k == 128) memcpy(vm_base + d, vm_base + s, 128);
        else if (plain) for (uint32_t i = 0; i < k; i += 16) memcpy(vm_base + d + i, vm_base + s + i, 16);
        else for (uint32_t i = 0; i < k; i += 8) vm_write64(d + i, vm_read64(s + i));
        d += k; s += k; n -= k;
    }
}
bool ring_consts(Ring& r, uint32_t op, uint32_t values, uint32_t first, uint32_t n)
{
    const uint32_t bytes = n * 16, size = bytes + 16;
    if (!ring_room(r, size)) return false;
    if (r.j) jr_add(*r.j, r.p, size, op == 0x13 ? "ring vertex constants" : "ring pixel constants");
    vm_write32(r.p, bytes << 8 | op);
    vm_write32(r.p + 4, first);
    ring_copy(r.p + 16, values + 16 * first, bytes);
    r.p += size; r.last = r.p; r.last_set = true; r.pending = true;
    return true;
}
/* 256 constants at P: 8 dirty words, 8 mask words at +0x20, the values at +0x40. Every run of dirty ones is a command. */
bool upload_block(Ring& r, uint32_t P, uint32_t op)
{
    uint32_t first = 0, n = 0;                                           /* the open run; it may go on in the next word */
    for (uint32_t w = 0; w < 8; w++) {
        const uint32_t d = vm_read32(P + 4 * w), m = vm_read32(P + 0x20 + 4 * w);
        uint32_t x = d & m;
        if (!x) {
            if (n) { if (!ring_consts(r, op, P + 0x40, first, n)) return false; n = 0; }
            continue;
        }
        vm_write32(P + 4 * w, d & ~m);
        for (uint32_t at = 0; at < 32; ) {
            uint32_t k;
            if (x >> 31) {
                k = ~x ? (uint32_t)__builtin_clz(~x) : 32;
                if (!n) first = w * 32 + at;
                n += k;
            } else {
                k = x ? (uint32_t)__builtin_clz(x) : 32;
                if (n) { if (!ring_consts(r, op, P + 0x40, first, n)) return false; n = 0; }
            }
            at += k;
            x = k < 32 ? x << k : 0;
        }
    }
    return !n || ring_consts(r, op, P + 0x40, first, n);
}
/* 32 booleans at B: +0 dirty, +4 mask, +8 the values. One command 0x14 with all 32 bits for every run of dirty ones. */
bool upload_bools(Ring& r, uint32_t B, uint32_t bits_ea)
{
    const uint32_t d = vm_read32(B), m = vm_read32(B + 4);
    uint32_t x = d & m;
    if (!x) return true;
    vm_write32(B, d & ~m);
    for (uint32_t at = 0; x; ) {
        uint32_t k = (uint32_t)__builtin_clz(x);
        at += k; x <<= k;
        k = ~x ? (uint32_t)__builtin_clz(~x) : 32;
        uint32_t bits = vm_read32(bits_ea);
        for (uint32_t i = at; i < at + k; i++) bits = (bits & ~(1u << i)) | (uint32_t)(vm_read32(B + 8 + 4 * i) != 0) << i;
        at += k; x = k < 32 ? x << k : 0;
        if (r.end == r.p && !ring_wrap(r)) return false;
        if (r.c == r.p + 16) {
            r.c = vm_read32(r.ctl);
            while (r.c == r.p + 16) if (!ring_wait(r)) return false;
        }
        if (r.j) jr_add(*r.j, r.p, 16, "ring booleans");
        vm_write32(r.p + 4, bits);
        vm_write32(r.p, 0x14);
        r.p += 16; r.pending = true;
        vm_write32(bits_ea, bits);
    }
    return true;
}
struct Upload { uint32_t obj, bits_ea; bool vertex, pixel; };
Upload upload_args(ppu_context* ctx, Ring& r, Journal* j)
{
    Upload u;
    u.obj = (uint32_t)ctx->gpr[3];
    u.bits_ea = vm_read32(vm_read32(u.obj) + 0x14) + 0xAC4;
    const uint32_t v = vm_read32(u.obj + 0x8), p = vm_read32(u.obj + 0xC), t = vm_read32((uint32_t)ctx->gpr[2] + ds_r2<-0x6600>());
    u.vertex = v && vm_read32(v + 0x10);
    u.pixel = p && vm_read32(p + 0x10);
    r.ctx = ctx; r.j = j;
    r.ctl = vm_read32(t - 0x7FD0); r.last_ea = vm_read32(t - 0x7FCC);
    r.start = vm_read32(r.ctl + 0x10); r.end = vm_read32(r.ctl + 0x14);
    r.p = vm_read32(r.ctl + 0x80); r.c = vm_read32(r.ctl);
    r.last = 0; r.pending = r.last_set = r.stuck = false;
    return u;
}
bool upload_run(const Upload& u, Ring& r)
{
    if (u.vertex) {
        if (!upload_block(r, u.obj + 0x10, 0x13)) return false;
        const uint32_t d = vm_read32(u.obj + 0x1050), m = vm_read32(u.obj + 0x1054);     /* integer constants: nobody sends them */
        if (d & m) vm_write32(u.obj + 0x1050, d & ~m);
        if (!upload_bools(r, u.obj + 0x1160, u.bits_ea)) return false;
    }
    if (u.pixel && !upload_block(r, u.obj + 0x11F0, 0x15)) return false;
    ring_publish(r);
    return true;
}

/* ======================================================================
 * func_00A43718(six planes, box) and the sine and cosine (fix 380). They read memory and return one value; what the
 * lifted code leaves below the stack pointer is nobody's. VSCR[NJ] set (the game never does) = the lifted code.
 * ==================================================================== */
/* Asia and Japan 1.00: the same steps on the same numbers, but the constants stand elsewhere in their tables: the box's one word
 * later, the sine's two, with half a turn in the place of the whole one (the US code has that number in its instructions). */
constexpr bool OLD_TABLES = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN;
constexpr uint32_t BOX_MASK = OLD_TABLES ? 0x7FEC : 0x7FF0, BOX_W = OLD_TABLES ? 0x7FE8 : 0x7FEC;
constexpr uint32_t SINE_HALF = 0x7FD4;                                /* only with OLD_TABLES */
constexpr uint32_t SINE_TURN = OLD_TABLES ? 0x7FCC : 0x7FD4, SINE_BACK = OLD_TABLES ? 0x7FC4 : 0x7FCC;
constexpr uint32_t SINE_SIN = OLD_TABLES ? 0x7FBC : 0x7FC4, SINE_COS = OLD_TABLES ? 0x7FB0 : 0x7FB8;
DN_INL dnf4 dn_f4(const uint8_t* vb, uint32_t ea) { const dnv v = vmxq_ld(vb + (ea & ~15u)); dnf4 f; memcpy(&f, &v, 16); return f; }

/* Planes at +0x00 .. +0x50 of planes; the box's low corner at +0, the high one at +0x10. For every plane the corner that
 * lies nearest along it (low where the plane's x, y, z is >= 0) and the one opposite; the constants give the corners their
 * w. 0 = a nearest corner has plane . corner > 0; else 1 = an opposite one has; else 2. The lifted code leaves at the first
 * plane that says 0; the answer is the same. Its sum (0 + 2) + (1 + 3) has the same value in each lane, NaN is not > 0. */
DN_FN uint32_t box_run(const uint8_t* vb, uint32_t planes, uint32_t box, uint32_t mask_ea, uint32_t w_ea)
{
    const dni4 m = (dni4)dn_f4(vb, mask_ea), one = (dni4)dn_f4(vb, w_ea);
    const dnf4 lo = (dnf4)((one & ~m) | ((dni4)dn_f4(vb, box) & m)), hi = (dnf4)((one & ~m) | ((dni4)dn_f4(vb, box + 0x10) & m));
#define DN_SP(v, k) __builtin_shufflevector(v, v, k, k, k, k)
    const dnf4 L[4] = { DN_SP(lo, 0), DN_SP(lo, 1), DN_SP(lo, 2), DN_SP(lo, 3) }, H[4] = { DN_SP(hi, 0), DN_SP(hi, 1), DN_SP(hi, 2), DN_SP(hi, 3) };
    const dni4 M[4] = { DN_SP(m, 0), DN_SP(m, 1), DN_SP(m, 2), DN_SP(m, 3) };
#undef DN_SP
    bool cut = false;
    for (uint32_t g = 0; g < 2; g++) {                                   /* planes 0 to 3, then 2 to 5 */
        const uint32_t at = planes + g * 0x20;
        const dnf4 a = dn_f4(vb, at), b = dn_f4(vb, at + 0x10), c = dn_f4(vb, at + 0x20), d = dn_f4(vb, at + 0x30);
        const dnf4 ab0 = __builtin_shufflevector(a, b, 0, 4, 1, 5), ab1 = __builtin_shufflevector(a, b, 2, 6, 3, 7);
        const dnf4 cd0 = __builtin_shufflevector(c, d, 0, 4, 1, 5), cd1 = __builtin_shufflevector(c, d, 2, 6, 3, 7);
        const dnf4 P[4] = { __builtin_shufflevector(ab0, cd0, 0, 1, 4, 5), __builtin_shufflevector(ab0, cd0, 2, 3, 6, 7),
                            __builtin_shufflevector(ab1, cd1, 0, 1, 4, 5), __builtin_shufflevector(ab1, cd1, 2, 3, 6, 7) };
        dnf4 n[4], f[4];
        for (int i = 0; i < 4; i++) {
            const dni4 s = (dnf4)((dni4)P[i] & M[i]) >= dnf4{ 0, 0, 0, 0 };
            n[i] = P[i] * (dnf4)(((dni4)L[i] & s) | ((dni4)H[i] & ~s));
            f[i] = P[i] * (dnf4)(((dni4)H[i] & s) | ((dni4)L[i] & ~s));
        }
        if (dn_any((n[0] + n[2]) + (n[1] + n[3]) > dnf4{ 0, 0, 0, 0 })) return 0;
        cut |= dn_any((f[0] + f[2]) + (f[1] + f[3]) > dnf4{ 0, 0, 0, 0 });
    }
    return cut ? 1 : 2;
}
inline uint32_t box_args(ppu_context* ctx)
{
    const uint32_t k = vm_read32((uint32_t)ctx->gpr[2] + ds_r2<-0x6C38>());
    return box_run(vm_base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4], vm_read32(k - BOX_MASK), vm_read32(k - BOX_W));
}

DN_INL float dn_word(uint32_t ea) { const uint32_t w = vm_read32(ea); float f; memcpy(&f, &w, 4); return f; }
/* x minus the nearest whole number of turns (truncated after half a turn with x's sign); then twelve powers of it times
 * twelve constants, summed in the lifted code's order: (0 + 2) + (1 + 3) of each four, (first + second) + third. */
DN_FN bool sine_run(const uint8_t* vb, uint32_t k, float x, bool cosine, float* out)
{
    if (!(__builtin_fabsf(x) < 1e6f)) return false;                      /* also a NaN: the lifted code knows what to do */
    float half; { uint32_t b; memcpy(&b, &x, 4); b = (b & 0x80000000u) | (OLD_TABLES ? vm_read32(k - SINE_HALF) : 0x40490FDBu); memcpy(&half, &b, 4); }
    const float turns = (x + half) / dn_word(k - SINE_TURN);
    const float w = (float)fma((double)(float)(int32_t)turns, (double)dn_word(k - SINE_BACK), (double)x), w2 = w * w;
    dnf4 a = dnf4{ dn_word(k - 0x8000), w, w2, w * w2 };
    a = a * a;
    const uint32_t t = k - (cosine ? SINE_COS : SINE_SIN);             /* the addresses of the three groups of constants */
    const float step = cosine ? w2 : w;
    const dnf4 s = dnf4{ step, step, step, step };
    if (!cosine) a = a * s;
    dnf4 b = dnf4{ a[3], a[3], a[3], a[3] } * s;                         /* four powers on */
    const dnf4 a2 = a * b, a3 = a2 * b;
    const dnf4 p = a * dn_f4(vb, vm_read32(t)), q = a2 * dn_f4(vb, vm_read32(t + 4)), u = a3 * dn_f4(vb, vm_read32(t + 8));
    const float r = (((p[0] + p[2]) + (p[1] + p[3])) + ((q[0] + q[2]) + (q[1] + q[3]))) + ((u[0] + u[2]) + (u[1] + u[3]));
    if (r != r) return false;
    *out = r;
    return true;
}
/* the answer in f1 (as a double) or r3 */
int pure_compare(ppu_context* ctx, int part, uint32_t fn, uint64_t native, const char* what)
{
    ppu_context* in = (ppu_context*)malloc(sizeof(ppu_context));
    *in = *ctx;
    run_lifted(ctx, part, fn);
    uint64_t want = ctx->gpr[3];
    if (part == SINE) memcpy(&want, &ctx->fpr[1], 8);
    const bool same = want == native;
    if (!same && g_shown.fetch_add(1) < 10)
        fprintf(stderr, "[draw] DIFFERENCE %s: native %016llX, lifted %016llX (r3 0x%08X r4 0x%08X f1 %.9g)\n", what,
                (unsigned long long)native, (unsigned long long)want, (uint32_t)in->gpr[3], (uint32_t)in->gpr[4], in->fpr[1]);
    free(in);
    count(part, same, 8);
    lines();
    return 1;
}
inline int sine_entry(ppu_context* ctx, bool cosine)
{
    const int m = mode_of(ctx, SINE);
    if (!m || ctx->vscr & VMX_NJ) return 0;
    if (OLD_TABLES && (double)(float)ctx->fpr[1] != ctx->fpr[1]) return 0;   /* their code does not round f1 to a float first; a caller's always is one */
    float r;
    if (!sine_run(vm_base, vm_read32((uint32_t)ctx->gpr[2] + ds_r2<-0x6E38>()), (float)ctx->fpr[1], cosine, &r)) return 0;
    const double d = r;
    if (m == 1) { ctx->fpr[1] = d; return 1; }
    uint64_t b; memcpy(&b, &d, 8);
    return pure_compare(ctx, SINE, cosine ? DS.cosine : DS.sine, b, cosine ? "cosine" : "sine");
}

/* May [ea, ea+n) be written with plain host stores? As plain() in ds_break_native.cpp: the mapping, no memory diagnostic
 * armed, no line an SPU holds a reservation on. */
bool plain(uint32_t ea, uint64_t n)
{
    const uint32_t top = ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u ? ppu_vm_size : 0xE0000000u;
    if (ea < 0x10000u || ea + n > top || !vm_inline_ok || !vm_inline_st_ok || (g_barrier_sync_watch | g_null_sweep_hi)) return false;
    const uint32_t poll = ppu_hle_inject_base + 0x2008u;                 /* the gcm ref-poll word */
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

} /* namespace */

/* func_01666594(to, from, bytes): the game's memcpy, 8 bytes at a time with a checked store each. Areas that overlap are the
 * lifted code's: which way it goes depends on the two addresses. */
int ds_draw_copy(ppu_context* ctx)
{
    int m = g_mode.load(std::memory_order_relaxed);
    if (__builtin_expect(m == 0, 1)) return 0;
    if (m < 0) m = mode_init();
    if (!m || t_lifted || !(g_parts & 1 << COPY)) return 0;
    const uint64_t n = ctx->gpr[5];
    const uint32_t to = (uint32_t)ctx->gpr[3], from = (uint32_t)ctx->gpr[4];
    if (n < 48 || n > 0x4000000u) return 0;
    const uint32_t top = ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u ? ppu_vm_size : 0xE0000000u;
    if (from < 0x10000u || from + n > top || (to < from ? to + n > from : from + n > to) || !plain(to, n)) return 0;
    if (m == 1) { memcpy(vm_base + to, vm_base + from, (size_t)n); ctx->gpr[3] = to; return 1; }
    Journal* j = journal();
    if (!j) return 0;
    jr_begin(*j);
    jr_add(*j, to, (uint32_t)n, "bytes");
    if (j->full) { g_count[COPY].skipped++; return 0; }                  /* more than 64 KB */
    memcpy(vm_base + to, vm_base + from, (size_t)n);
    jr_restore(*j);
    run_lifted(ctx, COPY);
    if (memcmp(vm_base + to, j->new_, (size_t)n) && memcmp(vm_base + from, j->new_, (size_t)n)) g_count[COPY].skipped++;     /* another thread has written to the source meanwhile */
    else count(COPY, jr_compare(*j, COPY, ctx) && ctx->gpr[3] == to, (uint32_t)n);
    lines();
    return 1;
}

int ds_palette_set(ppu_context* ctx)
{
    const int m = mode_of(ctx, PALETTE);
    if (!m) return 0;
    const Palette a = palette_args(ctx);
    const bool remapped = ctx->gpr[7] != 0;
    if (m == 1) { palette_go(a, remapped, ctx->vscr); return 1; }
    Journal* j = journal();
    if (!j || a.shadow < 0x10000u) return 0;
    jr_begin(*j);
    jr_add(*j, a.shadow & ~15u, 28 * 48, "shadow");
    if (a.consts) { jr_add(*j, a.consts, 0x20, "dirty words"); jr_add(*j, (a.consts + 0x40) & ~15u, 256 * 16, "constants"); }
    palette_go(a, remapped, ctx->vscr);
    jr_restore(*j);
    const uint32_t r3 = (uint32_t)ctx->gpr[3];
    run_lifted(ctx, PALETTE);
    ctx->gpr[3] = r3;                                                    /* the function gives nothing back; for the message */
    count(PALETTE, jr_compare(*j, PALETTE, ctx), j->bytes);
    lines();
    return 1;
}

int ds_model_bones(ppu_context* ctx)
{
    const int m = mode_of(ctx, BONES);
    if (!m) return 0;
    const uint32_t obj = (uint32_t)ctx->gpr[3], r2 = (uint32_t)ctx->gpr[2];
    const uint64_t flags = vm_read64(obj + 0x90);
    if (!(flags >> 63)) return 1;                                        /* no new pose since the last time */
    const int32_t n = (int32_t)vm_read32(obj + 0x3C);
    const uint32_t bones = vm_read32(obj + 0x40), out = vm_read32(obj + 0x50), k = vm_read32(vm_read32(r2 + ds_r2<-0x7D58>()) - BONES_K);
    const uint32_t bind = n > 0 ? vm_read32(vm_read32(obj + 0x2C) + 0x90) : 0;
    Journal* j = 0;
    if (m == 2) {
        if (!(j = journal())) return 0;
        jr_begin(*j);
        jr_add(*j, obj + 0x48, 4, "state");
        jr_add(*j, obj + 0x90, 8, "flags");
        if (n > 0) {
            if ((uint32_t)n > 1200) { g_count[BONES].skipped++; return 0; }
            jr_add(*j, out & ~15u, (uint32_t)n * 48, "bones");
        }
    }
    vm_write32(obj + 0x48, 2);
    if (n > 0) {
        if (ctx->vscr & VMX_NJ) bones_run<true>((uint32_t)n, bones, bind, out, k);
        else bones_run<false>((uint32_t)n, bones, bind, out, k);
    }
    vm_write64(obj + 0x90, vm_read64(obj + 0x90) & ~(1ull << 63));
    if (m == 1) return 1;
    jr_restore(*j);
    run_lifted(ctx, BONES);
    ctx->gpr[3] = obj;
    count(BONES, jr_compare(*j, BONES, ctx), j->bytes);
    lines();
    return 1;
}

int ds_const_upload(ppu_context* ctx)
{
    const int m = mode_of(ctx, CONSTS);
    if (!m) return 0;
    Ring r;
    if (m == 1) {
        const Upload u = upload_args(ctx, r, 0);
#ifdef __ANDROID__
        gcm_lf_queue(r.ctl, 0);
#endif
        upload_run(u, r);
        return 1;
    }
    Journal* j = journal();
    if (!j) return 0;
    jr_begin(*j);
    const Upload u = upload_args(ctx, r, j);
    jr_add(*j, u.obj + 0x10, 0x40, "vertex dirty words");
    jr_add(*j, u.obj + 0x1050, 8, "integer dirty word");
    jr_add(*j, u.obj + 0x1160, 8, "boolean dirty word");
    jr_add(*j, u.obj + 0x11F0, 0x40, "pixel dirty words");
    jr_add(*j, u.bits_ea, 4, "boolean bits");
    jr_add(*j, r.last_ea, 4, "end of the last command");
    const bool done = upload_run(u, r) && !j->full;
    jr_restore(*j);
    run_lifted(ctx, CONSTS);
    ctx->gpr[3] = u.obj;
    if (!done) { g_count[CONSTS].skipped++; lines(); return 1; }         /* the ring had no room without waiting */
    bool same = jr_compare(*j, CONSTS, ctx);
    const uint32_t p = vm_read32(r.ctl + 0x80);
    if (p != r.p) {
        same = false;
        if (g_shown.fetch_add(1) < 10)
            fprintf(stderr, "[draw] DIFFERENCE constants, producer: native 0x%08X, lifted 0x%08X (r3 0x%08X)\n", r.p, p, u.obj);
    }
    count(CONSTS, same, j->bytes);
    lines();
    return 1;
}

int ds_box_visible(ppu_context* ctx)
{
    const int m = mode_of(ctx, BOX);
    if (!m || ctx->vscr & VMX_NJ) return 0;
    if (m == 1) { ctx->gpr[3] = box_args(ctx); return 1; }
    /* another thread may move the box between the two ways: such a call says nothing. The first ones are shown with their numbers */
    const uint32_t planes = (uint32_t)ctx->gpr[3] & ~15u, box = (uint32_t)ctx->gpr[4] & ~15u;
    uint8_t before[0x80], after[0x80];
    const auto take = [&](uint8_t* to) { memcpy(to, vm_base + planes, 0x60); memcpy(to + 0x60, vm_base + box, 0x20); };
    take(before);
    const uint32_t mine = box_args(ctx);
    ppu_context in = *ctx;
    run_lifted(ctx, BOX, 0);
    const uint32_t want = (uint32_t)ctx->gpr[3];
    take(after);
    if (mine != want && memcmp(before, after, sizeof before) != 0) {
        g_count[BOX].skipped++;
        return 1;
    }
    if (mine != want && g_shown.fetch_add(1) < 10) {
        fprintf(stderr, "[draw] DIFFERENCE box: native %u, lifted %u, again %u (r3 0x%08X r4 0x%08X)", mine, want, box_args(&in), (uint32_t)in.gpr[3], (uint32_t)in.gpr[4]);
        for (int i = 0; i < 32; i++) fprintf(stderr, " %02X%02X%02X%02X", before[i * 4], before[i * 4 + 1], before[i * 4 + 2], before[i * 4 + 3]);
        fprintf(stderr, "\n");
    }
    count(BOX, mine == want, 8);
    lines();
    return 1;
}
int ds_draw_sin(ppu_context* ctx) { return sine_entry(ctx, false); }
int ds_draw_cos(ppu_context* ctx) { return sine_entry(ctx, true); }

#else   /* neither x86-64 nor arm64: the lifted code */
int ds_palette_set(ppu_context*) { return 0; }
int ds_model_bones(ppu_context*) { return 0; }
int ds_const_upload(ppu_context*) { return 0; }
int ds_box_visible(ppu_context*) { return 0; }
int ds_draw_sin(ppu_context*) { return 0; }
int ds_draw_cos(ppu_context*) { return 0; }
int ds_draw_copy(ppu_context*) { return 0; }
#endif
