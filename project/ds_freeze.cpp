/* The freeze recorder (NOTES: "freeze recorder"). Once in 173 logs the game stood still from one frame to the next, with every game
 * thread asleep and the sound running on, and nothing in the log said who waited for what. This file writes that down the next time.
 *
 * ds_freeze_tick() is called once a second from a thread that exists anyway (android_main.cpp's memory log). When the game has been
 * stepping and then makes no step for 3 s, while it is not loading (nothing is read, no thread but the sound's has more than half a
 * core), not in the background and no movie plays, it writes a report to the log and to files/logs/freeze_<time>.txt, and a second one
 * 5 s later in the same file, to compare. Every part is in the file as soon as it is made:
 *   - what stands out: a thread that waits for something that is there (a lost wake), who waits for whom, a ring of such waits
 *   - every guest PPU thread: the call it waits in and the state of that object, lr / r1 / arguments, the guest back trace
 *   - every running SPU task: image, stack, reservation with the content it saw and the content now, events, mailboxes
 *   - Havok's job queue and the locks of ds_lock_native.cpp, the parked SPURS tasks, the lv2 objects that somebody waits on
 *   - every host thread: state, processor time, the kernel's word on the call it sleeps in, return addresses on its stack
 *
 * Nothing is stopped or signalled and no lock is waited for: other threads' memory is read through the kernel (a bad address is
 * an error there, not a crash), the few locks that lists need are only tried. A number read while a thread runs can be stale; the
 * threads of a frozen game do not run.
 *
 *   DES_FREEZE_LOG=0        off (default: on for Android, off elsewhere; only Android calls the tick)
 *   DES_FREEZE_TEST=<s>     a false alarm <s> seconds after the start, to try the report
 *   DES_FREEZE_KICK=1       after the second report every sleeper is woken once, one kind of object after the other, and the log says
 *                           whether the game goes on: then a wake was lost, and at which kind. A real ring of waits stays as it is. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <time.h>
#include <atomic>
#include <chrono>
#include <thread>
#include "spu_context.h"
#include "spu_live.h"
#include "sys_ppu_thread.h"
#include "sys_cond.h"
#include "sys_mutex.h"
#include "sys_rwlock.h"
#include "sys_semaphore.h"
#include "sys_event.h"
#define DS_DISC_TABLE_ONLY   /* finds the disc by r2 */
#include "ds_disc.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <link.h>
#endif
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#define FREEZE_GUEST 64
struct FreezeFunction { uint64_t addr; void (*func)(void*); const char* name; };   /* func_entry of ppu_recomp.h, which cannot be read beside ppu_context.h */
extern "C" {
extern const FreezeFunction function_table[];
extern const uint64_t function_table_count;
extern ppu_context* volatile g_ppu_main_ctx;                                       /* ppu_loader.cpp */
extern uint32_t g_sc_inflight[FREEZE_GUEST];
extern const char* g_hle_inflight[FREEZE_GUEST];                                   /* ppu_hle.cpp */
int ppu_prof_snapshot(int idx, unsigned* tid, unsigned* cia, const char** name);   /* sys_ppu_thread.c */
int sys_cond_freeze_look(uint32_t id, int* waiting, int* signalled);               /* sys_cond.c */
int ppu_lwmutex_freeze_look(uint32_t ea);                                          /* ppu_sysprx.cpp */
int ppu_lwmutex_freeze_kick(uint32_t ea);
int spu_taskset_freeze_parked(uint64_t* key, uint32_t* obj, int room);             /* spu_workload.c */
int spu_taskset_freeze_kick(void);
extern uint32_t g_ds_lock_wait[FREEZE_GUEST][4], g_ds_lock_seen[16], g_ds_jobs_at[2];   /* ds_lock_native.cpp */
}

namespace {

/* ------------------------------------------------------------------------------------------------ what the game tells */
std::atomic<uint32_t> g_steps{0}, g_marks{0}, g_step_thread{0};
std::atomic<int> g_paused{0};
char g_dir[512] = ".";

unsigned long long now_ms()
{
    return (unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint32_t host_tid()
{
#if defined(_WIN32)
    return GetCurrentThreadId();
#elif defined(__linux__)
    return (uint32_t)syscall(SYS_gettid);
#else
    return 0;
#endif
}

/* ------------------------------------------------------------------------------------------------ when to speak */
enum Act { NOTHING, FIRST, SECOND, GOES_ON };
struct Watch {
    unsigned long long last = 0, since = 0, told = 0;      /* the tick before; the last tick with a step; the first report */
    uint32_t steps = 0, marks = 0, lived = 0, row = 0;     /* ticks with a step: all, and since the last stillness */
    unsigned waited = 0;                                   /* seconds that work (files, a busy thread) has put off the alarm */
    unsigned long long moved = 0;                          /* the last tick with a step, whatever put the alarm off */
    int state = 0, reports = 0;                            /* 0 = watching, 1 = one report, 2 = both */

    Act tick(unsigned long long now, uint32_t s, uint32_t m, bool paused, bool works)
    {
        const unsigned long long gap = last ? now - last : 0;
        const bool lives = s != steps || m != marks;
        last = now; steps = s; marks = m;
        if (lives || !moved) moved = now;
        if (paused || !since || gap > 2500) {              /* in the background, or this thread itself had no time */
            since = now; row = 0;
            if (state && lives) { state = 0; return GOES_ON; }
            if (paused || !state) return NOTHING;
        }
        if (lives) {
            row = now - since > 1500 ? 1 : row + 1;        /* it had stood still for a tick */
            since = now; lived++; waited = 0;
            if (!state) return NOTHING;
            state = 0;
            return GOES_ON;
        }
        if (state == 1) {
            if (now - told < 5000) return NOTHING;
            state = 2;
            return SECOND;
        }
        if (state == 2) return NOTHING;
        if (works && waited < 30) { since += gap; waited++; return NOTHING; }      /* loading: that second does not count */
        if (now - since < 3000 || lived < 20 || row < 5 || reports >= 5) return NOTHING;
        told = now; state = 1; reports++;
        return FIRST;
    }
};
Watch g_watch;

/* ------------------------------------------------------------------------------------------------ reading what may not be there */
#ifndef _WIN32
int g_pipe[2] = {-1, -1};
#endif
bool host_read(void* to, const void* from, size_t n)
{
    if ((uintptr_t)from < 0x1000u) return false;
#if defined(_WIN32)
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), from, to, n, &got) && got == n;
#else
#if defined(__linux__)
    struct iovec a = {to, n}, b = {(void*)from, n};
    const long r = syscall(SYS_process_vm_readv, (long)getpid(), &a, 1L, &b, 1L, 0L);
    if (r == (long)n) return true;
    if (r >= 0 || (errno != ENOSYS && errno != EPERM)) return false;
#endif
    if (g_pipe[0] < 0 && pipe(g_pipe)) return false;       /* write() looks at the address and fails without a signal */
    for (size_t at = 0; at < n; ) {
        const size_t k = n - at < 2048 ? n - at : 2048;
        const ssize_t w = write(g_pipe[1], (const char*)from + at, k);
        if (w <= 0) return false;
        if (read(g_pipe[0], (char*)to + at, (size_t)w) != w) return false;
        at += (size_t)w;
    }
    return true;
#endif
}
bool guest_read(void* to, uint32_t ea, size_t n) { return ea >= 0x10000u && (uint64_t)ea + n <= 0x100000000ull && host_read(to, vm_base + ea, n); }
bool g32(uint32_t ea, uint32_t* v) { if (!guest_read(v, ea, 4)) return false; *v = __builtin_bswap32(*v); return true; }
bool g64(uint32_t ea, uint64_t* v) { if (!guest_read(v, ea, 8)) return false; *v = __builtin_bswap64(*v); return true; }
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* ------------------------------------------------------------------------------------------------ the text */
char g_text[256 * 1024];
size_t g_len;
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
void put(const char* f, ...)
{
    if (g_len + 2 >= sizeof g_text) return;
    va_list a;
    va_start(a, f);
    const int n = vsnprintf(g_text + g_len, sizeof g_text - g_len, f, a);
    va_end(a);
    if (n > 0) g_len = g_len + (size_t)n < sizeof g_text ? g_len + (size_t)n : sizeof g_text - 1;
}
void name8(char out[9], const char* in)
{
    memcpy(out, in, 8); out[8] = 0;
    for (int i = 0; i < 8 && out[i]; i++) if (out[i] < 32 || out[i] > 126) out[i] = '?';
}
/* the text so far to the log and to the file; the log's lock is only tried, a sleeper may hold it */
void to_log(const char* s, size_t n)
{
#ifdef _WIN32
    fwrite(s, 1, n, stderr); fflush(stderr);
#else
    for (int i = 0; i < 20; i++) {
        if (!ftrylockfile(stderr)) { fwrite(s, 1, n, stderr); fflush(stderr); funlockfile(stderr); return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    while (n) { const ssize_t w = write(2, s, n); if (w <= 0) return; s += w; n -= (size_t)w; }
#endif
}
char g_file[640];
void send_text()
{
    if (!g_file[0]) {
        char stamp[32] = "0";
        const time_t t = time(nullptr);
        struct tm d;
#ifdef _WIN32
        const bool ok = !localtime_s(&d, &t);
#else
        const bool ok = localtime_r(&t, &d) != nullptr;
#endif
        if (ok) strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &d);
        snprintf(g_file, sizeof g_file, "%s/freeze_%s.txt", g_dir, stamp);
    }
#ifdef _WIN32
    if (FILE* f = fopen(g_file, "ab")) { fwrite(g_text, 1, g_len, f); fclose(f); }
#else
    const int fd = open(g_file, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
    if (fd >= 0) {
        fchmod(fd, 0666);                                  /* the log folder is open to adb */
        for (size_t at = 0; at < g_len; ) { const ssize_t w = write(fd, g_text + at, g_len - at); if (w <= 0) break; at += (size_t)w; }
        close(fd);
    }
#endif
    to_log(g_text, g_len);
    g_len = 0;
}

/* ------------------------------------------------------------------------------------------------ guest threads */
struct Guest {
    bool used;
    unsigned tid, sc, fn;                                  /* fn: the function of its last system or library call */
    int prio;
    char name[40], hle[48];
    ppu_context c;
    char waits[320];
    uint32_t lwmutex;                                      /* that it waits for */
    unsigned owner;                                        /* the guest thread that has what it waits for, 0 = nobody known */
    bool there;                                            /* what it waits for is there: the wake is missing */
};
Guest g_now[FREEZE_GUEST], g_before[FREEZE_GUEST];         /* before: the first report, and for that one a look 0.2 s earlier */
int g_which = 1;                                           /* which report this is */

bool is_call(uint32_t w) { const uint32_t op = w >> 26; return (w & 1u) && (op == 18 || op == 16 || (op == 19 && ((w >> 1 & 0x3FF) == 528 || (w >> 1 & 0x3FF) == 16))); }
/* an address behind a call instruction of the program */
bool is_return(uint64_t a)
{
    uint32_t w;
    return a >= 0x10004u && a < 0x10000000u && !(a & 3u) && g32((uint32_t)a - 4u, &w) && is_call(w);
}
const char* where(uint32_t a)
{
    static char b[4][48];
    static int k;
    char* o = b[k++ & 3];
    uint32_t best = 0;
    for (uint64_t i = 0; i < function_table_count; i++) {
        const uint32_t f = (uint32_t)function_table[i].addr;
        if (f <= a && f > best) best = f;
    }
    if (best && a - best < 0x20000u) snprintf(o, sizeof b[0], "%08X=func_%08X+0x%X", a, best, a - best);
    else snprintf(o, sizeof b[0], "%08X", a);
    return o;
}
/* The stack's back chain: [r1] = the caller's r1, and the caller's return address at + 0x10 of that. A function without a frame has
 * its own only in lr, and an indirect call does not write lr, so what the stack holds is also searched for return addresses when the
 * chain is short. */
void back_trace(const Guest& t)
{
    put("      back trace:");
    uint32_t sp = (uint32_t)t.c.gpr[1];
    int n = 0;
    for (int i = 0; i < 40; i++) {
        uint64_t up, lr;
        if (!g64(sp, &up) || up <= sp || up - sp > 0x100000u || (up & 7u)) break;
        if (g64((uint32_t)up + 0x10u, &lr) && is_return(lr)) { put(" %s", where((uint32_t)lr)); n++; }
        else put(" ?");
        sp = (uint32_t)up;
    }
    put("\n");
    if (n >= 4) return;
    static uint8_t s[0x2000];
    const uint32_t r1 = (uint32_t)t.c.gpr[1] & ~7u;
    size_t have = sizeof s;
    while (have && !guest_read(s, r1, have)) have /= 2;
    if (have < 64) return;
    put("      return addresses on the stack:");
    int k = 0;
    for (size_t i = 0; i + 8 <= have && k < 24; i += 8)
        if (!be32(s + i) && is_return(be32(s + i + 4))) { put(" +%X:%s", (unsigned)i, where(be32(s + i + 4))); k++; }
    put(k ? "\n" : " none\n");
}

unsigned by_r13(uint64_t id)                               /* the program names a thread by its r13 (func_010D49D0) */
{
    for (const Guest& g : g_now) if (g.used && g.c.gpr[13] && g.c.gpr[13] == id) return g.tid;
    return 0;
}
const char* tid_name(unsigned tid) { return tid && tid <= FREEZE_GUEST && g_now[tid - 1].used ? g_now[tid - 1].name : "?"; }

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
void add(char (&to)[320], const char* f, ...)
{
    const size_t n = strlen(to);
    va_list a;
    va_start(a, f);
    vsnprintf(to + n, sizeof to - n, f, a);
    va_end(a);
}
/* what the thread waits for, and whether it is there already. Every field is read once, without a lock. */
void look_wait(Guest& t)
{
    const uint32_t r3 = (uint32_t)t.c.gpr[3], r4 = (uint32_t)t.c.gpr[4];
    char nm[9] = "";
#define say(...) add(t.waits, __VA_ARGS__)
    const uint32_t* lock = t.tid < FREEZE_GUEST ? g_ds_lock_wait[t.tid] : nullptr;
    if (lock && __atomic_load_n(&lock[3], __ATOMIC_ACQUIRE)) {
        uint32_t w = 0; uint64_t who = 0;
        const uint32_t ea = lock[0];
        g32(ea, &w); g64(ea + 8, &who);
        t.owner = by_r13(who);
        t.there = (w >> 16) == lock[1];
        say("ticket lock %08X: my number %u, served %u, handed out %u, owner %llX (guest thread %u), called from %08X", ea, lock[1], w >> 16, w & 0xFFFFu,
            (unsigned long long)who, t.owner, lock[2]);
        return;
    }
    if (t.sc) {
        say("system call %u ", t.sc);
        switch (t.sc) {
        case SYS_SEMAPHORE_WAIT:
            if (r3 && r3 <= SYS_SEMAPHORE_MAX) {
                const sys_semaphore_info& s = g_sys_semaphores[r3 - 1];
                name8(nm, s.name);
                t.there = s.active && s.value > 0;
                say("semaphore_wait(id %u '%s'): value %d of %d, %d waiting, timeout %u us%s", r3, nm, s.value, s.max_value, s.waiters, r4, s.active ? "" : ", DESTROYED");
            }
            return;
        case SYS_EVENT_QUEUE_RECEIVE:
            if (r3 && r3 <= SYS_EVENT_QUEUE_MAX) {
                const sys_event_queue_info& q = g_sys_event_queues[r3 - 1];
                name8(nm, q.name);
                t.there = q.active && (q.count > 0 || q.cancelled);
                say("event_queue_receive(id %u '%s'): %d of %d events, timeout %u us%s%s", r3, nm, q.count, q.capacity, (uint32_t)t.c.gpr[5], q.cancelled ? ", CANCELLED" : "",
                    q.active ? "" : ", DESTROYED");
                /* Havok's semaphore (func_010D48C8, r31): + 4 the word {sleepers, value}, + 8 the port, + 12 the queue */
                const uint32_t h = (uint32_t)t.c.gpr[31];
                uint32_t at, id, w;
                if (g32(h + 12, &id) && id == r3 && g32(h + 4, &at) && g32(at, &w)) {
                    say("; Havok semaphore %08X: value %u, %u asleep", h, w & 0xFFFFu, (w >> 16) & 0xFFu);   /* the top byte is the SPU port */
                    if (w & 0xFFFFu) t.there = true;
                }
            }
            return;
        case SYS_EVENT_FLAG_WAIT:
            if (r3 && r3 <= SYS_EVENT_FLAG_MAX) {
                const sys_event_flag_info& f = g_sys_event_flags[r3 - 1];
                const uint64_t want = t.c.gpr[4], have = f.pattern;
                name8(nm, f.name);
                t.there = f.active && (((uint32_t)t.c.gpr[5] & SYS_EVENT_FLAG_WAIT_OR) ? (have & want) != 0 : (have & want) == want);
                say("event_flag_wait(id %u '%s'): has %llX, wants %llX, mode %X, timeout %u us%s", r3, nm, (unsigned long long)have, (unsigned long long)want,
                    (uint32_t)t.c.gpr[5], (uint32_t)t.c.gpr[7], f.active ? "" : ", DESTROYED");
            }
            return;
        case SYS_MUTEX_LOCK:
            if (r3 && r3 <= SYS_MUTEX_MAX) {
                const sys_mutex_info& m = g_sys_mutexes[r3 - 1];
                name8(nm, m.name);
                t.owner = (unsigned)m.owner_tid;
                t.there = m.active && !m.owner_tid && !m.lock_count;
                say("mutex_lock(id %u '%s'): owner %u %s, count %d, %d waiting", r3, nm, t.owner, tid_name(t.owner), m.lock_count, m.waiters);
            }
            return;
        case SYS_COND_WAIT:
            if (r3 && r3 <= SYS_COND_MAX) {
                const sys_cond_info& c = g_sys_conds[r3 - 1];
                const uint32_t mx = c.mutex_id;
                int w = 0, sig = 0;
                name8(nm, c.name);
                const int ok = sys_cond_freeze_look(r3, &w, &sig);
                say("cond_wait(id %u '%s', mutex %u), timeout %u us: ", r3, nm, mx, r4);
                if (!ok) say("its lock is held");
                else say("%d waiting, %d of them signalled%s", w, sig, sig ? " and not back yet" : "");
                t.there = ok && sig > 0;
                if (mx && mx <= SYS_MUTEX_MAX) {
                    const sys_mutex_info& m = g_sys_mutexes[mx - 1];
                    say("; mutex owner %u, count %d, %d waiting", (unsigned)m.owner_tid, m.lock_count, m.waiters);
                    if (ok && !w) { say(" (signalled, now wants the mutex)"); t.owner = (unsigned)m.owner_tid; }
                }
            }
            return;
        case SYS_RWLOCK_RLOCK: case SYS_RWLOCK_WLOCK:
            if (r3 && r3 <= SYS_RWLOCK_MAX) {
                t.owner = (unsigned)g_sys_rwlocks[r3 - 1].writer_tid;
                say("rwlock_%s(id %u): writer %u", t.sc == SYS_RWLOCK_RLOCK ? "rlock" : "wlock", r3, t.owner);
            }
            return;
        case SYS_PPU_THREAD_JOIN: t.owner = r3 <= FREEZE_GUEST ? r3 : 0; say("ppu_thread_join(%u %s)", r3, tid_name(t.owner)); return;
        case SYS_TIMER_USLEEP: say("timer_usleep(%u us): it comes back by itself", r3); return;
        case SYS_TIMER_SLEEP: say("timer_sleep(%u s): it comes back by itself", r3); return;
        case SYS_SPU_THREAD_GROUP_JOIN: say("spu_thread_group_join(%X)", r3); return;
        default: say("(r3 %08X, r4 %08X, r5 %08X, r6 %08X)", r3, r4, (uint32_t)t.c.gpr[5], (uint32_t)t.c.gpr[6]); return;
        }
    }
    if (t.hle[0]) {
        const bool cond = !strcmp(t.hle, "sys_lwcond_wait");
        if (cond || !strcmp(t.hle, "sys_lwmutex_lock")) {
            uint32_t ea = r3, own = 0, rec = 0;
            if (cond) g32(r3, &ea);
            g32(ea, &own); g32(ea + 12, &rec);
            const int state = ppu_lwmutex_freeze_look(ea);
            t.owner = own <= FREEZE_GUEST ? own : 0;
            t.there = state == 0 && !cond;
            t.lwmutex = ea;
            say("%s(%08X): lwmutex %08X owner %u %s, count %u, state %d (%s), timeout %u us", t.hle, r3, ea, own, tid_name(t.owner), rec, state,
                state == 0 ? "free" : state == 1 ? "held" : state == 2 ? "held, somebody waits" : "unknown", cond ? 0u : r4);
            if (state > 0 && !own) say("; HELD, BUT NOBODY IS ITS OWNER");
            return;
        }
        say("library call %s(r3 %08X, r4 %08X, r5 %08X, r6 %08X)", t.hle, r3, r4, (uint32_t)t.c.gpr[5], (uint32_t)t.c.gpr[6]);
        return;
    }
    say("no system or library call: guest code, or a wait in the runtime (its last call was made in func_%08X)", t.fn);
#undef say
}

void gather()
{
    for (int i = 0; i < FREEZE_GUEST; i++) {
        Guest& t = g_now[i];
        memset((void*)&t, 0, sizeof t);
        const ppu_thread_info& p = g_ppu_threads[i];
        const ppu_context* c = i ? &p.ctx : (const ppu_context*)g_ppu_main_ctx;
        if (i && p.state != PPU_THREAD_STATE_RUNNING && p.state != PPU_THREAD_STATE_DETACHED) continue;
        if (!c || !host_read(&t.c, c, sizeof t.c)) continue;
        t.used = true;
        t.tid = (unsigned)i + 1u;
        t.prio = p.priority;
        const char* nm = nullptr;
        unsigned tid = 0;
        ppu_prof_snapshot(i, &tid, &t.fn, &nm);
        snprintf(t.name, sizeof t.name, "%s", i && p.name[0] ? p.name : i ? "(no name)" : "main");
        if (t.tid < FREEZE_GUEST) {
            t.sc = __atomic_load_n(&g_sc_inflight[t.tid], __ATOMIC_RELAXED);
            const char* h = __atomic_load_n(&g_hle_inflight[t.tid], __ATOMIC_RELAXED);
            if (h && !host_read(t.hle, h, sizeof t.hle - 1)) snprintf(t.hle, sizeof t.hle, "?");
        }
    }
    for (Guest& t : g_now) if (t.used) look_wait(t);
}
bool same(const Guest& a, const Guest& b)
{
    return a.used && b.used && a.tid == b.tid && a.sc == b.sc && !strcmp(a.hle, b.hle) && a.c.lr == b.c.lr && a.c.ctr == b.c.ctr && !memcmp(a.c.gpr, b.c.gpr, sizeof a.c.gpr);
}
bool moves(const Guest& t) { return !same(t, g_before[&t - g_now]); }                   /* it runs, so it is not stuck (the sound's threads) */
void stands_out()
{
    put("--- what stands out (a thread that has moved since the look before is left out)\n");
    int n = 0;
    for (const Guest& t : g_now)
        if (t.used && t.there && !moves(t)) {
            put("  LOST WAKE? guest thread %u %s sleeps, but what it waits for is there: %s\n", t.tid, t.name, t.waits);
            n++;
        }
    for (const Guest& t : g_now) {
        if (!t.used || !t.owner || moves(t)) continue;
        uint64_t seen = 0;
        unsigned a = t.tid;
        bool least = true;
        char line[700];
        int k = snprintf(line, sizeof line, "%u %s", t.tid, t.name);
        for (;;) {
            seen |= 1ull << (a - 1);
            const Guest& g = g_now[a - 1];
            if (!g.used || !g.owner || g.owner > FREEZE_GUEST) break;
            a = g.owner;
            if (a < t.tid) least = false;
            if (k < (int)sizeof line - 80) k += snprintf(line + k, sizeof line - (size_t)k, " -> %u %s", a, tid_name(a));
            if (seen >> (a - 1) & 1) break;
        }
        const bool ring = a == t.tid;
        if (ring && !least) continue;                      /* a ring is told once */
        put("  %s: %s", ring ? "RING OF WAITS" : "waits for", line);
        if (!ring && g_now[a - 1].used) put(" (which waits: %s)", g_now[a - 1].waits);
        put("\n");
        n++;
    }
    if (!n) put("  nothing: every waiting thread waits for something that is not there, and no owner is known\n");
}
void guests()
{
    put("--- guest PPU threads (functions are the program's; lr = the last direct call)\n");
    for (int i = 0; i < FREEZE_GUEST; i++) {
        const Guest& t = g_now[i];
        if (!t.used) continue;
        put("  %u %s, priority %d%s%s\n    waits: %s\n", t.tid, t.name, t.prio, g_which == 1 ? (moves(t) ? ", IT MOVES" : ", still for 0.2 s") : moves(t) ? ", HAS MOVED since the first report" : ", where it was in the first report",
            t.there ? "   <<< it is there" : "", t.waits);
        put("    last call made in func_%08X, lr %s, r1 %08X, ctr %08X, r3-r10", t.fn, where((uint32_t)t.c.lr), (uint32_t)t.c.gpr[1], (uint32_t)t.c.ctr);
        for (int r = 3; r <= 10; r++) put(" %llX", (unsigned long long)t.c.gpr[r]);
        put(", r20-r31");
        for (int r = 20; r <= 31; r++) put(" %llX", (unsigned long long)t.c.gpr[r]);
        put("\n");
        back_trace(t);
    }
}

/* ------------------------------------------------------------------------------------------------ SPU tasks */
spu_context g_spu;                                         /* a copy without the local store */
uint32_t g_spu_runs[SPU_LIVE_MAX];
uint64_t g_spu_regs[SPU_LIVE_MAX];                         /* a sum of the registers in the first report */
void nap20() { std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
/* what the program keeps in that line, as far as it is known here */
const char* line_name(uint32_t line)
{
    static char b[96];
    const auto in = [&](uint32_t a, uint32_t n) { return a && line + 128u > a && line < a + n; };
    const uint32_t q = __atomic_load_n(&g_ds_jobs_at[0], __ATOMIC_RELAXED), c = __atomic_load_n(&g_ds_jobs_at[1], __ATOMIC_RELAXED);
    b[0] = 0;
    if (in(q, 0x80)) snprintf(b, sizeof b, " (Havok's job queue and its lock)");
    else if (in(c, 0x80)) snprintf(b, sizeof b, " (the job queue's control block)");
    else {
        uint32_t s, w;
        for (uint32_t o = 0x70; q && o <= 0x7C; o += 4)
            if (g32(q + o, &s) && s >= 0x10000u && g32(s + 4, &w) && in(w, 4)) { snprintf(b, sizeof b, " (the job queue's semaphore of +%02X, at +%02X)", o, w & 127u); return b; }
        for (const uint32_t& l : g_ds_lock_seen) {
            const uint32_t ea = __atomic_load_n(&l, __ATOMIC_RELAXED);
            if (in(ea, 16)) { snprintf(b, sizeof b, " (the ticket lock %08X)", ea); break; }
        }
    }
    return b;
}
/* A line that has changed without a note, seen while its SPU thread sleeps: the wait looks again every 1 to 16 ms by itself, so only
 * what is still so after 20 ms is a wait that nothing ends. */
bool missed_for_long(const spu_context* c)
{
    static uint8_t line[128], saw[128];
    uint32_t ea = 0, ev = 0;
    decltype(g_spu.lr_seq) seq = 0;
    nap20();
    return host_read((void*)&seq, (const void*)&c->lr_seq, sizeof seq) && seq == g_spu.lr_seq && host_read(&ea, &c->resv_ea, 4) && ea == g_spu.resv_ea && host_read(&ev, &c->event_status, 4) && !(ev & 0x400u) && host_read(saw, c->resv_line, 128) &&
           guest_read(line, ea & ~127u, 128) && !memcmp(saw, g_spu.resv_line, 128) && memcmp(saw, line, 128);
}
bool ls32(uint32_t a, uint32_t* v) { uint8_t b[4]; if (!g_spu.ls || !host_read(b, g_spu.ls + (a & 0x3FFFCu), 4)) return false; *v = be32(b); return true; }
void spus()
{
    put("--- running SPU tasks\n");
    int n = 0;
    for (int i = 0; i < SPU_LIVE_MAX; i++) {
        const spu_live_entry e = g_spu_live[i];
        const spu_context* c = (const spu_context*)e.ctx;
        if (!c) continue;
        n++;
        const size_t tail = offsetof(spu_context, ls);
        if (!host_read((void*)&g_spu, c, sizeof g_spu.gpr) || !host_read((char*)&g_spu + tail, (const char*)c + tail, sizeof g_spu - tail) ||
            __atomic_load_n(&g_spu_live[i].runs, __ATOMIC_ACQUIRE) != e.runs || !__atomic_load_n(&g_spu_live[i].ctx, __ATOMIC_ACQUIRE)) {
            put("  image %d: it ended while it was read\n", e.image);
            continue;
        }
        const spu_context& s = g_spu;
        uint32_t ts = 0, task = 0;
        ls32(0x27BC, &ts); ls32(0x27D4, &task);
        put("  image %d, host thread %u, taskset %08X task %u, argument %08X, run %u%s\n", e.image, e.host_tid, ts, task, e.args, e.runs,
            g_which == 1 ? "" : g_spu_runs[i] == e.runs ? " (the same as in the first report)" : " (NEW since the first report)");
        uint64_t sum = s.pc;
        for (const u128& v : s.gpr) sum = (sum ^ v._u32[0] ^ (uint64_t)v._u32[1] << 32) * 0x100000001B3ull + v._u32[2] + ((uint64_t)v._u32[3] << 32);
        if (g_which == 2 && g_spu_runs[i] == e.runs) put("    its registers %s since the first report\n", g_spu_regs[i] == sum ? "are the same" : "HAVE CHANGED");
        g_spu_runs[i] = e.runs;
        g_spu_regs[i] = sum;
        put("    pc %05X, r0 %05X, r1 %05X, status %X%s, stop code %X, stop request %d\n", s.pc & 0x3FFFFu, s.gpr[0]._u32[0], s.gpr[1]._u32[0], s.status,
            (s.status & SPU_STATUS_WAITING_CHANNEL) ? " (waits for a channel)" : "", s.stop_code, s.stop_request);
        put("    events %X of mask %X, in-mailbox %u + %d, signals %u %u, r3-r9", s.event_status, s.event_mask, s.ch_in_mbox.count, s.rcv_evt_n, s.ch_sig_notify[0].count, s.ch_sig_notify[1].count);
        for (int r = 3; r <= 9; r++) put(" %08X", s.gpr[r]._u32[0]);
        put("\n    calls:");
        uint32_t sp = s.gpr[1]._u32[0], up, lr;
        for (int k = 0; k < 12 && sp >= 0x100u && sp < 0x40000u && !(sp & 15u) && ls32(sp, &up) && up > sp && up < 0x40000u && ls32(up + 16, &lr); k++, sp = up) put(" %05X", lr);
        put("\n");
        if (!s.resv_ea) { put("    no line reserved\n"); continue; }
        uint8_t line[128];
        put("    line %08X%s, reservation %s, %s, wakes %ld%s:", s.resv_ea, line_name(s.resv_ea & ~127u), s.resv_valid ? "held" : "lost", s.lr_waiting ? "sleeps until it changes" : "not asleep on it", (long)s.lr_seq,
            (s.event_status & 0x400u) ? ", a change is noted (event 400)" : "");
        if (!guest_read(line, s.resv_ea & ~127u, sizeof line)) { put(" not readable\n"); continue; }
        int d = 0;
        for (int w = 0; w < 128; w += 4)
            if (memcmp(line + w, s.resv_line + w, 4)) { put(" +%02X saw %08X is %08X", w, be32(s.resv_line + w), be32(line + w)); d++; }
        if (!d) { put(" as it was seen:"); for (int w = 0; w < 128; w += 4) put(" %08X", be32(line + w)); }
        put("\n");
        const bool sleeps = s.lr_waiting || ((s.status & SPU_STATUS_WAITING_CHANNEL) && (s.event_mask & 0x400u));
        if (d && sleeps && !(s.event_status & 0x400u) && missed_for_long(c)) put("    LOST WAKE? the line has changed and no change is noted\n");
    }
    if (!n) put("  none\n");
    const uint32_t ended = __atomic_load_n(&g_spu_ended_n, __ATOMIC_ACQUIRE);
    put("--- the last SPU tasks that ended (%u in all; stop code 102, or a return to the SPURS kernel at 00A70, is the ordinary end), the newest first\n", ended);
    for (uint32_t k = 0; k < SPU_ENDED_MAX && k < ended; k++) {
        const uint32_t want = ended - k;
        const spu_ended_entry e = g_spu_ended[(want - 1u) % SPU_ENDED_MAX];
        if (e.seq != want) continue;
        put("  %u: image %d, argument %08X, pc %05X, status %X, stop code %X%s, r3 %08X, host thread %u\n", e.seq, e.image, e.args, e.pc & 0x3FFFFu, e.status,
            e.stop, e.stop == 0x102u || (!e.stop && (e.pc & 0x3FFFFu) == 0xA70u) ? "" : " (NOT the ordinary end)", e.r3, e.host_tid);
    }
    uint64_t key[64];
    uint32_t obj[64];
    const int p = spu_taskset_freeze_parked(key, obj, 64);
    if (p < 0) put("--- tasks that wait for a signal: the list's lock is held\n");
    else put("--- tasks that wait for a signal: %d\n", p);
    for (int i = 0; i < p; i++) {
        const uint32_t ts = (uint32_t)(key[i] >> 32), task = (uint32_t)key[i] - 1u;
        uint8_t t[0x60];
        put("  taskset %08X task %u, object %08X", ts, task, obj[i]);
        if (task < 128 && guest_read(t, ts, sizeof t)) {
            const auto bit = [&](int at) { return t[at + task / 8] >> (7 - (task & 7)) & 1; };
            put(": running %d, ready %d, enabled %d, signalled %d, waiting %d", bit(0), bit(0x10), bit(0x30), bit(0x40), bit(0x50));
            if (bit(0x40)) { nap20(); if (guest_read(t, ts, sizeof t) && bit(0x40)) put("   LOST WAKE? it is signalled"); }
        }
        put("\n");
    }
}

/* ------------------------------------------------------------------------------------------------ Havok's queue, the locks, lv2 objects */
void words(uint32_t ea, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t w;
        if (!(i & 7)) put("\n    +%02X:", i * 4);
        if (g32(ea + (uint32_t)i * 4u, &w)) put(" %08X", w); else put(" ?");
    }
    put("\n");
}
bool hk_semaphore(uint32_t s, const char* what)
{
    uint32_t at, port, queue, w;
    if (!g32(s + 4, &at) || !g32(at, &w) || !g32(s + 8, &port) || !g32(s + 12, &queue) || port > 0xFFFFu || queue > 0xFFFFu) return false;
    put("  %s %08X: value %u, %u asleep, port %u, queue %u", what, s, w & 0xFFFFu, (w >> 16) & 0xFFu, port, queue);   /* the top byte of w is the SPU port */
    if (queue && queue <= SYS_EVENT_QUEUE_MAX) put(" (%d events in it)", g_sys_event_queues[queue - 1].count);
    const uint32_t was = w;
    if ((w & 0xFFFFu) && ((w >> 16) & 0xFFu)) nap20();
    put("%s\n", (w & 0xFFFFu) && ((w >> 16) & 0xFFu) && g32(at, &w) && w == was ? "   LOST WAKE? a value and a sleeper" : "");
    return true;
}
/* main's batch of animation tasks (func_003CA678 waits for it without a time limit), and ChrInsMan's part of a step */
void batch()
{
    uint32_t obj = 0, jq = 0, ctl = 0, sem = 0, v = 0, a = 0, b = 0;
    put("--- the batch of animation tasks\n");
    /* the disc, by the r2 of a thread: every program has its own three (Asia and Japan with 1.04 share theirs, and these two addresses) */
    const DsDisc* disc = nullptr;
    for (const Guest& t : g_now) { const uint32_t r2 = (uint32_t)t.c.gpr[2]; if (t.used) for (const DsDisc& d : DS_DISCS) if (r2 == d.toc || r2 == d.toc_fx || r2 == d.toc_3) disc = &d; }
    if (!disc) put("  no thread of a known disc's program\n");
    else if (!g32(disc->batch_man, &obj) || !g32(obj + 0x2C, &jq)) put("  not there\n");
    else {
        if (!hk_semaphore(jq + 0x280, "its jobs")) put("  its jobs: no semaphore at %08X\n", jq + 0x280);
        if (!g32(jq + 0xB0, &sem) || !hk_semaphore(sem, "its tasks")) put("  its tasks: no semaphore\n");
        if (g32(jq + 0x78, &ctl) && g32(ctl + 0x60, &a) && g32(ctl, &b)) put("  control %08X: jobs left %d, being worked on %d\n", ctl, (int)a, (int)b);
        if (g32(disc->batch_count, &a) && g32(a, &v)) put("  count of jobs %d\n", (int)v);
        if (g32(obj + 0x34, &a) && g32(a + 0x60, &b) && g32(b, &v)) put("  tasks %d\n", (int)v);
    }
    for (const Guest& t : g_now) {
        if (!t.used || strncmp(t.name, "ChrIns", 6)) continue;
        const uint32_t m = (uint32_t)t.c.gpr[25];                  /* func_002A6AA8 keeps it there */
        if (g32(m + 0x1C, &a) && g32(m + 0x14, &b)) put("--- ChrInsMan %08X (r25 of its thread): the step is %s (+1C %02X), +14 %08X\n", m, a >> 24 ? "done" : "to be done", a >> 24, b);
    }
}
void queue()
{
    const uint32_t q = __atomic_load_n(&g_ds_jobs_at[0], __ATOMIC_RELAXED), c = __atomic_load_n(&g_ds_jobs_at[1], __ATOMIC_RELAXED);
    put("--- Havok's job queue");
    if (!q || !c) put(": not seen yet\n");
    else {
        uint32_t w = 0, depth = 0, asleep = 0, s = 0;
        uint64_t who = 0;
        g32(q, &w); g32(q + 4, &depth); g64(q + 8, &who); g32(c + 8, &asleep);
        put(" %08X, control %08X\n  its lock: served %u, handed out %u, count %d, owner %llX (guest thread %u)\n  SPU threads asleep %d\n", q, c, w >> 16, w & 0xFFFFu, (int)depth,
            (unsigned long long)who, by_r13(who), (int)asleep);
        uint32_t jobs = 0;
        for (int i = 0; i < 5; i++) {
            uint32_t v[5] = {0, 0, 0, 0, 0};
            for (int k = 0; k < 5; k++) g32(c + 0x14u + (uint32_t)i * 20u + (uint32_t)k * 4u, &v[k]);
            put("  queue %d: %d entries of %d, first %d, end %d, data %08X\n", i, (int)v[4], (int)v[1], (int)v[2], (int)v[3], v[0]);
            if (i >= 3) jobs += v[4];
        }
        uint32_t value = 0;
        bool read = false;
        for (uint32_t o = 0x70; o <= 0x7C; o += 4)
            if (g32(q + o, &s) && s >= 0x10000u) {
                char nm[24];
                uint32_t at;
                snprintf(nm, sizeof nm, "semaphore of +%02X", o);
                if (hk_semaphore(s, nm) && o == 0x74 && g32(s + 4, &at) && g32(at, &value)) read = true;
            }
        if (jobs && (int)asleep > 0 && read && !(value & 0xFFFFu)) put("  LOOK HERE: entries for the SPU threads, SPU threads asleep and no wake on its way\n");
        put("  the queue's words:"); words(q, 40);
        put("  the control block's words:"); words(c, 40);
    }
    put("--- ticket locks seen (Havok's critical sections)\n");
    for (const uint32_t& l : g_ds_lock_seen) {
        const uint32_t ea = __atomic_load_n(&l, __ATOMIC_RELAXED);
        uint32_t w = 0, depth = 0, own = 0;
        uint64_t who = 0;
        if (!ea || !g32(ea, &w)) continue;
        g32(ea + 4, &depth); g64(ea + 8, &who); g32(ea + 0x10, &own);
        put("  %08X: served %u, handed out %u%s, count %d, owner %llX (guest thread %u); its lwmutex: owner %u, state %d\n", ea, w >> 16, w & 0xFFFFu, (w >> 16) != (w & 0xFFFFu) ? " (HELD)" : "",
            (int)depth, (unsigned long long)who, by_r13(who), own, ppu_lwmutex_freeze_look(ea + 0x10));
    }
}
void objects()
{
    char nm[9];
    put("--- lv2 objects with a waiter or a content\n");
    for (int i = 0; i < SYS_SEMAPHORE_MAX; i++) {
        const sys_semaphore_info& s = g_sys_semaphores[i];
        if (!s.active || (!s.waiters && !s.value)) continue;
        name8(nm, s.name);
        put("  semaphore %d '%s': value %d of %d, %d waiting\n", i + 1, nm, s.value, s.max_value, s.waiters);
    }
    for (int i = 0; i < SYS_EVENT_QUEUE_MAX; i++) {
        const sys_event_queue_info& q = g_sys_event_queues[i];
        if (!q.active) continue;
        name8(nm, q.name);
        put("  event queue %d '%s': %d of %d events%s%s\n", i + 1, nm, q.count, q.capacity, q.spu_fed ? ", an SPU thread receives from it" : "", q.cancelled ? ", cancelled" : "");
    }
    for (int i = 0; i < SYS_EVENT_FLAG_MAX; i++) {
        const sys_event_flag_info& f = g_sys_event_flags[i];
        if (!f.active || !f.pattern) continue;
        name8(nm, f.name);
        put("  event flag %d '%s': %llX\n", i + 1, nm, (unsigned long long)f.pattern);
    }
    for (int i = 0; i < SYS_MUTEX_MAX; i++) {
        const sys_mutex_info& m = g_sys_mutexes[i];
        if (!m.active || (!m.owner_tid && !m.waiters)) continue;
        name8(nm, m.name);
        put("  mutex %d '%s': owner %u, count %d, %d waiting\n", i + 1, nm, (unsigned)m.owner_tid, m.lock_count, m.waiters);
    }
    for (int i = 0; i < SYS_COND_MAX; i++) {
        const sys_cond_info& c = g_sys_conds[i];
        if (!c.active || !c.waiters) continue;
        int w = 0, s = 0;
        name8(nm, c.name);
        if (sys_cond_freeze_look((uint32_t)i + 1u, &w, &s)) put("  condition %d '%s': %d waiting, %d signalled, mutex %u\n", i + 1, nm, w, s, c.mutex_id);
        else put("  condition %d '%s': its lock is held\n", i + 1, nm);
    }
}

/* ------------------------------------------------------------------------------------------------ host threads */
#if defined(__linux__)
struct Image { uintptr_t base = 0, lo = 0, hi = 0, end = 0; bool done = false; } g_image;       /* our library: where it is, its code */
int find_image(struct dl_phdr_info* i, size_t, void*)
{
    const uintptr_t me = (uintptr_t)&find_image;
    Image m;
    m.base = i->dlpi_addr;
    for (int k = 0; k < i->dlpi_phnum; k++) {
        const auto& p = i->dlpi_phdr[k];
        if (p.p_type != PT_LOAD) continue;
        const uintptr_t a = m.base + p.p_vaddr, e = a + p.p_memsz;
        if (p.p_flags & PF_X) { if (!m.lo || a < m.lo) m.lo = a; if (e > m.hi) m.hi = e; }
        if (e > m.end) m.end = e;
    }
    if (me < m.lo || me >= m.hi) return 0;
    m.done = true;
    g_image = m;
    return 1;
}
bool code(uint64_t v, uintptr_t* a)                        /* behind a call in our library? */
{
    for (int bits : {64, 48, 39}) {                        /* a signed return address carries bits on top */
        const uintptr_t x = (uintptr_t)(bits == 64 ? v : v & ((1ull << bits) - 1));
        if (x < g_image.lo + 8 || x >= g_image.hi) continue;
#if defined(__aarch64__)
        uint32_t w;
        if ((x & 3) || !host_read(&w, (const void*)(x - 4), 4) || ((w >> 26) != 0x25u && (w & 0xFFFFFC1Fu) != 0xD63F0000u && (w & 0xFFFFF800u) != 0xD73F0800u)) return false;
#else
        uint8_t b[5];
        if (!host_read(b, (const void*)(x - 5), 5) || (b[0] != 0xE8 && b[3] != 0xFF && b[2] != 0xFF)) return false;
#endif
        *a = x;
        return true;
    }
    return false;
}
size_t slurp(const char* path, char* b, size_t n)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { b[0] = 0; return 0; }
    const ssize_t r = read(fd, b, n - 1);
    close(fd);
    const size_t k = r > 0 ? (size_t)r : 0;
    b[k] = 0;
    return k;
}
template <class T, size_t N> bool inside(const T (&table)[N], uintptr_t a, const char* what)
{
    const uintptr_t t = (uintptr_t)table;
    if (a < t || a >= t + sizeof table) return false;
    put(" = %s %u", what, (unsigned)((a - t) / sizeof(T)) + 1u);
    return true;
}
void futex_name(uintptr_t a)
{
    if (inside(g_sys_semaphores, a, "semaphore") || inside(g_sys_event_queues, a, "event queue") || inside(g_sys_event_flags, a, "event flag") ||
        inside(g_sys_mutexes, a, "mutex") || inside(g_sys_conds, a, "condition") || inside(g_sys_rwlocks, a, "rwlock") || inside(g_ppu_threads, a, "end of guest thread")) return;
    for (int i = 0; i < SPU_LIVE_MAX; i++) {
        const uintptr_t c = (uintptr_t)g_spu_live[i].ctx;
        if (c && a >= c && a < c + sizeof(spu_context)) { put(" = the SPU context of image %d + 0x%X", g_spu_live[i].image, (unsigned)(a - c)); return; }
    }
    if (a >= g_image.base && a < g_image.end) put(" = library + 0x%llX", (unsigned long long)(a - g_image.base));
}
struct Cpu { int tid; unsigned long long ns; } g_cpu[256];
int g_cpus;
void hosts()
{
    if (!g_image.done) dl_iterate_phdr(find_image, nullptr);
    put("--- host threads (stack: return addresses in the library, as offsets for llvm-symbolizer)\n");
    DIR* d = opendir("/proc/self/task");
    if (!d) { put("  not readable\n"); return; }
    static Cpu now[256];
    int n = 0;
    const int me = (int)host_tid();
    while (const dirent* e = readdir(d)) {
        const int tid = atoi(e->d_name);
        if (tid <= 0 || tid == me) continue;
        char path[80], b[512], nm[32], state = '?';
        unsigned long long ns = 0;
        snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid); slurp(path, nm, sizeof nm); nm[strcspn(nm, "\n")] = 0;
        snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid); slurp(path, b, sizeof b);
        if (const char* p = strrchr(b, ')')) if (p[1]) state = p[2];
        snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid); slurp(path, b, sizeof b); ns = strtoull(b, nullptr, 10);
        put("  %d %s: %c, %.1f ms", tid, nm, state, (double)ns / 1e6);
        for (int i = 0; i < g_cpus; i++) if (g_cpu[i].tid == tid) put(" (%.1f since the first report)", (double)(ns - g_cpu[i].ns) / 1e6);
        if (n < 256) now[n++] = {tid, ns};
        snprintf(path, sizeof path, "/proc/self/task/%d/wchan", tid);
        if (slurp(path, b, sizeof b) && b[0] != '0') put(", %.60s", b);
        /* "number 6 arguments sp pc"; "running" for one that runs; not there on some kernels */
        snprintf(path, sizeof path, "/proc/self/task/%d/syscall", tid);
        unsigned long long a[6] = {0}, sp = 0, pc = 0;
        long nr = -1;
        if (slurp(path, b, sizeof b) && sscanf(b, "%ld %llx %llx %llx %llx %llx %llx %llx %llx", &nr, &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &sp, &pc) == 9) {
            put(", call %ld(%llX, %llX, %llX)", nr, a[0], a[1], a[2]);
            if (nr == SYS_futex) futex_name((uintptr_t)a[0]);
            static uint64_t s[1024];
            size_t have = sizeof s;
            while (have >= 256 && !host_read(s, (const void*)(uintptr_t)sp, have)) have /= 2;
            int k = 0;
            uintptr_t x;
            if (have >= 256 && g_image.done)
                for (size_t i = 0; i < have / 8 && k < 16; i++) if (code(s[i], &x)) { put("%s%llX", k++ ? " " : "\n      stack ", (unsigned long long)(x - g_image.base)); }
        }
        put("\n");
    }
    closedir(d);
    memcpy(g_cpu, now, sizeof now);
    g_cpus = n;
}
bool movie_runs()                                          /* the movie player's threads (sail_engine.c) */
{
    bool yes = false;
    if (DIR* d = opendir("/proc/self/task")) {
        while (const dirent* e = readdir(d)) {
            char path[80], nm[32];
            if (e->d_name[0] == '.') continue;
            snprintf(path, sizeof path, "/proc/self/task/%.16s/comm", e->d_name);
            slurp(path, nm, sizeof nm);
            if (!strncmp(nm, "sail_", 5)) yes = true;
        }
        closedir(d);
    }
    return yes;
}
/* A thread that has had more than half a core since the last look, the sound's left out: then the game is loading or compiling, or
 * something turns in a circle. In the freeze of run uA1 the most was the synthesiser's 0.35 and after it 0.06 cores. */
bool busy_thread(char (&who)[32], bool first)
{
    static Cpu was[256];
    static int had;
    static unsigned long long at;
    static Cpu now[256];
    if (first) had = 0;
    const unsigned long long t = now_ms();
    int n = 0, hot = 0;
    unsigned long long most = 0;
    if (DIR* d = opendir("/proc/self/task")) {
        while (const dirent* e = readdir(d)) {
            char path[80], b[64];
            const int tid = atoi(e->d_name);
            if (tid <= 0 || n >= 256) continue;
            snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
            if (!slurp(path, b, sizeof b)) continue;
            now[n] = {tid, strtoull(b, nullptr, 10)};
            for (int i = 0; i < had; i++)
                if (was[i].tid == tid && now[n].ns > was[i].ns && now[n].ns - was[i].ns > most) {
                    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                    slurp(path, b, sizeof b);
                    b[strcspn(b, "\n")] = 0;
                    if (strstr(b, "synth") || strstr(b, "Audio")) break;
                    most = now[n].ns - was[i].ns; hot = tid;
                    snprintf(who, sizeof who, "%.31s", b);
                    break;
                }
            n++;
        }
        closedir(d);
    }
    const bool yes = hot && had && most > (t - at) * 500000ull;
    memcpy(was, now, sizeof was);
    had = n; at = t;
    return yes;
}
/* the bytes the process has asked for so far, files and all; 0 = not known */
unsigned long long bytes_read()
{
    char b[256];
    slurp("/proc/self/io", b, sizeof b);
    const char* p = strstr(b, "rchar:");
    return p ? strtoull(p + 6, nullptr, 10) : 0;
}
#else
void hosts() { put("--- host threads: only on Linux and Android\n"); }
bool movie_runs() { return false; }
bool busy_thread(char (&)[32], bool) { return false; }
unsigned long long bytes_read() { return 0; }
#endif

/* ------------------------------------------------------------------------------------------------ report and kick */
unsigned long long g_start;
char g_worked[32];                                         /* what put the alarm off last: a thread's name or "files" */
unsigned long long g_test;                                 /* when the false alarm was given; 0 = there is none */
void report(int which)
{
    const unsigned long long t0 = now_ms();
    char when[32] = "";
    const time_t t = time(nullptr);
    if (const struct tm* d = localtime(&t)) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", d);
    g_which = which;
    if (which == 1) {                                      /* who moves at all? */
        g_file[0] = 0;
        gather();
        memcpy((void*)g_before, (const void*)g_now, sizeof g_before);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    put("[freeze] report %d of 2, %s, %.1f s after the start%s\n", which, when, (double)(t0 - g_start) / 1000.0, g_test ? " -- A TEST, NOT A FREEZE (DES_FREEZE_TEST)" : "");
    put("  no game step for %.1f s; %u steps so far, on host thread %u; %u screens of a cutscene or the title\n", (double)(t0 - (g_watch.moved ? g_watch.moved : t0)) / 1000.0, g_steps.load(), g_step_thread.load(), g_marks.load());
    if (g_watch.waited) put("  %u s of that did not count: %s was at work\n", g_watch.waited, g_worked);
    gather();
    /* each part goes to the file at once: whatever happens later, the beginning is there */
    stands_out(); send_text();
    guests(); send_text();
    spus(); send_text();
    batch();
    queue();
    objects(); send_text();
    hosts();
    put("[freeze] end of report %d, made in %llu ms, file %s\n", which, now_ms() - t0, g_file[0] ? g_file : g_dir);
    if (which == 1) memcpy((void*)g_before, (const void*)g_now, sizeof g_before);
    send_text();
}

int kick(int kind)
{
    int n = 0;
#ifdef _WIN32
#define WAKE_CV(c) WakeAllConditionVariable(&(c))
#else
#define WAKE_CV(c) pthread_cond_broadcast(&(c))
#endif
    switch (kind) {
    case 0: for (sys_cond_info& c : g_sys_conds) if (c.active && c.initialized) { WAKE_CV(c.cv); n++; } break;
    case 1:
        for (sys_semaphore_info& s : g_sys_semaphores) if (s.active) {
#ifdef _WIN32
            ReleaseSemaphore(s.sem_handle, 1, nullptr);    /* only a wake channel there: the waiter looks at the value again */
#else
            WAKE_CV(s.cv);
#endif
            n++;
        }
        break;
    case 2: for (sys_event_queue_info& q : g_sys_event_queues) if (q.active) { WAKE_CV(q.not_empty); n++; } break;
    case 3: for (sys_event_flag_info& f : g_sys_event_flags) if (f.active) { WAKE_CV(f.cv); n++; } break;
    case 4: for (const Guest& t : g_now) if (t.used && t.lwmutex) n += ppu_lwmutex_freeze_kick(t.lwmutex); break;      /* of the second report */
    case 5:
        __atomic_store_n(&g_spu_live_pin, 1, __ATOMIC_SEQ_CST);      /* a task that ends now waits until this is over */
        for (int i = 0; i < SPU_LIVE_MAX; i++)
            if (void* c = __atomic_load_n(&g_spu_live[i].ctx, __ATOMIC_SEQ_CST)) { spu_ch_wake((spu_context*)c); n++; }
        __atomic_store_n(&g_spu_live_pin, 0, __ATOMIC_SEQ_CST);
        break;
    case 6: n = spu_taskset_freeze_kick(); break;
    }
    return n;
#undef WAKE_CV
}
void kick_all()
{
    static const char* const what[] = {"condition variables", "semaphores", "event queues", "event flags", "lwmutexes with a waiter", "SPU contexts (lock lines and channels)", "SPURS signal waiters"};
    const uint32_t s = g_steps.load();
    put("[freeze] DES_FREEZE_KICK=1: every sleeper is woken once, nothing else is changed\n");
    bool on = false;
    for (int i = 0; i < 7 && !on; i++) {
        const unsigned long long t0 = now_ms();
        const int n = kick(i);
        while (!on && now_ms() - t0 < 300) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); on = g_steps.load() != s; }
        if (on && g_test) { put("[freeze] kick %d: %d %s woken; the game was running anyway (test)\n", i, n, what[i]); on = false; }
        else if (on) put("[freeze] kick %d: %d %s woken, and the game GOES ON after %llu ms: a wake was lost, at one of these\n", i, n, what[i], now_ms() - t0);
        else put("[freeze] kick %d: %d %s woken, no step within 0.3 s\n", i, n, what[i]);
    }
    if (!on && !g_test) put("[freeze] the game still stands. No sleeper only missed its wake; what is left: a ring of waits, a post or event that was never made, a mutex\n");
    send_text();
}

struct Switches {
    bool on, kick;
    int test;
    Switches()
    {
        const char* e = getenv("DES_FREEZE_LOG");
#if defined(__ANDROID__)
        on = !e || *e != '0';
#else
        on = e && *e == '1';
#endif
        e = getenv("DES_FREEZE_KICK"); kick = e && *e == '1';
        e = getenv("DES_FREEZE_TEST"); test = e ? atoi(e) : 0;
        if (test > 0) on = true;
    }
};
const Switches& sw() { static const Switches s; return s; }           /* read at the first tick: Android sets them after the library is loaded */
}  // namespace

/* From br_step (ds_boss_rush.cpp), at the top of every game step; one thread. */
extern "C" void ds_freeze_step(void)
{
    const uint32_t n = g_steps.load(std::memory_order_relaxed);
    if (!n) g_step_thread.store(host_tid(), std::memory_order_relaxed);
    g_steps.store(n + 1u, std::memory_order_relaxed);
}
/* From br_mark: every frame of a cutscene or the title screen. */
extern "C" void ds_freeze_mark(void) { g_marks.store(g_marks.load(std::memory_order_relaxed) + 1u, std::memory_order_relaxed); }
/* Android: the app goes to the background (1) or comes back (0). */
extern "C" void ds_freeze_pause(int on) { g_paused.store(on, std::memory_order_relaxed); }
extern "C" void ds_freeze_dir(const char* dir) { snprintf(g_dir, sizeof g_dir, "%s", dir); }

/* Once a second, always from the same thread. */
extern "C" void ds_freeze_tick(void)
{
    const Switches& s = sw();
    if (!s.on) return;
    const unsigned long long now = now_ms();
    static unsigned long long bytes;
    if (!g_start) {
        g_start = now;
        char b[200];
        const int n = snprintf(b, sizeof b, "[freeze] the freeze recorder is on (DES_FREEZE_LOG=0 turns it off)%s%s\n", s.kick ? ", DES_FREEZE_KICK=1" : "", s.test > 0 ? ", DES_FREEZE_TEST" : "");
        to_log(b, (size_t)n);
    }
    static bool tested;
    if (s.test > 0 && !tested && now - g_start >= (unsigned long long)s.test * 1000u) { tested = true; g_test = now; report(1); return; }
    if (g_test) {                                          /* the game runs on meanwhile, so the watch has no part in it */
        if (now - g_test < 5000) return;
        report(2);
        if (s.kick) kick_all();
        g_test = 0; g_watch.since = 0; g_watch.state = 0;  /* and begin anew */
        return;
    }
    const uint32_t steps = g_steps.load(std::memory_order_relaxed), marks = g_marks.load(std::memory_order_relaxed);
    bool works = false;
    static bool still;
    if (steps && steps == g_watch.steps && marks == g_watch.marks && !g_watch.state) {      /* only when nothing moves: is it loading? */
        const unsigned long long b = bytes_read();
        if (bytes && b - bytes > (2u << 20)) { works = true; snprintf(g_worked, sizeof g_worked, "reading files"); }
        bytes = b;
        char who[32];
        if (busy_thread(who, !still)) { works = true; memcpy(g_worked, who, sizeof who); }
        still = true;
    } else { bytes = 0; still = false; }
    const Act a = g_watch.tick(now, steps, marks, g_paused.load(std::memory_order_relaxed) != 0, works);
    if (a == FIRST && movie_runs()) { g_watch.state = 0; g_watch.reports--; g_watch.since = now; return; }
    if (a == FIRST) report(1);
    else if (a == SECOND) {
        report(2);
        if (s.kick) kick_all();
    } else if (a == GOES_ON) {
        put("[freeze] the game goes on, %.1f s after the first report\n", (double)(now - g_watch.told) / 1000.0);
        send_text();
    }
}
