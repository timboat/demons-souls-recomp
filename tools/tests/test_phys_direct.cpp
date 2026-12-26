/* The unit test of the rounds of time of impact without the job queue (DES_PHYS_DIRECT in project/ds_phys_native.cpp, NOTES fix 460),
 * run by test_phys_direct.py. Made-up pairs, no game runs and no game data is read. The program's own code: func_011DD538 (one round),
 * func_011DD1D8 (the loop of a Havok thread), func_011E3DE8 (a task), func_011E7EC0 (puts the results together), the results' places, the
 * thread context, the split of an entry, and the whole job queue. Ours: what they call for a pair (func_0122EFE8 and the callbacks), memory,
 * and the SPU threads. The guest, the queue and the threads come from test_phys_rounds.cpp.
 *   arguments: PPU threads, SPU threads, pairs a task, rounds, seed, microseconds a pair; or "cases"; DES_PHYS_DIRECT as in the game
 * The last line has one number for each thing that has to be the same with and without the switch. */
#define PHYS_DIRECT_TEST 1
#include "test_phys_rounds.cpp"
#undef main
#include <algorithm>
#include <map>

extern void func_011DD538(ppu_context*);
extern void func_011DD1D8(ppu_context*);
extern void func_0121D0A0(ppu_context*);
extern void func_011E3DE8(ppu_context*);
extern void func_0121CEC8(ppu_context*);
extern "C" int ds_phys_direct(ppu_context* ctx, uint32_t sim, uint32_t job, void (*context)(ppu_context*), void (*handler)(ppu_context*), void (*get)(ppu_context*), void (*put)(ppu_context*));
extern "C" int ds_phys_direct_task(uint32_t job);
extern "C" int ds_phys_direct_alone(uint32_t spu, uint32_t control);

static const uint32_t SIM = QUEUE - 0x180u, TOC = 0x019B5040u, WORLD = 0x00600000u, INFO = 0x00602000u, FILTER = 0x00604000u, OWNER = 0x00608000u, WORLDS = 0x00608100u,
    STEP = 0x00609000u, ISLAND = 0x0060A000u, LIST = 0x0060B000u, AGENT = 0x0060C000u, TIMES = 0x0060D000u, PAIRS = 0x00610000u, HEAPS = 0x00800000u, HEAP = 0x00100000u,
    SHARED = 0x01000040u, SHARED_VT = 0x00605000u, CONTACT = 0x01000030u, ALLOC = 0x01000034u, FREE = 0x01000038u;
static const int PAIR = 0x40, PAIR_MOST = 24;
static uint64_t g_first_id = 0x100;
static uint32_t memory_of(uint64_t id) { return TLS + 0x10000u * (uint32_t)(id - 0x100) + 0x4000u; }

/* ------------------------------------------------------------------------------------------------ memory: one heap a thread, last freed first */
struct Heap { std::map<uint32_t, std::vector<uint32_t>> free; uint32_t top = 0; long live = 0, calls = 0; };
static Heap g_heaps[8];
static uint32_t heap_get(uint64_t id, uint32_t size)
{
    Heap& h = g_heaps[id - 0x100]; h.live++; h.calls++;
    std::vector<uint32_t>& f = h.free[size];
    if (!f.empty()) { const uint32_t a = f.back(); f.pop_back(); return a; }
    const uint32_t a = HEAPS + HEAP * (uint32_t)(id - 0x100) + h.top; h.top += (size + 127u) & ~127u;
    CHECK(h.top < HEAP, "the heap of thread %d is full", (int)(id - 0x100));
    return a;
}
static void heap_put(uint64_t id, uint32_t a, uint32_t size) { Heap& h = g_heaps[id - 0x100]; h.live--; h.free[size].push_back(a); }

/* the program's jumps to its other modules: r2 kept at + 0x28, the other module's r2, then the function */
static void other_module(ppu_context* c, void (*f)(ppu_context*))
{
    vm_write64(c->gpr[1] + 0x28, c->gpr[2]);
    c->gpr[2] += (int64_t)-0x20000 + 0x1494;
    f(c);
}
static std::atomic<unsigned long long> g_posts[8];
static void add_job(ppu_context* c) { g_posts[c->gpr[6] & 7]++; func_010CF7A8(c); }
void func_01180558(ppu_context* c) { other_module(c, add_job); }
static std::atomic<unsigned long long> g_finished{0};
static void finish_job(ppu_context* c) { g_finished++; func_010D0EB8(c); }
void func_01180188(ppu_context* c) { other_module(c, finish_job); }
void func_0117F598(ppu_context* c) { other_module(c, func_010D3A78); }
void func_0117F6D8(ppu_context* c) { other_module(c, func_010D49D0); }
static void get_block(ppu_context* c) { CHECK(c->gpr[3] == memory_of(c->thread_id), "another thread's memory"); c->gpr[3] = heap_get(c->thread_id, (uint32_t)c->gpr[4]); for (int i = 4; i < 13; i++) c->gpr[i] = 0xBAD0000u + (uint32_t)i; }
static void put_block(ppu_context* c) { CHECK(c->gpr[3] == memory_of(c->thread_id), "another thread's memory"); heap_put(c->thread_id, (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]); for (int i = 3; i < 13; i++) c->gpr[i] = 0xBAD0000u + (uint32_t)i; }
void func_0117FA98(ppu_context* c) { other_module(c, get_block); }
void func_0117F948(ppu_context* c) { other_module(c, put_block); }
static std::atomic<int> g_slow_get{0}, g_slow_put{0}, g_no_block{0};      /* the last: so many requests get nothing */
static void get_context(ppu_context* c) { CHECK(c->gpr[3] == memory_of(c->thread_id) && c->gpr[4] == 0xD, "thread context: %X, %X", (uint32_t)c->gpr[3], (uint32_t)c->gpr[4]); g_slow_get++; c->gpr[3] = g_no_block > 0 && g_no_block-- > 0 ? 0 : heap_get(c->thread_id, 0x400); for (int i = 4; i < 13; i++) c->gpr[i] = 0xBAD0000u + (uint32_t)i; }
static void put_context(ppu_context* c) { CHECK(c->gpr[3] == memory_of(c->thread_id) && c->gpr[4] == 0xD, "thread context: %X, %X", (uint32_t)c->gpr[3], (uint32_t)c->gpr[4]); g_slow_put++; heap_put(c->thread_id, (uint32_t)c->gpr[5], 0x400); for (int i = 3; i < 13; i++) c->gpr[i] = 0xBAD0000u + (uint32_t)i; }
void func_0117FAB8(ppu_context* c) { other_module(c, get_context); }
void func_0117FBE8(ppu_context* c) { other_module(c, put_context); }
#define NEVER(a) void func_##a(ppu_context*) { fprintf(stderr, "func_" #a " was called\n"); abort(); }
NEVER(0117FC38) NEVER(011808E8) NEVER(0121E680) NEVER(01666594) NEVER(0128EE10) NEVER(011E49E0) NEVER(011E49F8) NEVER(011E53C0) NEVER(011E54E8) NEVER(011E5828) NEVER(011E5A98)
NEVER(011E7D58) NEVER(011E8168) NEVER(011E8278) NEVER(011E8390) NEVER(011E8538) NEVER(011E8638) NEVER(011E8918)

/* ------------------------------------------------------------------------------------------------ a pair */
struct Seen { std::atomic<int> times{0}, contacts{0}, events{0}; uint64_t job = 0, places = 0, context = 0, thread = 0; uint32_t index = 0; };
static Seen g_seen[2 * PAIR_MOST];
static std::vector<uint32_t> g_applied; static std::vector<int> g_events_of; static std::mutex g_note;
static uint32_t g_round, g_sp, g_nested; static double g_us; static int g_per;
static std::atomic<unsigned long long> g_first_did{0}, g_helpers_did{0};
static uint64_t hash(uint64_t h, uint32_t ea, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) h = mix(h ^ vm_read32(ea + i)) + i; return h; }
static int number_of(uint32_t pair) { const int k = (int)(pair - PAIRS) / PAIR; CHECK(pair >= PAIRS && k < 2 * PAIR_MOST && !((pair - PAIRS) % PAIR), "not a pair: %08X", pair); return (k + 2 * PAIR_MOST) % (2 * PAIR_MOST); }
static uint64_t of_pair(int k) { return mix(((uint64_t)g_round << 16 ^ (uint64_t)k) * 0x100000001B3ull + 7); }
static void bad_volatiles(ppu_context* c) { for (int i = 0; i < 13; i++) if (i != 1 && i != 2) c->gpr[i] = 0xBAD0000u + (uint32_t)i; for (int i = 0; i < 14; i++) c->fpr[i] = -7.5; memset(&c->vr[0], 0xC3, 14 * sizeof c->vr[0]); }

/* func_0122EFE8: r3 the pair, r4 thread context + 0x10, r5 the contact points' output, r6 the agent. Hands out made-up results. */
void func_0122EFE8(ppu_context* c)
{
    const uint32_t pair = (uint32_t)c->gpr[3], context = (uint32_t)c->gpr[4] - 0x10u, out = (uint32_t)c->gpr[5], job = (uint32_t)c->gpr[16], memory = memory_of(c->thread_id);
    const int k = number_of(pair);
    Seen& s = g_seen[k];
    CHECK(c->gpr[2] == TOC && c->gpr[6] == AGENT, "r2 %llX, r6 %llX", (unsigned long long)c->gpr[2], (unsigned long long)c->gpr[6]);
    CHECK(!s.times++, "round %u: pair %d twice", g_round, k);
    CHECK(vm_read32(context + 4) == SIM && vm_read32(context) == WORLD, "the thread context: %08X %08X", vm_read32(context), vm_read32(context + 4));
    s.context = hash(hash(1, context, 8), context + 0xC, 0x1F4);  /* without + 8, the kind of thread */
    /* + 0xC the results' places, and + 0x7C the same of the SPUs' job (func_011DD538 has the two 0x70 apart): addresses from the heap. With helpers
     * they depend on whether the first thread needed a block for its context before, so they count to "memory", which is compared for one thread. */
    s.job = hash(hash(2, job, 0xC), job + 0x10, 0x6C); s.places = hash(hash(3, job + 0xC, 4), job + 0x7C, 4); s.index = vm_read16(job + 0x10); s.thread = c->thread_id;
    if (c->thread_id == g_first_id) {
        g_first_did++;
        CHECK((uint32_t)c->gpr[1] == g_sp - 0x440u - 0x130u - 0xF80u, "round %u, pair %d: r1 %08X, the round began at %08X", g_round, k, (uint32_t)c->gpr[1], g_sp);
        CHECK(vm_read32(context + 8) == 2, "the kind of thread: %u", vm_read32(context + 8));
        CHECK(vm_read64(g_sp - 0x440u - 0x130u) == g_sp - 0x440u, "the back chain of the frame: %llX", (unsigned long long)vm_read64(g_sp - 0x440u - 0x130u));
        if (g_nested) {                                           /* a round that begins inside a task is not for the direct way */
            const uint32_t other = g_nested; g_nested = 0;
            ppu_context in = *c; in.gpr[1] = c->gpr[1] - 0x1000u;
            CHECK(!ds_phys_direct(&in, SIM, other, func_0121CEC8, func_011E3DE8, func_0117FAB8, func_0117FBE8), "a direct round inside a task");
        }
    } else g_helpers_did++;
    /* scratch memory, a stack of blocks */
    const uint32_t top = vm_read32(memory + 0x10), size = 0x100u + 0x80u * (uint32_t)(k & 3);
    CHECK(top >= HEAPS + 0xC0000u && top < HEAPS + HEAP * 8 && top + size < vm_read32(memory + 0x1C), "scratch memory: %08X", top);
    vm_write32(memory + 0x10, top + size);
    for (uint32_t i = 0; i < size; i += 64) vm_write32(top + i, pair + i);
    const uint64_t x = of_pair(k);
    if (g_us > 0) busy(g_us * (0.5 + (double)(x >> 40 & 127) / 127.));
    for (uint32_t i = 0; i < size; i += 64) CHECK(vm_read32(top + i) == pair + i, "somebody else wrote into the scratch memory");
    vm_write32(memory + 0x10, top);
    /* points: the program then calls the agent. A time of impact: it takes the lock. A result for the end of the round: three kinds. */
    if (x & 3) vm_write32(out, vm_read32(out) + 0x30u * (uint32_t)(x & 3));
    if (!(x >> 2 & 3)) { const float f = 0.25f; uint32_t v; memcpy(&v, &f, 4); vm_write32(out + 0xC40, v); }
    const uint32_t r = vm_read32(out + 0x10);                      /* + 8 sums, + 0x20 what kind, + 0x30, + 0x50 */
    for (uint32_t i = 0; i < 4; i++) vm_write32(r + 8 + 4 * i, vm_read32(r + 8 + 4 * i) + (uint32_t)(x >> (8 + 4 * i) & 15));
    const int kind = (int)(x >> 32 & 3);
    if (kind) { vm_write32(r + 0x20, kind == 3 ? 0xFFFFFFFFu : (uint32_t)kind); vm_write32(r + 0x30, pair); vm_write32(r + 0x50, (uint32_t)(x >> 44)); }
    bad_volatiles(c);
}
/* the agent's callback, and the memory for more than three results */
static bool calls(ppu_context* c, uint32_t f)
{
    if (f == CUT) { func_0121D0A0(c); return true; }               /* the program's own split */
    if (f == CONTACT) {
        const int k = (int)c->gpr[4] - 0x1000;
        CHECK(c->gpr[3] == AGENT && k >= 0 && k < 2 * PAIR_MOST && c->gpr[5] == c->gpr[4] + 0x1000, "callback: %X %X %X", (uint32_t)c->gpr[3], (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]);
        g_seen[k % (2 * PAIR_MOST)].contacts += (int)((vm_read32(c->gpr[7]) - ((uint32_t)c->gpr[7] + 0x20u)) / 0x30u);
        bad_volatiles(c); return true;
    }
    if (f == ALLOC) { for (uint32_t i = 0; i < (uint32_t)c->gpr[5]; i++) vm_write32(c->gpr[4] + 4 * i, heap_get(c->thread_id, (uint32_t)c->gpr[6])); bad_volatiles(c); return true; }
    if (f == FREE) { for (uint32_t i = 0; i < (uint32_t)c->gpr[5]; i++) heap_put(c->thread_id, vm_read32(c->gpr[4] + 4 * i), (uint32_t)c->gpr[6]); bad_volatiles(c); return true; }
    return false;
}
/* a new time of impact goes on the list, under the lock */
void func_0128FD68(ppu_context* c)
{
    const int k = number_of((uint32_t)c->gpr[5]);
    CHECK(c->gpr[3] == SIM && vm_read64(SIM + 0x348) == c->thread_id && vm_read32(SIM + 0x344) == 1, "without the lock");
    g_seen[k].events++; g_events_of.push_back(k);
    bad_volatiles(c);
}
static void note(uint32_t a, uint32_t b) { g_applied.push_back(a); g_applied.push_back(b); }
void func_011C0A40(ppu_context* c) { note(1, (uint32_t)c->gpr[4]); bad_volatiles(c); }
void func_011BE1C0(ppu_context* c) { note(2, (uint32_t)c->gpr[4]); bad_volatiles(c); }
void func_0121C940(ppu_context* c)
{
    CHECK(c->gpr[3] == WORLD, "world %X", (uint32_t)c->gpr[3]);
    note(3, (uint32_t)c->gpr[5]);
    for (uint32_t i = 0; i < (uint32_t)c->gpr[5]; i += 16) {
        const uint32_t e = (uint32_t)c->gpr[4] + i, first = vm_read8(e);
        note(first, vm_read32(e + 4)); if (!first) note(4, vm_read32(e + 8));
    }
    bad_volatiles(c);
}
/* a task on an SPU thread: the same results in the same form */
static void spu_task(const uint8_t* job, Rng& r, double us)
{
    const uint32_t list = be32(job + 0x18), index = be16(job + 0x10), n = be16(job + 0x14), per = be16(job + 0x16), place = vm_read32(be32(job + 0xC) + 0xC + 4 * index);
    CHECK(be16(job) == 0xF && n && n <= per, "an SPU task of %u pairs", n);
    uint32_t sum[4] = { 0, 0, 0, 0 }, len = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t pair = vm_read32(list + 4 * (index * per + i)); const int k = number_of(pair);
        CHECK(!g_seen[k].times++, "round %u: pair %d twice", g_round, k);
        g_seen[k].index = index; g_seen[k].thread = 1;
        const uint64_t x = of_pair(k);
        if (us > 0) busy(us * (0.3 + r(140) / 100.0));
        for (uint32_t j = 0; j < 4; j++) sum[j] += (uint32_t)(x >> (8 + 4 * j) & 15);
        const uint32_t e = place + 0x20 + len; vm_write32(e, 0); vm_write32(e + 4, pair); vm_write32(e + 8, (uint32_t)(x >> 44)); len += 16;
    }
    for (uint32_t j = 0; j < 4; j++) vm_write32(place + 4 * j, sum[j]);
    vm_write32(place + 0x14, len);
}

/* ------------------------------------------------------------------------------------------------ the world */
static const uint32_t LOOP_JUMPS[16] = { 0x40, 0xD4, 0xFFFFFFD8, 0xEC, 0x104, 0x11C, 0x134, 0x14C, 0x164, 0x17C, 0x194, 0x1AC, 0x1C4, 0x200, 0x1DC, 0x200 };      /* 0x011DD2B8 */
static const uint32_t CUT_JUMPS[16] = { 0x170, 0x13C, 0x44, 0xEC, 0xA8, 0x44, 0xEC, 0x80, 0xC8, 0x80, 0xA8, 0x318, 0x1A4, 0x2CC, 0xEC, 0x108 };                  /* 0x0121D1D4 */
static void world(int per, uint32_t kept)
{
    set().ticket = 1; set().wake = 1; set().log = false;
    g_call = calls; g_task = spu_task; g_per = per;
    new_queue(0);
    { ppu_context c = ppu(0); c.gpr[3] = QUEUE; c.gpr[4] = 2; run(c, func_010CE738); }     /* the game's policy */
    vm_write32(CTRL, 0); vm_write8(CTRL + 0x10, 1);
    vm_write32(QUEUE + 0x60, OPD + 8); vm_write32(OPD + 8, FINISH); vm_write32(OPD + 12, TOC);
    for (uint32_t i = 0; i < 3; i++) { vm_write32(SEM + 0x100 * i + 8, i); vm_write32(SEM + 0x100 * i + 12, i); g_events[i] = 0; }
    for (int i = 0; i < 6; i++) {
        const uint32_t t = TLS + 0x8000u + 0x10000u * (uint32_t)i, m = memory_of(0x100 + (uint64_t)i), s = HEAPS + HEAP * (uint32_t)i + 0xC0000u;
        g_heaps[i] = Heap();
        vm_write32(t - 28096, TLS + 0x10); vm_write32(t - 28100, m);
        vm_write32(m, SHARED_VT); vm_write32(m + 0x10, s + 0x100); vm_write32(m + 0x18, s); vm_write32(m + 0x1C, s + 0x20000); vm_write32(m + 0x24, kept); vm_write32(m + 0x90, 0); vm_write32(m + 0x94, 0);
    }
    vm_write32(SIM + 0xC, WORLD); vm_write32(SIM + 0x340, 0); vm_write32(SIM + 0x344, 0); vm_write64(SIM + 0x348, ~0ull);
    CHECK(vm_read32(SIM + 0x1B8) == CTRL, "the control block");
    memset(vm_base + WORLD, 0, 0x20000);
    for (uint32_t i = 0; i < 0x400; i += 4) { const float f = 1.f + (float)i / 64.f; uint32_t v; memcpy(&v, &f, 4); vm_write32(WORLD + i, v); vm_write32(INFO + i, 0x3F000000u + i * 77u); }
    vm_write32(WORLD + 0x6C, INFO); vm_write8(WORLD + 0xD0, 1); vm_write32(WORLD + 0xD8, (uint32_t)per);
    vm_write32(INFO, FILTER);
    for (uint32_t i = 0; i < 0x2000; i += 4) vm_write32(FILTER + i, 0x40000000u + i * 5u);
    vm_write32(QUEUE + 0x64, OWNER); vm_write32(OWNER + 0x28, WORLDS); vm_write32(WORLDS, 0x00ABCDE0u);
    for (uint32_t i = 0; i < 0xC0; i += 4) vm_write32(STEP + i, 0x3E000000u + i * 3u);
    vm_write32(TOC - 0xAA4, 0x011DD2B8); vm_write32(TOC - 0x204, 0x0121D1D4); vm_write32(TOC - 0x208, SHARED_VT + 0x80);
    for (uint32_t i = 0; i < 16; i++) { vm_write32(0x011DD2B8 + 4 * i, LOOP_JUMPS[i]); vm_write32(0x0121D1D4 + 4 * i, CUT_JUMPS[i]); }
    vm_write32(TOC - 0xA44, 0x7F7FFFFF);
    vm_write32(SHARED_VT + 0x80, SHARED); vm_write32(SHARED, SHARED + 0x10); vm_write32(SHARED + 0x10 + 8, SHARED + 0x40); vm_write32(SHARED + 0x10 + 0xC, SHARED + 0x48);
    vm_write32(SHARED + 0x40, ALLOC); vm_write32(SHARED + 0x44, TOC); vm_write32(SHARED + 0x48, FREE); vm_write32(SHARED + 0x4C, TOC);
    vm_write32(AGENT, AGENT + 0x10); vm_write32(AGENT + 0x10 + 0x1C, AGENT + 0x40); vm_write32(AGENT + 0x40, CONTACT); vm_write32(AGENT + 0x44, TOC);
    for (uint32_t k = 0; k < 2 * PAIR_MOST; k++) { const uint32_t p = PAIRS + PAIR * k; vm_write32(p + 8, AGENT); vm_write8(p + 0xC, (uint8_t)(k % 5)); vm_write32(p + 0x10, 0x1000 + k); vm_write32(p + 0x14, 0x2000 + k); }
}
static void new_round(uint32_t k)
{
    g_round = k; g_applied.clear(); g_events_of.clear();
    for (Seen& s : g_seen) { s.times = s.contacts = s.events = 0; s.job = s.places = s.context = s.thread = 0; s.index = 0; }
}
/* one event: the pairs of `who` (1 = the SPUs can do it), as func_012931F8 has it done. How deep the stack was used. */
static uint32_t one_round(ppu_context& c, const std::vector<int>& who, int flag)
{
    static const uint32_t DEEP = 0x4000;
    for (size_t i = 0; i < who.size(); i++) { const uint32_t p = PAIRS + PAIR * (uint32_t)i; vm_write8(p + 0xD, (uint8_t)who[i]); vm_write32(LIST + 0x10 + 4 * (uint32_t)i, p); }
    vm_write32(LIST, LIST + 0x10); vm_write32(LIST + 4, (uint32_t)who.size());
    vm_write32(ISLAND + 8, 0);
    const uint32_t sp = (uint32_t)c.gpr[1]; g_sp = sp;
    memset(vm_base + sp - DEEP, 0xC5, DEEP);
    std::vector<uint8_t> above(vm_base + sp, vm_base + sp + 0x100);
    c.gpr[3] = SIM; c.gpr[4] = LIST; c.gpr[5] = STEP; c.gpr[6] = ISLAND; c.gpr[7] = (uint64_t)flag;
    run(c, func_011DD538);
    CHECK(!memcmp(above.data(), vm_base + sp, 0x10) && !memcmp(above.data() + 0x18, vm_base + sp + 0x18, 0x100 - 0x18), "the caller's stack was written");      /* + 0x10: the return address */
    uint32_t low = 0; while (low < DEEP && vm_base[sp - DEEP + low] == 0xC5) low++;
    return DEEP - low;
}
static bool state_ok(uint32_t k)
{
    const uint32_t m = memory_of(g_first_id);
    const bool ok = !vm_read32(CTRL) && !vm_read32(CTRL + 0x24) && !vm_read32(CTRL + 0x38) && !vm_read32(CTRL + 0x74) && !vm_read32(CTRL + 0xC) && !(vm_read32(FIRST_W) & 0xFFFFu) && vm_read8(CTRL + 0x10) == 1;
    CHECK(ok, "round %u: in work %d, entries %u %u %u, the first thread asleep %u, its wakes %08X", k, (int)vm_read32(CTRL), vm_read32(CTRL + 0x24), vm_read32(CTRL + 0x38), vm_read32(CTRL + 0x74), vm_read32(CTRL + 0xC), vm_read32(FIRST_W));
    CHECK(vm_read32(m + 0x10) == HEAPS + 0xC0100u, "round %u: the scratch memory stands at %08X", k, vm_read32(m + 0x10));
    CHECK(vm_read32(SIM + 0x344) == 0 && vm_read64(SIM + 0x348) == ~0ull, "round %u: the lock is still held", k);
    return ok && !g_bad_tests;
}

static void rounds(int ppus, int spus, int per, int n, uint64_t seed, double us)
{
    world(per, seed & 1 ? 1u : 0u);                                /* 0: a thread keeps no block for its context, the slow way each time */
    g_us = us;
    std::atomic<bool> end{false};
    std::vector<Spu> s((size_t)spus); std::vector<std::thread> t, h;
    for (int i = 0; i < spus; i++) { s[(size_t)i].id = i; s[(size_t)i].r.s = seed + 5u + (uint64_t)i; g_spu[i] = &s[(size_t)i]; }
    for (int i = 0; i < spus; i++) t.emplace_back([&, i] { spu_thread(s[(size_t)i], us, end); });
    for (int i = 1; i < ppus; i++) h.emplace_back([i] { ppu_context c = ppu(i); c.gpr[3] = SIM; c.gpr[4] = i == 1 ? 1 : 0; run(c, func_011DD1D8); });
    Rng r{seed}; ppu_context c = ppu(0);
    uint64_t pairs = 0, applied = 0, events = 0, order = 0, memory = 0, spu_queue = 0; uint32_t deep = 0; unsigned long long tasks = 0, for_spu = 0, own = 0;
    const Clock::time_point t0 = Clock::now();
    for (int k = 0; k < n; k++) {
        std::vector<int> who((size_t)(k < 21 ? k : r(6) ? r(9) : r(21)));
        const uint32_t kind = k < 21 ? 0 : r(4);                   /* no pair for the SPUs, all, every second one, a few */
        for (int& w : who) w = spus && (kind == 1 || (kind == 2 && r(2)) || (kind == 3 && !r(5)));
        /* a pair with + 0xD = 0 goes to the SPUs */
        std::vector<int> byte; for (int w : who) byte.push_back(!w);
        const int flag = (int)r(2);
        new_round((uint32_t)k);
        const uint32_t used = one_round(c, byte, flag);
        if (used > deep) deep = used;
        std::vector<int> list[2];                                  /* the program goes through the pairs from the last to the first */
        for (size_t i = who.size(); i-- > 0;) list[who[i]].push_back((int)i);
        for (int l = 0; l < 2; l++) for (size_t i = 0; i < list[l].size(); i++) {
            Seen& x = g_seen[list[l][i]];
            const uint64_t v = of_pair(list[l][i]);
            CHECK(x.times == 1 && x.index == i / (size_t)per && (l ? x.thread == 1 : x.thread >= 0x100), "round %d: pair %d done %d times, as task %u, by %llX", k, list[l][i], x.times.load(), x.index, (unsigned long long)x.thread);
            if (!l) CHECK(x.contacts == (int)(v & 3) && x.events == !(v >> 2 & 3), "round %d: pair %d: %d points, %d events", k, list[l][i], x.contacts.load(), x.events.load());
            pairs = mix(pairs ^ x.job) + mix(x.context ^ x.index);
            memory = mix(memory ^ x.places);
        }
        for (uint32_t x : g_applied) applied = mix(applied ^ x);
        for (int x : g_events_of) order = mix(order ^ (uint64_t)x);
        std::sort(g_events_of.begin(), g_events_of.end());
        for (int x : g_events_of) events = mix(events ^ (uint64_t)x);
        for (uint32_t i = 0; i < 20; i += 4) spu_queue = mix(spu_queue ^ vm_read32(CTRL + 0x64 + i));
        for (uint32_t i = 0; i < 0x20; i += 4) applied = mix(applied ^ vm_read32(ISLAND + i));
        const Heap& f = g_heaps[0];
        for (uint64_t x : { (uint64_t)f.top, (uint64_t)f.live, (uint64_t)vm_read32(memory_of(g_first_id) + 0x90), (uint64_t)vm_read32(memory_of(g_first_id) + 0x94) }) memory = mix(memory ^ x);
        own += (list[0].size() + (size_t)per - 1) / (size_t)per; for_spu += (list[1].size() + (size_t)per - 1) / (size_t)per;
        if (!state_ok((uint32_t)k)) break;
        if (!r(64)) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    tasks = own + for_spu;
    const double took = seconds(t0);
    c.gpr[3] = QUEUE; c.gpr[4] = CTRL;                             /* the end of the step: the flag down, all sleepers let go */
    enter(CS, c.thread_id); vm_write8(CTRL + 0x10, 0); run(c, func_010CE848); leave(CS);
    for (auto& x : h) x.join();
    end = true;
    for (auto& x : t) x.join();
    for (Spu*& x : g_spu) x = nullptr;
    CHECK(!vm_read32(CTRL + 4) && !vm_read32(CTRL + 0xC) && !vm_read32(PPU_W) && !vm_read32(FIRST_W) && !g_events[1] && !g_events[2], "wakes or sleepers left over");
    CHECK(g_by_spu == for_spu && g_posts[4] <= for_spu, "%llu tasks for the SPU threads, they did %llu", for_spu, g_by_spu.load());
    for (int i = 0; i < ppus; i++) CHECK(g_heaps[i].live == (long)vm_read32(memory_of(0x100 + (uint64_t)i) + 0x94), "thread %d: %ld blocks of memory are missing", i, g_heaps[i].live);
    printf("%d PPU, %d SPU, %d a task: %d rounds, %llu tasks, %llu finished in the queue, entries for the PPU %llu, for the SPUs %llu, pairs by the first thread %llu, by helpers %llu, %llu sleeps, %.2f s\n",
           ppus, spus, per, n, tasks, g_finished.load(), g_posts[0].load(), g_posts[4].load(), g_first_did.load(), g_helpers_did.load(), g_waited.load(), took);
    printf("same: pairs %016llX applied %016llX events %016llX memory %016llX spu-queue %016llX order %016llX stack %X\n", (unsigned long long)pairs, (unsigned long long)applied,
           (unsigned long long)events, (unsigned long long)memory, (unsigned long long)spu_queue, (unsigned long long)order, deep);
}

/* ------------------------------------------------------------------------------------------------ single cases, with DES_PHYS_DIRECT=3 */
static void direct_cases()
{
    ppu_context c = ppu(0);
    const auto round = [&](int per, int n, unsigned long long posts, const char* what) {
        world(per, 1); new_round(5);
        const unsigned long long before = g_posts[0], done = g_finished;
        one_round(c, std::vector<int>((size_t)n, 1), 0);
        CHECK(g_posts[0] - before == posts, "%s: %llu entries in the queue", what, g_posts[0] - before);
        CHECK((g_finished == done) == !posts, "%s: %llu tasks finished in the queue", what, g_finished - done);
        for (int i = 0; i < n; i++) CHECK(g_seen[i].times == 1, "%s: pair %d", what, i);
        state_ok(5);
    };
    round(1, 3, 0, "three tasks"); round(1, 4, 1, "four tasks"); round(4, 12, 0, "twelve pairs in fours"); round(4, 13, 1, "thirteen pairs in fours"); round(1, 0, 0, "no pairs"); round(4, 1, 0, "one pair");
    /* something is left in the queue: an entry of this kind that somebody else put there. The first thread still works it off. */
    for (uint32_t q : { 0u, 1u }) {
        world(1, 1); new_round(6);
        const uint32_t job = 0x0060E000u, list = 0x0060E100u, res = 0x0060E200u, place = 0x0060E300u, extra = PAIRS + PAIR * 30u;
        vm_write16(job, 0xF); vm_write16(job + 0x14, 1); vm_write16(job + 0x16, 1); vm_write32(job + 0x18, list); vm_write32(list, extra); vm_write32(job + 0xC, res); vm_write32(res + 0xC, place); vm_write32(place + 0x10, 0x10);
        add(c, job, 0, (int)q);
        CHECK(vm_read32(CTRL + 0x24 + 20 * q) == 1, "the entry is not there");
        one_round(c, { 1, 1 }, 0);
        CHECK(g_seen[30].times == 1 && g_seen[0].times == 1 && g_seen[1].times == 1, "queue %u: the entry left over was done %d times", q, g_seen[30].times.load());
        state_ok(6);
    }
    /* no block for the thread context: the round goes through the queue, and func_011DD1D8 asks again */
    world(1, 0); new_round(7); g_no_block = 1;
    { const unsigned long long before = g_posts[0]; one_round(c, { 1, 1, 1 }, 0); CHECK(g_posts[0] - before == 1 && !g_no_block, "no block: %llu entries in the queue", g_posts[0] - before); }
    for (int i = 0; i < 3; i++) CHECK(g_seen[i].times == 1, "no block: pair %d", i);
    state_ok(7);
    /* the hooks alone: when the first thread need not look into the queue, and a round inside a task */
    const uint32_t mine = 0x0060E000u, list = 0x0060E100u, res = 0x0060E200u, place = 0x0060E300u, frame = (uint32_t)c.gpr[1];
    const auto alone = [&](uint32_t in_work, uint32_t spu, int want, bool nested) {
        world(1, 1); new_round(8);
        memset(vm_base + mine, 0, 0x1000);
        vm_write16(mine, 0xF); vm_write16(mine + 0x14, 1); vm_write16(mine + 0x16, 1); vm_write32(mine + 0x18, list); vm_write32(list, PAIRS); vm_write32(mine + 0xC, res); vm_write32(res + 0xC, place); vm_write32(place + 0x10, 0x10);
        g_sp = frame; c.gpr[1] = frame - 0x440u; g_nested = nested ? mine : 0;
        CHECK(ds_phys_direct(&c, SIM, mine, func_0121CEC8, func_011E3DE8, func_0117FAB8, func_0117FBE8) == 1 && c.gpr[1] == frame - 0x440u && g_seen[0].times == 1 && !g_nested, "one task alone, done %d times", g_seen[0].times.load());
        vm_write32(CTRL, in_work);
        CHECK(ds_phys_direct_alone(spu, CTRL) == want, "in work %u, pairs for the SPUs %u: not %d", in_work, spu, want);
        CHECK(!ds_phys_direct_alone(0, CTRL), "the note of the round stays after it");
        vm_write32(CTRL, 0); c.gpr[1] = frame;
        state_ok(8);
    };
    alone(0, 0, 1, false); alone(1, 0, 0, false); alone(0, 1, 0, false); alone(0, 0, 1, true);
    /* a job that is not the one: the flag is only for the task it was set for, and only on that thread */
    CHECK(!ds_phys_direct_task(0x0060E000u) && !ds_phys_direct_task(0), "a task of the queue was taken for a direct one");
    CHECK(!ds_phys_direct_alone(0, CTRL), "no direct round, and yet nobody waits");
    printf("cases: done\n");
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef _WIN32
    SetProcessAffinityMask(GetCurrentProcess(), 15);               /* four cores at most: the PC may be in use */
#endif
    vm_base = (uint8_t*)calloc(1, MEM + 128); vm_base += (128 - ((uintptr_t)vm_base & 127)) & 127;
    g_spu_coh_bits = g_bits;
#ifdef LIFT_OPT
    for (uint32_t a = CS; a < CS + 0x10000; a += 0x1000) ppu_pgcls[a >> 12] = 2;      /* pages with SPU lines: the slow store */
#endif
    std::thread([] {
        const char* e = getenv("DES_TEST_HANG");
        std::this_thread::sleep_for(std::chrono::seconds(e ? atoi(e) : 50));
        fprintf(stderr, "HANG: round %u, in work %d, asleep: PPU %d, SPU %d, first %d, entries %d %d\n", g_round, (int)vm_read32(CTRL), (int)vm_read32(CTRL + 4), (int)vm_read32(CTRL + 8),
                (int)vm_read32(CTRL + 0xC), (int)vm_read32(CTRL + 0x24), (int)vm_read32(CTRL + 0x74));
        fflush(stderr); _exit(3);
    }).detach();
    if (argc > 1 && !strcmp(argv[1], "cases")) direct_cases();
    else if (argc > 6) rounds(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), (uint64_t)atoi(argv[5]), atof(argv[6]));
    else g_bad_tests++;
    if (g_bad_tests) fprintf(stderr, "%d checks failed\n", g_bad_tests.load());
    fflush(stdout); fflush(stderr);
    _exit(g_bad_tests ? 1 : 0);
}
