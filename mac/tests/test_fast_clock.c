/* runtime/platform/fast_clock.h on this Mac's arm64 timer (forced on with PS3_FAST_CLOCK_TEST; in the
 * runtime it is compiled for arm64 Linux / Android only): it keeps pace with CLOCK_MONOTONIC, never
 * goes backwards, and PS3_FAST_CLOCK=0 turns it off. */
#if defined(__aarch64__)
#define PS3_FAST_CLOCK_TEST 1
#include "fast_clock.h"
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#if defined(__aarch64__)
static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int main(void)
{
    unsetenv("PS3_FAST_CLOCK");
    const uint64_t f0 = ps3_fast_clock_ns(), m0 = mono_ns();
    assert(f0 != 0 && ps3_fast_clock_state_ == 1);            /* usable on this machine */
    uint64_t prev = f0;
    for (int i = 0; i < 1000000; i++) {                        /* monotonic */
        const uint64_t f = ps3_fast_clock_ns();
        assert(f >= prev);
        prev = f;
    }
    struct timespec nap = {0, 50000000};
    nanosleep(&nap, NULL);
    const uint64_t df = ps3_fast_clock_ns() - f0, dm = mono_ns() - m0;
    /* the same span as CLOCK_MONOTONIC within 0.5% (both read across the same 50 ms nap) */
    printf("fast clock: %llu ns over CLOCK_MONOTONIC's %llu ns\n", (unsigned long long)df, (unsigned long long)dm);
    assert(df * 1000 >= dm * 995 && df * 1000 <= dm * 1005);

    /* cost against clock_gettime */
    volatile uint64_t sink = 0;
    const uint64_t t0 = mono_ns();
    for (int i = 0; i < 10000000; i++) sink += ps3_fast_clock_ns();
    const uint64_t t1 = mono_ns();
    for (int i = 0; i < 10000000; i++) sink += mono_ns();
    const uint64_t t2 = mono_ns();
    printf("10M reads: fast clock %.1f ms, clock_gettime %.1f ms\n", (t1 - t0) / 1e6, (t2 - t1) / 1e6);

    /* PS3_FAST_CLOCK=0: not usable, the caller falls back */
    setenv("PS3_FAST_CLOCK", "0", 1);
    ps3_fast_clock_state_ = 0;
    assert(ps3_fast_clock_ns() == 0 && ps3_fast_clock_state_ == 2);
    puts("fast clock: ok");
    return 0;
}
#else
int main(void) { puts("fast clock: not an arm64 host, skipped"); return 0; }
#endif
