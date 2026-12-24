/* Put in front of the runtime's own files by test_wake_fast.py (NOTES fix 461). On Linux: the real headers, with the futex calls
 * counted. On Windows: the Linux side of those files is compiled for this PC. What it needs of pthread.h, time.h and the futex call is
 * a model in test_wake_fast.cpp, made of real threads: the kernel's compare-and-queue in one step, and a mutex and a condition variable
 * on top of it that take the same number of futex calls as Android's libc. The headers of those names are empty files then. */
#pragma once
#ifdef _WIN32
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <sys/stat.h>
#include <sys/types.h>
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* futex calls; held = wakes made while the thread holds the lock-line lock; dead = signals to a destroyed condition variable */
typedef struct { long long wait, sleep, wake, wake_none, held, dead; } test_count;
extern int g_test_signal_delay;                                  /* us between the unlock and the signal, to let a destroy in */
test_count test_counted(void);                                   /* since the last call */
void* test_pages(size_t n);                                      /* zeroed; an access after test_unpages is a fault */
void test_unpages(void* p, size_t n);
void test_four_cores(void);
void test_lock_held(int yes);                                    /* the lock-line lock, set by the test's threads */
long test_syscall(long nr, ...);
#ifdef _WIN32
typedef struct { volatile int v; } pthread_mutex_t;
typedef struct { volatile unsigned state; volatile int waiters, dead; } pthread_cond_t;
typedef struct { pthread_mutex_t m; } pthread_rwlock_t;
typedef volatile int pthread_once_t;
typedef int pthread_mutexattr_t;
typedef void* pthread_t;
#define PTHREAD_MUTEX_INITIALIZER { 0 }
#define PTHREAD_COND_INITIALIZER { 0, 0, 0 }
#define PTHREAD_ONCE_INIT 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define SYS_futex 98
#define SYS_gettid 178
int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* a);
int pthread_mutex_destroy(pthread_mutex_t* m);
int pthread_mutex_lock(pthread_mutex_t* m);
int pthread_mutex_trylock(pthread_mutex_t* m);
int pthread_mutex_unlock(pthread_mutex_t* m);
int pthread_mutexattr_init(pthread_mutexattr_t* a);
int pthread_mutexattr_settype(pthread_mutexattr_t* a, int t);
int pthread_mutexattr_destroy(pthread_mutexattr_t* a);
int pthread_cond_init(pthread_cond_t* c, const void* a);
int pthread_cond_destroy(pthread_cond_t* c);
int pthread_cond_signal(pthread_cond_t* c);
int pthread_cond_broadcast(pthread_cond_t* c);
int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m);
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t);
int pthread_rwlock_init(pthread_rwlock_t* l, const void* a);
int pthread_rwlock_wrlock(pthread_rwlock_t* l);
int pthread_rwlock_trywrlock(pthread_rwlock_t* l);
int pthread_rwlock_rdlock(pthread_rwlock_t* l);
int pthread_rwlock_tryrdlock(pthread_rwlock_t* l);
int pthread_rwlock_unlock(pthread_rwlock_t* l);
int pthread_once(pthread_once_t* o, void (*f)(void));
int pthread_create(pthread_t* t, const void* a, void* (*f)(void*), void* p);
int pthread_join(pthread_t t, void** r);
pthread_t pthread_self(void);
int clock_gettime(int c, struct timespec* t);
int nanosleep(const struct timespec* t, struct timespec* rest);
int sched_yield(void);
int getpid(void);
int isatty(int fd);
#undef fileno
#define fileno(f) 2
/* runtime/memory/vm.h asks for sys/mman.h and more: only what sys_event.c and sys_semaphore.c use of it */
#define VM_H
typedef struct { int unused; } vm_stack_alloc;
extern uint8_t* vm_base;
static inline void* vm_to_host(uint32_t a) { return vm_base + a; }
static inline int vm_is_valid_addr(uint32_t a) { return a < 0x10000u; }
#endif
#ifdef __cplusplus
}
#endif
#if !defined(TEST_HOST_SIDE)
#define syscall test_syscall
#ifdef _WIN32
#undef _WIN32
#undef _WIN64
#undef _MSC_VER
#define __linux__ 1
#define _ReadWriteBarrier test_rw_barrier      /* built into the compiler for Windows */
#define _ReadBarrier test_r_barrier
#define _WriteBarrier test_w_barrier
#define mkdir(p, m) (-1)
#define WaitOnAddress runtime_WaitOnAddress        /* the model uses the ones of Windows */
#define WakeByAddressSingle runtime_WakeByAddressSingle
#define WakeByAddressAll runtime_WakeByAddressAll
#define GetLastError runtime_GetLastError
#define SetLastError runtime_SetLastError
#endif
#endif
