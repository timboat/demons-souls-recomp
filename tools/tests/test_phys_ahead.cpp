/* The unit test of the reading ahead in Havok's step (DES_PHYS_AHEAD in project/ds_phys_native.cpp, NOTES fix 477), run by
 * test_phys_ahead.py. Made-up islands only, no game runs. The program's own code with the hooks: func_011E3DE8 (the pairs of a task),
 * func_0122EFE8 (one pair) and func_01216780 (moves the bodies of an island). What they call for a pair is made up: it changes the
 * contact blocks and bodies in a way that depends on all it can see, so a different order or value gives another result.
 *   arguments: tasks, seed. The last line has the hash of the memory and of the order of the pairs, and how much of what a pair reads
 *   had been asked for before its turn.
 * The guest has 64 MB and behind it there is nothing: a wrong pointer that is followed ends the test. */
#include <set>
#include <vector>
static void note(const void* p);
#ifndef PLAIN
#define __builtin_prefetch(p) note(p)
#include "../../project/ds_phys_native.cpp"
#undef __builtin_prefetch
#else                                                            /* the lifted code without the hooks */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "ppu_recomp.h"
#endif
#ifdef _WIN32
#include <windows.h>
#undef near
#undef far
#else
#include <sys/mman.h>
#endif

extern "C" {
uint8_t* vm_base; int vm_inline_ok = 1, vm_inline_st_ok = 1; uint32_t ppu_vm_size = 0x04000000u, ppu_hle_inject_base = 0x03FF0000u;
uint32_t g_barrier_sync_watch, g_null_sweep_hi; const unsigned char* g_spu_coh_bits;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
int ppu_vmx_fma = 1;
#ifdef LIFT_OPT
uint8_t ppu_pgcls[1u << 20];
void ppu_drain_slow(void* c) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
#endif
void ds_toc_check(void*) {}
unsigned long long ps3_qpc_us(void) { return 0; }
void lv2_syscall(ppu_context*) {}
uint64_t ppu_timebase_now(void) { return 0; }
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
[[noreturn]] static void outside(uint64_t a) { fprintf(stderr, "access outside the made-up memory: %08llX\n", (unsigned long long)a); fflush(stderr); _Exit(3); }
uint8_t vm_read8(uint64_t a) { outside(a); }
uint16_t vm_read16(uint64_t a) { outside(a); }
uint32_t vm_read32(uint64_t a) { if ((uint32_t)a < ppu_vm_size - 4) { uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); } outside(a); }
uint64_t vm_read64(uint64_t a) { outside(a); }
void vm_write8(uint64_t a, uint8_t) { outside(a); }
void vm_write16(uint64_t a, uint16_t) { outside(a); }
void vm_write32(uint64_t a, uint32_t) { outside(a); }
void vm_write64(uint64_t a, uint64_t) { outside(a); }
}
static uint32_t r32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static void w32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static void w16(uint32_t a, uint16_t v) { vm_base[a] = (uint8_t)(v >> 8); vm_base[a + 1] = (uint8_t)v; }
static void wf(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); w32(a, v); }

static uint64_t g_seed;
static uint32_t rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return (uint32_t)(g_seed >> 16); }
static uint32_t rnd(uint32_t n) { return rnd() % n; }
static float rf() { return ((int)rnd(20001) - 10000) / 1000.f; }

static int g_mode;
static std::set<uint32_t> g_asked;                               /* lines of 64 bytes */
static unsigned long long g_notes;
static void note(const void* p)
{
    const uint64_t a = (uint64_t)((const uint8_t*)p - vm_base);
    if (a >= 0xD0000000ull) { fprintf(stderr, "asked for a line outside the guest\n"); _Exit(4); }
    g_notes++; g_asked.insert((uint32_t)a >> 6);
}
struct Cover { unsigned long long want, there; void of(uint32_t ea, uint32_t n) { for (uint32_t l = ea >> 6; l <= (ea + n - 1) >> 6; l++) { want++; there += g_asked.count(l); } } };
static Cover g_blocks, g_bodies, g_moved;

static const uint32_t MEM = 0x04000000u, TOC = 0x00100000u, R13 = 0x00120000u, STACK = 0x00200000u, THREAD = 0x00210000u, JOB = 0x00211000u, ISLAND = 0x00212000u,
    TABLE = 0x00213000u, DISP = 0x00220000u, RESULTS = 0x00230000u, RESULT = 0x00231000u, WORLD = 0x00240000u, CLOCK = 0x00250000u, AGENT = 0x00260000u, HEAP = 0x01000000u;
static uint32_t g_top;
static uint32_t take(uint32_t n) { const uint32_t a = g_top + 16 * rnd(200); g_top = a + ((n + 15) & ~15u); if (g_top > MEM - 0x10000) { fprintf(stderr, "made-up memory full\n"); _Exit(5); } return a; }

static uint64_t g_hash;
static void mix(uint64_t v) { g_hash = (g_hash ^ v) * 0x100000001B3ull; g_hash ^= g_hash >> 29; }
static int g_index, g_pairs;                                     /* the pair of the task, all pairs */

/* a pair: r3 what goes in, r4 the entry, r5 the list of its blocks, r7 the contact points' output */
static void process(ppu_context* c)
{
    const uint32_t e = (uint32_t)c->gpr[4], list = (uint32_t)c->gpr[5], out = (uint32_t)c->gpr[7];
    const uint32_t data = r32(list), n = r32(list + 4);
    if (g_index) {                                               /* the first of a task has nobody in front of it */
        g_blocks.of(data, 4);
        for (uint32_t i = 0; i < n && i < 2; i++) g_blocks.of(r32(data + 4 * i), 0x200);
        for (uint32_t k = 0x10; k <= 0x14; k += 4) { const uint32_t cd = r32(e + k); g_bodies.of(cd, 12); g_bodies.of(r32(cd), 0x20); g_bodies.of(r32(cd + 8), 0xB0); }
    }
    uint64_t h = e;
    for (uint32_t i = 0; i < n; i++) { const uint32_t b = r32(data + 4 * i); for (uint32_t o = 0; o < 0x200; o += 4) h = (h ^ r32(b + o)) * 0x100000001B3ull; }
    for (uint32_t i = 0; i < n; i++) w32(r32(data + 4 * i) + 4 * (uint32_t)(h % 128), (uint32_t)(h >> 20));
    w32(r32(r32(e + 0x10) + 8) + 0x9C, (uint32_t)h & 0x3FFFFFFF);
    mix(h);
    if (h % 3 == 0) { const uint32_t p = r32(out); w32(p, (uint32_t)h); w32(out, p + 0x30); }      /* a contact point: the manager is called */
}
static uint32_t g_calls[4];
extern "C" void ps3_indirect_call(ppu_context* c)
{
    const uint32_t f = (uint32_t)c->ctr;
    mix(f); mix((uint32_t)c->gpr[4]);
    if (f == 0x012230C0u) { g_calls[0]++; process(c); }
    else if (f == 0x0BAD0010u) { g_calls[1]++; mix(r32((uint32_t)c->gpr[5])); }                     /* another agent; its data are no pointers */
    else if (f == 0x0BAD0020u) g_calls[2]++;                                                        /* the contact manager, a pair with its own object */
    else { fprintf(stderr, "a call of %08X\n", f); _Exit(6); }
    for (int r = 3; r < 13; r++) c->gpr[r] = 0xBAD0000u + (uint32_t)r;
}
void func_0122EFE8(ppu_context*);
void func_011E3DE8(ppu_context*);
void func_01216780(ppu_context*);
void func_pair(ppu_context* c) { func_0122EFE8(c); g_index++; g_pairs++; }
static void keep_r2(ppu_context* c) { const uint32_t at = (uint32_t)c->gpr[1] + 0x28; w32(at, (uint32_t)(c->gpr[2] >> 32)); w32(at + 4, (uint32_t)c->gpr[2]); }   /* as the way into another module does */
static void fill(uint32_t a, uint32_t n) { for (uint32_t i = 0; i < n; i++) wf(a + 4 * i, (float)((int)(g_hash >> (i & 31)) & 0xFF) / 64.f - 2.f); }
void func_01180518(ppu_context* c) { keep_r2(c); fill((uint32_t)c->gpr[3], 16); }
void func_01180748(ppu_context* c) { keep_r2(c); fill((uint32_t)c->gpr[5], 16); }
void func_01180188(ppu_context* c) { keep_r2(c); c->gpr[3] = 3; }
void func_0117F6D8(ppu_context* c) { keep_r2(c); c->gpr[3] = 0x100; }
void func_011BE1C0(ppu_context* c) { mix(c->gpr[4]); }
void func_011C0A40(ppu_context* c) { mix(c->gpr[4]); }
void func_0121C940(ppu_context* c) { mix(c->gpr[5]); }
void func_0128FD68(ppu_context* c) { mix(c->gpr[5]); }
void func_016B8884(ppu_context* c) { keep_r2(c); c->gpr[3] = 0; }
void func_016B88A4(ppu_context* c) { keep_r2(c); c->gpr[3] = 0; }
void func_016BB244(ppu_context* c) { keep_r2(c); c->gpr[3] = 0; }
void func_016BB264(ppu_context* c) { keep_r2(c); c->gpr[3] = 0; }
void func_011E49E0(ppu_context*) { fprintf(stderr, "func_011E3DE8 ran past its end\n"); _Exit(7); }
void func_0117F768(ppu_context* c) { keep_r2(c); mix(r32((uint32_t)c->gpr[3])); fill((uint32_t)c->gpr[3], 4); }
void func_0117FCB8(ppu_context* c) { keep_r2(c); mix(r32((uint32_t)c->gpr[3])); fill((uint32_t)c->gpr[3], 4); }
void func_0117FFD8(ppu_context* c) { keep_r2(c); mix(r32((uint32_t)c->gpr[3])); fill((uint32_t)c->gpr[3], 4); }

static uint32_t body()
{
    const uint32_t b = take(0x1C0 + 0x20);
    for (uint32_t o = 0; o < 0x1E0; o += 4) wf(b + o, rf());
    const uint32_t shape = take(0x40);
    for (uint32_t o = 0; o < 0x40; o += 4) wf(shape + o, rf());
    w32(b + 0x10, shape); w32(b + 0x18, b + 0xE0);
    vm_base[b + 0xD8] = (uint8_t)(1 + rnd(5));                   /* the kind of motion: not a fixed one */
    w32(b + 0xD0 + 0xA8, 0); w32(b + 0xD0 + 0xAC, 0);
    return b;
}

static ppu_context context()
{
    ppu_context c; memset(&c, 0, sizeof c);
    for (int r = 0; r < 32; r++) c.gpr[r] = 0xA5000000u + (uint32_t)r;
    c.gpr[1] = STACK; c.gpr[2] = TOC; c.gpr[13] = R13; c.cr = 0x12345678u; c.lr = 0x01000000u;
    return c;
}

static void task()
{
    g_top = HEAP; g_asked.clear(); g_index = 0;
    std::vector<uint32_t> bodies;
    for (int i = 0, n = 2 + (int)rnd(30); i < n; i++) bodies.push_back(body());
    const uint32_t per = 0x200, last = 0x80 * (1 + rnd(4)), n = 1 + rnd(6), before = rnd(3), sectors = before + n + rnd(2);
    for (uint32_t s = 0; s < sectors; s++) {
        const uint32_t at = take(0x200 + 0x80) + 0x7F & ~0x7Fu;
        w32(TABLE + 4 * s, at);
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t e = at + 0x80 * k;
            for (uint32_t o = 0; o < 0x80; o += 4) w32(e + o, rnd(4) ? rnd() : rnd(MEM));   /* anything, also addresses that exist */
            const uint32_t what = rnd(10);
            vm_base[e] = what < 6 ? 4 : what < 8 ? 2 : what < 9 ? 6 : 0;
            vm_base[e + 1] = (uint8_t)(what < 6 ? rnd(3) : rnd(2) ? 0 : 3);                 /* agents 0 and 1 have blocks, 2 and 3 have not */
            vm_base[e + 2] = 0; vm_base[e + 0xC] = (uint8_t)rnd(3);
            const uint32_t a = bodies[rnd((uint32_t)bodies.size())], b = bodies[rnd((uint32_t)bodies.size())];
            w32(e + 0x10, a + 0x10); w32(e + 0x14, b + 0x10); w32(e + 8, AGENT); wf(e + 0x18, rnd(2) ? 0.5f : 1.5f); wf(e + 0x2C, rnd(4) ? -1000.f : 1000.f);
            if (!vm_base[e]) { w32(e + 8, rnd()); w32(e + 0x10, rnd()); w32(e + 0x14, rnd(2) ? rnd() : rnd(0x10000)); }   /* an empty place: the program passes it by, what it holds leads nowhere */
            if (vm_base[e] == 6) w32(e + 0x20, AGENT);
            else if (vm_base[e + 1] < 2) {
                const uint32_t list = e + (vm_base[e] == 4 ? 0x30u : 0x20u), blocks = 1 + rnd(3), data = take(4 * blocks);
                w32(list, data); w32(list + 4, blocks); w32(list + 8, blocks | 0x80000000u);
                for (uint32_t i = 0; i < blocks; i++) { const uint32_t x = take(0x200); w32(data + 4 * i, x); for (uint32_t o = 0; o < 0x200; o += 4) w32(x + o, rnd()); }
            }
        }
    }
    memset(vm_base + JOB, 0, 0x100); memset(vm_base + ISLAND, 0, 0x400); memset(vm_base + THREAD, 0, 0x400); memset(vm_base + STACK - 0x4000, 0, 0x4000);
    w16(JOB, 0xD); w32(JOB + 4, ISLAND); w32(JOB + 0xC, rnd(2) ? RESULTS : 0); w16(JOB + 0x10, 1); w16(JOB + 0x14, (uint16_t)n); w32(JOB + 0x60, before);
    w16(ISLAND + 0x54, (uint16_t)sectors); w16(ISLAND + 0x56, (uint16_t)last); w16(ISLAND + 0x58, (uint16_t)per); w32(ISLAND + 0x5C, TABLE); w32(ISLAND + 0x60, 0);
    w32(RESULTS + 0x10, RESULT); w32(RESULT + 0x10, 0x20);
    w32(THREAD, WORLD); w32(THREAD + 4, WORLD); w32(THREAD + 0x10, DISP);
    wf(THREAD + 0x10 + 0x90, 0.5f); wf(THREAD + 0x10 + 0xA0, 1.f); wf(THREAD + 0x10 + 0xB0, 0.0333f); wf(THREAD + 0x10 + 0x20, .1f); w32(THREAD + 0x10 + 0xD0, WORLD);
    ppu_context c = context();
    c.gpr[3] = THREAD; c.gpr[4] = WORLD; c.gpr[5] = JOB;
    func_011E3DE8(&c);
    for (int r = 14; r < 32; r++) if (c.gpr[r] != 0xA5000000u + (uint32_t)r) { fprintf(stderr, "r%d is not put back\n", r); _Exit(8); }
    mix(c.gpr[3]); mix(c.gpr[1]);

    /* the island's bodies move */
    const uint32_t list = take(4 * (uint32_t)bodies.size() + 16);
    for (size_t i = 0; i < bodies.size(); i++) w32(list + 4 * (uint32_t)i, bodies[i]);
    for (uint32_t o = 0; o < 0x100; o += 4) wf(WORLD + 0x400 + o, rf());
    g_asked.clear();
    c = context();
    c.gpr[3] = WORLD + 0x440; c.gpr[4] = WORLD + 0x400; c.gpr[5] = WORLD + 0x460; c.gpr[6] = list; c.gpr[7] = bodies.size(); c.gpr[8] = 0xD0;
    func_01216780(&c);
    for (uint32_t b : bodies) { g_moved.of(b + 0x10, 0x48); g_moved.of(b + 0xD0, 0xF0); }
    mix(c.gpr[3]);
    for (uint32_t a = HEAP; a < g_top; a += 4) mix(r32(a));
    for (uint32_t a = STACK - 0x3000; a < THREAD + 0x400; a += 4) if (a < STACK - 0x3000 || a >= STACK) mix(r32(a));
    for (uint32_t a = RESULT; a < RESULT + 0x400; a += 4) mix(r32(a));
}

int main(int argc, char** argv)
{
    const int tasks = argc > 1 ? atoi(argv[1]) : 100;
    g_seed = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], 0, 0) * 0x1234567ull : 0);
    const char* e = getenv("DES_PHYS_AHEAD"); g_mode = e ? atoi(e) : 0;
#ifdef _WIN32
    vm_base = (uint8_t*)VirtualAlloc(0, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS);
    if (!vm_base || !VirtualAlloc(vm_base, MEM, MEM_COMMIT, PAGE_READWRITE)) return 2;
#else
    vm_base = (uint8_t*)mmap(0, 0x100000000ull, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED || mprotect(vm_base, MEM, PROT_READ | PROT_WRITE)) return 2;
#endif
    /* the program's constants: here every word of the table is the address of some floats, or a float where one is loaded */
    for (uint32_t o = 0; o < 0x1000; o += 4) w32(TOC - 0x1000 + o, TOC + 0x100 + (o & 0xF0));
    for (uint32_t o = 0; o < 0x400; o += 4) w32(TOC + 0x100 + o, rnd() & 0x1F1F1F1Fu);
    wf(TOC - 0xA44, 0.f); wf(TOC - 0x24, 0.f);
    w32(R13 - 28096, CLOCK); w32(CLOCK + 0x10, 0x1000); w32(CLOCK + 0x30, 0x1000);
    for (uint32_t a = 0; a < 4; a++) {
        const uint32_t row = DISP + 0x16D0 + 64 * a, d = DISP + 0x8000 + 0x20 * a;
        w32(row + 8, d + 0x10); w32(row + 0xC, d); w32(d, a < 2 ? 0x012230C0u : 0x0BAD0010u); w32(d + 4, TOC); w32(d + 0x10, 0x0BAD0020u); w32(d + 0x14, TOC);
    }
    w32(AGENT, AGENT + 0x100); w32(AGENT + 0x11C, AGENT + 0x200); w32(AGENT + 0x200, 0x0BAD0020u); w32(AGENT + 0x204, TOC);
    for (uint32_t o = 0; o < 0x200; o += 4) wf(DISP + 0x1B20 + o, rf());
    for (int i = 0; i < tasks; i++) task();
    auto pc = [](const Cover& c) { return c.want ? 100. * (double)c.there / (double)c.want : 0.; };
    printf("%d pairs (%u with blocks, %u others), result %016llX, asked for %llu lines; there before their turn: blocks %.1f %%, bodies and shapes of a pair %.1f %%, bodies that move, by the end %.1f %%\n",
           g_pairs, g_calls[0], g_calls[1] + g_calls[2], (unsigned long long)g_hash, g_notes, pc(g_blocks), pc(g_bodies), pc(g_moved));
    return 0;
}
