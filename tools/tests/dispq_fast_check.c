/* The command dispatcher's fast run (NOTES fix 381, DES_DISPQ_FAST) without the game: the lifted, patched image 1 with a
 * made-up queue. A producer writes random commands into a small ring (7 and 8 most of the time, commands with a payload,
 * a jump back to the start of the ring) and moves its position at random moments, never past the cursor that the
 * dispatcher has published; what the cursor has passed is overwritten with rubbish at once. Every other command and the
 * end mix the local store into a hash; the number of commands is fixed, so the hashes of DES_DISPQ_BATCH / _FAST = 0/0,
 * 1/0, 1/1 and 1/2 have to be the same. An empty queue with an unpublished cursor ends the test at once.
 * test_dispq_fast.py builds and runs it. usage: dispq_fast_check [commands] [seed] */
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
static void other(spu_context* c) { (void)c; }
fn_t spu_lifted_lookup(const spu_context* c, uint32_t a)
{ (void)c; return (a &= SPU_LS_MASK) == 0x4958u ? spu_0001_at_0176C200_spu_func_00004958 : a == 0x49C0u ? spu_0001_at_0176C200_spu_func_000049C0 : other; }
void spu_indirect_branch(spu_context* c) { (void)c; }
void spu_drain_call(spu_context* c, uint32_t ret) { (void)c; (void)ret; exit(3); }
#undef spu_wrch
#undef spu_rdch
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; }          /* the slow side of the channels: masks and the like */
u128 spu_rdch(spu_context* c, uint32_t ch) { (void)c; (void)ch; return spu_il(0); }
void spu_img_restore(spu_context* c, int32_t i) { c->image_id = i; }

enum { CTL = 0x51000, RING = 0x60000, RING_N = 0x2000, MEM = 0x80000, TABLE = 0x475C, STATE = 0x20000, DIRTY = 0x23000 };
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
    if (cmd != 32 || ea != CTL || n != 16 || ls != 0x13400) fail("a PUT that is not the cursor's");
    s_puts++;
    const uint32_t now = rd(c->ls + ls);
    for (uint32_t a = s_seen; a != now; ) { if (a >= RING + RING_N) a = RING; else { mem[a++] = 0xEE; } if (a == now) break; }   /* it is free now */
    if (now < s_seen && s_prod < now) fail("the cursor went back");
    memcpy(mem + ea, c->ls + ls, 16); s_seen = now;
    if (!when(4)) producer(when(20));
}
u128 spu_rdch_dispq_wait(spu_context* c)
{
    if (rd(c->ls + 0x13400) != s_seen) fail("the queue is empty and the cursor was never published");
    if (rd(c->ls + 0x13400) != s_prod) return spu_il(0);
    if (!s_left) { s_waiting = 1; g_spu_direct = 0; }                  /* the end: the loop leaves at its next gate */
    producer(1 + when(200));
    return spu_il(0);
}
static void state(spu_context* c)
{
    mix(c->ls + STATE, 0x4000); mix(c->ls + 0x13340, 0x4C); mix(c->ls + 0x1335C, 4); mix(c->ls + 0x13380, 0x80); mix(c->ls + 0x13560, 16);
    mix(&c->gpr[5], 16); mix(&c->gpr[1], 16); mix(&c->gpr[80], 16 * 48);
}
static double now_us(void) { struct timespec t; timespec_get(&t, TIME_UTC); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
int main(int argc, char** argv)
{
    const long total = argc > 1 ? atol(argv[1]) : 300000;
    s_left = total; s_rng = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], 0, 0) * 0x2545F4914F6CDD1Dull : 0);
    s_rng2 = s_rng * 31 + des_dqf_mode() * 7 + des_dispq_batch_mode() + 1;
    spu_context* c = (spu_context*)calloc(1, sizeof *c); c->ls = c->ls_store;
    memset(mem, 0xEE, sizeof mem);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) c->gpr[i]._u32[k] = 0x10000u * i + k;
    c->steps = 1; c->image_id = 1;
    c->gpr[1] = spu_ila(0x3F000); c->gpr[5] = spu_il(0); c->gpr[82] = spu_ila(0x13480); c->gpr[83] = spu_il(0x100);
    c->gpr[84] = spu_ila(TABLE); c->gpr[85] = spu_ila(0x13500);
    for (int k = 0; k < 37; k++) wr(c->ls + TABLE + 4 * k, k == 6 ? 0x4958 : k == 7 ? 0x49C0 : 0x5400);
    for (int q = 0; q < 16; q++) for (int i = 0; i < 16; i++) c->ls[0x12D60 + 16 * q + i] = i == 0 ? 0 : (uint8_t)(1u << (q & 7)) | (uint8_t)i;
    wr(c->ls + 0x13400, RING); wr(c->ls + 0x13404, 0x77); wr(c->ls + 0x13408, 0); wr(c->ls + 0x1340C, CTL);
    memcpy(mem + CTL, c->ls + 0x13400, 16); wr(mem + CTL + 0x80, RING); wr(mem + CTL + 0x84, 0x77); wr(mem + CTL + 0x8C, CTL + 0x80);
    memcpy(c->ls + 0x13480, mem + CTL + 0x80, 128);
    wr(c->ls + 0x13384, 100); wr(c->ls + 0x13388, 3); wr(c->ls + 0x13390, STATE - 10320); wr(c->ls + 0x133A0, DIRTY);
    long others = 0;
    const clock_t t0 = clock();
    c->pc = 0x4808; c->gpr[81] = spu_il(0);
    while (!s_waiting) {
        g_spu_trampoline_fn = 0;
        if (!des_dispq_native(c, 1)) fail("the native pop did not run");
        if (c->status) fail("halted");
        if (g_spu_trampoline_fn != spu_indirect_branch) {              /* the burst limit, or too many looks at an empty queue */
            c->gpr[81] = spu_andi(c->gpr[83], 255);
            if (c->pc == 0x5120) { spu_rdch_dispq_wait(c); }
            continue;
        }
        if (c->pc != 0x5400) { printf("pc %05X, entry %08X %08X %08X %08X\n", c->pc, rd(c->ls + 0x13560), rd(c->ls + 0x13564), rd(c->ls + 0x13568), rd(c->ls + 0x1356C)); fail("a jump to nowhere"); }
        const uint32_t w = rd(c->ls + 0x13560), op = w & 255, at = rd(c->ls + 0x13400);
        others++; state(c);
        if (op == 1) { wr(c->ls + 0x13400, RING); des_dqf_publish(c); }
        else if (op == 19) {                                           /* reads its payload, moves the cursor over it */
            const uint32_t n = rd(c->ls + 0x13564);
            for (uint32_t i = 0; i < n; i += 4) if (rd(mem + at + i) != rd(c->ls + 0x1356C) + 16 + i) fail("a payload that is overwritten already");
            wr(c->ls + 0x13400, at + n); des_dqf_publish(c);
        } else {                                                       /* anything a handler may change */
            const uint32_t v = rd(c->ls + 0x13568);
            if (op == 2) wr(c->ls + 0x133A0, DIRTY + 16 * (v % 64));
            if (op == 3) wr(c->ls + 0x13390, STATE - 10320 + 16 * (v % 32));
            if (op == 4) wr(c->ls + 0x13388, v % 90);
            if (op == 5) c->gpr[80] = spu_ls_read128(c, DIRTY);
        }
        c->gpr[81] = spu_andi(c->gpr[83], 255); c->gpr[5] = spu_ls_read128(c, 0x13560); c->pc = 0x4808;
    }
    const double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    state(c); mix(mem + CTL, 16);
    printf("hash %016llX, %ld commands, %ld others\n", (unsigned long long)s_hash, s_made, others);
    printf("  %.1f ns a command; %ld reservations, %ld GETs, %ld PUTs; fast runs %llu with %llu commands, compared %llu, different %llu\n", s * 1e9 / total, s_atomics, s_gets,
           s_puts, s_dqf_runs, s_dqf_cmds, s_dqf_chk, s_dqf_bad);
    return s_dqf_bad || s_made != total;
}
