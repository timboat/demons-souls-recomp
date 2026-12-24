/* The unit test of the wakes between PPU and SPU threads (NOTES fix 461, DES_WAKE_FAST), run by test_wake_fast.py. The runtime's own
 * text: WaitOnAddress (pl.inc), all of spu_coherency.c, spu_ch_wake (ch_wake.inc) and the SPU's two waits (ch_wait.inc), sys_event.c
 * and sys_semaphore.c. Written here: a small guest memory, and what an SPU thread does with GETLLAR and PUTLLC (spu_mfc_atomic_body).
 *   argument 1: wait = WaitOnAddress alone, spu = the SPU waits, sys = event queue and semaphore; argument 2: seconds.
 * A wait looks again after SPU_LR_WAIT_POLL_MS, 1000 here: a lost wake is a wait of a second and fails the test. */
#include "test_wake_fast.h"
#include "../platform/win32_compat.h"
static __thread DWORD t_last_error;
DWORD GetLastError(void) { return t_last_error; }
void SetLastError(DWORD e) { t_last_error = e; }
static __thread int t_resv_lock;                                   /* a reservation lock of ppu_loader.cpp is held */
static volatile long long g_under_resv;                            /* wakes made meanwhile, after the lock-line lock was given back */
#include "pl.inc"
#include "spu_coherency_copy.inc"
#include "spu_lockstep.h"
#include "ps3emu/ps3_ftrace.h"
#include "ps3emu/perf_hooks.h"
#include "sys_event.h"
#include "sys_semaphore.h"
int sys_event_queue_inject(uint32_t queue_id, uint64_t source, uint64_t data1, uint64_t data2, uint64_t data3);
#ifndef SPU_TLS
#define SPU_TLS __thread
#endif

uint8_t* vm_base;
uint8_t ppu_pgcls[1u << 20];
int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)a; (void)w; (void)p; (void)pc; (void)lr; abort(); }
int yz_lockstep_enabled(void) { return 0; }
int ps3_hot_cores_reserved(void) { return 0; }
static uint64_t spu_host_ns(void) { return ps3__mono_ns(); }
#include "ch_wake.inc"
#include "ch_wait.inc"
u128 spu_rdch(spu_context* ctx, uint32_t channel) { u128 v; (void)ctx; (void)channel; memset(&v, 0, sizeof v); return v; }
/* lwarx/stwcx. of the PPU threads: the reservation list, ppu_stwcx32 and ppu_stdcx64 of ppu_loader.cpp */
__thread ppu_context* g_active_ctx;
uint32_t g_ww_lo, g_ww_hi;
void ppu_ww_note_atomic(uint32_t ea, uint32_t val, int width, void* ra) { (void)ea; (void)val; (void)width; (void)ra; }
#include "resv.inc"
/* what sys_event.c and sys_semaphore.c call elsewhere */
void ydkj_release_pending_threads(void) {}
void ppu_thread_note_block(uint64_t tid) { (void)tid; }
void ppu_dump_guest_stack(ppu_context* c, const char* t) { (void)c; (void)t; }
int spu_workload_dispatch_async(const uint8_t* e, uint32_t n, uint32_t c) { (void)e; (void)n; (void)c; return 0; }
size_t spu_elf_image_size(const uint8_t* e, size_t n) { (void)e; (void)n; return 0; }
int spu_dispatch_frame_by_queue(uint32_t q, uint32_t w) { (void)q; (void)w; return 0; }
uint32_t g_spu_pending_evt[3]; int g_spu_pending_evt_valid;
void lbp_breadcrumb_dump(const char* t) { (void)t; }
void ps3_spu_job_complete_pending(void) {}
void ppu_log_host_chain(const char* t) { (void)t; }

static volatile int g_failed;
#define CHECK(c, ...) do { if (!(c)) { if (__atomic_fetch_add(&g_failed, 1, __ATOMIC_RELAXED) < 20) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)
static double ms_now(void) { return (double)ps3__mono_ns() / 1e6; }
static uint32_t rnd(uint32_t* s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static void busy_us(double us) { const uint64_t t = ps3__mono_ns(); while ((double)(ps3__mono_ns() - t) < us * 1e3) YieldProcessor(); }
static double g_seconds = 3;
static int g_fast;
static volatile int g_stop, g_posters_gone, g_quit;
static void* watchdog(void* p)
{
    (void)p;
    for (int i = 0; i < 900; i++) { struct timespec t = { 0, 100000000 }; nanosleep(&t, NULL); if (g_quit) return NULL; }
    fprintf(stderr, "HANG\n"); fflush(stderr); _exit(3);
}

/* ------------------------------------------------------------------------------------------------ WaitOnAddress alone */
static union { volatile uint64_t q; volatile uint32_t w[2]; volatile uint16_t h[4]; volatile uint8_t b[8]; } g_u;
static volatile int g_up;
static double g_took;
typedef struct { int size, off; DWORD ms; int ok; uint64_t cmp; } waiting;
static void* one_wait(void* p)
{
    waiting* const w = (waiting*)p;
    const double t = ms_now();
    g_up = 1;
    while ((w->ok = WaitOnAddress(g_u.b + w->off, &w->cmp, (SIZE_T)w->size, w->ms)) && !memcmp((const char*)&g_u + w->off, &w->cmp, (size_t)w->size)) {}
    g_took = ms_now() - t;
    return NULL;
}
static double woken(waiting* w, double after_ms, int store_byte, int wake)
{
    pthread_t t;
    g_up = 0;
    pthread_create(&t, NULL, one_wait, w);
    while (!g_up) sched_yield();
    busy_us(after_ms * 1e3);
    if (store_byte >= 0) __atomic_store_n(&g_u.b[store_byte], 0x5A, __ATOMIC_SEQ_CST);
    if (wake) WakeByAddressAll((void*)(g_u.b + w->off));
    pthread_join(t, NULL);
    return g_took;
}
static void test_wait(void)
{
    uint64_t c = 0;
    for (int size = 1; size <= 8; size *= 2)
        for (int off = 0; off < 8; off += size) {
            g_u.q = 0x1122334455667788ull;
            memcpy(&c, (const char*)&g_u + off, (size_t)size);
            double t = ms_now();
            CHECK(!WaitOnAddress(g_u.b + off, &c, (SIZE_T)size, 30) && GetLastError() == ERROR_TIMEOUT, "size %d + %d: no timeout", size, off);
            t = ms_now() - t; CHECK(t > 28 && t < 400, "size %d + %d: 30 ms took %.1f", size, off, t);
            CHECK(!WaitOnAddress(g_u.b + off, &c, (SIZE_T)size, 0) && GetLastError() == ERROR_TIMEOUT, "size %d: 0 ms", size);
            c ^= 1; CHECK(WaitOnAddress(g_u.b + off, &c, (SIZE_T)size, INFINITE), "size %d + %d: different already", size, off); c ^= 1;
            for (int k = 0; k < size; k++) {                       /* each byte of the value wakes, whether or not the futex covers it */
                g_u.q = 0x1122334455667788ull;
                waiting w = { size, off, INFINITE, 0, c };
                t = woken(&w, 20, off + k, 1);
                CHECK(w.ok && t < 500, "size %d + %d: byte %d changed and woken, %.1f ms", size, off, k, t);
            }
        }
    CHECK(!WaitOnAddress(&g_u, &c, 3, 1) && GetLastError() == ERROR_INVALID_PARAMETER, "size 3");
    if (g_fast) {                                                   /* the upper half changed and nobody woke: seen all the same */
        g_u.q = 7; waiting w = { 8, 0, INFINITE, 0, 7 };
        const double t = woken(&w, 20, 6, 0);
        CHECK(w.ok && t < 1500, "upper half without a wake: %.0f ms", t);
        printf("  upper half changed without a wake: seen after %.0f ms\n", t);
        g_u.q = 7; waiting x = { 8, 0, 1300, 0, 7 };
        const double u = woken(&x, 1, -1, 0);
        CHECK(!x.ok && u > 1280 && u < 1700, "1300 ms in two parts took %.0f", u);
    }
}

/* ------------------------------------------------------------------------------------------------ the SPU side */
enum { SEM = 0x00100000, LOCK = 0x00100400 };
static __thread int t_me;
static volatile long long g_taken, g_posted, g_waits, g_slow, g_ctxs;
static volatile double g_longest;
static void ll_lock(void) { spu_lockline_lock(); test_lock_held(1); }
static spu_context* spu_new(void)
{
    spu_context* c = (spu_context*)test_pages(sizeof(spu_context) + 4096);
    if (!c) abort();
    c->event_mask = SPU_EVENT_LR;
    __atomic_fetch_add(&g_ctxs, 1, __ATOMIC_RELAXED);
    return c;
}
static void spu_gone(spu_context* c) { spu_coh_unregister(c); test_unpages(c, sizeof(spu_context) + 4096); }   /* a late read or write faults */
static void getllar(spu_context* c, uint32_t ea, uint8_t* line)
{
    const int fast = spu_coh_reserve_fast(c, ea);
    if (!fast) { ll_lock(); spu_coh_reserve(c, ea); }
    memcpy(line, vm_base + ea, 128); memcpy(c->resv_line, line, 128);
    if (!fast) { c->resv_ea = ea; c->resv_valid = 1; spu_lockline_unlock(); }
}
static int putllc(spu_context* c, uint32_t ea, const uint8_t* line)
{
    int ok = 0;
    ll_lock();
    if (c->resv_valid && c->resv_ea == ea && !memcmp(vm_base + ea, c->resv_line, 128)) {
        memcpy(vm_base + ea, line, 128); c->resv_valid = 0; spu_coh_notify_write(ea); ok = 1;
    }
    c->resv_valid = 0; spu_coh_release(c);
    spu_lockline_unlock();
    return ok;
}
static uint32_t h16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
static void h16_set(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void note(double t0)
{
    const double t = ms_now() - t0;
    __atomic_fetch_add(&g_waits, 1, __ATOMIC_RELAXED);
    if (t > g_longest) g_longest = t;
    if (t > 700) __atomic_fetch_add(&g_slow, 1, __ATOMIC_RELAXED);
}
/* images 6 to 9 at their semaphore: take one, or wait until the line changes (fix 144's wait). Contexts come and go as jobs do. */
static void* sem_spu(void* p)
{
    uint8_t line[128] __attribute__((aligned(16)));
    uint32_t r = (uint32_t)(uintptr_t)p * 77777u + 1;
    while (1) {
        spu_context* const c = spu_new();
        int over = 0;
        for (int n = 0; n < 40 && !over;) {
            const int stop = __atomic_load_n(&g_posters_gone, __ATOMIC_SEQ_CST);   /* not g_stop: a post may still be on its way */
            getllar(c, SEM, line);
            const uint32_t v = h16(line + 2);
            if (v) { h16_set(line + 2, v - 1); if (putllc(c, SEM, line)) { __atomic_fetch_add(&g_taken, 1, __ATOMIC_RELAXED); n++; if (!(rnd(&r) & 3)) busy_us(rnd(&r) % 20); } continue; }
            if (stop) { over = 1; break; }
            if (__atomic_load_n(&g_posters_gone, __ATOMIC_SEQ_CST)) continue;   /* the last write may have come before this reservation: no other follows */
            const double t = ms_now();
            spu_rdch_lr_wait(c, 0);
            note(t);
            SPU_EVENT_CLEAR(c, SPU_EVENT_LR);
        }
        spu_gone(c);
        if (over) return NULL;
    }
}
static void ppu_store16(uint32_t ea, int add)
{
    ll_lock();
    h16_set(vm_base + ea, h16(vm_base + ea) + (uint32_t)add);
    spu_coh_notify_write_ppu(ea);
    spu_lockline_unlock();
}
static unsigned g_apart;                                           /* us between two posts, at most */
static void* sem_ppu(void* p)
{
    uint32_t r = (uint32_t)(uintptr_t)p * 99991u + 5;
    while (!g_stop) {
        if (h16(vm_base + SEM + 2) < 100) { ppu_store16(SEM + 2, 1); __atomic_fetch_add(&g_posted, 1, __ATOMIC_RELAXED); }
        busy_us(rnd(&r) % g_apart);
    }
    return NULL;
}
/* the same post with lwarx/stwcx., as func_010D4808 (Havok's queue) does it, and now and then with ldarx/stdcx. */
static volatile long long g_failed_commits;
static void* sem_ppu_stwcx(void* p)
{
    static ppu_context cx[8];
    ppu_context* const c = &cx[(uintptr_t)p];
    uint32_t r = (uint32_t)(uintptr_t)p * 99991u + 5;
    g_active_ctx = c; ppu_resv_register(c);
    while (!g_stop) {
        if (h16(vm_base + SEM + 2) >= 100) { busy_us(5); continue; }
        for (int ok = 0; !ok;) {
            c->reserve_addr = SEM; ppu_resv_filter_mark(SEM); __atomic_thread_fence(__ATOMIC_SEQ_CST);
            if (rnd(&r) & 3) { const uint32_t v = __builtin_bswap32(__atomic_load_n((uint32_t*)(vm_base + SEM), __ATOMIC_SEQ_CST)); ok = c->reserve_addr == SEM && ppu_stwcx32(SEM, v, v + 1); }
            else { const uint64_t v = __builtin_bswap64(__atomic_load_n((uint64_t*)(vm_base + SEM), __ATOMIC_SEQ_CST)); ok = c->reserve_addr == SEM && ppu_stdcx64(SEM, v, v + (1ull << 32)); }
            c->reserve_addr = 0;
            if (!ok) __atomic_fetch_add(&g_failed_commits, 1, __ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&g_posted, 1, __ATOMIC_RELAXED);
        busy_us(rnd(&r) % g_apart);
    }
    return NULL;
}
/* Havok's ticket lock as the SPUs take it: a number, the wait for it (fix 245), the line written once unchanged, the release */
static volatile int g_inside;
static void* lock_spu(void* p)
{
    uint8_t line[128] __attribute__((aligned(16)));
    uint32_t r = (uint32_t)(uintptr_t)p * 31337u + 3;
    while (!g_stop) {
        spu_context* const c = spu_new();
        for (int n = 0; n < 40 && !g_stop; n++) {
            uint32_t mine;
            do { getllar(c, LOCK, line); mine = h16(line + 2); h16_set(line + 2, mine + 1); } while (!putllc(c, LOCK, line));
            for (;;) {
                getllar(c, LOCK, line);
                if (h16(line) == mine) { if (putllc(c, LOCK, line)) break; continue; }
                const double t = ms_now();
                spu_getllar_poll_wait(c, 6, mine, 0);
                note(t);
            }
            CHECK(__atomic_exchange_n(&g_inside, 1, __ATOMIC_SEQ_CST) == 0, "two inside the ticket lock");
            g_taken++;                                             /* plain: only the lock protects it */
            busy_us(rnd(&r) % 25);
            __atomic_store_n(&g_inside, 0, __ATOMIC_SEQ_CST);
            __atomic_fetch_add(&g_posted, 1, __ATOMIC_RELAXED);
            do { getllar(c, LOCK, line); h16_set(line, h16(line) + 1); } while (!putllc(c, LOCK, line));
            if (!(rnd(&r) & 3)) busy_us(rnd(&r) % 30);
        }
        spu_gone(c);
    }
    return NULL;
}
static void run(const char* what, void* (*spu)(void*), int spus, void* (*ppu)(void*), int ppus)
{
    pthread_t t[8];
    g_stop = g_posters_gone = 0; g_taken = g_posted = g_waits = g_slow = 0; g_longest = 0; g_ctxs = 0; test_counted();
    for (int i = 0; i < spus; i++) pthread_create(&t[i], NULL, spu, (void*)(uintptr_t)(i + 1));
    for (int i = 0; i < ppus; i++) pthread_create(&t[spus + i], NULL, ppu, (void*)(uintptr_t)(i + 1));
    for (const double e = ms_now() + g_seconds * 1e3; ms_now() < e;) { struct timespec n = { 0, 20000000 }; nanosleep(&n, NULL); }
    __atomic_store_n(&g_stop, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < ppus; i++) pthread_join(t[spus + i], NULL);
    __atomic_store_n(&g_posters_gone, 1, __ATOMIC_SEQ_CST);
    if (ppus) ppu_store16(SEM + 8, 1);                             /* one last write to the line: who still sleeps looks again */
    for (int i = 0; i < spus; i++) pthread_join(t[i], NULL);
    const test_count k = test_counted();
    CHECK(g_taken == g_posted, "%s: %lld taken of %lld", what, g_taken, g_posted);
    CHECK(!g_slow && g_longest < 700, "%s: LOST WAKE, %lld waits over 700 ms, longest %.0f", what, g_slow, g_longest);
    const double n = g_taken ? (double)g_taken : 1;
    CHECK(g_taken > 1000, "%s: only %lld", what, g_taken);
    printf("  %-34s %7lld hand-offs, %7lld waits, longest %5.1f ms, %5lld contexts; kernel calls a hand-off %.2f (wait %.2f of it asleep %.2f, wake %.2f of it for nobody %.2f, under the lock-line lock %.2f)\n",
           what, g_taken, g_waits, g_longest, g_ctxs, (double)(k.wait + k.wake) / n, (double)k.wait / n, (double)k.sleep / n, (double)k.wake / n, (double)k.wake_none / n, (double)k.held / n);
    if (g_fast) CHECK(!k.held, "%s: %lld wakes under the lock", what, k.held);
    for (int i = 0; i < 64; i++) CHECK(!s_coh_slot_used[i], "%s: slot %d kept", what, i);
    CHECK(!s_coh_watches && !g_lockline_word, "%s: a watch or the lock is left", what);
#ifdef SPU_LOCKLINE_WAKES
    CHECK(!s_lockline_wake.n, "%s: a wake is left", what);
#endif
}
/* many holders of one line: more than the unlock can note */
enum { MANY = 18 };
static volatile uint32_t g_seen[MANY];                             /* the round each has read */
static void* many_spu(void* p)
{
    uint8_t line[128] __attribute__((aligned(16)));
    spu_context* const c = spu_new();
    for (;;) {
        const int stop = __atomic_load_n(&g_stop, __ATOMIC_SEQ_CST);
        getllar(c, SEM, line);
        if (stop) break;
        if (__atomic_load_n(&g_stop, __ATOMIC_SEQ_CST)) continue;   /* as in sem_spu */
        __atomic_store_n(&g_seen[(uintptr_t)p], h16(line + 8), __ATOMIC_SEQ_CST);
        const double t = ms_now(); spu_rdch_lr_wait(c, 0); note(t);
        SPU_EVENT_CLEAR(c, SPU_EVENT_LR);
    }
    spu_gone(c);
    return NULL;
}
static void many(void)
{
    pthread_t t[MANY];
    g_stop = 0; g_waits = g_slow = 0; g_longest = 0; test_counted();
    for (int i = 0; i < MANY; i++) pthread_create(&t[i], NULL, many_spu, (void*)(uintptr_t)i);
    for (int k = 1; k <= 200 && !g_slow; k++) {
        ppu_store16(SEM + 8, 1);
        const uint32_t now = h16(vm_base + SEM + 8);
        int back = 0;
        const double e = ms_now() + 3000;
        for (; back < MANY && ms_now() < e; sched_yield()) { back = 0; for (int i = 0; i < MANY; i++) back += __atomic_load_n(&g_seen[i], __ATOMIC_SEQ_CST) == now; }
        CHECK(back == MANY, "round %d: %d of %d saw it", k, back, MANY);
        busy_us(300);                                              /* most of them asleep */
    }
    __atomic_store_n(&g_stop, 1, __ATOMIC_SEQ_CST); ppu_store16(SEM + 8, 1);
    for (int i = 0; i < MANY; i++) pthread_join(t[i], NULL);
    const test_count k = test_counted();
    CHECK(!g_slow, "%d sleepers: LOST WAKE, %lld waits over 700 ms", MANY, g_slow);
    CHECK(!s_coh_watches && !g_lockline_word, "a watch or the lock is left");
#ifdef SPU_LOCKLINE_WAKES
    CHECK(!s_lockline_wake.n, "a wake is left");
    if (g_fast) CHECK(k.held <= 201 * (MANY - SPU_LOCKLINE_WAKES), "%lld wakes under the lock", k.held);   /* 200 rounds and the last write */
#endif
    printf("  %d sleepers on one line, 200 rounds: longest wait %.1f ms, %lld wakes, %lld of them under the lock-line lock\n", MANY, g_longest, k.wake, k.held);
}

/* ------------------------------------------------------------------------------------------------ event queue and semaphore */
static uint32_t g_q[2], g_s[2];
static int64_t call(int64_t (*f)(ppu_context*), uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    static __thread ppu_context* x;
    if (!x) x = (ppu_context*)calloc(1, sizeof *x);
    x->gpr[3] = a; x->gpr[4] = b; x->gpr[5] = c; x->gpr[6] = d; x->thread_id = (uint64_t)t_me;
    return f(x);
}
static uint32_t rd32(uint32_t a) { const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t sem_new(uint32_t at) { CHECK(call(sys_semaphore_create, at, 0, 0, 1000) == 0, "no semaphore"); return rd32(at); }
static void ping(int side, int sem)
{
    if (sem) { CHECK(call(sys_semaphore_post, g_s[side], 1, 0, 0) == 0, "post"); CHECK(call(sys_semaphore_wait, g_s[!side], 0, 0, 0) == 0, "wait"); }
    else { CHECK(sys_event_queue_inject(g_q[side], 1, 2, 3, 4) == 0, "push"); CHECK(call(sys_event_queue_receive, g_q[!side], 0, 0, 0) == 0, "receive"); }
}
static volatile int g_sem;
static long long g_n;
static void* ponger(void* p) { t_me = 2; (void)p; for (long long i = 0; i < g_n; i++) { ping(1, g_sem); } return NULL; }
static void ping_pong(int sem)
{
    g_sem = sem; g_n = (long long)(g_seconds * 4000); test_counted();
    const double t0 = ms_now();
    pthread_t t; pthread_create(&t, NULL, ponger, NULL);
    for (long long i = 0; i < g_n; i++) ping(0, sem);
    pthread_join(t, NULL);
    const test_count k = test_counted();
    const double n = 2.0 * (double)g_n;
    printf("  %-34s %7.0f hand-offs, %5.2f us each; kernel calls a hand-off %.2f (wait %.2f of it asleep %.2f, wake %.2f)\n", sem ? "semaphore, there and back" : "event queue, there and back",
           n, (ms_now() - t0) * 1e3 / n, (double)(k.wait + k.wake) / n, (double)k.wait / n, (double)k.sleep / n, (double)k.wake / n);
}
/* the receiver destroys the object as soon as it has what it waited for, and the slot is used again */
static volatile uint32_t g_id; static volatile int g_turn;
static void* giver(void* p)
{
    t_me = 3; (void)p;
    for (int i = 1; i <= g_n; i++) {
        while (__atomic_load_n(&g_turn, __ATOMIC_ACQUIRE) != i) YieldProcessor();
        if (g_sem) { while (g_sys_semaphores[g_id - 1].waiters == 0) YieldProcessor(); CHECK(call(sys_semaphore_post, g_id, 1, 0, 0) == 0, "post"); }
        else CHECK(sys_event_queue_inject(g_id, 1, 2, 3, 4) == 0, "push");
    }
    return NULL;
}
static volatile int g_got;
static void* second(void* p)                                       /* semaphore: the sleeper; the token may go to a trywait before the signal */
{
    t_me = 4; (void)p; call(sys_semaphore_wait, g_id, 0, 0, 0); __atomic_store_n(&g_got, 1, __ATOMIC_RELEASE); return NULL;
}
static void destroyed_early(int sem)
{
    g_sem = sem; g_n = sem ? 300 : 3000; g_turn = 0; g_test_signal_delay = 30; test_counted();
    int early = 0;
    pthread_t t; pthread_create(&t, NULL, giver, NULL);
    for (int i = 1; i <= g_n; i++) {
        pthread_t s;
        g_id = sem ? sem_new(0x200) : sys_event_queue_create_direct(1, 4);
        if (sem) { g_got = 0; pthread_create(&s, NULL, second, NULL); }
        __atomic_store_n(&g_turn, i, __ATOMIC_RELEASE);
        if (sem) {
            int mine = 0;
            while (!__atomic_load_n(&g_got, __ATOMIC_ACQUIRE) && !(mine = !call(sys_semaphore_trywait, g_id, 0, 0, 0))) YieldProcessor();
            if (mine) { early++; call(sys_semaphore_post, g_id, 1, 0, 0); }
            pthread_join(s, NULL);
            CHECK(call(sys_semaphore_destroy, g_id, 0, 0, 0) == 0, "destroy");
        } else {
            while (!g_sys_event_queues[g_id - 1].count) YieldProcessor();
            CHECK(call(sys_event_queue_receive, g_id, 0, 0, 0) == 0, "receive");
            CHECK(call(sys_event_queue_destroy, g_id, 0, 0, 0) == 0, "destroy");
        }
        busy_us(60);                                               /* before the slot is made new: a late signal meets the dead one */
    }
    pthread_join(t, NULL);
    g_test_signal_delay = 0;
    const test_count k = test_counted();
    CHECK(!k.dead, "%s: %lld SIGNALS AFTER DESTROY", sem ? "semaphore" : "event queue", k.dead);
    printf("  %s destroyed by its receiver at once: %lld rounds", sem ? "semaphore" : "event queue", g_n);
    if (sem) printf(" (%d times the token was taken before the sleeper had it)", early);
    printf("\n");
}

int main(int argc, char** argv)
{
    const char* const what = argc > 1 ? argv[1] : "wait";
    if (argc > 2) g_seconds = atof(argv[2]);
    g_fast = getenv("DES_WAKE_FAST") && getenv("DES_WAKE_FAST")[0] == '1';
    setvbuf(stdout, NULL, _IONBF, 0);
    test_four_cores();
    vm_base = (uint8_t*)test_pages(0x00200000);
    pthread_t dog; pthread_create(&dog, NULL, watchdog, NULL);
    printf("%s, DES_WAKE_FAST=%d\n", what, g_fast);
    if (!strcmp(what, "wait")) test_wait();
    else if (!strcmp(what, "spu")) {
        g_apart = 60; run("semaphore, 3 SPU + 2 PPU threads", sem_spu, 3, sem_ppu, 2);
        g_apart = 400; run("the same, 3 + 1, posts far apart", sem_spu, 3, sem_ppu, 1);
        g_apart = 60; g_under_resv = 0; run("stwcx. posts, 3 SPU + 3 PPU threads", sem_spu, 3, sem_ppu_stwcx, 3);
        printf("  %-34s %7lld failed commits, %lld wakes with the reservation lock held after the lock-line lock\n", "", g_failed_commits, g_under_resv);
        for (int i = 0; i < PPU_RESV_LOCKS; i++) CHECK(!g_resv_locks[i], "a reservation lock is left");
        run("ticket lock, 4 SPU threads", lock_spu, 4, NULL, 0);
        many();
    } else {
        g_q[0] = sys_event_queue_create_direct(1, 16); g_q[1] = sys_event_queue_create_direct(2, 16);
        g_s[0] = sem_new(0x100); g_s[1] = sem_new(0x104);
        ping_pong(0); ping_pong(1); destroyed_early(0); destroyed_early(1);
    }
    g_quit = 1; pthread_join(dog, NULL);
    fflush(stdout);
    if (g_failed) fprintf(stderr, "%d checks failed\n", g_failed);
    return g_failed ? 1 : 0;
}
