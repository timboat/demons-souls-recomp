/* The unit test of the rounds of time of impact and of the scratch memory in project/ds_phys_native.cpp (NOTES fix 459), run by
 * test_phys_rounds.py. Made-up jobs, no game runs and no game data is read. The queue is the program's own code with our hooks (addJob,
 * getNextJob, finishJobAndGetNextJob, both ends of the semaphore, the release of all sleepers), the lock is libs/sync/cellSync.c and
 * ds_lock_native.cpp, the SPU threads are written after what the SPU images do. The small guest comes from test_lock_native.cpp.
 *   arguments: policy, PPU threads, SPU threads, rounds, seed, or "cases" or "scratch"; DES_PHYS_QUIET as in the game
 * The policy says which thread looks into which queue (func_010CE738). In its steps the game sets 2 (func_001D1E30, func_011DDB00): the
 * PPU threads look into queues 0 and 1 only, so a queue 4 entry nobody wakes an SPU thread for stops everything. With 0 they take all. */
#define PHYS_ROUNDS_TEST 1
#define main lock_test_main
#define ps3_indirect_call lock_test_indirect_call
#define lv2_syscall lock_test_syscall
#define func_010D43E8 lock_test_sleep
#include "test_lock_native.cpp"
#undef main
#undef ps3_indirect_call
#undef lv2_syscall
#undef func_010D43E8
#ifdef PHYS_DIRECT_TEST                                            /* test_phys_direct.cpp takes the threads and the queue from here */
#define main rounds_test_main
#endif
#include <condition_variable>

extern void func_010D3A78(ppu_context*);
extern void func_010D0EB8(ppu_context*);
extern void func_010CE848(ppu_context*);
extern void func_010A6900(ppu_context*);
extern void func_0129CBD8(ppu_context*);
extern void func_0129CB38(ppu_context*);
extern "C" void ds_phys_round(uint32_t spu, uint32_t ppu, int per);
extern "C" void ds_phys_round_end(void);
extern "C" int ds_phys_quiet(uint32_t control, int adding);
extern "C" uint32_t ds_phys_scratch(uint32_t size, uint32_t thread);

static const uint32_t FINISH = 0x0121D698u, CUT = 0x0121D0A0u, FULL = 0x01000018u, EMPTY = 0x0100001Cu;
static const uint32_t FIRST_SEM = SEM + 0x100, PPU_SEM = SEM + 0x200, FIRST_W = SEMW + 0x80, PPU_W = SEMW + 0x100;

/* ------------------------------------------------------------------------------------------------ what the queue calls */
static std::mutex g_em; static std::condition_variable g_ec; static int g_events[3];        /* the event queue behind each semaphore */
static std::atomic<unsigned long long> g_sent{0}, g_waited{0};
static int g_full, g_empty;
static void send(uint32_t which) { { std::lock_guard<std::mutex> g(g_em); g_events[which]++; } g_ec.notify_all(); }
extern "C" void lv2_syscall(ppu_context* c)
{
    const uint32_t n = (uint32_t)c->gpr[11], which = (uint32_t)c->gpr[3];
    if (n == 0x8Du) { std::this_thread::yield(); return; }
    CHECK((n == 0x8Au || n == 0x82u) && which < 3, "syscall %X of %u", n, which);
    if (n == 0x8Au) { g_sent++; send(which); }
    else { g_waited++; std::unique_lock<std::mutex> g(g_em); g_ec.wait(g, [which] { return g_events[which] > 0; }); g_events[which]--; }
    c->gpr[3] = 0;
}
/* func_0121D0A0 as the lifted code has it for type 0xF: the front `per` pairs, and the next one's task number */
static bool cut15(uint8_t* entry, uint8_t* out)
{
    memcpy(out, entry, 128);
    const uint16_t n = be16(entry + 0x14), per = be16(entry + 0x16);
    if (be16(entry) != 0xF || per >= n) return false;
    be16(entry + 0x14, (uint16_t)(n - per)); be16(entry + 0x10, (uint16_t)(be16(entry + 0x10) + 1));
    be16(out + 0x14, per);
    return true;
}
static bool (*g_call)(ppu_context*, uint32_t);                      /* test_phys_direct.cpp's calls */
extern "C" void ps3_indirect_call(ppu_context* c)
{
    const uint32_t f = (uint32_t)c->ctr;
    if (g_call && g_call(c, f)) return;
    if (f == CUT) c->gpr[3] = cut15(vm_base + (uint32_t)c->gpr[5], vm_base + (uint32_t)c->gpr[6]);
    else if (f == FINISH) c->gpr[3] = 1;                           /* a finished task of this type makes no new job */
    else if (f == FULL) { g_full++; c->gpr[3] = 0x00700000u; }
    else if (f == EMPTY) g_empty++;
    else { CHECK(false, "call of %08X", f); abort(); }
}

/* ------------------------------------------------------------------------------------------------ rounds */
static const int MOST = 64;
struct Result { std::atomic<int> times; std::atomic<uint64_t> value; };
static Result g_result[2][MOST];                                   /* one place a task, as the program's result buffers */
static std::atomic<unsigned long long> g_by_first{0}, g_by_helper{0}, g_by_spu{0};
static uint64_t mix(uint64_t x) { x ^= x >> 31; x *= 0x9E3779B97F4A7C15ull; return x ^ x >> 29; }
static void task(const uint8_t* job, Rng& r, double us)
{
    const uint32_t list = be32(job + 0x18), index = be16(job + 0x10);
    CHECK(be16(job) == 0xF && list < 2 && index < (uint32_t)MOST && be16(job + 0x14) == 1, "a broken task: type %X, list %u, number %u, %u pairs", be16(job), list, index, be16(job + 0x14));
    if (us > 0) busy(us * (0.3 + r(140) / 100.0));
    Result& x = g_result[list & 1][index % MOST];
    x.value = mix(be32(job + 0x1C) * 1000003ull + list * 77u + index);
    x.times++;
}
static void (*g_task)(const uint8_t*, Rng&, double) = task;         /* what an SPU thread does with a task */
static uint32_t job_of(const ppu_context& c) { return STACKS + 0x8000u * (uint32_t)(c.thread_id - 0xFF) - 0x80; }
/* func_011DD1D8: take, work, finish and take, until the queue says so */
static uint32_t take_loop(ppu_context& c, int type, Rng& r, double us, std::atomic<unsigned long long>& count)
{
    const uint32_t j = job_of(c);
    c.gpr[3] = QUEUE; c.gpr[4] = (uint64_t)type; c.gpr[5] = j; c.gpr[6] = 0;
    run(c, func_010D3A78);
    while (!(uint32_t)c.gpr[3]) {
        uint8_t job[128]; memcpy(job, vm_base + j, 128);
        task(job, r, us); count++;
        c.gpr[3] = QUEUE; c.gpr[4] = (uint64_t)type; c.gpr[5] = j; c.gpr[6] = j; c.gpr[7] = 0; c.gpr[8] = 0;
        run(c, func_010D0EB8);
    }
    return (uint32_t)c.gpr[3];
}
/* an SPU thread: queue 4 only; the last one to finish wakes the first PPU thread, as the program does */
static void spu_thread(Spu& s, double us, const std::atomic<bool>& end)
{
    uint8_t job[128]; bool have = false;
    for (;;) {
        if (have) { g_task(job, s.r, us); g_by_spu++; }
        uint8_t ctl[128]; bool wake = false, first = false;
        s.take(QUEUE);
        memcpy(ctl, vm_base + CTRL, 128);
        if (have) be32(ctl, be32(ctl) - 1);
        have = false;
        uint8_t* q = ctl + 0x64;
        const uint32_t count = be32(q + 0x10), asleep = be32(ctl + 8);
        if (count) {
            uint8_t entry[128]; uint32_t head = be32(q + 8); const uint32_t room = be32(q + 4);
            memcpy(entry, vm_base + be32(q) + head * 128u, 128);
            if (cut15(entry, job)) coherent(be32(q) + head * 128u, entry, 128);
            else { head = head + 1 == room ? 0 : head + 1; be32(q + 8, head); be32(q + 0x10, count - 1); }
            be32(ctl, be32(ctl) + 1);
            wake = be32(q + 0x10) && asleep;
            if (wake) be32(ctl + 8, asleep - 1);
            have = true;
        } else {
            const uint32_t f = be32(ctl + 0xC);
            if (!be32(ctl) && !be32(ctl + 0x24) && f) { first = true; be32(ctl + 0xC, f - 1); }
            be32(ctl + 8, asleep + 1);
        }
        coherent(CTRL, ctl, 128);
        if (wake) s.sem_post(SEMW);
        if (first) {                                               /* 010D4808 on the SPU: a token, and an event for a waiter */
            bool waiter;
            do { s.getllar(FIRST_W); const uint16_t w = s.h(FIRST_W); waiter = w != 0; if (waiter) s.h(FIRST_W, (uint16_t)(w - 1)); s.h(FIRST_W + 2, (uint16_t)(s.h(FIRST_W + 2) + 1)); } while (!s.putllc());
            if (waiter) { g_sent++; send(1); }
        }
        s.release(QUEUE);
        if (!have && !s.sem_wait(SEMW, end)) return;
    }
}
static void rounds15(int policy, int ppus, int spus, int n, uint64_t seed, double us)
{
    set().ticket = 1; set().wake = 1; set().log = false;
    new_queue(0);
    if (policy) { ppu_context c = ppu(0); c.gpr[3] = QUEUE; c.gpr[4] = (uint64_t)policy; run(c, func_010CE738); }        /* a new one, then the step's own, as in the game */
    for (uint32_t list : { 0x3Cu, 0x42u, 0x48u }) {               /* of the three kinds of PPU thread: how many, then which queues */
        bool four = false;
        for (uint32_t i = 1; i <= vm_read8(QUEUE + list); i++) four |= vm_read8(QUEUE + list + i) == 4;
        CHECK(four == (policy != 2), "policy %d, list %X: queue 4 %d", policy, list, four);
    }
    vm_write32(CTRL, 0); vm_write8(CTRL + 0x10, 1);                /* nothing in work, the hold flag */
    vm_write32(QUEUE + 0x60, OPD + 8); vm_write32(OPD + 8, FINISH); vm_write32(OPD + 12, 0x019B5040);
    for (uint32_t i = 0; i < 3; i++) { vm_write32(SEM + 0x100 * i + 8, i); vm_write32(SEM + 0x100 * i + 12, i); g_events[i] = 0; }
    for (int i = 0; i < 6; i++) { const uint32_t t = TLS + 0x8000u + 0x10000u * (uint32_t)i; vm_write32(t - 28096, TLS + 0x10); vm_write32(t - 28100, TLS + 0x80); }
    std::atomic<bool> end{false};
    std::vector<Spu> s((size_t)spus);
    std::vector<std::thread> t, h;
    for (int i = 0; i < spus; i++) { s[(size_t)i].id = i; s[(size_t)i].r.s = seed + 5u + (uint64_t)i; g_spu[i] = &s[(size_t)i]; }
    for (int i = 0; i < spus; i++) t.emplace_back([&, i] { spu_thread(s[(size_t)i], us, end); });
    std::vector<uint32_t> came((size_t)ppus, 99);
    for (int i = 1; i < ppus; i++) h.emplace_back([&, i] {
        Rng r{seed * 7 + (uint64_t)i}; ppu_context c = ppu(i);
        if (i & 1) std::this_thread::sleep_for(std::chrono::milliseconds(i * 3));          /* comes late: the rounds have begun */
        came[(size_t)i] = take_loop(c, i == 1 ? 1 : 0, r, us, g_by_helper);
    });
    Rng r{seed}, mine{seed ^ 99}; ppu_context c = ppu(0);
    uint64_t sum = 0; unsigned long long tasks = 0, for_spu = 0;
    const Clock::time_point t0 = Clock::now();
    for (int k = 0; k < n; k++) {
        /* the same lists for every number of threads: empty ones, single pairs, a few, many */
        int len[2];
        for (int& x : len) { const uint32_t w = r(10); x = w < 3 ? 0 : w < 5 ? 1 : w < 9 ? 1 + (int)r(6) : 1 + (int)r(MOST); }
        for (auto& l : g_result) for (Result& x : l) { x.times = 0; x.value = 0; }
        ds_phys_round((uint32_t)len[0], (uint32_t)len[1], 1);
        for (int l = 0; l < 2; l++) if (len[l]) {
            const uint32_t j = job_of(c);
            memset(vm_base + j, 0, 128);
            vm_write16(j, 0xF); vm_write16(j + 0x14, (uint16_t)len[l]); vm_write16(j + 0x16, 1); vm_write32(j + 0x18, (uint32_t)l); vm_write32(j + 0x1C, (uint32_t)k);
            add(c, j, 0, l ? 0 : 4);
        }
        const uint32_t got = take_loop(c, 2, mine, us, g_by_first);
        ds_phys_round_end();
        CHECK(got == 3, "round %d: the first thread came back with %u", k, got);
        CHECK(!vm_read32(CTRL) && !vm_read32(CTRL + 0x24) && !vm_read32(CTRL + 0x74), "round %d: the first thread left too early", k);
        for (int l = 1; l >= 0; l--) for (int i = 0; i < MOST; i++) {                      /* the program's order: the PPU list first */
            CHECK(g_result[l][i].times == (i < len[l]), "round %d, list %d of %d: task %d done %d times", k, l, len[l], i, g_result[l][i].times.load());
            if (i < len[l]) sum = mix(sum ^ g_result[l][i].value);
        }
        tasks += (unsigned)(len[0] + len[1]); for_spu += (unsigned)len[0];
        if (!mine(16)) busy(mine(40));                           /* the serial part of an event */
        if (!mine(200)) std::this_thread::sleep_for(std::chrono::microseconds(300));      /* everybody asleep */
    }
    const double took = seconds(t0);
    /* the end of func_011DE908: the flag down and all sleepers let go under one lock */
    c.gpr[3] = QUEUE; c.gpr[4] = CTRL;
    enter(CS, c.thread_id); vm_write8(CTRL + 0x10, 0); run(c, func_010CE848); leave(CS);
    for (auto& x : h) x.join();
    for (int i = 1; i < ppus; i++) CHECK(came[(size_t)i] == 3, "helper %d came back with %u", i, came[(size_t)i]);
    end = true;
    for (auto& x : t) x.join();
    for (Spu*& x : g_spu) x = nullptr;
    CHECK(vm_read32(CTRL + 4) == 0 && vm_read32(CTRL + 0xC) == 0, "still counted as asleep: %u, %u", vm_read32(CTRL + 4), vm_read32(CTRL + 0xC));
    CHECK(vm_read32(PPU_W) == 0 && vm_read32(FIRST_W) == 0 && !g_events[1] && !g_events[2], "wakes left over: %08X %08X, %d %d", vm_read32(PPU_W), vm_read32(FIRST_W), g_events[1], g_events[2]);
    if (policy == 2) CHECK(g_by_spu == for_spu, "%llu tasks for the SPU threads, they did %llu", for_spu, g_by_spu.load());
    printf("policy %d, %d PPU, %d SPU: %d rounds, %llu tasks (first thread %llu, helpers %llu, SPU %llu), %llu sleeps, %llu wakes, %.2f s, result %016llX\n",
           policy, ppus, spus, n, tasks, g_by_first.load(), g_by_helper.load(), g_by_spu.load(), g_waited.load(), g_sent.load(), took, (unsigned long long)sum);
}

/* ------------------------------------------------------------------------------------------------ when it may be quiet */
static void entry(uint32_t q, uint32_t at, uint32_t type, uint32_t n, uint32_t per) { const uint32_t e = DATA + 0x10000u * q + at * 128u; vm_write16(e, (uint16_t)type); vm_write16(e + 0x14, (uint16_t)n); vm_write16(e + 0x16, (uint16_t)per); }
static void fill(uint32_t q, uint32_t first, uint32_t count) { vm_write32(CTRL + 0x1C + 20 * q, first); vm_write32(CTRL + 0x24 + 20 * q, count); }
static void cases()                                                /* with DES_PHYS_QUIET=3 */
{
    auto fresh = [] { new_queue(0); vm_write8(CTRL + 0x10, 1); fill(0, 5, 1); entry(0, 5, 0xF, 3, 1); };
    auto is = [](int want, int adding, const char* what) { CHECK(ds_phys_quiet(CTRL, adding) == want, "%s: %d expected", what, want); };
    fresh(); is(1, 0, "three left");
    entry(0, 5, 0xF, 4, 1); is(0, 0, "four left");
    entry(0, 5, 0xF, 6, 2); is(1, 0, "six pairs in twos");
    entry(0, 5, 0xF, 7, 2); is(0, 0, "seven pairs in twos");
    fresh(); fill(0, ROOM - 1, 2); entry(0, ROOM - 1, 0xF, 3, 1); entry(0, 0, 0xF, 1, 1); is(0, 0, "three and one, over the end of the ring");
    entry(0, ROOM - 1, 0xF, 2, 1); is(1, 0, "two and one");
    entry(0, 0, 0xD, 1, 1); is(0, 0, "a collide job behind it");
    fresh(); fill(4, 0, 1); entry(4, 0, 0xF, 50, 1); is(1, 0, "what the SPU threads have to do does not count");
    fresh(); fill(0, 5, 0); is(0, 0, "nothing left");
    fresh(); entry(0, 5, 0xD, 1, 4); is(0, 0, "a collide job");
    fresh(); fill(1, 0, 1); is(0, 0, "an own job of the PPU threads");
    fresh(); vm_write32(CTRL + 0xC, 1); is(0, 0, "the first thread asleep");
    fresh(); vm_write8(CTRL + 0x10, 0); is(0, 0, "no hold flag");
    fresh(); fill(0, ROOM, 1); is(0, 0, "a broken queue");
    fresh(); is(0, 1, "adding outside a round");
    ds_phys_round(9, 3, 1); is(1, 1, "adding in a round of three and nine for the SPU threads");
    std::thread([&] { is(0, 1, "adding on another thread"); }).join();
    ds_phys_round_end(); is(0, 1, "adding after the round");
    ds_phys_round(0, 4, 1); is(0, 1, "adding in a round of four"); ds_phys_round_end();
    ds_phys_round(0, 6, 2); is(1, 1, "adding in a round of six pairs in twos"); ds_phys_round_end();
    ds_phys_round(2, 0, 1); is(0, 1, "nothing for the PPU threads"); ds_phys_round_end();
    ds_phys_round(0, 0, 0); is(0, 1, "an empty round"); ds_phys_round_end();
    printf("cases: done\n");
}

/* ------------------------------------------------------------------------------------------------ the scratch memory */
/* The program's own block for a time of impact event (func_0129CBD8, func_0129CB38) on the stack of a Havok thread of 128 KB and of the
 * size we give it: how often it has to go to the heap, for the event's block and for 16 KB blocks above it. */
static void scratch(void)                                          /* with DES_PHYS_SCRATCH=1 */
{
    new_queue(0);
    const uint32_t MEMORY = TLS + 0x80, MANAGER = 0x00108000u, RES = 0x00109000u, VT = 0x0010A000u;
    vm_write32(MEMORY, VT); vm_write32(VT + 0x18, VT + 0x40); vm_write32(VT + 0x1C, VT + 0x48);
    vm_write32(VT + 0x40, FULL); vm_write32(VT + 0x48, EMPTY);
    vm_write32(MANAGER + 8, 0x20000);                              /* what its constructor (0129CA60, 0129CBB0) puts there */
    int went[2] = { 0, 0 };
    for (int big = 0; big < 2; big++) {
        const uint32_t size = big ? ds_phys_scratch(0x20000, 0) : 0x20000u, base = 0x00800010u;
        CHECK(!big || size == 0x40000u, "size %X", size);
        ppu_context c = ppu(0);
        c.gpr[3] = MEMORY; c.gpr[4] = base; c.gpr[5] = size; run(c, func_010A6900);
        g_full = g_empty = 0;
        for (int k = 0; k < 10; k++) {
            const uint32_t before = vm_read32(MEMORY + 0x10);
            c.gpr[3] = MANAGER; c.gpr[4] = c.gpr[5] = 0; c.gpr[6] = RES; run(c, func_0129CBD8);
            const uint32_t block = vm_read32(RES + 0x18), top = vm_read32(MEMORY + 0x10);
            if (big) CHECK(block == before && top == before + 0x20010u && top + 5 * 0x4010u <= base + size, "event %d: block %08X, top %08X", k, block, top);
            c.gpr[3] = MANAGER; c.gpr[4] = c.gpr[5] = 0; c.gpr[6] = RES; run(c, func_0129CB38);
            if (big) CHECK(vm_read32(MEMORY + 0x10) == before, "event %d: %08X after it", k, vm_read32(MEMORY + 0x10));
            else vm_write32(MEMORY + 0x10, before);
        }
        went[big] = g_full;
    }
    CHECK(went[0] == 10 && went[1] == 0 && !g_empty, "the heap was asked %d and %d times", went[0], went[1]);
    CHECK(ds_phys_scratch(0x20000, 1) == 0x20000 && ds_phys_scratch(0x30000, 0) == 0x30000, "another thread or another size was changed");
    printf("scratch: 10 events ask the heap %d times with 128 KB and %d times with 256 KB\n", went[0], went[1]);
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
    guest_text();
    std::thread([] {                                               /* never ends: a lost wake, say who sleeps */
        std::this_thread::sleep_for(std::chrono::seconds(50));
        fprintf(stderr, "HANG: in work %d, asleep: PPU %d, SPU %d, first %d, flag %d, entries %d %d, semaphores %08X %08X %08X, events %d %d, lock %08X\n",
                (int)vm_read32(CTRL), (int)vm_read32(CTRL + 4), (int)vm_read32(CTRL + 8), (int)vm_read32(CTRL + 0xC), vm_read8(CTRL + 0x10), (int)vm_read32(CTRL + 0x24), (int)vm_read32(CTRL + 0x74),
                vm_read32(PPU_W), vm_read32(SEMW), vm_read32(FIRST_W), g_events[2], g_events[1], lock_word());
        fflush(stderr); _exit(3);
    }).detach();
    if (argc > 1 && !strcmp(argv[1], "cases")) cases();
    else if (argc > 1 && !strcmp(argv[1], "scratch")) scratch();
    else if (argc > 5) rounds15(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), (uint64_t)atoi(argv[5]), argc > 6 ? atof(argv[6]) : 4.0);
    if (g_bad_tests) fprintf(stderr, "%d checks failed\n", g_bad_tests.load());
    fflush(stdout); fflush(stderr);
    _exit(g_bad_tests ? 1 : 0);
}
