/* The host side of test_wake_fast.py: four cores, pages that fault once they are given back, and on Windows the model of futex and
 * pthread described in test_wake_fast.h. */
#define TEST_HOST_SIDE
#include "test_wake_fast.h"
#include <atomic>
int g_test_signal_delay;
static std::atomic<long long> n_wait{0}, n_sleep{0}, n_wake{0}, n_none{0}, n_held{0}, n_dead{0};
static thread_local int t_held;
void test_lock_held(int yes) { t_held = yes; }
test_count test_counted(void)
{
    test_count c = { n_wait.exchange(0), n_sleep.exchange(0), n_wake.exchange(0), n_none.exchange(0), n_held.exchange(0), n_dead.exchange(0) };
    return c;
}
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#pragma comment(lib, "synchronization.lib")
void* test_pages(size_t n) { return VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
void test_unpages(void* p, size_t) { VirtualFree(p, 0, MEM_RELEASE); }
void test_four_cores(void)
{
    SYSTEM_INFO s; GetSystemInfo(&s);
    SetProcessAffinityMask(GetCurrentProcess(), s.dwNumberOfProcessors >= 16 ? (DWORD_PTR)0x55 << (s.dwNumberOfProcessors - 8) : 0xF);
}
/* ---- futex: compare and queue under one lock, wake takes them out of the queue in turn. A wake uses the address only. */
struct Sleeper { const volatile void* at; Sleeper* next; bool queued; volatile LONG go; };
static struct { SRWLOCK l; Sleeper* first; } g_bucket[256];
static double now_ms() { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return (double)c.QuadPart * 1e3 / (double)f.QuadPart; }
static int bucket(const volatile void* p) { return (int)(((uintptr_t)p >> 2) * 0x9E3779B97F4A7C15ull >> 56); }
static int futex_wait(const volatile void* p, unsigned val, double ms /* < 0 = no end */)
{
    n_wait++;
    auto& b = g_bucket[bucket(p)];
    Sleeper s = { p, nullptr, true, 0 };
    AcquireSRWLockExclusive(&b.l);
    if (*(const volatile unsigned*)p != val) { ReleaseSRWLockExclusive(&b.l); return EAGAIN; }
    Sleeper** q = &b.first; while (*q) q = &(*q)->next;
    *q = &s;
    ReleaseSRWLockExclusive(&b.l);
    n_sleep++;
    const double end = now_ms() + ms;
    for (;;) {
        LONG zero = 0;
        if (s.go) return 0;
        const double left = end - now_ms();
        if (ms >= 0 && left <= 0) break;
        WaitOnAddress(&s.go, &zero, sizeof zero, ms < 0 ? INFINITE : (DWORD)left + 1);
    }
    AcquireSRWLockExclusive(&b.l);
    const bool timeout = s.queued;
    if (timeout) { for (q = &b.first; *q != &s; q = &(*q)->next) {} *q = s.next; }
    ReleaseSRWLockExclusive(&b.l);
    return timeout ? ETIMEDOUT : 0;
}
static int futex_wake(const volatile void* p, int n)
{
    n_wake++; n_held += t_held;
    auto& b = g_bucket[bucket(p)];
    int k = 0;
    AcquireSRWLockExclusive(&b.l);
    for (Sleeper** q = &b.first; *q && k < n;) {
        Sleeper* s = *q;
        if (s->at != p) { q = &s->next; continue; }
        *q = s->next; s->queued = false; k++;
        volatile LONG* go = &s->go;
        InterlockedExchange(go, 1);                     /* s may be gone from here on */
        WakeByAddressSingle((void*)go);
    }
    ReleaseSRWLockExclusive(&b.l);
    if (!k) n_none++;
    return k;
}
static double ms_of(const struct timespec* t) { return (double)t->tv_sec * 1e3 + (double)t->tv_nsec / 1e6; }
long test_syscall(long nr, ...)
{
    if (nr == SYS_gettid) return (long)GetCurrentThreadId();
    va_list a; va_start(a, nr);
    void* p = va_arg(a, void*); const int op = va_arg(a, int); const unsigned v = va_arg(a, unsigned); const struct timespec* t = va_arg(a, const struct timespec*);
    va_end(a);
    if (nr != SYS_futex || (op != 128 && op != 129) || ((uintptr_t)p & 3)) { fprintf(stderr, "FAILED: a system call the test does not know: %ld %d %p\n", nr, op, p); _exit(4); }
    if (op == 129) return futex_wake(p, (int)v);
    const int r = futex_wait(p, v, t ? ms_of(t) : -1);
    if (r) { errno = r; return -1; }
    return 0;
}
/* ---- a mutex: 0 free, 1 taken, 2 taken and somebody sleeps; and a condition variable that knows whether anybody waits */
#define V(m) ((volatile LONG*)&(m)->v)
int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t*) { m->v = 0; return 0; }
int pthread_mutex_destroy(pthread_mutex_t*) { return 0; }
int pthread_mutex_trylock(pthread_mutex_t* m) { return InterlockedCompareExchange(V(m), 1, 0) ? EBUSY : 0; }
int pthread_mutex_lock(pthread_mutex_t* m)
{
    if (!InterlockedCompareExchange(V(m), 1, 0)) return 0;
    while (InterlockedExchange(V(m), 2)) futex_wait(&m->v, 2, -1);
    return 0;
}
int pthread_mutex_unlock(pthread_mutex_t* m) { if (InterlockedExchange(V(m), 0) == 2) futex_wake(&m->v, 1); return 0; }
int pthread_mutexattr_init(pthread_mutexattr_t* a) { *a = 0; return 0; }
int pthread_mutexattr_settype(pthread_mutexattr_t* a, int t) { *a = t; return 0; }
int pthread_mutexattr_destroy(pthread_mutexattr_t*) { return 0; }
int pthread_cond_init(pthread_cond_t* c, const void*) { c->state = 0; c->waiters = 0; c->dead = 0; return 0; }
int pthread_cond_destroy(pthread_cond_t* c) { c->dead = 1; return 0; }
static int pulse(pthread_cond_t* c, int n)
{
    if (g_test_signal_delay) { const double t = now_ms(); while (now_ms() - t < g_test_signal_delay / 1e3) YieldProcessor(); }
    if (c->dead) n_dead++;
    if (!c->waiters) return 0;
    InterlockedIncrement((volatile LONG*)&c->state);
    futex_wake(&c->state, n);
    return 0;
}
int pthread_cond_signal(pthread_cond_t* c) { return pulse(c, 1); }
int pthread_cond_broadcast(pthread_cond_t* c) { return pulse(c, INT_MAX); }
static int cond_wait(pthread_cond_t* c, pthread_mutex_t* m, double ms)
{
    const unsigned old = c->state;
    InterlockedIncrement((volatile LONG*)&c->waiters);
    pthread_mutex_unlock(m);
    const int r = futex_wait(&c->state, old, ms);
    InterlockedDecrement((volatile LONG*)&c->waiters);
    pthread_mutex_lock(m);
    return r == ETIMEDOUT ? ETIMEDOUT : 0;
}
int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) { return cond_wait(c, m, -1); }
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t)
{
    struct timespec n; clock_gettime(CLOCK_REALTIME, &n);
    const double ms = ms_of(t) - ms_of(&n);
    return cond_wait(c, m, ms > 0 ? ms : 0);
}
int pthread_rwlock_init(pthread_rwlock_t* l, const void*) { l->m.v = 0; return 0; }
int pthread_rwlock_wrlock(pthread_rwlock_t* l) { return pthread_mutex_lock(&l->m); }
int pthread_rwlock_trywrlock(pthread_rwlock_t* l) { return pthread_mutex_trylock(&l->m); }
int pthread_rwlock_rdlock(pthread_rwlock_t* l) { return pthread_mutex_lock(&l->m); }
int pthread_rwlock_tryrdlock(pthread_rwlock_t* l) { return pthread_mutex_trylock(&l->m); }
int pthread_rwlock_unlock(pthread_rwlock_t* l) { return pthread_mutex_unlock(&l->m); }
static SRWLOCK g_once = SRWLOCK_INIT;
int pthread_once(pthread_once_t* o, void (*f)(void))
{
    if (*o == 2) return 0;
    AcquireSRWLockExclusive(&g_once);
    if (*o != 2) { f(); InterlockedExchange((volatile LONG*)o, 2); }
    ReleaseSRWLockExclusive(&g_once);
    return 0;
}
struct Start { void* (*f)(void*); void* p; };
static DWORD WINAPI thread_main(void* v) { Start s = *(Start*)v; delete (Start*)v; s.f(s.p); return 0; }
int pthread_create(pthread_t* t, const void*, void* (*f)(void*), void* p) { *t = CreateThread(nullptr, 0, thread_main, new Start{ f, p }, 0, nullptr); return *t ? 0 : EAGAIN; }
int pthread_join(pthread_t t, void**) { WaitForSingleObject(t, INFINITE); CloseHandle(t); return 0; }
pthread_t pthread_self(void) { return (pthread_t)(uintptr_t)GetCurrentThreadId(); }
int clock_gettime(int c, struct timespec* t)
{
    if (c == CLOCK_REALTIME) {
        FILETIME f; GetSystemTimePreciseAsFileTime(&f);
        const unsigned long long v = ((unsigned long long)f.dwHighDateTime << 32 | f.dwLowDateTime) - 116444736000000000ull;
        t->tv_sec = (time_t)(v / 10000000u); t->tv_nsec = (long)(v % 10000000u) * 100; return 0;
    }
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    t->tv_sec = (time_t)(q.QuadPart / f.QuadPart); t->tv_nsec = (long)((q.QuadPart % f.QuadPart) * 1000000000 / f.QuadPart);
    return 0;
}
int nanosleep(const struct timespec* t, struct timespec*) { Sleep((DWORD)ms_of(t) ? (DWORD)ms_of(t) : 1); return 0; }
int sched_yield(void) { SwitchToThread(); return 0; }
int getpid(void) { return (int)GetCurrentProcessId(); }
int isatty(int) { return 1; }
#else
void* test_pages(size_t n) { void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return p == MAP_FAILED ? nullptr : p; }
void test_unpages(void* p, size_t n) { munmap(p, n); }
void test_four_cores(void)
{
    cpu_set_t have, use; CPU_ZERO(&use);
    if (sched_getaffinity(0, sizeof have, &have)) return;
    for (int i = 0, k = 0; i < CPU_SETSIZE && k < 4; i++) if (CPU_ISSET(i, &have)) { CPU_SET(i, &use); k++; }
    sched_setaffinity(0, sizeof use, &use);
}
/* the real kernel; the calls inside the C library's mutexes and condition variables are not counted here */
long test_syscall(long nr, ...)
{
    va_list v; va_start(v, nr); long a[6]; for (long& x : a) x = va_arg(v, long); va_end(v);
    if (nr == SYS_futex) ((int)a[1] == 128 ? n_wait : n_wake)++, n_held += (int)a[1] != 128 && t_held;
    const long r = syscall(nr, a[0], a[1], a[2], a[3], a[4], a[5]);
    if (nr == SYS_futex) { if ((int)a[1] == 128) { if (!r || errno != EAGAIN) n_sleep++; } else if (!r) n_none++; }
    return r;
}
#endif
