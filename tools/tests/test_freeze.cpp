/* The unit test of project/ds_freeze.cpp (the freeze recorder), run by test_freeze.py: made-up guest threads, objects and memory, and a
 * few real host threads that sleep on them. No game runs and no game data is read. runtime/syscalls/sys_cond.c is the real one. */
#include "../../project/ds_freeze.cpp"
#include <string>

static int g_bad;
#define CHECK(c) do { if (!(c)) { g_bad++; fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #c); } } while (0)

/* ------------------------------------------------------------------------------------------------ what the runtime has */
static const uint32_t MEM = 0x01000000u;
static uint8_t* g_mem;
static int g_lwm_state = 2, g_lwm_kicks;
extern "C" {
uint8_t* vm_base;
ppu_thread_info g_ppu_threads[PPU_THREAD_MAX];
sys_mutex_info g_sys_mutexes[SYS_MUTEX_MAX];
sys_rwlock_info g_sys_rwlocks[SYS_RWLOCK_MAX];
sys_semaphore_info g_sys_semaphores[SYS_SEMAPHORE_MAX];
sys_event_queue_info g_sys_event_queues[SYS_EVENT_QUEUE_MAX];
sys_event_flag_info g_sys_event_flags[SYS_EVENT_FLAG_MAX];
ppu_context* volatile g_ppu_main_ctx;
uint32_t g_sc_inflight[64];
const char* g_hle_inflight[64];
uint32_t g_ds_lock_wait[64][4], g_ds_lock_seen[16], g_ds_jobs_at[2];
const FreezeFunction function_table[] = {{0x00012000u, nullptr, "a"}, {0x00013000u, nullptr, "b"}, {0x00014000u, nullptr, "c"}};
const uint64_t function_table_count = 3;
int ppu_prof_snapshot(int i, unsigned* tid, unsigned* cia, const char** name) { *tid = (unsigned)i + 1; *cia = 0x00013000u; *name = ""; return 1; }
int ppu_lwmutex_freeze_look(uint32_t ea) { return ea == 0x20100u ? g_lwm_state : -1; }
int ppu_lwmutex_freeze_kick(uint32_t ea) { if (ea != 0x20100u) return 0; g_lwm_kicks++; return 1; }
int spu_taskset_freeze_parked(uint64_t* key, uint32_t* obj, int) { key[0] = (uint64_t)0x30000u << 32 | 3u; obj[0] = 0x31000u; return 1; }
int spu_taskset_freeze_kick(void) { return 1; }
static int g_spu_wakes;
void spu_ch_wake(spu_context*) { g_spu_wakes++; }
void ppu_thread_note_block(uint64_t) {}
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
}
static void w32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static void w64(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(vm_base + a, &v, 8); }

static std::string g_out;                                  /* the report's text, from its file */
static std::string file_text()
{
    std::string s;
    if (FILE* f = fopen(g_file, "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0; ) s.append(b, n); fclose(f); }
    return s;
}
static bool has(const char* t) { const bool y = g_out.find(t) != std::string::npos; if (!y) fprintf(stderr, "not in the report: %s\n", t); return y; }

/* ------------------------------------------------------------------------------------------------ 1: when it speaks */
struct Play {
    Watch w; unsigned long long t = 1000; uint32_t s = 0, m = 0; int first = 0, second = 0, on = 0; unsigned long long at = 0;
    void go(int seconds, int steps, bool paused = false, bool reads = false, int marks = 0, int ms = 1000)
    {
        while (seconds-- > 0) {
            t += (unsigned)ms; s += (uint32_t)steps; m += (uint32_t)marks;
            const Act a = w.tick(t, s, m, paused, reads);
            if (a == FIRST) { first++; at = t; }
            second += a == SECOND; on += a == GOES_ON;
        }
    }
};
static void test_watch()
{
    { Play p; p.go(30, 0); p.go(3, 30); p.go(20, 0); CHECK(!p.first); }                       /* before the game, and the pauses while it starts */
    { Play p; p.go(60, 30); p.go(2, 0); p.go(10, 30); CHECK(!p.first); }                      /* a loading of 2.6 s, the longest seen */
    { Play p; p.go(80, 30); const auto t0 = p.t; p.go(35, 0); CHECK(p.first == 1 && p.second == 1 && !p.on && p.at - t0 == 3000); p.go(5, 30); CHECK(p.on == 1); }   /* run uA1 */
    { Play p; p.go(80, 30); p.go(4, 0); CHECK(p.first == 1); p.go(1, 1); CHECK(p.on == 1 && !p.second); p.go(3, 30); p.go(10, 0); CHECK(p.first == 1); }              /* it moved again; 4 s are not play */
    { Play p; p.go(80, 30); p.go(600, 0, true); p.go(2, 0); p.go(10, 30); CHECK(!p.first); }  /* in the background */
    { Play p; p.go(80, 30); p.go(3, 0, false, false, 0, 60000); p.go(10, 30); CHECK(!p.first); }                 /* the process was stopped */
    { Play p; p.go(80, 30); p.go(20, 0, false, true); p.go(10, 30); CHECK(!p.first); }        /* 20 s of loading */
    { Play p; p.go(80, 30); p.go(20, 0, false, true); p.go(5, 0); CHECK(p.first == 1); }      /* ... that then hangs */
    { Play p; p.go(80, 30); p.go(40, 0, false, true); CHECK(p.first == 1 && p.w.waited == 30 && p.t - p.w.moved == 40000); }   /* work without end (a thread in a circle) does not hide it */
    { Play p; p.go(80, 30); p.go(100, 0, false, false, 30); CHECK(!p.first); }                /* a cutscene, the title */
    { Play p; for (int i = 0; i < 9; i++) { p.go(30, 30); p.go(12, 0); } CHECK(p.first == 5); }                 /* not without end */
}

/* ------------------------------------------------------------------------------------------------ 2: the report */
static ppu_context g_main;
static ppu_context& guest(int tid, const char* name, uint32_t sc)
{
    ppu_thread_info& t = g_ppu_threads[tid - 1];
    t.state = PPU_THREAD_STATE_RUNNING;
    snprintf(t.name, sizeof t.name, "%s", name);
    g_sc_inflight[tid] = sc;
    ppu_context& c = tid == 1 ? g_main : t.ctx;
    c.thread_id = (uint64_t)tid;
    c.gpr[1] = 0x00800000u + 0x1000u * (unsigned)tid;
    c.gpr[13] = 0x500000u + (unsigned)tid;
    return c;
}
static void scene()
{
    g_ppu_main_ctx = &g_main;
    /* a call at 12010, 13020, 14030 of the "program": bl, bctrl, blrl */
    w32(0x00012010u, 0x48000001u); w32(0x00013020u, 0x4E800421u); w32(0x00014030u, 0x4E800021u);
    ppu_context& m = guest(1, "main", 0);
    g_hle_inflight[1] = "sys_lwmutex_lock";
    m.gpr[2] = 0x019B5040u;                                /* the US program: batch() knows its addresses only */
    m.gpr[3] = 0x20100u; m.lr = 0x00012014u;
    w32(0x20100u, 5); w32(0x2010Cu, 1);
    /* its stack: two frames, the return addresses at + 0x10 of the frame above */
    uint32_t sp = (uint32_t)m.gpr[1];
    w64(sp, sp + 0x90); w64(sp + 0x90 + 0x10, 0x00013024u); w64(sp + 0x90, sp + 0x200); w64(sp + 0x200 + 0x10, 0x00014034u); w64(sp + 0x200, 0);
    ppu_context& p = guest(5, "ChrProxyThr", SYS_MUTEX_LOCK);
    p.gpr[3] = 7;
    g_sys_mutexes[6].active = 1; g_sys_mutexes[6].owner_tid = 1; g_sys_mutexes[6].lock_count = 1; memcpy(g_sys_mutexes[6].name, "physmtx", 7);
    ppu_context& s = guest(6, "HighGraphic", SYS_SEMAPHORE_WAIT);
    s.gpr[3] = 3; s.gpr[1] = 0xF0001230u;                  /* a stack that is not there */
    g_sys_semaphores[2].active = 1; g_sys_semaphores[2].value = 1; g_sys_semaphores[2].max_value = 8; g_sys_semaphores[2].waiters = 1;
    ppu_context& h = guest(7, "Havok PPU T", SYS_EVENT_QUEUE_RECEIVE);
    h.gpr[3] = 9; h.gpr[31] = 0x22000u; h.gpr[1] = 7;      /* and one that cannot be */
    w32(0x22004u, 0x22010u); w32(0x22008u, 4); w32(0x2200Cu, 9); w32(0x22010u, 0x04010001u);   /* port 4, one asleep, value 1 */
    g_sys_event_queues[8].active = 1; g_sys_event_queues[8].capacity = 127;
    ppu_context& f = guest(8, "ChrInsManTh", SYS_EVENT_FLAG_WAIT);
    f.gpr[3] = 2; f.gpr[4] = 0x6; f.gpr[5] = SYS_EVENT_FLAG_WAIT_AND;
    g_sys_event_flags[1].active = 1; g_sys_event_flags[1].pattern = 0x2;
    ppu_context& t = guest(9, "Havok 2", 0);
    (void)t;
    w32(0x23000u, 0x00110013u); w32(0x23004u, 1); w64(0x23008u, 0x500007u);        /* served 17, handed out 19, thread 7 has it */
    g_ds_lock_wait[9][0] = 0x23000u; g_ds_lock_wait[9][1] = 18; g_ds_lock_wait[9][2] = 0x00012014u; g_ds_lock_wait[9][3] = 1;
    g_ds_lock_seen[2] = 0x23000u;
    /* the job queue: an entry in queue 4, three SPU threads asleep, no wake on the way */
    g_ds_jobs_at[0] = 0x23000u; g_ds_jobs_at[1] = 0x24000u;
    w32(0x24008u, 3); w32(0x24064u, 0x25000u); w32(0x24068u, 64); w32(0x2406Cu, 5); w32(0x24070u, 6); w32(0x24074u, 1);
    w32(0x23074u, 0x26000u); w32(0x26004u, 0x26010u); w32(0x26008u, 5); w32(0x2600Cu, 11); w32(0x26010u, 0x00030000u);
    /* the batch of animation tasks: a job is out, its semaphore's word holds only the port (nobody asleep); and the step ChrIns was given */
    w32(0x01B3BFE8u, 0x40000u); w32(0x4002Cu, 0x41000u); w32(0x40034u, 0x42000u); w32(0x42060u, 0x42100u); w32(0x42100u, 3);
    w32(0x41284u, 0x41300u); w32(0x41288u, 3); w32(0x4128Cu, 0); w32(0x41300u, 0x03000000u);
    w32(0x410B0u, 0x41400u); w32(0x41404u, 0x41410u); w32(0x41408u, 3); w32(0x4140Cu, 0); w32(0x41410u, 0x03010000u);
    w32(0x41078u, 0x43000u); w32(0x43060u, 0); w32(0x43000u, 1); w32(0x01B42444u, 0x43100u); w32(0x43100u, 7);
    f.gpr[25] = 0x44000u; w32(0x4401Cu, 0x01000000u); w32(0x44014u, 0x55u);
    vm_base[0x30040u] = 0x20;                              /* taskset 30000: task 2 is signalled */
    guest(20, "gone", 0); g_ppu_threads[19].state = PPU_THREAD_STATE_FINISHED;
    /* one of the sound's threads, which runs on: caught while its event is there */
    ppu_context& a = guest(10, "MOMainThread", SYS_EVENT_QUEUE_RECEIVE);
    a.gpr[3] = 11;
    g_sys_event_queues[10].active = 1; g_sys_event_queues[10].capacity = 8; g_sys_event_queues[10].count = 1;
    /* three in a ring of lwmutexes, with the thread that starts nothing outside of it: 21 -> 22 -> 23 -> 21, 24 -> 22 */
    const uint32_t lock[4] = {0x28000u, 0x28020u, 0x28040u, 0x28000u}, own[3] = {22, 23, 21};
    for (int i = 0; i < 4; i++) { guest(21 + i, i < 3 ? "Ring" : "Behind", 0).gpr[3] = lock[i]; g_hle_inflight[21 + i] = "sys_lwmutex_lock"; }
    for (int i = 0; i < 3; i++) { w32(lock[i], own[i]); w32(lock[i] + 12, 1); }
}
static spu_context g_task, g_quick, g_chan;
static void test_report()
{
    scene();
    memset((void*)&g_task, 0, sizeof g_task);
    g_task.ls = g_task.ls_store;
    g_task.gpr[1]._u32[0] = 0x3FF00; g_task.gpr[0]._u32[0] = 0x4AB8;
    const uint8_t up[4] = {0, 3, 0xFF, 0x40}, lr[4] = {0, 0, 0x51, 0x08}, ts[4] = {0, 3, 0, 0};
    memcpy(g_task.ls_store + 0x3FF00, up, 4); memcpy(g_task.ls_store + 0x3FF50, lr, 4); memcpy(g_task.ls_store + 0x27BC, ts, 4);
    g_task.resv_ea = 0x23000u; g_task.resv_valid = 0; g_task.lr_waiting = 1;
    memcpy(g_task.resv_line, vm_base + 0x23000u, 128);
    g_task.resv_line[3] = 0x12;
    const int slot = spu_live_add(&g_task, 7, 0x1234u);
    CHECK(slot == 0);
    spu_live_add((void*)(uintptr_t)0x7000, 8, 0);          /* a context whose stack is gone */
    /* one that sees its change within a few ms, as they all do in a game that runs; and one that waits at the channel for good */
    memcpy((void*)&g_quick, (const void*)&g_task, sizeof g_task); memcpy((void*)&g_chan, (const void*)&g_task, sizeof g_task);
    g_quick.ls = g_quick.ls_store; g_chan.ls = g_chan.ls_store;
    g_chan.lr_waiting = 0; g_chan.status = SPU_STATUS_WAITING_CHANNEL; g_chan.event_mask = 0x400u;
    const int quick = spu_live_add(&g_quick, 21, 0), chan = spu_live_add(&g_chan, 22, 0);
    g_start = now_ms();
    std::atomic<bool> end{false};
    std::thread mover([&] {
        for (uint32_t k = 0; !end; k++) {
            g_ppu_threads[9].ctx.gpr[4] = k;
            __atomic_store_n(&g_quick.resv_line[3], (uint8_t)(k & 1 ? 0x12 : 0x14), __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_quick.lr_seq, 1, __ATOMIC_RELAXED);
            std::this_thread::sleep_for(std::chrono::milliseconds(7));
        }
    });
    report(1);
    end = true; mover.join();
    g_out = file_text();
    CHECK(g_out.find("LOST WAKE? guest thread 10") == std::string::npos); CHECK(has("10 MOMainThread, priority 0, IT MOVES"));
    CHECK(has("RING OF WAITS: 21 Ring -> 22 Ring -> 23 Ring -> 21 Ring")); CHECK(has("waits for: 24 Behind -> 22 Ring -> 23 Ring -> 21 Ring -> 22 Ring"));
    {   /* each context's part of the text */
        const auto part = [](const char* from) { const size_t a = g_out.find(from); return a == std::string::npos ? std::string() : g_out.substr(a, g_out.find("  image ", a + 4) - a); };
        const char* const lost = "LOST WAKE? the line has changed";
        CHECK(part("  image 7,").find(lost) != std::string::npos);
        CHECK(!part("  image 21,").empty() && part("  image 21,").find(lost) == std::string::npos);
        CHECK(part("  image 22,").substr(0, part("  image 22,").find("--- ")).find(lost) != std::string::npos);
    }
    CHECK(has("line 00023000 (Havok's job queue and its lock), reservation lost"));
    spu_live_del(quick); spu_live_del(chan);
    CHECK(has("RING OF WAITS: 1 main -> 5 ChrProxyThr -> 1 main"));
    CHECK(has("LOST WAKE? guest thread 6 HighGraphic"));
    CHECK(has("semaphore_wait(id 3 ''): value 1 of 8, 1 waiting"));
    CHECK(has("LOST WAKE? guest thread 7 Havok PPU T"));
    CHECK(has("Havok semaphore 00022000: value 1, 1 asleep"));
    CHECK(has("its jobs 00041280: value 0, 0 asleep, port 3"));
    CHECK(has("its tasks 00041400: value 0, 1 asleep, port 3"));
    CHECK(has("control 00043000: jobs left 0, being worked on 1"));
    CHECK(has("count of jobs 7") && has("  tasks 3\n"));
    CHECK(has("ChrInsMan 00044000 (r25 of its thread): the step is done (+1C 01), +14 00000055"));
    CHECK(has("event_flag_wait(id 2 ''): has 2, wants 6, mode 1"));
    CHECK(g_out.find("LOST WAKE? guest thread 8") == std::string::npos);
    CHECK(has("mutex_lock(id 7 'physmtx'): owner 1 main"));
    CHECK(has("sys_lwmutex_lock(00020100): lwmutex 00020100 owner 5 ChrProxyThr, count 1, state 2 (held, somebody waits)"));
    CHECK(has("ticket lock 00023000: my number 18, served 17, handed out 19, owner 500007 (guest thread 7)"));
    CHECK(has("9 Havok 2 -> 7 Havok PPU T"));
    CHECK(has("back trace: 00013024=func_00013000+0x24 00014034=func_00014000+0x34"));
    CHECK(has("return addresses on the stack: +A0:00013024=func_00013000+0x24 +210:00014034=func_00014000+0x34"));
    CHECK(has("image 7, host thread")); CHECK(has("taskset 00030000 task 0"));
    CHECK(has("calls: 05108")); CHECK(has("+00 saw 00110012 is 00110013")); CHECK(has("the line has changed and no change is noted"));
    CHECK(has("image 8: it ended while it was read"));
    CHECK(has("taskset 00030000 task 2, object 00031000: running 0, ready 0, enabled 0, signalled 1, waiting 0   LOST WAKE?"));
    CHECK(has("queue 4: 1 entries of 64, first 5, end 6")); CHECK(has("LOOK HERE: entries for the SPU threads"));
    CHECK(has("served 17, handed out 19 (HELD)"));
    CHECK(g_out.find("gone,") == std::string::npos);
    /* the second report: one has moved */
    g_ppu_threads[7].ctx.gpr[3] = 1;
    report(2);
    g_out = file_text();
    CHECK(has("report 1 of 2")); CHECK(has("report 2 of 2"));
    CHECK(has("8 ChrInsManTh, priority 0, HAS MOVED")); CHECK(has("5 ChrProxyThr, priority 0, where it was"));
    CHECK(has("(the same as in the first report)")); CHECK(has("its registers are the same since the first report"));
    remove(g_file);
    spu_live_del(slot); spu_live_del(1);
    CHECK(!g_spu_live[0].ctx && !g_spu_live[1].ctx);
}

/* ------------------------------------------------------------------------------------------------ 3: conditions, with the real sys_cond.c */
static std::atomic<int> g_up{0};
static void sleeper()                                      /* a thread whose wake never came: signalled in the list, asleep on the host's object */
{
    ppu_context c;
    memset((void*)&c, 0, sizeof c);
    c.thread_id = 12; c.gpr[3] = 1; c.gpr[4] = 0;
    sys_mutex_info& m = g_sys_mutexes[20];
#ifdef _WIN32
    EnterCriticalSection(&m.cs);
#else
    pthread_mutex_lock(&m.mtx);
#endif
    m.owner_tid = 12; m.lock_count = 1;
    g_up = 1;
    sys_cond_wait(&c);
    m.owner_tid = 0; m.lock_count = 0;
#ifdef _WIN32
    LeaveCriticalSection(&m.cs);
#else
    pthread_mutex_unlock(&m.mtx);
#endif
    ds_freeze_step();                                      /* the game goes on */
    g_up = 2;
}
struct sys_cond_waiter { struct sys_cond_waiter* next; int signalled; };       /* as in sys_cond.c */
static void test_kick()
{
    sys_mutex_info& m = g_sys_mutexes[20];
    m.active = 1;
#ifdef _WIN32
    InitializeCriticalSection(&m.cs);
    for (sys_semaphore_info& s : g_sys_semaphores) if (s.active) s.sem_handle = CreateSemaphoreA(nullptr, 0, 100, nullptr);
#else
    pthread_mutex_init(&m.mtx, nullptr);
    for (sys_semaphore_info& s : g_sys_semaphores) if (s.active) pthread_cond_init(&s.cv, nullptr);
#endif
    ppu_context c;
    memset((void*)&c, 0, sizeof c);
    c.gpr[3] = 0x27000u; c.gpr[4] = 21; c.gpr[5] = 0;
    CHECK(sys_cond_create(&c) == 0);
    std::thread t(sleeper);
    int w = 0, sig = 0;
    for (int i = 0; i < 1000 && !w; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); sys_cond_freeze_look(1, &w, &sig); }
    CHECK(w == 1 && sig == 0);
    g_sys_conds[0].waiters->signalled = 1;                 /* signalled without the wake */
    CHECK(sys_cond_freeze_look(1, &w, &sig) == 1 && w == 1 && sig == 1);
    guest(12, "Lost", SYS_COND_WAIT).gpr[3] = 1;
    g_test = 0;
    g_file[0] = 0;
    gather();
    CHECK(g_now[11].there && strstr(g_now[11].waits, "1 waiting, 1 of them signalled and not back yet"));
    CHECK(g_up == 1);
    kick_all();
    g_out = file_text();
    CHECK(has("kick 0: 1 condition variables woken, and the game GOES ON"));
    CHECK(g_up == 2 || (std::this_thread::sleep_for(std::chrono::milliseconds(200)), g_up == 2));
    if (g_up != 2) { fprintf(stderr, "the sleeper sleeps on\n"); fflush(stderr); _exit(3); }
    t.join();
    remove(g_file);
    /* nobody to wake: all kinds are tried, and it says so */
    const int slot = spu_live_add(&g_task, 7, 0);
    g_file[0] = 0;
    kick_all();
    spu_live_del(slot);
    g_out = file_text();
    CHECK(has("the game still stands")); CHECK(g_spu_wakes == 1 && g_lwm_kicks == 1 && !g_spu_live_pin);
    remove(g_file);
}

/* ------------------------------------------------------------------------------------------------ 4: the tick with DES_FREEZE_TEST, and what it costs */
static void test_tick(bool on)
{
    g_file[0] = 0;
    for (int i = 0; i < 9; i++) {
        for (int k = 0; k < 30; k++) ds_freeze_step();
        ds_freeze_tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    }
    if (!on) { CHECK(!g_file[0]); return; }
    g_out = file_text();
    CHECK(has("A TEST, NOT A FREEZE")); CHECK(has("report 2 of 2")); CHECK(!g_test);
    CHECK(has("the game was running anyway (test)") || has("no step within"));
    remove(g_file);
}
static void cost()
{
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000000; i++) ds_freeze_step();
    const double step = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 1e6;
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000000; i++) spu_live_del(spu_live_add(&g_task, 7, 0));
    const double live = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 1e6;
    printf("cost: %.1f ns a game step, %.1f ns an SPU task\n", step, live);
}

int main(int n, char** a)
{
    const int what = n > 1 ? atoi(a[1]) : 0;
    ds_freeze_dir(n > 2 ? a[2] : ".");
#ifdef _WIN32
    g_mem = (uint8_t*)VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_READWRITE);
    CHECK(g_mem && VirtualAlloc(g_mem, MEM, MEM_COMMIT, PAGE_READWRITE));
    CHECK(VirtualAlloc(g_mem + 0x01B30000u, 0x20000, MEM_COMMIT, PAGE_READWRITE));   /* the program's own words of batch() */
#else
    g_mem = (uint8_t*)mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(g_mem != MAP_FAILED && !mprotect(g_mem, MEM, PROT_READ | PROT_WRITE));
    CHECK(!mprotect(g_mem + 0x01B30000u, 0x20000, PROT_READ | PROT_WRITE));
#endif
    vm_base = g_mem;
    if (what == 1) test_watch();
    if (what == 2) test_report();
    if (what == 3) { scene(); test_kick(); }
    if (what == 4 || what == 5) test_tick(what == 4);
    if (what == 6) cost();
    fflush(stderr);
    printf("part %d: %s\n", what, g_bad ? "FAILED" : "ok");
    return g_bad ? 1 : 0;
}
