/* The live switches of the Settings menu that need no game (NOTES 497): the guest clock's change of speed
 * (runtime/syscalls/guest_clock.h), sound on / off (libs/audio/audio_mute.h), the rate and play switches
 * (project/ds_settings_play.cpp). */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <atomic>
#include <chrono>
#include <random>
#include <thread>
#include <vector>
#include "audio_mute.h"
#include "ds_settings_host.h"
#include "guest_clock.h"

static uint64_t g_t;           /* a counter that moves on by itself, as a real one does */
static uint64_t fake_now(void) { return g_t++; }
static uint64_t real_now(void) { return (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count(); }

/* 1,000 random switches: never backwards, never a jump, and the sum of the pieces is right */
static void clock_switches(uint64_t start)
{
    std::mt19937_64 rnd(497 + start);
    const int speeds[] = { 10, 100, 100, 167, 200, 200, 133, 1000 };
    guest_clock c = {};
    g_t = start;
    assert(guest_clock_init(&c, 100) && !guest_clock_init(&c, 200) && guest_clock_pct(&c) == 100);
    uint64_t last = guest_clock_read(&c, fake_now), x = g_t;
    assert(last == start);                          /* 100 % and never changed: the counter itself */
    long double want = (long double)last;
    int pct = 100;
    for (int i = 0; i < 1000; i++) {
        const uint64_t steps = rnd() % 20;
        for (uint64_t k = 0; k < steps; k++) {
            g_t += rnd() % (i % 7 ? 200000 : 4000000000ull);
            const uint64_t t = g_t, g = guest_clock_read(&c, fake_now);
            want += (long double)(t - (x - 1)) * pct / 100; x = t + 1;
            assert(g >= last && fabsl((long double)g - want) < 1001);      /* a tick lost at most at each switch so far */
            last = g;
        }
        const uint64_t before = g_t;
        const int to = speeds[rnd() % (sizeof speeds / sizeof *speeds)];
        guest_clock_set(&c, to, fake_now, 10);
        const uint64_t t = g_t, g = guest_clock_read(&c, fake_now);
        assert(t - before < 32 && guest_clock_pct(&c) == to);
        assert(g >= last && g - last <= (t + 1 - (x - 1)) * (uint64_t)(pct > to ? pct : to) / 100 + 2);   /* no jump at the switch */
        want = (long double)g; x = t + 1; pct = to; last = g;
    }
}

/* the same with threads that read all the time and tell each other what they saw */
static void clock_threads(void)
{
    static guest_clock c;
    static std::atomic<uint64_t> seen{ 0 };
    static std::atomic<bool> stop{ false };
    static std::atomic<unsigned long long> reads{ 0 };
    guest_clock_init(&c, 200);
    std::vector<std::thread> t;
    for (int i = 0; i < 3; i++) t.emplace_back([] {
        unsigned long long n = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            const uint64_t s = seen.load(std::memory_order_seq_cst);
            const uint64_t g = guest_clock_read(&c, real_now);
            assert(g >= s);                                       /* not before what any thread has seen */
            uint64_t o = seen.load(); while (o < g && !seen.compare_exchange_weak(o, g)) { }
            n++;
        }
        reads += n;
    });
    std::mt19937 rnd(1);
    const int speeds[] = { 100, 167, 200, 1000, 10 };
    for (int i = 0; i < 1000; i++) {
        guest_clock_set(&c, speeds[rnd() % 5], real_now, 1000);
        const uint64_t until = real_now() + rnd() % 200000;      /* not a sleep: 15 ms each on Windows */
        while (real_now() < until) std::this_thread::yield();
    }
    stop = true;
    for (auto& th : t) th.join();
    printf("  %llu reads by three threads over 1000 switches\n", reads.load());
}

static void sound(void)
{
    float b[512], gain = -1.0f;
    const auto fill = [&] { for (float& f : b) f = 1.0f; };
    fill(); audio_mute_apply(b, 256, 0, &gain); for (float f : b) assert(f == 1.0f);         /* on from the start: untouched */
    fill(); audio_mute_apply(b, 256, 1, &gain);                                              /* off: down over one block */
    for (int i = 0; i < 256; i++) { assert(b[2 * i] == b[2 * i + 1]); assert(fabsf((i ? b[2 * i - 2] : 1.0f) - b[2 * i] - 1.0f / 256) < 1e-6f); }
    assert(b[510] == 0.0f);
    fill(); audio_mute_apply(b, 256, 1, &gain); for (float f : b) assert(f == 0.0f);
    fill(); audio_mute_apply(b, 256, 0, &gain); assert(b[0] == 1.0f / 256 && b[511] == 1.0f);  /* on again */
    fill(); audio_mute_apply(b, 256, 0, &gain); for (float f : b) assert(f == 1.0f);
    gain = -1.0f; fill(); audio_mute_apply(b, 256, 1, &gain); for (float f : b) assert(f == 0.0f);   /* AUDIO_MUTE: silent from the first */
}

static void switches(void)
{
    assert(ds_rate_sixty(1) == 1 && ds_rate_sixty(0) == 0 && ds_rate_max_fps(0) == 0);       /* untouched: the caller's own */
    ds_rate_set(0, 60); assert(ds_rate_sixty(1) == 0 && ds_rate_max_fps(0) == 60);
    ds_rate_set(1, 240); assert(ds_rate_sixty(0) == 1 && ds_rate_max_fps(0) == 240);
    assert(ds_play_get(DS_PLAY_GOD) == -1 && ds_play_get(9) == -1);
    assert(ds_play_poll(DS_PLAY_GOD, 0) == 0 && ds_play_get(DS_PLAY_GOD) == 0);
    ds_play_set(DS_PLAY_GOD, 1); assert(ds_play_get(DS_PLAY_GOD) == 1 && ds_play_poll(DS_PLAY_GOD, 0) == 1);
    assert(ds_play_poll(DS_PLAY_GOD, 0) == 0 && ds_play_get(DS_PLAY_GOD) == 0);              /* F9 since: the hotkey counts */
    assert(ds_play_get(DS_PLAY_ROLL) == 0);                                                  /* no roll yet: the variable's */
    ds_play_set(DS_PLAY_ROLL, 1); assert(ds_play_get(DS_PLAY_ROLL) == 1 && ds_play_poll(DS_PLAY_ROLL, 0) == 1);
    assert(!ds_player_wanted() && ds_player_hp() == -1);
    ds_player_want(1); ds_player_report(500); assert(ds_player_wanted() && ds_player_hp() == 500);
    ds_player_report(-7); assert(ds_player_hp() == -1);
    ds_player_report(9); ds_player_want(0); assert(ds_player_hp() == -1);
}

int main(void)
{
    clock_switches(0); clock_switches(123456789012ull); clock_switches(0x0020000000000000ull);
    clock_threads();
    sound();
    switches();
    printf("settings speed: ok\n");
    return 0;
}
