/* The command dispatcher's fast run (NOTES fix 381, DES_DISPQ_FAST) without the game: the lifted, patched image 1 with a
 * made-up queue. A producer writes random commands into a small ring (7 and 8 most of the time, commands with a payload,
 * a jump back to the start of the ring) and moves its position at random moments, never past the cursor that the
 * dispatcher has published; what the cursor has passed is overwritten with rubbish at once. Every other command and the
 * end mix the local store into a hash; the number of commands is fixed, so the hashes of DES_DISPQ_BATCH / _FAST = 0/0,
 * 1/0, 1/1 and 1/2 have to be the same. An empty queue with an unpublished cursor ends the test at once.
 * "loops" as the third argument: the two loops of fix 397 (the constants against their shadow, the 16 texture units) on made-up
 * blocks instead, with every register and the whole local store in the hash.
 * "drive" / "driveall": the queue once more, but every function is entered as in the game (the hook, the lifted functions it hands
 * back to, calls and returns), so DES_DISPQ_NATIVE=0 is the lifted chain alone; "driveall" has every register and the whole
 * local store in the hash at every other command (for the chain without DES_DISPQ_BATCH / _FAST).
 * IMG = the image's name. That of the 1.00 discs of Asia and Japan (IMAGE_OLD) has the same program at other addresses.
 * test_dispq_fast.py builds and runs it. usage: dispq_fast_check [commands] [seed] [loops | drive | driveall] */
#include <stdint.h>
#include "spu_recomp.c"
#include "tests/spu_ls_watch_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

volatile int g_spu_direct = 1;
uint8_t g_spu_stack_reset_hint[1024];
SPU_THREAD_LOCAL void (*g_spu_trampoline_fn)(spu_context*);
typedef void (*fn_t)(spu_context*);
#ifndef IMG
#define IMG spu_0001_at_0176C200
#endif
#define AT3(i, a) i##_spu_func_0000##a
#define AT2(i, a) AT3(i, a)
#define AT(a) AT2(IMG, a)
#ifdef IMAGE_OLD
enum { A_LOOP = 0x48BC, A_IDLE = 0x5288, A_CMD7 = 0x4A20, A_CMD8 = 0x4A88, A_CONST_LOOP = 0x9080, A_CONST_END = 0x91D0, TABLE = 0x480C,
       L_CUR = 0x13800, L_CTL = 0x13880, L_BUF = 0x13980, L_ENT = 0x13960, L_SLOTS = 0x13750, L_USED = 0x1376C, L_STATE = 0x13790, L_BITS = 0x13120,
       L_KEYS = 0x133C0, L_SHUF = 0x131C0, L_STEP = 0x13400 };
#define F_LOOP AT(48BC)
#define F_IDLE AT(5288)
#define F_CMD7 AT(4A20)
#define F_CMD8 AT(4A88)
#define F_CONST AT(9040)
#define F_CONST_LOOP AT(9080)
#define F_CONST_END AT(91D0)
#define F_UNITS AT(74A8)
#define F_UNITS_END1 AT(7300)
#define F_UNITS_END2 AT(7308)
#else
enum { A_LOOP = 0x4808, A_IDLE = 0x5120, A_CMD7 = 0x4958, A_CMD8 = 0x49C0, A_CONST_LOOP = 0x8E18, A_CONST_END = 0x8F60, TABLE = 0x475C,
       L_CUR = 0x13400, L_CTL = 0x13480, L_BUF = 0x13580, L_ENT = 0x13560, L_SLOTS = 0x13340, L_USED = 0x1335C, L_STATE = 0x13380, L_BITS = 0x12D60,
       L_KEYS = 0x13000, L_SHUF = 0x12E00, L_STEP = 0x13040 };
#define F_LOOP AT(4808)
#define F_IDLE AT(5120)
#define F_CMD7 AT(4958)
#define F_CMD8 AT(49C0)
#define F_CONST AT(8DE0)
#define F_CONST_LOOP AT(8E18)
#define F_CONST_END AT(8F60)
#define F_UNITS AT(72F0)
#define F_UNITS_END1 AT(7160)
#define F_UNITS_END2 AT(7168)
#endif
static void other(spu_context* c) { (void)c; }
fn_t spu_lifted_lookup(const spu_context* c, uint32_t a)
{ (void)c; return (a &= SPU_LS_MASK) == A_CMD7 ? F_CMD7 : a == A_CMD8 ? F_CMD8 : other; }
void spu_indirect_branch(spu_context* c) { (void)c; }
void spu_drain_call(spu_context* c, uint32_t ret)
{   /* a called function that left through a transfer: go on until it returns */
    while (g_spu_trampoline_fn) { fn_t f = g_spu_trampoline_fn; g_spu_trampoline_fn = 0; f(c); }
    if (c->pc != ret) { printf("DIFFERENCE: a call came back to %05X, not %05X\n", c->pc, ret); exit(3); }
}
#undef spu_wrch
#undef spu_rdch
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; }          /* the slow side of the channels: masks and the like */
u128 spu_rdch(spu_context* c, uint32_t ch) { (void)c; (void)ch; return spu_il(0); }
void spu_img_restore(spu_context* c, int32_t i) { c->image_id = i; }

enum { CTL = 0x51000, RING = 0x60000, RING_N = 0x2000, MEM = 0x80000, STATE = 0x20000, DIRTY = 0x23000 };
static uint8_t mem[MEM];
static uint64_t s_rng, s_rng2, s_hash = 0xCBF29CE484222325ull;
static uint32_t step(uint64_t* s, uint32_t n) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return (uint32_t)(*s >> 24) % n; }
static uint32_t rnd(uint32_t n) { return step(&s_rng, n); }           /* the commands: the same in every mode */
static uint32_t when(uint32_t n) { return step(&s_rng2, n); }         /* the moments: not the same */
static uint32_t rd(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wr(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void mix(const void* p, size_t n) { for (size_t i = 0; i < n; i++) s_hash = (s_hash ^ ((const uint8_t*)p)[i]) * 0x100000001B3ull; }
static long s_left, s_made, s_gets, s_puts, s_atomics;
static uint32_t s_prod = RING, s_seen = RING, s_waiting;              /* the producer's next free entry; the cursor last published */
static void fail(const char* w) { printf("DIFFERENCE: %s (producer %05X, published %05X)\n", w, s_prod, s_seen); exit(1); }

/* one command more if it fits (always one entry kept free); 0 = no room or no more to make */
static int produce(void)
{
    static uint32_t w[4]; static int have;                            /* decided once, whenever there is room */
    if (!have) {
        if (!s_left) return 0;
        const uint32_t k = rnd(16);
        w[0] = (rnd(256) << 8) | (k < 9 ? 7 : k < 14 ? 8 : k == 14 ? 19 : 2 + rnd(4)); w[1] = rnd(k < 9 ? 88 : 32); w[2] = (w[0] & 255) == 8 ? rnd(24) : rnd(1u << 30); w[3] = rnd(1u << 30);
        if ((w[0] & 255) == 19) w[1] = 16 * (1 + rnd(12));            /* a payload */
        have = 1;
    }
    const uint32_t need = 16 + ((w[0] & 255) == 19 ? w[1] : 0);
    if (s_prod + need + 16 > RING + RING_N) {                          /* back to the start */
        if (s_seen > s_prod || s_seen == RING) return 0;
        wr(mem + s_prod, 1); s_prod = RING; wr(mem + CTL + 0x80, s_prod); return 1;
    }
    if (s_seen > s_prod && s_seen <= s_prod + need) return 0;
    for (int i = 0; i < 4; i++) wr(mem + s_prod + 4 * i, w[i]);
    for (uint32_t i = 16; i < need; i += 4) wr(mem + s_prod + i, w[3] + i);
    s_prod += need; wr(mem + CTL + 0x80, s_prod);
    have = 0; s_left--; s_made++;
    return 1;
}
static void producer(uint32_t n) { while (n-- && produce()) { } }

void spu_wrch_mfc_getllar(spu_context* c)
{
    s_atomics++;
    if (!when(3)) producer(when(40));
    memcpy(c->ls + (c->mfc_lsa & 0x3FF80u), mem + (c->mfc_eal & ~127u), 128); c->atomic_stat = 4;
}
void spu_wrch_mfc_putllc(spu_context* c) { c->atomic_stat = 0; }
void spu_wrch_light(spu_context* c, uint32_t ch, u128 v) { (void)ch; (void)v; c->atomic_stat = 0; if (!when(8)) producer(when(9)); }
void spu_wrch_mfc_tagupd(spu_context* c, uint32_t v) { (void)c; (void)v; }
void spu_wrch_mfc_dma(spu_context* c, uint32_t cmd)
{
    const uint32_t ea = c->mfc_eal, n = c->mfc_size, ls = c->mfc_lsa & SPU_LS_MASK;
    if (ea + n > MEM) fail("a transfer outside");
    if (cmd == 64) { s_gets++; memcpy(c->ls + ls, mem + ea, n); return; }
    if (cmd != 32 || ea != CTL || n != 16 || ls != L_CUR) fail("a PUT that is not the cursor's");
    s_puts++;
    const uint32_t now = rd(c->ls + ls);
    for (uint32_t a = s_seen; a != now; ) { if (a >= RING + RING_N) a = RING; else { mem[a++] = 0xEE; } if (a == now) break; }   /* it is free now */
    if (now < s_seen && s_prod < now) fail("the cursor went back");
    memcpy(mem + ea, c->ls + ls, 16); s_seen = now;
    if (!when(4)) producer(when(20));
}
u128 spu_rdch_dispq_wait(spu_context* c)
{
    if (rd(c->ls + L_CUR) != s_seen) fail("the queue is empty and the cursor was never published");
    if (rd(c->ls + L_CUR) != s_prod) return spu_il(0);
    if (!s_left) { s_waiting = 1; g_spu_direct = 0; }                  /* the end: the loop leaves at its next gate */
    producer(1 + when(200));
    return spu_il(0);
}
static void state(spu_context* c)
{
    mix(c->ls + STATE, 0x4000); mix(c->ls + L_SLOTS, 0x4C); mix(c->ls + L_USED, 4); mix(c->ls + L_STATE, 0x80); mix(c->ls + L_ENT, 16);
    mix(&c->gpr[5], 16); mix(&c->gpr[1], 16); mix(&c->gpr[80], 16 * 48);
}
static double now_us(void) { struct timespec t; timespec_get(&t, TIME_UTC); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static void words(spu_context* c, uint32_t a, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) wr(c->ls + a + i, rnd(1u << 31) << 1 ^ rnd(1u << 16)); }
static int loops(spu_context* c, long cases)
{
    double t[2] = { 0, 0 }; long quads = 0, units = 0, odd = 0;
    g_spu_direct = 0;                                                  /* every branch comes back here */
    for (long k = 0; k < cases; k++) {
        for (int i = 0; i < 128; i++) for (int w = 0; w < 4; w++) c->gpr[i]._u32[w] = rnd(1u << 31);
        /* the constants: r60 + 3280 = behind the new block, r7 + 4944 = behind the shadow */
        const int strange = !rnd(16);
        uint32_t a = 0x20800 + 16 * rnd(256), b = 0x28800 + 16 * rnd(256);
        words(c, L_KEYS, 64);
        if (rnd(8)) for (int i = 0; i < 4; i++) { memset(c->ls + L_KEYS + 16 * i, 0, 16); c->ls[L_KEYS + 16 * i] = (uint8_t)(0x80 >> i); }
        if (!(k & 15)) words(c, 0x20000, 0x10000);
        if (strange) { odd++; const uint32_t w = rnd(5); if (w == 0) b = a + 16 * rnd(256); else if (w == 1) a += 4 * rnd(4); else if (w == 2) b = 16 * rnd(200); else if (w == 3) a = 0x40000 - 16 * rnd(200); else b += 1 + rnd(15); }
        else {
            memcpy(c->ls + b - 0x800, c->ls + a - 0x800, 0x1000);
            for (uint32_t i = rnd(4) ? rnd(40) : rnd(400); i; i--) { c->ls[b - 0x800 + rnd(0x1000)] ^= (uint8_t)rnd(256); quads++; }
        }
        c->gpr[60] = spu_ila(0); c->gpr[7] = spu_ila(0);
        for (int w = 0; w < 4; w++) { c->gpr[60]._u32[w] = a - 3280 + (w ? rnd(9) : 0); c->gpr[7]._u32[w] = b - 4944 + (w ? rnd(9) : 0); }
        c->gpr[3] = spu_ila(0x1F000);
        F_CONST(c);
        const double t0 = now_us();
        F_CONST_LOOP(c);
        while (g_spu_trampoline_fn != F_CONST_END && c->pc >= A_CONST_LOOP && c->pc < A_CONST_END) g_spu_trampoline_fn(c);   /* one round is more than one function */
        t[0] += now_us() - t0;
        if (g_spu_trampoline_fn != F_CONST_END) fail("the constants' loop went somewhere else");
        mix(c->gpr, sizeof c->gpr); for (uint32_t i = 0; i < 0x1000; i += 16) mix(c->ls + ((b - 0x800 + i) & 0x3FFF0), 16);
        /* the texture units, three times: at first all are new, then some, then hardly any */
        const uint32_t list = 0x1E000;
        words(c, L_SHUF, 0x180); words(c, L_STEP, 16); words(c, 0x14000, 0x4000);
        for (int pass = 0; pass < 3; pass++) {
            for (uint32_t n = pass == 1 ? rnd(12) : pass == 2 ? rnd(3) : 0; n; n--) { c->ls[(rnd(2) ? 0x14000 + 240 + rnd(16 * 32) : 0x14000 + 10672 + rnd(16 * 96))] ^= (uint8_t)rnd(256); units++; }
            for (int i = 0; i < 128; i++) for (int w = 0; w < 4; w++) c->gpr[i]._u32[w] = rnd(1u << 31);
            c->gpr[3] = c->gpr[29] = spu_ila(0x14000); c->gpr[5] = c->gpr[26] = spu_ila(0x1A000); c->gpr[27] = spu_ila(0x1D000 + 16 * rnd(4)); c->gpr[24] = spu_ila(0x1D800); c->gpr[34] = spu_il(0);
            c->gpr[28] = spu_il(rnd(2)); c->gpr[1] = spu_ila(0x3F000);
            wr(c->ls + c->gpr[27]._u32[0] + 8, list + 8 * rnd(8));
            void (*f)(spu_context*) = F_UNITS;
            const double t1 = now_us();
            for (int s = 0; s < 400; s++) {
                f(c); f = g_spu_trampoline_fn;
                if (f == F_UNITS_END1 || f == F_UNITS_END2 || f == spu_indirect_branch) break;
            }
            if (pass == 2) t[1] += now_us() - t1;
            if (f != F_UNITS_END1 && f != F_UNITS_END2 && f != spu_indirect_branch) fail("the texture units' loop went somewhere else");
            mix(c->gpr, sizeof c->gpr);
        }
        mix(c->ls + 0x1A000, 0x5000);
        if (!(k & 63)) mix(c->ls, SPU_LS_SIZE);
    }
    mix(c->ls, SPU_LS_SIZE);
    printf("hash %016llX, %ld cases (%ld strange, %ld changed quadwords, %ld changed units)\n", (unsigned long long)s_hash, cases, odd, quads, units);
    printf("  %.0f ns the constants, %.0f ns the units; compared %llu and %llu, passed over %llu and %llu, different %llu and %llu\n", t[0] * 1e3 / cases, t[1] * 1e3 / cases,
           s_dql_n[0], s_dql_n[1], s_dql_rounds[0], s_dql_rounds[1], s_dql_bad[0], s_dql_bad[1]);
    return s_dql_bad[0] || s_dql_bad[1] || (des_dql_mode() == 2 && (!s_dql_n[0] || !s_dql_rounds[1]));
}
int main(int argc, char** argv)
{
    const long total = argc > 1 ? atol(argv[1]) : 300000;
    s_left = total; s_rng = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], 0, 0) * 0x2545F4914F6CDD1Dull : 0);
    s_rng2 = s_rng * 31 + des_dqf_mode() * 7 + des_dispq_batch_mode() + 1;
    spu_context* c = (spu_context*)calloc(1, sizeof *c); c->ls = c->ls_store;
    memset(mem, 0xEE, sizeof mem);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) c->gpr[i]._u32[k] = 0x10000u * i + k;
    c->steps = 1; c->image_id = 1;
    const int drive = argc > 3 && !strncmp(argv[3], "drive", 5), all = drive && argv[3][5];
    if (argc > 3 && !drive) return loops(c, total);
    c->gpr[1] = spu_ila(0x3F000); c->gpr[5] = spu_il(0); c->gpr[82] = spu_ila(L_CTL); c->gpr[83] = spu_il(0x100);
    c->gpr[84] = spu_ila(TABLE); c->gpr[85] = spu_ila(L_BUF);
    for (int k = 0; k < 37; k++) wr(c->ls + TABLE + 4 * k, k == 6 ? A_CMD7 : k == 7 ? A_CMD8 : 0x5400);
    for (int q = 0; q < 16; q++) for (int i = 0; i < 16; i++) c->ls[L_BITS + 16 * q + i] = i == 0 ? 0 : (uint8_t)(1u << (q & 7)) | (uint8_t)i;
    wr(c->ls + L_CUR, RING); wr(c->ls + L_CUR + 4, 0x77); wr(c->ls + L_CUR + 8, 0); wr(c->ls + L_CUR + 12, CTL);
    memcpy(mem + CTL, c->ls + L_CUR, 16); wr(mem + CTL + 0x80, RING); wr(mem + CTL + 0x84, 0x77); wr(mem + CTL + 0x8C, CTL + 0x80);
    memcpy(c->ls + L_CTL, mem + CTL + 0x80, 128);
    wr(c->ls + L_STATE + 4, 100); wr(c->ls + L_STATE + 8, 3); wr(c->ls + L_STATE + 16, STATE - 10320); wr(c->ls + L_STATE + 32, DIRTY);
    long others = 0;
    const clock_t t0 = clock();
    c->pc = A_LOOP; c->gpr[81] = spu_il(0);
    while (!s_waiting) {
        g_spu_trampoline_fn = 0;
        if (drive) {                                                   /* the lifted functions, with the hook in them */
            fn_t f = F_LOOP;
            while (f != spu_indirect_branch) { g_spu_trampoline_fn = 0; f(c); f = g_spu_trampoline_fn; if (!f) fail("a function without an end"); if (c->status) fail("halted");
                if (f == spu_indirect_branch && c->pc == A_CMD7) f = F_CMD7; if (f == spu_indirect_branch && c->pc == A_CMD8) f = F_CMD8;
                if (s_waiting) break; }
            if (s_waiting) break;
        } else if (!des_dispq_native(c, 1)) fail("the native pop did not run");
        if (c->status) fail("halted");
        if (g_spu_trampoline_fn != spu_indirect_branch) {              /* the burst limit, or too many looks at an empty queue */
            c->gpr[81] = spu_andi(c->gpr[83], 255);
            if (c->pc == A_IDLE) { spu_rdch_dispq_wait(c); }
            continue;
        }
        if (c->pc != 0x5400) { printf("pc %05X, entry %08X %08X %08X %08X\n", c->pc, rd(c->ls + L_ENT), rd(c->ls + L_ENT + 4), rd(c->ls + L_ENT + 8), rd(c->ls + L_ENT + 12)); fail("a jump to nowhere"); }
        const uint32_t w = rd(c->ls + L_ENT), op = w & 255, at = rd(c->ls + L_CUR);
        others++; state(c); if (all) { mix(c->gpr, sizeof c->gpr); if (!(others & 63)) mix(c->ls, SPU_LS_SIZE); }
        if (op == 1) { wr(c->ls + L_CUR, RING); des_dqf_publish(c); }
        else if (op == 19) {                                           /* reads its payload, moves the cursor over it */
            const uint32_t n = rd(c->ls + L_ENT + 4);
            for (uint32_t i = 0; i < n; i += 4) if (rd(mem + at + i) != rd(c->ls + L_ENT + 12) + 16 + i) fail("a payload that is overwritten already");
            wr(c->ls + L_CUR, at + n); des_dqf_publish(c);
        } else {                                                       /* anything a handler may change */
            const uint32_t v = rd(c->ls + L_ENT + 8);
            if (op == 2) wr(c->ls + L_STATE + 32, DIRTY + 16 * (v % 64));
            if (op == 3) wr(c->ls + L_STATE + 16, STATE - 10320 + 16 * (v % 32));
            if (op == 4) wr(c->ls + L_STATE + 8, v % 90);
            if (op == 5) c->gpr[80] = spu_ls_read128(c, DIRTY);
        }
        c->gpr[81] = spu_andi(c->gpr[83], 255); c->gpr[5] = spu_ls_read128(c, L_ENT); c->pc = A_LOOP;
    }
    const double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    state(c); mix(mem + CTL, 16);
    printf("hash %016llX, %ld commands, %ld others\n", (unsigned long long)s_hash, s_made, others);
    printf("  %.1f ns a command; %ld reservations, %ld GETs, %ld PUTs; fast runs %llu with %llu commands, compared %llu, different %llu\n", s * 1e9 / total, s_atomics, s_gets,
           s_puts, s_dqf_runs, s_dqf_cmds, s_dqf_chk, s_dqf_bad);
    return s_dqf_bad || s_made != total;
}
