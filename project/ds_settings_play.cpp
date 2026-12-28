/* The rate and play switches between the Settings menu and the lifted code (ds_settings_host.h, NOTES 497). -1 = the menu
 * has not touched it: the caller's own value from its variable stays. */
#include <atomic>
#include <stdlib.h>
#include "ds_settings_host.h"

namespace {
std::atomic<int> g_sixty{ -1 }, g_max_fps{ -1 };
std::atomic<int> g_want[DS_PLAY_COUNT] = { -1, -1, -1, -1 };   /* asked for, not yet taken */
std::atomic<int> g_now[DS_PLAY_COUNT] = { -1, -1, -1, -1 };    /* what the lifted code uses */
std::atomic<int> g_player_want{ 0 }, g_player_hp{ -1 };
bool known(int w) { return w >= 0 && w < DS_PLAY_COUNT; }
}

extern "C" {
void ds_rate_set(int sixty, int max_fps) { g_max_fps.store(max_fps, std::memory_order_relaxed); g_sixty.store(sixty ? 1 : 0, std::memory_order_relaxed); }
int ds_rate_sixty(int from_env) { const int v = g_sixty.load(std::memory_order_relaxed); return v < 0 ? from_env : v; }
int ds_rate_max_fps(int from_env) { const int v = g_max_fps.load(std::memory_order_relaxed); return v < 0 ? from_env : v; }

void ds_play_set(int which, int on) { if (known(which)) g_want[which].store(on ? 1 : 0); }
int ds_play_get(int which)
{
    if (!known(which)) return -1;
    const int w = g_want[which].load();
    if (w >= 0) return w;
    const int n = g_now[which].load();
    if (n < 0 && which == DS_PLAY_ROLL) {   /* the lifted code first asks at the first roll: until then its variable's value */
        static const int env = [] { const char* e = getenv("DES_OMNIROLL"); return e && *e == '1' ? 1 : 0; }();
        return env;
    }
    return n;
}
int ds_play_poll(int which, int now)
{
    if (!known(which)) return now;
    if (g_want[which].load(std::memory_order_relaxed) >= 0) {
        const int w = g_want[which].exchange(-1);
        if (w >= 0) now = w;
    }
    g_now[which].store(now, std::memory_order_relaxed);
    return now;
}

void ds_player_want(int on) { g_player_want.store(on ? 1 : 0); if (!on) g_player_hp.store(-1); }
int ds_player_wanted(void) { return g_player_want.load(std::memory_order_relaxed); }
void ds_player_report(int hp) { g_player_hp.store(hp < 0 ? -1 : hp); }
int ds_player_hp(void) { return g_player_hp.load(); }
}
