/* SPU_SIGNAL_ONE and SPURS_POP_WFE: the runtime's own text (cut out by test_signal_one.py) on the model of futex and pthread that comes with
 * tools/tests/test_wake_fast.py. Written here: a small guest memory, the threads, and for the pop a model of LDAXR and WFE.
 *   count [idle tasks]   one sound task is signalled 1000 times, N inflate tasks of another taskset sleep: futex calls per signal, latency
 *   stress               signals from three kinds of writers to four tasks of one taskset: nothing lost, nothing twice
 *   single               the same with one task: nobody else's signal makes a lost wake good
 *   down                 a shutdown reaches every sleeper, also one that is just going to sleep; the freeze recorder's kick
 *   pop                  cellSpursQueuePopBody against a producer: every element once and in order, how often it takes the lock */
#include "test_wake_fast.h"
#include "../platform/win32_compat.h"
static __thread DWORD t_last_error;
DWORD GetLastError(void) { return t_last_error; }
void SetLastError(DWORD e) { t_last_error = e; }
#include "pl.inc"
static volatile long long g_locks;
#include "spu_coherency_copy.inc"
#include "ps3emu/log_first.h"
uint8_t* vm_base;
uint32_t g_barrier_sync_watch;
uint8_t ppu_pgcls[1u << 20];
void spu_ch_wake(spu_context* c) { (void)c; }
int ps3_log_verbose(void) { return 0; }
unsigned long long ps3_ms_now(void) { return ps3__mono_ns() / 1000000u; }
#define SPU_THREAD_LOCAL __thread
#define CSTS_SIGNALLED 0x40u
static void ts_run_release(uint32_t ea) { (void)ea; }
static void spu_serial_acquire(void) {}
static void spu_serial_release(void) {}
static void busy_us(double us);
#include "workload.inc"

static volatile int g_failed;
#define CHECK(c, ...) do { if (!(c)) { if (__atomic_fetch_add(&g_failed, 1, __ATOMIC_RELAXED) < 10) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)
static double us_now(void) { return (double)ps3__mono_ns() / 1e3; }
static void busy_us(double us) { const double t = us_now(); while (us_now() - t < us) YieldProcessor(); }
static uint32_t rnd(uint32_t* s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static void* watchdog(void* p) { (void)p; for (int i = 0; i < 1000; i++) { struct timespec t = { 0, 100000000 }; nanosleep(&t, NULL); } fprintf(stderr, "HANG\n"); fflush(stderr); _exit(3); }

#define TS_A 0x10000u
#define TS_B 0x20000u
typedef struct { uint32_t ts, task; volatile int got, quit; volatile double sent, sum, top; pthread_t t; } task;
static void* task_main(void* p)
{
    task* const k = (task*)p;
    for (;;) {
        spu_taskset_parked_add(k->ts, k->task, 0);
        spu_taskset_wait_signal(k->ts, k->task);
        const double now = us_now();
        spu_taskset_parked_del(k->ts, k->task);
        if (k->quit) return NULL;
        const double d = now - k->sent;
        k->sum += d; if (d > k->top) k->top = d;
        __atomic_add_fetch(&k->got, 1, __ATOMIC_SEQ_CST);
    }
}
static void start(task* k, uint32_t ts, uint32_t t) { memset((void*)k, 0, sizeof *k); k->ts = ts; k->task = t; pthread_create(&k->t, NULL, task_main, k); }
static void count(int idle)
{
    static task a[32], b;
    for (int i = 0; i < idle; i++) start(&a[i], TS_A, (uint32_t)i);
    start(&b, TS_B, 3);
    { struct timespec t = { 0, 100000000 }; nanosleep(&t, NULL); }
    test_counted();
    const int n = 1000;
    double sender = 0;
    for (int i = 0; i < n; i++) {
        const double t = us_now(); b.sent = t;
        spu_taskset_signal_task(TS_B, 3);
        sender += us_now() - t;
        while (b.got <= i) { CHECK(us_now() - t < 200000, "a signal took more than 200 ms"); if (g_failed) return; sched_yield(); }
        busy_us(200);
    }
    const test_count c = test_counted();
    printf("%2d idle tasks + 1 signalled: per signal %.2f futex wakes (%.2f of them under the lock-line lock), %.2f sleeps; the sender's call %.1f us, signal to running mean %.0f us, longest %.0f us\n",
           idle, (double)c.wake / n, (double)c.held / n, (double)c.sleep / n, sender / n, b.sum / n, b.top);
    for (int i = 0; i < idle; i++) { CHECK(!a[i].got, "an idle task got a signal"); a[i].quit = 1; spu_taskset_signal_task(TS_A, (uint32_t)i); }
    b.quit = 1; spu_taskset_signal_task(TS_B, 3);
    for (int i = 0; i < idle; i++) pthread_join(a[i].t, NULL);
    pthread_join(b.t, NULL);
    CHECK(!s_coh_watches, "a watch is left"); 
#ifdef SPU_HAVE_SIGNAL_ONE
    CHECK(!s_sig_waiters, "a waiter is left");
#endif
}
/* a bit set by an atomic of the guest: way 0 = the SPU (store, notify, unlock, then the post-commit scan), 1 = the PPU (no scan) */
static void guest_signal(uint32_t ts, uint32_t t, int way)
{
    spu_lockline_lock();
    vm_base[ts + CSTS_SIGNALLED + t / 8] |= (uint8_t)(0x80u >> (t & 7));
    if (way) spu_coh_notify_write_ppu(ts + CSTS_SIGNALLED); else spu_coh_notify_write(ts);
    spu_lockline_unlock();
    if (!way) spu_taskset_line_committed(ts & ~127u);
}
static double g_seconds = 2;
static task g_c[4];
static long long g_sent;
static void* sender(void* p)
{
    task* const k = (task*)p;
    uint32_t s = 77u + (uint32_t)(k - g_c) * 13u;
    const double end = us_now() + g_seconds * 1e6;
    int n = 0;
    while (us_now() < end && !g_failed) {
        const int way = (int)(rnd(&s) % 3u);
        busy_us(rnd(&s) % 40u);
        const double t = us_now(); k->sent = t;
        if (way == 2) spu_taskset_signal_task(k->ts, k->task); else guest_signal(k->ts, k->task, way);
        n++;
        while (__atomic_load_n(&k->got, __ATOMIC_SEQ_CST) < n) { CHECK(us_now() - t < 200000, "LOST WAKE: a signal took more than 200 ms (task %u, way %d)", k->task, way); if (g_failed) break; sched_yield(); }
        CHECK(k->got <= n, "one signal, two wakes");
    }
    __atomic_add_fetch(&g_sent, n, __ATOMIC_SEQ_CST);
    return NULL;
}
static void stress(int tasks)
{
    const uint32_t id[4] = { 0, 1, 33, 127 };
    pthread_t t[4];
    for (int i = 0; i < tasks; i++) start(&g_c[i], TS_A, id[i]);
    for (int i = 0; i < tasks; i++) pthread_create(&t[i], NULL, sender, &g_c[i]);
    for (int i = 0; i < tasks; i++) pthread_join(t[i], NULL);
    if (g_failed) return;
    double top = 0, sum = 0;
    for (int i = 0; i < tasks; i++) { if (g_c[i].top > top) top = g_c[i].top; sum += g_c[i].sum; g_c[i].quit = 1; spu_taskset_signal_task(TS_A, id[i]); pthread_join(g_c[i].t, NULL); }
    for (int i = 0; i < 16; i++) CHECK(!vm_base[TS_A + CSTS_SIGNALLED + i], "a bit is left");
    printf("%lld signals to %d task(s) of one taskset, three kinds of writers: each taken once; mean %.0f us, longest %.0f us\n", g_sent, tasks, sum / (double)g_sent, top);
}
static void* down_main(void* p) { task* const k = (task*)p; busy_us(k->sum); spu_taskset_wait_signal(k->ts, k->task); k->got = 1; return NULL; }
static void down(void)
{
    double top = 0; uint32_t s = 5; const double end = us_now() + g_seconds * 1e6; int rounds = 0;
    while (us_now() < end && !g_failed) {
        static task k[6];
        const uint32_t ts = TS_A;
        for (int i = 0; i < 6; i++) { memset((void*)&k[i], 0, sizeof k[i]); k[i].ts = ts; k[i].task = (uint32_t)i; k[i].sum = rnd(&s) % 60u; pthread_create(&k[i].t, NULL, down_main, &k[i]); }
        busy_us(rnd(&s) % 300u);
        spu_taskset_freeze_kick();          /* wakes, but ends no wait */
        const double t = us_now();
        spu_taskset_shutdown(ts);
        for (int i = 0; i < 6; i++) pthread_join(k[i].t, NULL);
        const double d = us_now() - t; if (d > top) top = d;
        CHECK(d < 200000, "LOST WAKE: a shutdown took %.0f ms", d / 1e3);
        spu_taskset_revive(ts); rounds++;
    }
    printf("%d shutdowns with six tasks on their way into the wait: longest %.1f ms\n", rounds, top / 1e3);
}

/* ---- the blocking pop ---- */
#define ef_r16(a) ef_r16_(a)
typedef int32_t s32; typedef uint32_t u32; typedef uint16_t u16; typedef uint64_t u64;
static uint32_t vm_read32(uint32_t a) { const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t vm_read64(uint32_t a) { return (uint64_t)vm_read32(a) << 32 | vm_read32(a + 4); }
static void put32(uint32_t a, uint32_t v) { uint8_t* p = vm_base + a; p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline void ef_w16(uint32_t a, u16 v) { uint8_t* p = vm_base + a; p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void ef_line_end(uint32_t ea) { if (spu_coh_is_reserved(ea & ~127u)) spu_coh_notify_write(ea & ~127u); spu_lockline_unlock(); }
static inline u32 lfq_r32(uint32_t a) { return vm_read32(a); }
#define CELL_OK 0
#define CELL_SPURS_TASK_ERROR_NULL_POINTER -1
#define CELL_SPURS_TASK_ERROR_ALIGN -2
#define CELL_SPURS_TASK_ERROR_PERM -3
#define CELL_SPURS_TASK_ERROR_STAT -4
#define CELL_SPURS_TASK_ERROR_BUSY -5
#define CELL_SPURS_TASK_ERROR_AGAIN -6
static volatile long long g_yields, g_wfe_ends, g_pop_locks;
static __thread uint32_t t_armed[16]; static __thread const volatile uint32_t* t_at;
/* the model: the monitor is on the 64 bytes around the word; WFE ends at once after a way back from the kernel, when those bytes have changed
 * since the arming, or after 100 us */
static __thread int t_event;
static uint32_t test_ldaxr(const volatile uint32_t* p)
{
    t_at = (const volatile uint32_t*)((uintptr_t)p & ~(uintptr_t)63);
    for (int i = 0; i < 16; i++) t_armed[i] = __atomic_load_n(&t_at[i], __ATOMIC_ACQUIRE);
    return t_armed[((uintptr_t)p & 63) / 4];
}
static void test_wfe(void)
{
    if (t_event) { t_event = 0; return; }
    __atomic_add_fetch(&g_wfe_ends, 1, __ATOMIC_RELAXED);
    const double t = us_now();
    while (us_now() - t < 100) { for (int i = 0; i < 16; i++) if (__atomic_load_n(&t_at[i], __ATOMIC_ACQUIRE) != t_armed[i]) return; YieldProcessor(); }
}
static int test_yield(void) { __atomic_add_fetch(&g_yields, 1, __ATOMIC_RELAXED); t_event = 1; return sched_yield(); }
static __thread int t_popper;
static void test_pop_lock(void) { if (t_popper) __atomic_add_fetch(&g_pop_locks, 1, __ATOMIC_RELAXED); spu_lockline_lock(); }
#include "pop.inc"
#define Q 0x30000u
#define QBUF 0x31000u
#define DEPTH 8
static volatile int g_pushed; static volatile double g_push_at[1 << 20]; static volatile int g_stop;
static void* pusher(void* p)
{
    (void)p; uint32_t s = 99, push = 0;
    for (int n = 0; !g_stop;) {
        busy_us(rnd(&s) % 8u == 0 ? 400 + rnd(&s) % 3000u : rnd(&s) % 100u);
        spu_lockline_lock();
        const int32_t pop = (int32_t)vm_read32(Q); const int32_t rp = pop < 0 ? ~pop : pop;
        int32_t c = (int32_t)push - rp; if (c < 0) c += 2 * DEPTH;
        if (c >= DEPTH || pop < 0) { spu_lockline_unlock(); continue; }
        put32(QBUF + 16 * (push % DEPTH), (uint32_t)n);
        push = (push + 1) % (2 * DEPTH);
        uint8_t line[128]; memcpy(line, vm_base + Q, 128);
        line[4] = line[5] = line[6] = 0; line[7] = (uint8_t)push;
        g_push_at[n & 0xFFFFF] = us_now();
        memcpy(vm_base + Q, line, 128);      /* as a PUTLLC does */
        spu_coh_notify_write(Q);
        spu_lockline_unlock();
        n++; g_pushed = n;
    }
    return NULL;
}
static void pop(void)
{
    put32(Q + 0x1C, 1); put32(Q + 0x0C, DEPTH); put32(Q + 8, 16); put32(Q + 0x14, QBUF);
    pthread_t t; t_popper = 1;
    CHECK(cellSpursQueuePopBody(Q, 0x32000, 0, 0) == CELL_SPURS_TASK_ERROR_AGAIN, "an empty queue without waiting");
    pthread_create(&t, NULL, pusher, NULL);
    const double t0 = us_now(); int n = 0; double late = 0, top = 0; int waited = 0;
    g_pop_locks = g_yields = 0;
    while (us_now() - t0 < g_seconds * 1e6 && !g_failed) {
        const double a = us_now();
        const int r = cellSpursQueuePopBody(Q, 0x32000, 0, 1);
        const double b = us_now();
        CHECK(r == CELL_OK, "pop %d", r); CHECK(vm_read32(0x32000) == (uint32_t)n, "element %u instead of %d", vm_read32(0x32000), n);
        if (g_push_at[n & 0xFFFFF] > a) { const double d = b - g_push_at[n & 0xFFFFF]; late += d; if (d > top) top = d; waited++; }
        n++;
    }
    const double s = (us_now() - t0) / 1e6;
    printf("%d elements in order, %d of them waited for: from the push to the end of the pop mean %.1f us, longest %.0f us; the popping thread took the lock-line lock %.0f times/s, %.0f yields/s\n",
           n, waited, late / (waited ? waited : 1), top, g_pop_locks / s, g_yields / s);
    g_stop = 1; pthread_join(t, NULL);
}
int main(int c, char** v)
{
    pthread_t w; test_four_cores(); vm_base = (uint8_t*)test_pages(1u << 20);
    if (c > 2) g_seconds = atof(v[2]);
    pthread_create(&w, NULL, watchdog, NULL);
    const char* const what = c > 1 ? v[1] : "stress";
    if (!strcmp(what, "count")) { count(0); count(5); count(10); }
    else if (!strcmp(what, "stress")) stress(4);
    else if (!strcmp(what, "single")) stress(1);
    else if (!strcmp(what, "down")) down();
    else pop();
    fflush(stdout);
    _exit(g_failed != 0);
}
