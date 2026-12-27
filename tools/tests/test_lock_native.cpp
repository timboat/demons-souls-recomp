/* The unit test of project/ds_lock_native.cpp (NOTES fix 375), run by test_lock_native.py. Made-up guest memory, no game runs and no
 * game data is read. The PPU side of the lock is the real one (libs/sync/cellSync.c and our file, and with LIFTED also the
 * program's own addJob and finishAddJobAndGetNextJob from the build folder of whoever runs this). The SPU side is written here after
 * what images 6, 7 and 8 do: whole 128-byte lines, GETLLAR and PUTLLC, a ticket, a semaphore, one wakes the next.
 *   argument 1 = the ticket lock, 2 = the job queue (LIFTED only), 3 = room for the finished islands (NOTES 485) */
#include "../../project/ds_lock_native.cpp"
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <unistd.h>   // _exit
#endif

typedef std::chrono::steady_clock Clock;
static double seconds(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

/* ------------------------------------------------------------------------------------------------ a small guest */
static const uint32_t MEM = 0x02000000u;
static unsigned char g_bits[1u << 22];
static std::atomic<uint32_t> g_lines{0};
static void coherent(uint64_t a, const void* v, size_t n);
extern "C" {
uint8_t* vm_base;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
static int (*g_fast)(ppu_context*);
void ps3_hle_register_fast(uint32_t nid, int (*fn)(ppu_context*)) { if (nid == 0xD06918C4u) g_fast = fn; }
unsigned long long ps3_qpc_us(void) { return (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count() + 1u; }
/* spu_coherency.c in short */
static std::atomic<int> g_line_lock{0};
void spu_lockline_lock(void) { while (g_line_lock.exchange(1)) { for (int i = 0; g_line_lock; i++) if (i < 100) relax(1); else yield_core(); } }
void spu_lockline_unlock(void) { g_line_lock = 0; }
int spu_coh_is_reserved(uint32_t ea) { return g_bits[ea >> 10] >> (ea >> 7 & 7) & 1; }
void spu_coh_notify_write(uint32_t ea);
/* what the runtime's ppu_memory.h refers to */
uint32_t g_ww_lo, g_ww_hi; int g_resv_store_active; void ps3_ww_report_inline(uint32_t, uint64_t, int) {} void ppu_resv_break_store(uint64_t) {}
/* the runtime's nap: r3 microseconds */
int64_t sys_timer_usleep(ppu_context* c) { std::this_thread::sleep_for(std::chrono::microseconds(c->gpr[3])); return 0; }
int cellSyncMutexTryLock(void* m);
int cellSyncMutexUnlock(void* m);
int cellSyncMutexInitialize(void* m);
#ifdef LIFTED
int vm_inline_ok = 1, vm_inline_st_ok = 1; uint32_t ppu_vm_size = MEM, ppu_hle_inject_base = 0x01FF0000u;
uint32_t g_barrier_sync_watch, g_null_sweep_hi;                       /* g_spu_coh_bits is in cellSync.c's object (selectany) */
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
int ppu_vmx_fma = 0;
#ifdef LIFT_OPT
uint8_t ppu_pgcls[1u << 20];
void ppu_drain_slow(void* c) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
#endif
void ds_toc_check(void*) {}
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
#endif
uint8_t vm_read8(uint64_t a) { return vm_base[(uint32_t)a]; }
uint16_t vm_read16(uint64_t a) { return __builtin_bswap16(__atomic_load_n((uint16_t*)(vm_base + (uint32_t)a), __ATOMIC_RELAXED)); }
uint32_t vm_read32(uint64_t a) { return __builtin_bswap32(__atomic_load_n((uint32_t*)(vm_base + (uint32_t)a), __ATOMIC_RELAXED)); }
uint64_t vm_read64(uint64_t a) { return __builtin_bswap64(__atomic_load_n((uint64_t*)(vm_base + (uint32_t)a), __ATOMIC_RELAXED)); }
/* a store of the PPU takes the way of one to a line an SPU has reserved, always */
void vm_write8(uint64_t a, uint8_t v) { coherent(a, &v, 1); }
void vm_write16(uint64_t a, uint16_t v) { v = __builtin_bswap16(v); coherent(a, &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { v = __builtin_bswap32(v); coherent(a, &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { v = __builtin_bswap64(v); coherent(a, &v, 8); }
}
static void coherent(uint64_t a, const void* v, size_t n)
{
    spu_lockline_lock();
    memcpy(vm_base + (uint32_t)a, v, n);
    if (spu_coh_is_reserved((uint32_t)a)) spu_coh_notify_write((uint32_t)a);
    spu_lockline_unlock();
}

static std::atomic<int> g_bad_tests{0};
#define CHECK(c, ...) do { if (!(c)) { if (g_bad_tests++ < 20) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)
/* a test that never ends is a deadlock or a lost wake-up */
static std::atomic<const char*> g_now{"start"};
static void watch(double limit)
{
    std::thread([limit] { std::this_thread::sleep_for(std::chrono::duration<double>(limit)); fprintf(stderr, "HANG in: %s\n", g_now.load()); fflush(stderr); _exit(3); }).detach();
}
struct Rng { uint64_t s; uint32_t operator()() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); } uint32_t operator()(uint32_t n) { return (*this)() % n; } };
static void busy(double us) { const Clock::time_point t = Clock::now(); while (seconds(t) * 1e6 < us) relax(4); }

/* ------------------------------------------------------------------------------------------------ an SPU thread */
struct Spu;
static Spu* g_spu[8];
struct Spu {
    alignas(128) uint8_t line[128], was[128];
    uint32_t ea = 0; bool held = false; Rng r{1}; int id = 0;
    void getllar(uint32_t a)
    {
        a &= ~127u;
        spu_lockline_lock();
        g_bits[a >> 10] |= (unsigned char)(1u << (a >> 7 & 7));
        memcpy(line, vm_base + a, 128); memcpy(was, line, 128);
        ea = a; held = true;
        spu_lockline_unlock();
    }
    bool putllc()
    {
        spu_lockline_lock();
        const bool ok = held && !memcmp(vm_base + ea, was, 128);
        if (ok) { memcpy(vm_base + ea, line, 128); held = false; spu_coh_notify_write(ea); }
        held = false;
        spu_lockline_unlock();
        return ok;
    }
    uint16_t h(uint32_t a) const { return (uint16_t)(line[a & 127] << 8 | line[(a & 127) + 1]); }
    void h(uint32_t a, uint16_t v) { line[a & 127] = (uint8_t)(v >> 8); line[(a & 127) + 1] = (uint8_t)v; }
    static void pause(int i) { if (i < 200) relax(8); else yield_core(); }
    /* 0x11CC8 of image 7: a ticket, then wait for the number, then the line written once unchanged */
    uint16_t take(uint32_t lock)
    {
        uint16_t mine;
        do { getllar(lock); mine = h(lock + 2); h(lock + 2, (uint16_t)(mine + 1)); } while (!putllc());
        for (int i = 0;; i++) {
            getllar(lock);
            const uint16_t ahead = (uint16_t)(mine - h(lock)), out = (uint16_t)(h(lock + 2) - h(lock));
            CHECK(ahead < out && out <= 8, "the SPU sees an impossible lock: served %u, handed out %u, mine %u", h(lock), h(lock + 2), mine);
            if (!ahead && putllc()) return mine;
            pause(i);
        }
    }
    void release(uint32_t lock) { do { getllar(lock); h(lock, (uint16_t)(h(lock) + 1)); } while (!putllc()); }
    void sem_post(uint32_t w) { do { getllar(w); h(w + 2, (uint16_t)(h(w + 2) + 1)); } while (!putllc()); }
    bool sem_wait(uint32_t w, const std::atomic<bool>& end)
    {
        for (int i = 0;; i++) {
            getllar(w);
            const uint16_t v = h(w + 2);
            if (v) { h(w + 2, (uint16_t)(v - 1)); if (putllc()) return true; continue; }
            if (end) return false;
            pause(i);
        }
    }
};
extern "C" void spu_coh_notify_write(uint32_t a) { for (Spu* s : g_spu) if (s && s->held && s->ea == (a & ~127u)) s->held = false; }
#ifndef _WIN32   /* Windows: ppu_memory.h aliases it to the one above at link time */
extern "C" void spu_coh_notify_write_ppu(uint32_t a) { spu_coh_notify_write(a); }
#endif

/* ------------------------------------------------------------------------------------------------ a PPU thread at a critical section */
static const uint32_t CS = 0x00100000u, LOOP = 0x00200014u, OTHER = 0x00200104u, LOOP2 = 0x00200204u, GIVEUP = 0x00200314u;
static std::mutex g_lw;                                            /* the lwmutex at cs + 0x10 */
static std::atomic<unsigned long long> g_sleeps{0};
static void guest_text()
{
    /* sc; mr r3,r29; bl; [the return address] ld; li; cmpwi; li; bne to the sc */
    const uint32_t loop[8] = { 0x44000002u, 0x7FA3EB78u, 0x48000001u, 0xE8410028u, 0x3960008Du, 0x2F830000u, 0x38600001u, 0x409EFFE4u };
    /* mr r3,r29; bl; [the return address] ld; li; cmpwi; li; beq out; sc; b to the mr */
    const uint32_t loop2[9] = { 0x7FA3EB78u, 0x48000001u, 0xE8410028u, 0x3960008Du, 0x2F830000u, 0x38600001u, 0x419E0070u, 0x44000002u, 0x4BFFFFE0u };
    const uint32_t once[5] = { 0xE8410028u, 0x2F830000u, 0x409E0010u, 0x38000001u, 0x60000000u };
    for (uint32_t i = 0; i < 8; i++) for (uint32_t a : { LOOP, 0x010CF834u, 0x010D000Cu }) vm_write32(a - 12 + 4 * i, loop[i]);
    for (uint32_t i = 0; i < 9; i++) vm_write32(LOOP2 - 8 + 4 * i, loop2[i]);
    for (uint32_t i = 0; i < 5; i++) vm_write32(OTHER + 4 * i, once[i]);
    /* tries that sleep and then give up, one change each: they must not be taken over */
    for (uint32_t k = 0; k < 5; k++) {
        for (uint32_t i = 0; i < 9; i++) vm_write32(GIVEUP + 0x40 * k - 8 + 4 * i, loop2[i]);
        for (uint32_t i = 0; k < 2 && i < 8; i++) vm_write32(GIVEUP + 0x40 * k - 12 + 4 * i, loop[i]);
    }
    vm_write32(GIVEUP + 0x00 + 16, 0x409E0020u);                   /* bne to somewhere else */
    vm_write32(GIVEUP + 0x40 - 12, 0x60000000u);                   /* no sc where the bne goes */
    vm_write32(GIVEUP + 0x80 + 24, 0x4BFFFFC0u);                   /* a branch to further back, over a counter */
    vm_write32(GIVEUP + 0xC0 + 24, 0x38600000u);                   /* return 0 after the sleep */
    vm_write32(GIVEUP + 0x100 + 16, 0x409E0070u);                  /* sleeps after a success */
}
static int try_lock(ppu_context* c)                                /* ps3_hle_call for this import */
{
    if (g_fast && g_fast(c)) return 1;
    c->gpr[3] = (uint64_t)(int64_t)cellSyncMutexTryLock((void*)(uintptr_t)(uint32_t)c->gpr[3]);
    return 0;
}
static void enter(uint32_t cs, uint64_t me)
{
    g_lw.lock();
    ppu_context c; memset(&c, 0, sizeof c); c.thread_id = me;
    for (;;) { c.gpr[3] = cs; c.lr = LOOP; try_lock(&c); if (!c.gpr[3]) break; g_sleeps++; std::this_thread::sleep_for(std::chrono::microseconds(1)); }
    vm_write64(cs + 8, me); vm_write32(cs + 4, 1);
}
static void leave(uint32_t cs)
{
    vm_write32(cs + 4, 0); vm_write64(cs + 8, ~0ull);
    cellSyncMutexUnlock((void*)(uintptr_t)cs);
    g_lw.unlock();
}
static Switches& set() { return const_cast<Switches&>(sw()); }
static uint32_t lock_word() { return vm_read32(CS); }
static void new_cs(uint16_t at) { memset(g_bits, 0, sizeof g_bits); vm_write32(CS, (uint32_t)at << 16 | at); vm_write32(CS + 4, 0); vm_write64(CS + 8, ~0ull); }

static int g_inside; static unsigned long long g_total;            /* plain on purpose: only the lock protects them */
static void inside(Rng& r)
{
    CHECK(g_inside == 0, "two threads inside"); g_inside = 1; g_total++;
    if (!r(8)) busy(r(6));
    CHECK(g_inside == 1, "two threads inside"); g_inside = 0;
}

static void contended(int mode, int spus, int ppus, int rounds)
{
    set().ticket = mode; set().log = mode == 2;
    new_cs(0xFF00);                                                /* the 16-bit numbers run over */
    g_total = 0; g_sleeps = 0; g_inside = 0;
    std::atomic<bool> stop{false};
    std::atomic<unsigned long long> spu_rounds{0};
    std::vector<std::thread> t;
    std::vector<Spu> s((size_t)spus);
    double longest = 0; const Clock::time_point t0 = Clock::now();
    for (int i = 0; i < spus; i++) { s[(size_t)i].id = i; s[(size_t)i].r.s = 77 + (uint64_t)i; g_spu[i] = &s[(size_t)i]; }
    for (int i = 0; i < spus; i++) t.emplace_back([&, i] { Spu& x = s[(size_t)i]; while (!stop) { x.take(CS); inside(x.r); x.release(CS); spu_rounds++; if (!x.r(4)) busy(x.r(4)); } });
    std::vector<std::thread> p;
    std::mutex m;
    for (int i = 0; i < ppus; i++) p.emplace_back([&, i] {
        Rng r{1000 + (uint64_t)i}; double top = 0;
        for (int k = 0; k < rounds; k++) {
            const Clock::time_point a = Clock::now();
            enter(CS, 0x100 + (uint64_t)i);
            const double w = seconds(a); if (w > top) top = w;
            inside(r); leave(CS);
            if (!r(3)) busy(r(5));
            /* in turn on two cores that others keep busy, every hand-over can cost a time slice: then fewer rounds do */
            if (stop || seconds(t0) > 8) break;
        }
        std::lock_guard<std::mutex> g(m); if (top > longest) longest = top;
    });
    /* the game's own way may never get in while five others queue: after a second they stop */
    if (mode == 0) { std::this_thread::sleep_for(std::chrono::seconds(1)); stop = true; }
    for (auto& x : p) x.join();
    const double took = seconds(t0);
    stop = true;
    for (auto& x : t) x.join();
    for (Spu*& x : g_spu) x = nullptr;
    const uint32_t w = lock_word();
    CHECK(freed_of(w) == order_of(w), "the lock is not free at the end: %08X", w);
    CHECK((uint16_t)(freed_of(w) - 0xFF00) == (uint16_t)g_total, "%llu rounds, the lock counted %u", g_total, (uint16_t)(freed_of(w) - 0xFF00));
    if (mode) CHECK(g_sleeps == 0, "the call came back without the lock");
    if (mode == 2) CHECK(g_bad == 0, "%llu wrong turns", g_bad.load());
    printf("ticket=%d, %d SPU and %d PPU threads: %.2f s, %llu rounds, %llu of them the PPU's, %llu sleeps, longest wait of the PPU %.2f ms\n", mode, spus, ppus, took,
           g_total, g_total - spu_rounds, g_sleeps.load(), longest * 1e3);
}

static void ticket_tests()
{
    ppu_context c; memset(&c, 0, sizeof c);
    auto call = [&](uint32_t ea, uint32_t lr) { c.gpr[3] = ea; c.lr = lr; return ds_lock_try(&c); };
    g_now = "single calls";
    CHECK(g_fast == ds_lock_try, "the handler is not registered");
    set().rest = 0;                                                /* its own test is below; a busy PC would start it in the others */
    set().ticket = 0; new_cs(5);
    CHECK(!call(CS, LOOP) && lock_word() == 0x00050005u && c.gpr[3] == CS, "off: touched something");
    set().ticket = 2; set().log = 1;
    CHECK(call(CS, LOOP) && !c.gpr[3] && lock_word() == 0x00050006u, "a free lock: %08X", lock_word());
    new_cs(0xFFFF);
    CHECK(call(CS, LOOP) && lock_word() == 0xFFFF0000u, "the number runs over: %08X", lock_word());
    Spu w; g_spu[0] = &w; new_cs(5); w.getllar(CS);                /* an SPU that watches the line hears of the ticket */
    CHECK(call(CS, LOOP) && !w.held && !w.putllc(), "the SPU's reservation is still there");
    g_spu[0] = nullptr;
    new_cs(5);                                                     /* the same word as TryLock leaves */
    CHECK(cellSyncMutexTryLock((void*)(uintptr_t)CS) == 0 && lock_word() == 0x00050006u, "TryLock: %08X", lock_word());
    new_cs(5);
    CHECK(!call(CS, OTHER) && lock_word() == 0x00050005u, "another kind of call was taken over");
    CHECK(!call(CS, OTHER) && !call(0, LOOP) && !call(CS + 2, LOOP) && !call(CS, 0) && !call(CS, LOOP + 1) && lock_word() == 0x00050005u, "a call it must not take");
    for (uint32_t k = 0; k < 5; k++) CHECK(!call(CS, GIVEUP + 0x40 * k) && !call(CS, GIVEUP + 0x40 * k) && lock_word() == 0x00050005u, "a try that gives up was taken over, %u", k);
    CHECK(call(CS, LOOP2) && lock_word() == 0x00050006u, "the loop's other form was not taken over");

    g_now = "a holder that keeps it for 6 ms";
    new_cs(9);
    Spu s; g_spu[0] = &s;
    s.take(CS);
    std::atomic<int> in{0};
    std::thread p([&] { enter(CS, 1); in = 1; leave(CS); });
    while (lock_word() != 0x0009000Bu && !in) yield_core();        /* it has its number: on a busy PC that may take longer than 6 ms */
    std::this_thread::sleep_for(std::chrono::milliseconds(6));
    CHECK(!in && lock_word() == 0x0009000Bu, "it does not wait: %08X", lock_word());
    s.release(CS); p.join();
    CHECK(lock_word() == 0x000B000Bu, "after it: %08X", lock_word());

    /* an SPU's release is a copy of 128 bytes, and the lock word is at its front: the call may come back only after the last byte. The
     * copy is made slow here, and it carries a new value at its end. */
    g_now = "a release that is copied slowly";
    for (int k = 0; k < 20; k++) {
        new_cs(9); vm_write32(CS + 0x7C, 1); s.take(CS); in = 0;
        std::thread u([&] { ppu_context x; memset(&x, 0, sizeof x); x.gpr[3] = CS; x.lr = LOOP; ds_lock_try(&x); in = (int)vm_read32(CS + 0x7C); });
        while (lock_word() != 0x0009000Bu) yield_core();
        if (k & 1) std::this_thread::sleep_for(std::chrono::milliseconds(3));      /* it naps by now */
        spu_lockline_lock();
        memcpy(s.line, vm_base + CS, 128); s.h(CS, 10); s.line[0x7F] = 2;
        memcpy(vm_base + CS, s.line, 16); busy(500); memcpy(vm_base + CS + 16, s.line + 16, 112);
        spu_lockline_unlock();
        u.join();
        CHECK(in == 2, "round %d: back in the middle of the SPU's copy", k);
    }

    g_now = "made new while waiting";
    for (uint32_t at : { 9u, 0xFFFFu }) {                          /* the second one waits with number 0, which is served after that */
        const unsigned long long again = g_again;
        new_cs((uint16_t)at); s.take(CS); in = 0;
        std::thread q([&] { enter(CS, 1); in = 1; leave(CS); });
        while (lock_word() != (at << 16 | (uint16_t)(at + 2))) yield_core();
        cellSyncMutexInitialize((void*)(uintptr_t)CS);
        q.join();
        CHECK(in == 1 && lock_word() == 0x00010001u && g_again == again + 1, "made new: %08X, %llu", lock_word(), g_again - again);
    }
    g_spu[0] = nullptr;

    g_now = "mode 2 finds a wrong owner";
    new_cs(3); vm_write64(CS + 8, 0x777); vm_write32(CS + 4, 1);
    const unsigned long long bad = g_bad;
    CHECK(call(CS, LOOP) && g_bad == bad + 1, "not found");
    g_bad = 0;

    g_now = "turns that take too long";
    auto slow = [&](int ms) {                                      /* one wait of that length */
        new_cs(9); s.take(CS); g_spu[0] = &s;
        std::thread u([&] { ppu_context x; memset(&x, 0, sizeof x); x.gpr[3] = CS; x.lr = LOOP; ds_lock_try(&x); });
        while (lock_word() != 0x0009000Bu) yield_core();
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        s.release(CS); u.join(); g_spu[0] = nullptr;
    };
    slow(30);
    CHECK(!g_rests && !resting(), "off, and it rests");
    set().rest = 1;
    slow(30);
    CHECK(g_rests == 1 && resting(), "30 ms and it goes on in turn");
    new_cs(5);
    CHECK(!call(CS, LOOP) && lock_word() == 0x00050005u && c.gpr[3] == CS, "a call while it rests: %08X", lock_word());
    const unsigned long long until = g_rest_until;
    CHECK(until > ps3_qpc_us() + 5000000ull && until < ps3_qpc_us() + 10000000ull, "the first rest is not 10 s");
    g_rest_until = 1;                                              /* it is over */
    CHECK(call(CS, LOOP) && lock_word() == 0x00050006u && !g_rest_until, "after it: %08X", lock_word());
    slow(30);
    CHECK(g_rests == 2 && g_rest_until > ps3_qpc_us() + 15000000ull && g_rest_until < ps3_qpc_us() + 20000000ull, "the second rest is not 20 s");
    g_rest_until = 0;
    long_wait(ps3_qpc_us() + 1000000000ull, 9999);                 /* long after: not enough, and then enough for 10 s again */
    CHECK(g_rests == 2 && !g_rest_until, "9.999 ms are enough");
    long_wait(ps3_qpc_us() + 1000000000ull, 600);
    CHECK(g_rests == 3 && g_rest_until < ps3_qpc_us() + 1010000001ull, "not back to 10 s");
    g_rest_until = 0;
    for (int i = 1; i <= 100; i++) long_wait(ps3_qpc_us() + 3000000000ull + 100000ull * (unsigned)i, 1500);       /* 1.5% of the time */
    CHECK(g_rests == 3, "1.5%% of the time is too long");
    set().rest = 0;

    g_now = "contended, the game's own way";  contended(0, 5, 1, 4000);
    g_now = "contended, in turn";             contended(1, 5, 1, 4000);
    g_now = "contended, checked";             contended(2, 5, 2, 2000);
    g_now = "contended, one SPU thread";      contended(2, 1, 1, 4000);
}

/* ------------------------------------------------------------------------------------------------ the job queue */
#ifdef LIFTED
extern void func_010CE738(ppu_context*);
extern void func_010CF7A8(ppu_context*);
extern void func_010CFEE0(ppu_context*);
extern void func_010D4808(ppu_context*);
#ifndef PHYS_ROUNDS_TEST
extern "C" int ds_phys_quiet(uint32_t, int) { return 0; }           /* fix 459's hook in the same functions, off; test_phys_rounds.cpp has the real one */
#endif
static const uint32_t QUEUE = CS, CTRL = 0x00101000u, SEM = 0x00102000u, SEMW = 0x00102800u, OPD = 0x00103000u, DATA = 0x00110000u, TLS = 0x00180000u, STACKS = 0x00300000u;
static const uint32_t ROOM = 512;
static std::atomic<uint32_t> g_heap{0x00400000u};

static void ret(ppu_context*) {}
void func_010D49D0(ppu_context* c) { c->gpr[3] = c->thread_id; }
void func_016BB244(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); g_lw.lock(); c->gpr[3] = 0; }
void func_016BB264(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); g_lw.unlock(); c->gpr[3] = 0; }
void func_016B88A4(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); try_lock(c); }
void func_016B8884(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); c->gpr[3] = (uint64_t)(int64_t)cellSyncMutexUnlock((void*)(uintptr_t)(uint32_t)c->gpr[3]); }
void func_00011720(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); memmove(vm_base + (uint32_t)c->gpr[3], vm_base + (uint32_t)c->gpr[4], (size_t)c->gpr[5]); }
void func_0109BE18(ppu_context* c) { memmove(vm_base + (uint32_t)c->gpr[3], vm_base + (uint32_t)c->gpr[4], (size_t)c->gpr[5]); }
void func_010A7648(ppu_context* c) { c->gpr[3] = g_heap.fetch_add(((uint32_t)c->gpr[4] + 127u) & ~127u); }
void func_010A7A50(ppu_context* c) {}
void func_010D43E8(ppu_context*) { fprintf(stderr, "the PPU thread wants to sleep\n"); abort(); }
void func_010CE568(ppu_context*) { abort(); }
extern "C" uint64_t ppu_timebase_now(void) { return 0; }
extern "C" void lv2_syscall(ppu_context* c)
{
    CHECK((uint32_t)c->gpr[11] == 0x8Du && (uint32_t)c->gpr[3] == 1u, "syscall %X", (uint32_t)c->gpr[11]);
    g_sleeps++; std::this_thread::sleep_for(std::chrono::microseconds(1));
}
extern "C" int ppu_stwcx32(uint64_t ea, uint32_t expected, uint32_t val)
{
    spu_lockline_lock();
    const bool ok = vm_read32(ea) == expected;
    if (ok) { val = __builtin_bswap32(val); memcpy(vm_base + (uint32_t)ea, &val, 4); spu_coh_notify_write((uint32_t)ea); }
    spu_lockline_unlock();
    return ok;
}
/* func_0121D0A0 for a collide entry: r5 the entry, r6 what the taker gets; 1 = the rest goes back */
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void be16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static bool cut(uint8_t* entry, uint8_t* out)                      /* + 0x20: the number of the first part, ours */
{
    memcpy(out, entry, 128);
    const uint16_t n = be16(entry + 0x14), per = be16(entry + 0x16);
    if (be16(entry) != 0xD || per >= n) return false;
    be16(entry + 0x14, (uint16_t)(n - per)); be32(entry + 0x20, be32(entry + 0x20) + per);
    be16(out + 0x14, per);
    return true;
}
extern "C" void ps3_indirect_call(ppu_context* c)
{
    CHECK((uint32_t)c->ctr == 0x0121D0A0u, "call of %08X", (uint32_t)c->ctr);
    c->gpr[3] = cut(vm_base + (uint32_t)c->gpr[5], vm_base + (uint32_t)c->gpr[6]);
}

static std::vector<std::atomic<uint8_t>> g_done(1u << 20);
static std::atomic<uint32_t> g_left{0};
static void work(const uint8_t* job, Rng& r, double us)
{
    const uint32_t first = be32(job + 0x20), n = be16(job + 0x14);
    CHECK(n && n <= be16(job + 0x16), "a task of %u parts", n);
    busy(us * (0.5 + r(100) / 100.0));
    for (uint32_t i = 0; i < n; i++) CHECK(!g_done[first + i]++, "part %u twice", first + i);
    g_left -= n;
}
/* 0x10E90 of image 7, for a collide thread: lock and control block, look, take a share or sleep */
static bool spu_next(Spu& s, uint8_t* job, const std::atomic<bool>& end)
{
    for (;;) {
        uint8_t ctl[128];
        s.take(QUEUE);
        memcpy(ctl, vm_base + CTRL, 128);
        uint8_t* q = ctl + 0x64;
        const uint32_t count = be32(q + 0x10), asleep = be32(ctl + 8);
        if (count) {
            uint8_t entry[128]; uint32_t head = be32(q + 8); const uint32_t room = be32(q + 4);
            memcpy(entry, vm_base + be32(q) + head * 128u, 128);
            if (cut(entry, job)) coherent(be32(q) + head * 128u, entry, 128);      /* the rest stays in front */
            else { head = head + 1 == room ? 0 : head + 1; be32(q + 8, head); be32(q + 0x10, count - 1); }
            be32(ctl, be32(ctl) + 1);
            const bool wake = be32(q + 0x10) && asleep;
            if (wake) be32(ctl + 8, asleep - 1);
            coherent(CTRL, ctl, 128);
            if (wake) s.sem_post(SEMW);
            s.release(QUEUE);
            return true;
        }
        be32(ctl + 8, asleep + 1);
        coherent(CTRL, ctl, 128);
        s.release(QUEUE);
        if (!s.sem_wait(SEMW, end)) return false;
    }
}

static ppu_context ppu(int id)
{
    ppu_context c; memset(&c, 0, sizeof c);
    c.thread_id = 0x100 + (uint64_t)id; c.gpr[1] = STACKS + 0x8000u * (uint32_t)(id + 1) - 0x100; c.gpr[2] = 0x019B5040u; c.gpr[13] = TLS + 0x8000u + 0x10000u * (uint32_t)id; c.lr = 0x12345678;
    for (int i = 14; i < 32; i++) c.gpr[i] = 0x1111000000000000ull + (uint64_t)i;
    return c;
}
static void run(ppu_context& c, void (*fn)(ppu_context*))
{
    const ppu_context k = c;
    fn(&c);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(&c); }
    for (int i = 0; i < 32; i++) if (i == 1 || i == 2 || i > 12) CHECK(c.gpr[i] == k.gpr[i], "r%d changed: %llX", i, (unsigned long long)c.gpr[i]);
}
static void new_queue(int policy)
{
    memset(vm_base + CS, 0, 0x100000);
    new_cs(0);
    guest_text();
    vm_write32(QUEUE + 0x38, CTRL); vm_write32(QUEUE + 0x5C, OPD); vm_write32(QUEUE + 0x74, SEM); vm_write32(QUEUE + 0x68, SEM + 0x100); vm_write32(QUEUE + 0x6C, SEM + 0x200);
    vm_write32(SEM + 4, SEMW); vm_write32(SEM + 0x104, SEMW + 0x80); vm_write32(SEM + 0x204, SEMW + 0x100);
    vm_write32(OPD, 0x0121D0A0); vm_write32(OPD + 4, 0x019B5040);
    for (int i = 0; i < 4; i++) { const uint32_t t = TLS + 0x8000u + 0x10000u * (uint32_t)i; vm_write32(t - 28096, TLS + 0x10); vm_write32(t - 28100, TLS + 0x80); }
    vm_write32(CTRL, 1000000);                                     /* jobs in work: never 0, nobody says "all done" */
    for (uint32_t q = 0; q < 5; q++) { vm_write32(CTRL + 0x14 + 20 * q, DATA + 0x10000u * q); vm_write32(CTRL + 0x18 + 20 * q, ROOM); }
    ppu_context c = ppu(0); c.gpr[3] = QUEUE; c.gpr[4] = (uint64_t)policy;
    run(c, func_010CE738);
}
static uint32_t make_job(ppu_context& c, uint32_t type, uint32_t first, uint32_t n, uint32_t per)
{
    const uint32_t j = STACKS + 0x8000u * (uint32_t)(c.thread_id - 0xFF) - 0x80;
    memset(vm_base + j, 0, 128);
    vm_write16(j, (uint16_t)type); vm_write16(j + 0x14, (uint16_t)n); vm_write16(j + 0x16, (uint16_t)per); vm_write32(j + 0x20, first);
    return j;
}
static void add(ppu_context& c, uint32_t job, int front, int id) { c.gpr[3] = QUEUE; c.gpr[4] = job; c.gpr[5] = (uint64_t)!front; c.gpr[6] = (uint64_t)id; run(c, func_010CF7A8); }
/* finishAddJobAndGetNextJob(queue, id, front or back, thread type, job in and out, do not sleep): 0 = got a job, now in `job` */
static uint32_t add_and_next(ppu_context& c, uint32_t job, int front, int id)
{
    c.gpr[3] = QUEUE; c.gpr[4] = (uint64_t)id; c.gpr[5] = (uint64_t)!front; c.gpr[6] = 0; c.gpr[7] = job; c.gpr[8] = 1;
    run(c, func_010CFEE0);
    return (uint32_t)c.gpr[3];
}

/* one call at a time: what the switch changes, and that it changes nothing else */
static void one_call(int wake, int asleep, int n, int per, uint32_t type, int id, int waiting_wakes, bool finish, uint32_t* sem, uint32_t* left, std::vector<uint8_t>* rest)
{
    set().wake = wake;
    new_queue(0);
    vm_write32(CTRL + 8, (uint32_t)asleep); vm_write32(SEMW, (uint32_t)waiting_wakes);
    ppu_context c = ppu(0);
    const uint32_t j = make_job(c, type, 0, (uint32_t)n, (uint32_t)per);
    if (finish) add_and_next(c, j, 0, id); else add(c, j, 0, id);
    *sem = vm_read32(SEMW); *left = vm_read32(CTRL + 8);
    vm_write32(SEMW, 0); vm_write32(CTRL + 8, 0);
    rest->assign(vm_base + CS, vm_base + CS + 0x80000);
}
static void single_adds()
{
    int cases = 0;
    for (int asleep = 0; asleep <= 5; asleep++) for (int n : { 1, 4, 5, 8, 9, 40 }) for (int per : { 0, 4, 100 }) for (uint32_t type : { 0xDu, 9u }) for (int id : { 4, 3, 0 }) for (int pending : { 0, 2 }) for (int fin : { 0, 1 }) {
        if (fin && !per) continue;
        uint32_t s0, l0, s1, l1, s2, l2; std::vector<uint8_t> r0, r1, r2;
        one_call(0, asleep, n, per, type, id, pending, fin, &s0, &l0, &r0);
        one_call(1, asleep, n, per, type, id, pending, fin, &s1, &l1, &r1);
        one_call(2, asleep, n, per, type, id, pending, fin, &s2, &l2, &r2);
        CHECK(s0 + l0 == (uint32_t)(asleep + pending) && s1 + l1 == s0 + l0, "a wake was lost or made up: %u + %u, %u + %u", s0, l0, s1, l1);
        CHECK(s2 == s0 && l2 == l0, "counting changed something");
        CHECK(r0 == r1 && r0 == r2, "the queue differs (asleep %d, parts %d of %d, type %X, queue %d, finish %d)", asleep, n, per, type, id, fin);
        int parts = n;
        if (fin && per < n && type == 0xD) parts -= per;           /* it took the first share itself */
        else if (fin) parts = 0;
        const int tasks = parts <= 0 ? 0 : type == 0xD && per ? (parts + per - 1) / per : 1;
        int expect = (int)s0;
        if (id == 4 && tasks && s0 != (uint32_t)pending) { const int open = tasks - (int)s0, more = open < (int)l0 ? open : (int)l0; if (more > 0) expect += more; }
        CHECK((int)s1 == expect, "asleep %d, parts %d of %d, type %X, queue %d, on the way %d, finish %d: %u wakes, wanted %d", asleep, n, per, type, id, pending, fin, s1, expect);
        cases++;
    }
    printf("%d single calls of addJob and finishAddJobAndGetNextJob: the same queue, no wake lost or made up\n", cases);
}
static void orders()
{
    uint8_t t[3][0x20];
    for (int p = 0; p < 3; p++) { set().order = 0; new_queue(p); memcpy(t[p], vm_base + QUEUE + 0x3C, 0x20); }
    CHECK(!memcmp(t[0], "\4\0\3\1\4", 5) && !memcmp(t[1], "\4\0\1\3\4", 5), "the policies are not what the notes say");
    for (int p = 0; p < 3; p++) { set().order = 1; new_queue(p); CHECK(!memcmp(vm_base + QUEUE + 0x3C, t[p ? p : 1], 0x20), "policy %d", p); }
    CHECK(!memcmp(t[0] + 0x12, t[1] + 0x12, 0x0E), "the SPU threads' order changed");
    set().order = 0;
    printf("DES_JOBS_ORDER: policy 0 becomes the program's own policy 1, 1 and 2 stay\n");
}
/* whole rounds with five SPU threads: islands come in, every part is done once, everybody goes to sleep, again */
static void rounds(int ticket, int wake, int ppus, int n_rounds, uint64_t seed)
{
    set().ticket = ticket; set().log = ticket == 2; set().wake = wake; g_sleeps = 0;
    new_queue(0);
    for (auto& d : g_done) d = 0;
    std::atomic<bool> end{false};
    std::vector<Spu> s(5);
    std::vector<std::thread> t;
    for (int i = 0; i < 5; i++) { s[(size_t)i].id = i; s[(size_t)i].r.s = seed + (uint64_t)i; g_spu[i] = &s[(size_t)i]; }
    for (int i = 0; i < 5; i++) t.emplace_back([&, i] { uint8_t job[128]; while (spu_next(s[(size_t)i], job, end)) work(job, s[(size_t)i].r, 8); });
    std::atomic<uint32_t> next{0};
    const Clock::time_point t0 = Clock::now();
    std::atomic<int> gate{0};
    std::vector<std::thread> p;
    double working = 0; std::mutex m;
    for (int id = 0; id < ppus; id++) p.emplace_back([&, id] {
        Rng r{seed * 31 + (uint64_t)id}; ppu_context c = ppu(id);
        for (int k = 0; k < n_rounds; k++) {
            const Clock::time_point a = Clock::now();
            const int islands = 1 + (int)r(4);
            for (int i = 0; i < islands; i++) {
                const uint32_t n = 1 + r(r(3) ? 12 : 90), first = next.fetch_add(n);
                g_left += n;
                const uint32_t j = make_job(c, 0xD, first, n, 4);
                if (r(2)) add(c, j, (int)r(2), 4);
                else for (uint32_t got = add_and_next(c, j, (int)r(2), 4);; ) {
                    if (got) break;                                /* 0: a share for this thread */
                    uint8_t job[128]; memcpy(job, vm_base + j, 128); work(job, r, 8);
                    break;
                }
                if (!r(3)) busy(r(30));
            }
            if (id == 0 || ppus == 1) {
                while (g_left) yield_core();                       /* the end of a step */
                if (ppus == 1 && !r(4)) {                          /* everybody asleep: the counts must be whole again */
                    for (int i = 0; vm_read32(CTRL + 8) != 5; i++) yield_core();
                    CHECK(vm_read32(SEMW) == 0, "wakes left over: %u", vm_read32(SEMW));
                }
            }
            std::lock_guard<std::mutex> g(m); working += seconds(a);
        }
    });
    for (auto& x : p) x.join();
    while (g_left) yield_core();
    while (vm_read32(CTRL + 8) != 5) yield_core();
    CHECK(vm_read32(SEMW) == 0 && vm_read32(CTRL + 0x74) == 0, "left over: %u wakes, %u entries", vm_read32(SEMW), vm_read32(CTRL + 0x74));
    end = true;
    for (auto& x : t) x.join();
    for (Spu*& x : g_spu) x = nullptr;
    const uint32_t w = lock_word(), parts = next;
    CHECK(freed_of(w) == order_of(w), "the lock is not free at the end: %08X", w);
    for (uint32_t i = 0; i < parts; i++) if (g_done[i] != 1) { CHECK(false, "part %u done %d times", i, (int)g_done[i]); break; }
    printf("queue, ticket=%d wake=%d, %d PPU: %d rounds, %u parts, %.2f s, %llu sleeps of the PPU\n", ticket, wake, ppus, n_rounds, parts, seconds(t0), g_sleeps.load());
}
static void queue_tests()
{
#ifdef LIFT_OPT
    for (uint32_t a = CS; a < CS + 0x10000; a += 0x1000) ppu_pgcls[a >> 12] = 2;      /* pages with SPU lines: the slow store */
#endif
    set().ticket = 1;
    g_now = "the order of the queues"; orders();
    g_now = "single calls";            single_adds();
    g_now = "rounds, all off";         rounds(0, 0, 1, 250, 5);
    g_now = "rounds, ticket";          rounds(2, 0, 1, 1200, 6);
    g_now = "rounds, ticket + wake";   rounds(2, 1, 1, 1200, 7);
    g_now = "rounds, wake alone";      rounds(0, 1, 1, 250, 8);
    g_now = "rounds, two PPU threads"; rounds(2, 1, 2, 800, 9);
}
#endif

/* ------------------------------------------------------------------------------ room for the finished islands (NOTES 485) */
static const uint32_t RQ = 0x01F00000u, RD = 0x01F01000u, RING = 0x01F02000u;     /* queue, its control block, room for the entries */
static unsigned g_reserved; static uint32_t g_reserve_n;
/* stands for the game's own func_010CF180: longer (powers of two), what is in it stays, and every volatile register is another one after it */
static void fake_reserve(ppu_context* c)
{
    g_reserved++; g_reserve_n = (uint32_t)c->gpr[4];
    CHECK((uint32_t)c->gpr[3] == RQ && c->lr == 0x0121D384u, "called with %08X, lr %08X", (uint32_t)c->gpr[3], (uint32_t)c->lr);
    const uint32_t cap = vm_read32(RD + 0x18), head = vm_read32(RD + 0x1C), n = vm_read32(RD + 0x24);
    uint32_t want = cap; while (want < g_reserve_n) want *= 2;
    std::vector<uint32_t> keep; for (uint32_t i = 0; i < n; i++) keep.push_back(vm_read32(RING + (head + i) % cap * 4));
    for (uint32_t i = 0; i < n; i++) vm_write32(RING + i * 4, keep[i]);
    vm_write32(RD + 0x18, want); vm_write32(RD + 0x1C, 0); vm_write32(RD + 0x20, n);
    for (int i = 0; i < 13; i++) c->gpr[i] = 0xDEAD0000u + i;
    for (int i = 0; i < 14; i++) c->fpr[i] = -1.0;
    memset(&c->vr[0], 0xEE, 20 * sizeof c->vr[0]);
    c->lr = c->ctr = 0xBAD; c->cr = 0xBAD; c->xer = 0xBAD;
}
/* an SPU's way to add an entry: it does not look whether there is room */
static void spu_push(uint32_t job)
{
    const uint32_t cap = vm_read32(RD + 0x18), tail = vm_read32(RD + 0x20);
    vm_write32(RING + tail * 4, job); vm_write32(RD + 0x20, (tail + 1) % cap); vm_write32(RD + 0x24, vm_read32(RD + 0x24) + 1);
}
static uint32_t ppu_take()
{
    const uint32_t cap = vm_read32(RD + 0x18), head = vm_read32(RD + 0x1C), j = vm_read32(RING + head * 4);
    vm_write32(RD + 0x1C, (head + 1) % cap); vm_write32(RD + 0x24, vm_read32(RD + 0x24) - 1);
    return j;
}
static void room_tests()
{
    static ppu_context c, was;
    auto fresh = [](uint32_t head) { vm_write32(RQ + 0x38, RD); vm_write32(RD + 0x18, 128); vm_write32(RD + 0x1C, head); vm_write32(RD + 0x20, head); vm_write32(RD + 0x24, 0); g_reserved = 0; };
    for (int with = 0; with < 2; with++) for (uint32_t islands : { 20u, 90u, 91u, 128u, 141u, 400u, 0x4000u, 0x4001u }) {
        g_now = with ? "room for the islands" : "no room for the islands";
        fresh(100);
        for (uint32_t i = 1; i <= 10; i++) spu_push(i);            /* waiting already, over the end of the ring */
        for (int i = 0; i < 32; i++) { c.gpr[i] = 0x1111111100000000ull + i; c.fpr[i] = i + 0.5; memset(&c.vr[i], i + 1, sizeof c.vr[i]); }
        c.lr = 0x1234; c.ctr = 0x55; c.cr = 0x24428842u; c.xer = 0x20000000u; was = c;
        if (with) ds_jobs_room(&c, fake_reserve, RQ, islands);
        CHECK(!memcmp(&c, &was, sizeof c), "%u islands: the registers are not as before", islands);
        const bool call = with && islands > 90 && islands <= 0x4000;
        CHECK(g_reserved == (call ? 1u : 0u), "%u islands: %u calls", islands, g_reserved);
        if (call) CHECK(vm_read32(RD + 0x18) >= islands + 10, "%u islands: room for %u", islands, vm_read32(RD + 0x18));
        if (islands > 400) continue;
        for (uint32_t i = 11; i <= 10 + islands; i++) spu_push(i);
        bool right = true; for (uint32_t i = 1; i <= 10 + islands; i++) right &= ppu_take() == i;
        CHECK(right == (with || islands <= 118), "%u islands: every job once and in order: %d", islands, right);   /* without the call the old fault */
    }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef _WIN32
    SetProcessAffinityMask(GetCurrentProcess(), 3);                /* two cores are enough, and make the threads get in each other's way */
#endif
    vm_base = (uint8_t*)calloc(1, MEM + 128); vm_base += (128 - ((uintptr_t)vm_base & 127)) & 127;
#ifdef LIFTED
    g_spu_coh_bits = g_bits;
#endif
    guest_text();
    watch(150);
    const int what = argc > 1 ? atoi(argv[1]) : 1;
    if (what == 1) ticket_tests();
    if (what == 3) room_tests();
#ifdef LIFTED
    if (what == 2) queue_tests();
#endif
    if (g_bad_tests) fprintf(stderr, "%d checks failed\n", g_bad_tests.load());
    fflush(stdout); fflush(stderr);
    _exit(g_bad_tests ? 1 : 0);
}
