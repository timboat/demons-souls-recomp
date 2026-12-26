/* project/ds_fx_spu.cpp against the lifted SPU functions it stands in for (NOTES fix 377), without the game. It includes
 * one image's spu_recomp.c and gives the lifted and the native function the same made-up emitter: number of particles,
 * ages, sizes, colours, curves of every kind and length, extreme and special floats now and then (one emitter in four:
 * any bits, the smallest and the largest exponents, curve times that are equal, one bit apart or out of order), and one
 * emitter in three with up to some hundred particles, so that many groups of 32 follow each other. The whole local store
 * (without the function's dead stack), r3 and the registers a function must keep have to be the same afterwards.
 * test_fx_native.py builds and runs it. usage: fx_spu_check <the image's .elf> [seeds=2000] [time]; SEED0=<n>: other emitters
 * ENTRY = the function under test (test_fx_native.py reads it off the hook); without it the US disc's.
 * The .elf is the player's own (port/spu/images): the code needs its tables and constants. Exit code 1 = a difference. */
#include <stdint.h>
/* the hook at the top of the lifted functions comes here first, so that the lifted side is the lifted code */
#define ds_fx_spu_cluster test_hook_cluster
#define ds_fx_spu_move test_hook_move
#include "spu_recomp.c"
#undef ds_fx_spu_cluster
#undef ds_fx_spu_move
#include "tests/spu_ls_watch_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

volatile int g_spu_direct = 1;
uint8_t g_spu_stack_reset_hint[1024];
SPU_THREAD_LOCAL void (*g_spu_trampoline_fn)(spu_context*);
#ifdef SPU_X86_RZ
int g_spu_float_rz_on = 1, g_spu_float_rz_force = 1;
static void mode(void) { _mm_setcsr(SPU_MXCSR_RZFZ); }
#else
static void mode(void) { }
#endif

typedef void (*fn_t)(spu_context*);
static fn_t s_fn[SPU_LS_SIZE / 4];
fn_t spu_lifted_lookup(const spu_context* c, uint32_t a) { (void)c; return s_fn[(a & SPU_LS_MASK) >> 2]; }
static void never(const char* what, uint32_t pc) { fprintf(stderr, "fx_spu_check: %s at %05X\n", what, pc); exit(3); }
void spu_indirect_branch(spu_context* c)
{
    c->pc &= SPU_LS_MASK;
    fn_t f = s_fn[c->pc >> 2];
    if (!f) never("a jump to nowhere", c->pc);
    f(c);
}
void spu_drain_call(spu_context* c, uint32_t ret)
{
    for (;;) {
        while (g_spu_trampoline_fn) {
            fn_t f = g_spu_trampoline_fn; g_spu_trampoline_fn = 0;
            if (f == spu_indirect_branch && (c->pc & SPU_LS_MASK) == ret) return;
            c->steps++; f(c);
        }
        if ((c->pc & SPU_LS_MASK) == ret) return;
        g_spu_trampoline_fn = spu_indirect_branch;
    }
}
void spu_img_restore(spu_context* c, int32_t i) { c->image_id = i; }

#define BE32(p) ((uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | (uint32_t)(p)[2] << 8 | (p)[3])
static uint64_t s_rng;
static uint32_t rnd(uint32_t n) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 24) % n; }
static int s_grid;                             /* 1 = this emitter has quarters only: equal numbers, ages on a curve's time, zeros of both signs */
static float rf(float a, float b)
{
    const float f = a + (b - a) * (float)rnd(1 << 20) / (float)(1 << 20);
    if (!s_grid) return f;
    float q = (float)(int)(f * 4.0f) * 0.25f;
    if (q < a) q += 0.25f;
    return q == 0.0f && rnd(2) ? -0.0f : q;
}
static int s_odd;                              /* 1 = this emitter gets special values */
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static uint32_t fl(float a, float b)
{
    if (s_odd && !rnd(12)) {
        static const uint32_t sp[] = { 0, 0x80000000u, 1, 0x807FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FFFFFFFu, 0xFFC12345u, 0x4B000000u, 0xCB000001u };
        switch (rnd(8)) {
        case 0: case 1: return rnd(0xFFFFFFFFu);
        case 2: return rnd(2) << 31 | rnd(40) << 23 | rnd(1 << 23);
        case 3: return rnd(2) << 31 | (200 + rnd(56)) << 23 | rnd(1 << 23);
        }
        return sp[rnd(12)];
    }
    return bits(rf(a, b));
}
static uint8_t* L;                             /* the local store being filled */
static void w32(uint32_t a, uint32_t v) { a &= SPU_LS_MASK; L[a] = (uint8_t)(v >> 24); L[a + 1] = (uint8_t)(v >> 16); L[a + 2] = (uint8_t)(v >> 8); L[a + 3] = (uint8_t)v; }
static uint32_t s_top, s_data = 0x18000;       /* s_data: behind the image, from there on is made up */
static uint32_t room(uint32_t n, uint32_t align) { s_top = (s_top + align - 1) & ~(align - 1); const uint32_t a = s_top; s_top += n; return a; }

/* {kind, times, values, number}: kind 0 step, 1 linear, 2 step and 3 linear with the time taken modulo the last one.
 * wide: a value is a quadword (a colour); ints: whole numbers (the frame of a texture sheet). */
static uint32_t curve(int wide, int ints, float lo, float hi, uint32_t at)
{
    const uint32_t c = at ? at : room(16, 4), n = 1 + rnd(5), t = room(n * 4, 4), v = room(n * (wide ? 16 : 4), wide ? 16 : 4);
    float x = 0, end = 0;
    for (uint32_t i = 0; i < n; i++) {
        w32(t + 4 * i, bits(end = x));
        if (!s_odd || rnd(5)) x += rf(0.05f, 1.2f);
        else if (rnd(2)) { uint32_t u = bits(x) + rnd(3); memcpy(&x, &u, 4); }
        else x -= 0.3f;
        if (wide) for (int k = 0; k < 4; k++) w32(v + 16 * i + 4 * k, fl(lo, hi));
        else w32(v + 4 * i, ints ? rnd((uint32_t)hi) : fl(lo, hi));
    }
    const int modulo = n > 1 && (end >= 0.01f || end <= -0.01f);     /* the SPU stops on a modulo by 0 */
    w32(c, rnd(modulo ? 4 : 2));
    w32(c + 4, t); w32(c + 8, v); w32(c + 12, n);
    return c;
}
static uint32_t floats(uint32_t n, float lo, float hi) { const uint32_t a = room(n * 4, 4); for (uint32_t i = 0; i < n; i++) w32(a + 4 * i, fl(lo, hi)); return a; }

static uint8_t s_ls0[SPU_LS_SIZE];             /* the image as loaded */
static void base(spu_context* c, uint64_t seed, int plain_data)
{
    s_rng = seed * 0x9E3779B97F4A7C15ull + 88172645463325252ull;
    memset(c, 0, sizeof *c); c->ls = c->ls_store; memcpy(c->ls_store, s_ls0, SPU_LS_SIZE);
    c->status = SPU_STATUS_RUNNING; c->image_id = IMAGE; c->steps = 1;
    L = c->ls_store; s_top = s_data; s_grid = 0; s_odd = !plain_data && !rnd(4); s_grid = !plain_data && !s_odd && !rnd(3);
    for (int r = 2; r < 128; r++) for (int l = 0; l < 4; l++) c->gpr[r]._u32[l] = rnd(0xFFFFFFFFu);
}
static void reg(spu_context* c, int r, uint32_t v) { for (int l = 0; l < 4; l++) c->gpr[r]._u32[l] = l ? rnd(100000) : v; }
static void vec(uint32_t a, float lo, float hi) { for (int k = 0; k < 4; k++) w32(a + 4 * k, s_odd && rnd(8) ? bits(rf(lo, hi)) : fl(lo, hi)); }

#if IMAGE == 4 || IMAGE == 5
/* the entry of the loop's function: r3 emitter, r4 vertices, r5 and r6 two matrices, r7 first, r8 last, r9 sorted */
#ifndef ENTRY
#define ENTRY (IMAGE == 5 ? 0x8E48 : 0x7DF8)
#endif
static int make(spu_context* c, uint64_t seed, int plain_data)
{
    base(c, seed, plain_data);
    const uint32_t cap = 8 + rnd(plain_data ? 24 : rnd(3) ? 40 : 280), first = rnd(4), last = first + (plain_data || !rnd(3) ? cap - 5 : rnd(cap - 4));
    const uint32_t e = room(320, 16), v = room(cap * 0xE0 + 64, 16) + (plain_data ? 0 : 4 * rnd(4)), ma = room(64, 16), mb = room(64, 16);
    const int sorted = !plain_data && !rnd(5);
    for (int k = 0; k < 4; k++) { vec(ma + 16 * k, -1, 1); vec(mb + 16 * k, -1, 1); }
    for (uint32_t i = 0; i < 320; i += 4) w32(e + i, rnd(3) ? rnd(0xFFFFFFFFu) : 0);
    const float now = rf(3, 6);
    w32(e + 0x28, rnd(3)); w32(e + 0x34, rnd(2) << 24); w32(e + 0x70, bits(now)); w32(e + 0x74, fl(0.2f, 3)); w32(e + 0x78, fl(0.2f, 3));
    w32(e + 0x7C, rnd(0xFFFFFFFFu)); w32(e + 0xDC, rnd(2) << 24); w32(e + 0xD8, fl(-1, 2));
    const uint32_t pos = room(cap * 16, 16), birth = floats(cap, now - 3, plain_data ? now - 0.01f : now + 0.5f);
    for (uint32_t i = 0; i < cap; i++) vec(pos + 16 * i, -50, 50);
    w32(e + 0xB0, pos); w32(e + 0xB4, birth); w32(e + 0xB8, first); w32(e + 0xBC, last); w32(e + 0xC0, cap);
    /* sheet: curve, width, height, columns, -, frames, first frame of each particle */
    const uint32_t frames = 1 + rnd(16), cols = 1 + rnd(4), start = room(cap * 4, 4);
    for (uint32_t i = 0; i < cap; i++) w32(start + 4 * i, rnd(frames));
    w32(e + 0xEC, curve(0, 1, 0, (float)frames, 0)); w32(e + 0xF0, bits((s_grid && rnd(2) ? -1.0f : 1.0f) / (float)cols)); w32(e + 0xF4, bits(s_grid && rnd(2) ? -0.25f : 0.25f)); w32(e + 0xF8, cols);
    w32(e + 0xFC, frames); w32(e + 0x100, frames); w32(e + 0x104, start);
    w32(e + 0x108, curve(1, 0, 0, 1, 0));
    w32(e + 0x10C, curve(0, 0, 0.1f, 2, 0)); w32(e + 0x110, floats(cap, 0.5f, 1.5f));
    w32(e + 0x118, curve(0, 0, 0.1f, 2, 0)); w32(e + 0x11C, floats(cap, 0.5f, 1.5f));
    const int odd = s_odd; s_odd = 0;          /* a huge angle would be brought into -pi..pi for ever, on the PS3 too */
    w32(e + 0x124, curve(0, 0, -4, 4, 0)); w32(e + 0x130, bits(rnd(5) && !(s_grid && rnd(2)) ? now - 0.016f : now)); w32(e + 0x138, floats(cap, -3.2f, 3.2f));
    if (s_grid) for (uint32_t i = 0; i < cap; i++) {       /* on and beside the ends of the circle */
        static const uint32_t E[] = { 0x40490FDAu, 0x40490FDBu, 0x40490FD9u, 0xC0490FDAu, 0xC0490FDBu, 0xC0490FD9u, 0x40C90FDAu, 0xC0C90FDAu };
        if (rnd(2)) w32(BE32(L + e + 0x138) + 4 * i, E[rnd(8)]);
    }
    s_odd = odd;
    const uint32_t sign = room(cap, 1); for (uint32_t i = 0; i < cap; i++) L[sign + i] = (uint8_t)rnd(2);
    w32(e + 0x13C, sign);
    if (sorted) {                              /* pairs of particle and depth, their number at +0x960 */
        const uint32_t n = last - first + 1, list = room(0x970, 16);
        for (uint32_t i = 0; i < n; i++) { w32(list + 8 * i, first + rnd(n)); w32(list + 8 * i + 4, rnd(1000)); }
        w32(e + 0x20, list); w32(list + 0x960, n);
    }
    reg(c, 1, 0x3E000); for (int l = 1; l < 4; l++) c->gpr[1]._u32[l] = 0x4000;
    reg(c, 0, 0x3FFF0); reg(c, 3, e); reg(c, 4, v); reg(c, 5, ma); reg(c, 6, mb); reg(c, 7, first); reg(c, 8, last); reg(c, 9, 0);
    c->gpr[9]._u32[0] = (uint32_t)sorted;
    return (int)(last - first + 1);
}
#else
/* r3 emitter, r4 positions, r5 and r7 0, r6 their stride, r8 first, r9 end, r10 the time, r11 the step, r13 a matrix,
 * r14 and r15 the box (r15 the lower corner) */
#ifndef ENTRY
#define ENTRY 0x3328
#endif
static int make(spu_context* c, uint64_t seed, int plain_data)
{
    base(c, seed, plain_data);
    const uint32_t n = plain_data ? 40 : 1 + rnd(rnd(3) ? 60 : 500), first = plain_data ? 0 : rnd(n), e = room(320, 16), pos = room(n * 16, 16), vel = room(n * 16, 16);
    const uint32_t t = room(16, 16), m = room(64, 16), hi = room(16, 16), lo = room(16, 16);
    const float now = rf(3, 6);
    for (int k = 0; k < 4; k++) vec(m + 16 * k, -1, 1);
    for (uint32_t i = 0; i < 320; i += 4) w32(e + i, rnd(0xFFFFFFFFu));
    for (uint32_t i = 0; i < n; i++) { vec(pos + 16 * i, -50, 50); if (rnd(10)) vec(vel + 16 * i, -5, 5); else for (int k = 0; k < 4; k++) w32(vel + 16 * i + 4 * k, 0); }
    w32(e + 4, vel); w32(e + 12, rnd(8) || plain_data ? curve(0, 0, 0, 3, 0) : 0);
    w32(e + 0x10, curve(0, 0, -3, 3, 0)); vec(e + 0x20, -4, 4);
    if (s_grid && rnd(2)) {                    /* no push, speeds along one axis: a brake exactly as long as the speed */
        w32(e + 0x10, curve(0, 0, 0, 0, 0)); for (int k = 0; k < 4; k++) w32(e + 0x20 + 4 * k, 0);
        for (uint32_t i = 0; i < n; i++) { const uint32_t ax = rnd(3); for (uint32_t k = 0; k < 4; k++) w32(vel + 16 * i + 4 * k, k == ax ? bits(0.125f * (float)(1 + rnd(12)) * (rnd(2) ? 1.0f : -1.0f)) : 0); }
    } w32(e + 0x30, 0); w32(e + 0x40, floats(n, now - 3, plain_data ? now : now + 0.5f));
    w32(t, bits(now)); vec(hi, 0, 10); vec(lo, -10, 0);
    reg(c, 1, 0x3E000); for (int l = 1; l < 4; l++) c->gpr[1]._u32[l] = 0x4000;
    reg(c, 0, 0x3FFF0); reg(c, 3, e); reg(c, 4, pos); reg(c, 5, 0); reg(c, 6, 16); reg(c, 7, 0); reg(c, 8, first); reg(c, 9, n - 1); reg(c, 10, t);
    for (int l = 0; l < 4; l++) c->gpr[11]._u32[l] = bits(s_grid ? 0.5f : 0.0166f);
    reg(c, 13, m); reg(c, 14, hi); reg(c, 15, lo);
    return (int)(n - first);
}
#endif

unsigned long long ps3_qpc_us(void) { return 0; }
int ppu_vmx_fma = 1;
int ds_fx_spu_cluster(spu_context* ctx, void (*lifted)(spu_context*), int space);
int ds_fx_spu_move(spu_context* ctx, void (*lifted)(spu_context*));
static unsigned long s_native, s_left, s_hooks;
static int s_on, s_inside;                            /* 1: the native form may run; compare mode calls the lifted form from inside */
static int asked(spu_context* c, int cluster, void (*lifted)(spu_context*), int space)
{
    s_hooks++;
    if (!s_on) return 0;
    if (s_inside) return cluster ? ds_fx_spu_cluster(c, lifted, space) : ds_fx_spu_move(c, lifted);
    s_inside = 1;
    const int did = cluster ? ds_fx_spu_cluster(c, lifted, space) : ds_fx_spu_move(c, lifted);
    s_inside = 0;
    if (did) s_native++; else s_left++;
    return did;
}
int test_hook_cluster(spu_context* c, void (*lifted)(spu_context*), int space) { return asked(c, 1, lifted, space); }
int test_hook_move(spu_context* c, void (*lifted)(spu_context*)) { return asked(c, 0, lifted, 0); }
static double now_s(void) { struct timespec t; timespec_get(&t, TIME_UTC); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static void run(spu_context* c, int native)
{
    const unsigned long hooks = s_hooks;
    g_spu_trampoline_fn = 0;
    c->host_depth = 1; c->pc = ENTRY;
    s_on = native;
    s_fn[ENTRY >> 2](c);
    spu_drain_call(c, 0x3FFF0);
    if (c->pc != 0x3FFF0 || g_spu_trampoline_fn) never("a wrong return", c->pc);
    if (s_hooks == hooks) never("no hook in the lifted function", c->pc);
}
static int first_difference(const spu_context* a, const spu_context* b, uint64_t seed)
{
    for (int r = 0; r < 128; r = r == 1 ? (IMAGE > 3 ? 3 : 80) : r == 3 ? 80 : r + 1) if (memcmp(&a->gpr[r], &b->gpr[r], r == 3 ? 4 : 16)) {
        printf("seed %llu: r%d lifted %08X native %08X\n", (unsigned long long)seed, r, a->gpr[r]._u32[0], b->gpr[r]._u32[0]);
        return 1;
    }
    for (unsigned i = 0; i < SPU_LS_SIZE; i++) if (a->ls_store[i] != b->ls_store[i] && (i < 0x3E000 - 0x1000 || i >= 0x3E020)) {
        i &= ~3u;
        printf("seed %llu: local store %05X lifted %08X native %08X\n", (unsigned long long)seed, i, BE32(a->ls_store + i), BE32(b->ls_store + i));
        return 1;
    }
    if (a->pc != b->pc || a->host_depth != b->host_depth) { printf("seed %llu: another exit\n", (unsigned long long)seed); return 1; }
    return 0;
}

int main(int argc, char** argv)
{
    FILE* f = argc > 1 ? fopen(argv[1], "rb") : 0;
    if (!f) { fprintf(stderr, "usage: fx_spu_check <image.elf> [seeds] [time]\n"); return 2; }
    static uint8_t elf[1 << 18];
    const size_t len = fread(elf, 1, sizeof elf, f); fclose(f);
    if (len < 52 || memcmp(elf, "\177ELF", 4)) { fprintf(stderr, "not an ELF\n"); return 2; }
    for (int i = 0, n = elf[44] << 8 | elf[45]; i < n; i++) {
        const uint8_t* h = elf + BE32(elf + 28) + 32 * i;
        if (BE32(h) != 1) continue;
        const uint32_t at = BE32(h + 8) & SPU_LS_MASK, size = BE32(h + 16);
        memcpy(s_ls0 + at, elf + BE32(h + 4), size);
        if (at + size > s_data) s_data = (at + size + 0xFFF) & ~0xFFFu;
    }
    for (const spu_func_entry* e = spu_function_table; e->func; ++e) s_fn[e->addr >> 2] = e->func;
    mode();
    const int seeds = argc > 2 ? atoi(argv[2]) : 2000;
    const uint64_t seed0 = getenv("SEED0") ? strtoull(getenv("SEED0"), 0, 0) : 0;
    spu_context *a = (spu_context*)calloc(1, sizeof *a), *b = (spu_context*)calloc(1, sizeof *b);
    long parts = 0; int bad = 0; unsigned long plain_left = 0;
    for (int s = 0; s < seeds && bad < 5; s++) {
        parts += make(a, seed0 + (uint64_t)s + 1, 0);
        memcpy(b, a, sizeof *b); b->ls = b->ls_store;
        const unsigned long before = s_left;
        run(a, 0); run(b, 1);
        if (!s_odd) plain_left += s_left - before;
        bad += first_difference(a, b, seed0 + (uint64_t)s + 1);
    }
    /* ordinary emitters must not be left to the lifted code */
    if (plain_left || !s_native) bad++;
    printf("%s: image %d, %d emitters, %ld particles, %lu left to the lifted code (%lu without odd numbers in them), %d different\n", bad ? "FAILED" : "PASSED", IMAGE, seeds, parts, s_left, plain_left, bad);
    if (argc > 3) {
        double best[2] = { 0, 0 }; long n = 0;
        for (int s = 0; s < 40; s++) {
            double t[2] = { 1, 1 };
            spu_context* st = (spu_context*)calloc(1, sizeof *st);
            const int k = make(st, 1000 + (uint64_t)s, 1);
            for (int rep = 0; rep < 60; rep++) for (int w = 0; w < 2; w++) {
                memcpy(b, st, sizeof *b); b->ls = b->ls_store;
                const double t0 = now_s(); run(b, w); const double d = now_s() - t0;
                if (d < t[w]) t[w] = d;
            }
            best[0] += t[0]; best[1] += t[1]; n += k; free(st);
        }
        printf("time per particle: lifted %.1f ns, native %.1f ns (%.2f)\n", 1e9 * best[0] / n, 1e9 * best[1] / n, best[1] / best[0]);
    }
    return bad != 0;
}
