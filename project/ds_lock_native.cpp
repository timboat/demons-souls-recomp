/* Demon's Souls: Havok's job queue, how the PPU thread gets its lock and how the SPU threads are woken (docs/NOTES.md fix 375).
 * All off by default until measured. Nothing here changes what a job calculates.
 *
 *  DES_LOCK_TICKET=<n>   0 the game's own way (default): cellSyncMutexTryLock, then sleep a microsecond, again and again.
 *                        1 the call takes a ticket and comes back when it is its turn, as cellSyncMutexLock does.
 *                        2 the same, and at every turn the lock's owner field must be empty (mutual exclusion checked).
 *  DES_LOCK_REST=<n>     1 when the turns take too long, the game's own way for a while (default on Windows; NOTES 484), 0 never
 *  DES_LOCK_LOG=1        with DES_LOCK_TICKET=1 also: the counts every 10 s (mode 2 always prints them)
 *  DES_JOBS_WAKE=<n>     0 the game's own way (default): a new entry in the queue wakes one SPU thread, that one the next, ...
 *                        1 a new entry wakes as many sleeping SPU threads as there are collide tasks in the queue
 *                        2 only count what 1 would do
 *  DES_JOBS_ORDER=1      off by default: the PPU thread takes broadphase jobs before integrate jobs (the queue's own policy 1). It
 *                        only replaces policy 0; in its steps the game sets policy 2 (fix 459), so it does nothing there.
 *  DES_JOBS_ROOM=0       the queue of finished collide work keeps the length it has at the start of a step, as in the game (NOTES 485)
 *
 * The lock (hkCriticalSection, 0x20 bytes): +0 CellSyncMutex, big endian: u16 freed, u16 order, free when they are equal; +4 how
 * often the owner holds it; +8 u64 owner thread or -1; +0x10 an lwmutex that lets one PPU thread at a time as far as the ticket
 * lock. The SPU side (images 6, 7 and 8) takes a ticket (order + 1) and waits until freed is its number. TryLock succeeds only when
 * nobody holds the lock and nobody waits, so with five SPU threads in the queue the PPU thread rarely gets in.
 *
 * Which calls: all 113 calls of TryLock in the game are "try until it works" loops. A call is taken over only when the guest code
 * behind it is that loop, instruction by instruction (ds_lock_site). It needs no hook, so it works for every disc. The two DES_JOBS
 * switches need the hooks in the lifted code's patch; every disc has them (NOTES fix 486). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include "ppu_recomp.h"
#include "ds_disc.h"
#include "ps3emu/ps3_ftrace.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sched.h>
#endif

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_hle_register_fast(uint32_t nid, int (*fn)(ppu_context*));      /* runtime/ppu/ppu_hle.cpp */
void spu_lockline_lock(void);                                          /* runtime/spu/spu_coherency.c */
void spu_lockline_unlock(void);
int  spu_coh_is_reserved(uint32_t ea);
void spu_coh_notify_write(uint32_t ea);
int64_t sys_timer_usleep(ppu_context* ctx);                             /* runtime/syscalls/sys_timer.c */
int  ds_lock_try(ppu_context* ctx);
void ds_jobs_wake(ppu_context* ctx, void (*post)(ppu_context*), uint64_t queue, uint64_t control);
void ds_jobs_order(ppu_context* ctx);
void ds_jobs_room(ppu_context* ctx, void (*reserve)(ppu_context*), uint32_t queue, uint32_t islands);
}

namespace {

const uint32_t NID_TRYLOCK = 0xD06918C4u;             /* cellSyncMutexTryLock */

int env(const char* name, int top)
{
    const char* e = getenv(name);
    const int v = e ? atoi(e) : 0;
    return v < 0 || v > top ? 0 : v;
}
struct Switches {
    int ticket, log, wake, order, rest;
    Switches()
    {
        ticket = env("DES_LOCK_TICKET", 2);
        log = ticket == 2 || env("DES_LOCK_LOG", 1);
        wake = env("DES_JOBS_WAKE", 2);
        order = env("DES_JOBS_ORDER", 1);
#ifdef _WIN32
        rest = !getenv("DES_LOCK_REST") || env("DES_LOCK_REST", 1);
#else
        rest = env("DES_LOCK_REST", 1);
#endif
        if (ticket) fprintf(stderr, "[lock] cellSyncMutexTryLock loops wait in turn%s (DES_LOCK_TICKET=%d)\n", ticket == 2 ? ", checked" : "", ticket);
        if (wake) fprintf(stderr, "[jobs] %s (DES_JOBS_WAKE=%d)\n", wake == 1 ? "a new entry wakes an SPU thread for every collide task" : "counting the SPU threads that could be woken at once", wake);
        if (order) fprintf(stderr, "[jobs] the PPU thread takes broadphase jobs before integrate jobs (DES_JOBS_ORDER=1)\n");
    }
};
/* read at the first use, not when the program starts: on Android the launcher sets the variables after that */
const Switches& sw() { static const Switches s; return s; }

void drain(ppu_context* ctx) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf((void*)ctx); } }

/* ------------------------------------------------------------------------------------------------ the ticket lock */

inline uint32_t swap32(uint32_t v) { return __builtin_bswap32(v); }
inline uint32_t* word(uint32_t ea) { return (uint32_t*)(vm_base + ea); }
inline uint16_t freed_of(uint32_t w) { return (uint16_t)(w >> 16); }
inline uint16_t order_of(uint32_t w) { return (uint16_t)w; }

/* Is this call the loop "try, and on a miss sys_timer_usleep(1) and try again", without a way out? The code behind it says so:
 * ld r2,40(r1); li r11,0x8D (the syscall sys_timer_usleep); cmpwi cr7,r3,0; li r3,1 (its argument), and then either
 *   bne cr7 back to the sc that stands three instructions before the return address (sc; r3 = the lock; bl), or
 *   beq cr7 out; sc; b back to "r3 = the lock".
 * 104 of the US disc's 113 calls look like that (101 and 3), the four of the job queue among them; the other nine branch first, and
 * keep the lifted way. The same 104 in the programs of the Asia and Japan discs. The answer is kept per return address. */
bool ds_lock_site(uint32_t lr)
{
    static std::atomic<uint32_t> known[256];          /* the address, bit 0 = yes, bit 1 = no */
    if (lr < 0x10000u || (lr & 3u)) return false;
    std::atomic<uint32_t>& k = known[(lr >> 2) & 255u];
    const uint32_t v = k.load(std::memory_order_relaxed);
    if ((v & ~3u) == lr) return (v & 1u) != 0;
    uint32_t c[10];                                   /* c[3] is the one at the return address */
    memcpy(c, vm_base + lr - 12, sizeof c);
    for (uint32_t& i : c) i = swap32(i);
    const bool yes = c[3] == 0xE8410028u && c[4] == 0x3960008Du && c[5] == 0x2F830000u && c[6] == 0x38600001u &&
                     ((c[7] == 0x409EFFE4u && c[0] == 0x44000002u) || (c[7] >> 16 == 0x419Eu && c[8] == 0x44000002u && c[9] == 0x4BFFFFE0u));
    k.store(lr | (yes ? 1u : 2u), std::memory_order_relaxed);
    return yes;
}

struct Site { std::atomic<uint32_t> lr{0}; std::atomic<unsigned long long> calls{0}, waits{0}, us{0}, longest{0}; };
Site g_site[16];                                      /* the last one: all that find no place */
std::atomic<unsigned long long> g_bad{0}, g_again{0}, g_last_us{0};

Site& site(uint32_t lr)
{
    for (int i = 0; i < 15; i++) {
        uint32_t v = g_site[i].lr.load(std::memory_order_relaxed);
        if (v == lr) return g_site[i];
        if (!v && (g_site[i].lr.compare_exchange_strong(v, lr) || v == lr)) return g_site[i];
    }
    return g_site[15];
}
void report()
{
    const unsigned long long now = ps3_qpc_us();
    unsigned long long last = g_last_us.load(std::memory_order_relaxed);
    if (!last) { g_last_us.compare_exchange_strong(last, now); return; }
    if (now - last < 10000000ull || !g_last_us.compare_exchange_strong(last, now)) return;
    char b[1200]; int n = 0;
    for (Site& s : g_site)
        if (s.calls && n < (int)sizeof b - 120)
            n += snprintf(b + n, sizeof b - (size_t)n, "; %08X: %llu calls, %llu waited, %llu ms, longest %llu us", s.lr.load(), s.calls.load(),
                          s.waits.load(), s.us.load() / 1000, s.longest.exchange(0));
    fprintf(stderr, "[lock] %llu wrong turns, %llu times made new while waiting%s\n", g_bad.load(), g_again.load(), b);
}

inline void relax(int n)
{
    for (; n > 0; n--) {
#if defined(__x86_64__) || defined(_M_X64)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ __volatile__("yield");
#endif
    }
}
void yield_core()
{
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
}
/* 0.2 ms with the runtime's precise timer. Not Sleep(1): that is 1 to 16 ms, and if our number comes up in the meantime every SPU
 * thread behind us stands still for the rest of it. r3 is free here: it becomes the call's result. */
void nap(ppu_context* ctx)
{
    ctx->gpr[3] = 200;
    sys_timer_usleep(ctx);
}

/* order + 1, and the word it had. Under the lock-line lock with a notice to the SPUs, as cellSync.c does it: a PUTLLC compares and
 * then copies the whole 128-byte line under that lock, so this change is either seen by it or comes after it, never lost. The SPUs
 * only ever see a word that some take or release made: this is their own "take", bit for bit (order wraps by itself). */
uint32_t take_ticket(uint32_t ea)
{
    spu_lockline_lock();
    uint32_t raw = __atomic_load_n(word(ea), __ATOMIC_RELAXED), g;
    do g = swap32(raw);
    while (!__atomic_compare_exchange_n(word(ea), &raw, swap32((g & 0xFFFF0000u) | (uint16_t)(g + 1u)), false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
    if (spu_coh_is_reserved(ea)) spu_coh_notify_write(ea);
    spu_lockline_unlock();
    return g;
}

/* Waits until it is our turn. Returns false if the lock was made new meanwhile (cellSyncMutexInitialize sets it to 0): our number is
 * then no longer among those handed out and not served yet, nobody will ever call it, and the caller takes a new one.
 * The holder before us may be an SPU: its release is a PUTLLC, a copy of 128 bytes, and the new number can be seen before the copy is
 * over (and on ARM before what the holder wrote earlier). The copy is made under the lock-line lock, so to take that lock once after
 * our number came up means that all of it is there. TryLock changed the word under that lock and so had the same guarantee.
 * The holder needs a few microseconds, so: look again with short pauses for 50 us, then give the core away between looks, and after
 * 2 ms (a holder that has no core at all) sleep in between, so a PC with few cores is not kept from running the holder. */
bool wait_turn(ppu_context* ctx, uint32_t ea, uint16_t mine, uint32_t lr)
{
    const unsigned long long t0 = ps3_qpc_us();
    bool said = false;
    for (;;) {
        for (int i = 0; i < 16; i++) {
            const uint32_t g = swap32(__atomic_load_n(word(ea), __ATOMIC_ACQUIRE));
            const uint16_t ahead = (uint16_t)(mine - freed_of(g));
            if (ahead >= (uint16_t)(order_of(g) - freed_of(g))) return false;      /* asked first: made new, 0 is served and nobody's */
            if (!ahead) { spu_lockline_lock(); spu_lockline_unlock(); return true; }
            relax(ahead < 8 ? 8 * ahead : 64);
        }
        const unsigned long long us = ps3_qpc_us() - t0;
        if (us >= 2000) nap(ctx);
        else if (us >= 50) yield_core();
        if (us >= 2000000 && !said) {                 /* never seen; the word tells who is missing */
            said = true;
            const uint32_t g = swap32(__atomic_load_n(word(ea), __ATOMIC_RELAXED));
            fprintf(stderr, "[lock] waiting for 2 s: lock %08X, called from %08X, my number %u, served %u, handed out %u\n", ea, lr, mine, freed_of(g), order_of(g));
        }
    }
}

/* In turn is quick only while everyone in the queue has a core. With too few cores (4 logical processors, or more that other programs
 * keep busy) the number that is served often belongs to a thread that is not running: all the others spin, and take the core it needs.
 * Measured on 4: waits of up to 44 ms, 60 fps down to 7 for as long as many pieces moved, where the game's own way kept 60.
 * TryLock never queues, so it has no such chain, and both ways can be mixed call by call. So: waits of half a millisecond and more
 * fill a bucket that empties by 2% of the time that goes by; at 10 ms the calls go the game's own way for 10 s, and twice as long each
 * time (up to 320 s) unless the turns were good for a minute in between. */
const unsigned long long REST_WAIT = 500, REST_FULL = 10000, REST_FIRST = 10000000ull, REST_MOST = 320000000ull, REST_GOOD = 60000000ull;
std::atomic<unsigned long long> g_rest_until{0};      /* 0 = in turn */
std::atomic<unsigned> g_rests{0};
void long_wait(unsigned long long now, unsigned long long us)
{
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    static unsigned long long last = 0, sum = 0, ended = 0, length = REST_FIRST;
    if (busy.test_and_set(std::memory_order_acquire)) return;       /* another thread's wait is being counted */
    const unsigned long long out = now > last ? (now - last) / 50 : 0;
    sum = (sum > out ? sum - out : 0) + us;
    if (now > last) last = now;
    if (sum >= REST_FULL && !g_rest_until.load(std::memory_order_relaxed)) {
        if (now > ended && now - ended > REST_GOOD) length = REST_FIRST;
        ended = now + length;
        g_rest_until.store(ended, std::memory_order_relaxed);
        const unsigned n = ++g_rests;
        if (n <= 20 || !(n % 20)) fprintf(stderr, "[lock] the turns take too long (%llu us): the game's own way for %llu s (%u)\n", us, length / 1000000ull, n);
        length = length * 2 < REST_MOST ? length * 2 : REST_MOST;
        sum = 0;
    }
    busy.clear(std::memory_order_release);
}
/* true: this call goes the game's own way */
inline bool resting()
{
    unsigned long long until = g_rest_until.load(std::memory_order_relaxed);
    if (__builtin_expect(!until, 1)) return false;
    if (ps3_qpc_us() < until) return true;
    g_rest_until.compare_exchange_strong(until, 0, std::memory_order_relaxed);
    return false;
}

}  // namespace

/* Notes for the freeze recorder (ds_freeze.cpp), which reads them from another thread; nothing here depends on them: per guest thread
 * that waits for its turn {lock, its number, called from, 1}, the locks taken last, and the job queue {queue, control block}. */
extern "C" { uint32_t g_ds_lock_wait[64][4], g_ds_lock_seen[16], g_ds_jobs_at[2]; }
static inline void note(uint32_t* p, uint32_t v) { if (__atomic_load_n(p, __ATOMIC_RELAXED) != v) __atomic_store_n(p, v, __ATOMIC_RELAXED); }

/* The import cellSyncMutexTryLock(r3), asked before the normal handler (ps3_hle_register_fast). 0 = the normal handler does it. */
extern "C" int ds_lock_try(ppu_context* ctx)
{
    const Switches& s = sw();
    if (!s.ticket) return 0;
    const uint32_t ea = (uint32_t)ctx->gpr[3], lr = (uint32_t)ctx->lr;
    if (ea < 0x10000u || (ea & 3u) || resting() || !ds_lock_site(lr)) return 0;
    unsigned long long t0 = 0;
    const uint64_t ft0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    uint16_t mine;
    note(&g_ds_lock_seen[(ea >> 5) & 15u], ea);
    for (;;) {
        const uint32_t was = take_ticket(ea);
        mine = order_of(was);
        if (freed_of(was) == order_of(was)) break;    /* it was free */
        if (!t0) t0 = ps3_qpc_us();
        uint32_t* const w = g_ds_lock_wait[ctx->thread_id & 63u];
        w[0] = ea; w[1] = order_of(was); w[2] = lr;
        __atomic_store_n(&w[3], 1u, __ATOMIC_RELEASE);
        const bool turn = wait_turn(ctx, ea, order_of(was), lr);
        __atomic_store_n(&w[3], 0u, __ATOMIC_RELAXED);
        if (turn) break;
        g_again++;
    }
    if (t0 && s.rest) {
        const unsigned long long now = ps3_qpc_us();
        if (now - t0 >= REST_WAIT) long_wait(now, now - t0);
    }
    /* the waits show in PS3_FTRACE as calls of this import (the runtime makes no spans for fast handlers) */
    if (ft0 && t0) { const uint64_t ft1 = ps3_ft_now(); if (ft1 - ft0 >= ps3_ft_min_ns()) ps3_ft_span(PS3_FT_HLE, (uint32_t)ctx->thread_id, NID_TRYLOCK, lr, ft0, ft1); }
    if (s.log) {
        Site& w = site(lr);
        w.calls++;
        if (t0) {
            const unsigned long long us = ps3_qpc_us() - t0;
            unsigned long long top = w.longest.load(std::memory_order_relaxed);
            w.waits++; w.us += us;
            while (us > top && !w.longest.compare_exchange_weak(top, us)) { }
        }
        /* our turn: the owner before us has emptied the fields before it let go of the lock. Number 0 is the first turn of a new lock:
         * the program sets the owner to nobody then (011EC8E0, 011E1330), but not the count, which holds whatever the memory held. */
        if (s.ticket == 2) {
            const uint64_t owner = vm_read64(ea + 8);
            const uint32_t depth = vm_read32(ea + 4);
            if ((owner != ~0ull || (depth && mine)) && g_bad++ < 10)
                fprintf(stderr, "[lock] WRONG TURN: lock %08X from %08X: owner %llX, count %u, word %08X\n", ea, lr, (unsigned long long)owner, depth, vm_read32(ea));
        }
        report();
    }
    ctx->gpr[3] = 0;                                  /* CELL_OK */
    return 1;
}
namespace {
/* the runtime's table is plain memory, there before any constructor runs */
struct Register { Register() { ps3_hle_register_fast(NID_TRYLOCK, ds_lock_try); } } g_register;
}

/* ------------------------------------------------------------------------------------------------ the job queue */

/* In func_010CF7A8 (addJob) and func_010CFEE0 (finishAddJobAndGetNextJob), under the queue's lock, right after an entry for the SPU
 * threads went in and one of them was woken. The control block: + 8 the number of SPU threads asleep on the semaphore at queue + 0x74
 * (who wakes one takes it off that number first), + 0x64 queue 4, the collide jobs: data, room, first, end, count; 128 bytes an
 * entry. A collide entry (type 0xD) is cut on the way out (func_0121D0A0): u16 + 0x16 parts for each taker, the rest of u16 + 0x14
 * goes back. So the queue holds the sum of ceil(parts / per) tasks. Now each woken thread wakes the next one after it has had the lock
 * and taken its share. Here all that have a task are woken at once. The wakes already on their way (the semaphore's value) are
 * taken off. A thread that comes too late finds the queue empty, counts itself asleep again and waits: the same thing that happens
 * today when another thread is quicker. */
extern "C" void ds_jobs_wake(ppu_context* ctx, void (*post)(ppu_context*), uint64_t queue, uint64_t control)
{
    note(&g_ds_jobs_at[0], (uint32_t)queue);
    note(&g_ds_jobs_at[1], (uint32_t)control);
    const int mode = sw().wake;
    if (__builtin_expect(!mode, 1)) return;
    const uint32_t q = (uint32_t)control + 0x64u, asleep_ea = (uint32_t)control + 8u, sem = vm_read32((uint32_t)queue + 0x74u);
    const uint32_t data = vm_read32(q), room = vm_read32(q + 4), first = vm_read32(q + 8), count = vm_read32(q + 0x10);
    const int32_t asleep = (int32_t)vm_read32(asleep_ea);
    static std::atomic<unsigned long long> calls{0}, seen{0}, idle{0}, woken{0}, last_us{0};
    const unsigned long long now = ps3_qpc_us();
    unsigned long long last = last_us.load(std::memory_order_relaxed);
    if (now - last >= 10000000ull && last_us.compare_exchange_strong(last, now) && last)
        fprintf(stderr, "[jobs] %llu entries for the SPU threads, on average %.1f collide tasks in the queue and %.1f threads asleep then, %llu more threads %s\n",
                calls.load(), (double)seen.load() / (double)calls.load(), (double)idle.load() / (double)calls.load(), woken.load(), mode == 1 ? "woken" : "could be woken");
    calls++;
    if (asleep > 0) idle += (unsigned long long)asleep;
    if (!count || count > room || first >= room || count > 4096u) return;
    uint32_t tasks = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t e = data + (first + i) % room * 0x80u, parts = vm_read16(e + 0x14u), per = vm_read16(e + 0x16u);
        tasks += vm_read16(e) == 0xDu && per && parts > per ? (parts + per - 1u) / per : 1u;
    }
    seen += tasks;
    const int32_t open = (int32_t)tasks - (int32_t)(vm_read32(vm_read32(sem + 4u)) & 0xFFFFu);
    const int32_t more = open < asleep ? open : asleep;
    if (more <= 0) return;
    woken += (unsigned long long)more;
    if (mode != 1) return;
    for (int32_t i = 1; i <= more; i++) {
        vm_write32(asleep_ea, (uint32_t)(asleep - i));
        ctx->gpr[3] = sem;
        ctx->gpr[4] = 1;
        ctx->lr = DS.wake_lr;                          /* as the call before this one */
        post(ctx);                                    /* func_010D4808 */
        drain(ctx);
    }
}

/* At the top of func_010CE738(queue, policy), which writes the order in which each kind of thread looks into the queues. Policy 0:
 * the PPU threads look for their own jobs, then integrate, then broadphase, then collide. Policy 1: broadphase before integrate.
 * Policy 2: queues 0 and 1 only, integrate and collide are the SPUs'. That is what the game sets in every update (func_001D1E30,
 * func_011DDB00; found in fix 459), and it is left alone, so this switch does nothing in the game's steps. */
extern "C" void ds_jobs_order(ppu_context* ctx)
{
    if (sw().order && !(uint32_t)ctx->gpr[4]) ctx->gpr[4] = 1;
}

/* In func_0121D0A0 (the queue's lock is held), after a broadphase job has split islands off: `islands` is their number now.
 * Every island gives one job (type 0xE) to queue 0 when its collide tasks are done. The game makes that queue as long as the number
 * of islands when a step starts, 128 at least, and in the middle of a step it lengthens only the queues of the collide jobs (3 and 4).
 * The PPU looks before it adds an entry, the SPU does not. So with more than 128 islands split off in one step and the PPU thread
 * kept from emptying the queue, the SPUs' next entry goes over the oldest one: that island's results are never fetched, and the new
 * entry is taken twice, the second time with its header and result blocks long given back (NOTES 485).
 * reserve = the game's own function for the start of a step (func_010CF180, by its stub): it makes the queues 0, 1, 3 and 4 longer
 * and keeps what is in them. It takes the lock a second time as its owner. */
extern "C" void ds_jobs_room(ppu_context* ctx, void (*reserve)(ppu_context*), uint32_t queue, uint32_t islands)
{
    static const bool on = [] { const char* e = getenv("DES_JOBS_ROOM"); return !e || atoi(e) != 0; }();
    const uint32_t room = vm_read32(vm_read32(queue + 0x38u) + 0x18u), want = islands + islands / 4u + 16u;
    if (!on || room >= want || islands > 0x4000u) return;
    /* a call in a place where the program has none: everything it may change comes back */
    uint64_t gpr[13]; uint8_t fpr[14 * sizeof ctx->fpr[0]], vr[20 * sizeof ctx->vr[0]];
    memcpy(gpr, ctx->gpr, sizeof gpr); memcpy(fpr, ctx->fpr, sizeof fpr); memcpy(vr, ctx->vr, sizeof vr);
    const uint64_t lr = ctx->lr, ctr = ctx->ctr;
    const uint32_t cr = ctx->cr, xer = ctx->xer;
    ctx->gpr[3] = queue;
    ctx->gpr[4] = want;
    ctx->lr = DS.room_lr;                                  /* as the call before this one */
    reserve(ctx);
    drain(ctx);
    memcpy(ctx->gpr, gpr, sizeof gpr); memcpy(ctx->fpr, fpr, sizeof fpr); memcpy(ctx->vr, vr, sizeof vr);
    ctx->lr = lr; ctx->ctr = ctr; ctx->cr = cr; ctx->xer = xer;
    static std::atomic<unsigned> times{0};
    const unsigned n = ++times;
    if (n <= 5 || !(n % 100)) fprintf(stderr, "[jobs] %u islands in one step: the queue of finished collide work is made longer, %u to %u (%u)\n", islands, room, vm_read32(vm_read32(queue + 0x38u) + 0x18u), n);
}
