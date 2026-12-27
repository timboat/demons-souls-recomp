/* What a player on Windows or on native Linux (x86-64) gets without setting anything (NOTES fix 482): the native and quicker parts for many moving pieces,
 * particles and draw calls. Each was compared in the game with the lifted code, 0 differences (NOTES 372 to 397).
 *
 * A variable that is set stays as it is: NAME=0 turns one part back, DES_SPEED=0 these ten
 * (not the build options that came with them: docs/NOTES.md, 482). Android has its own list
 * (android/android_main.cpp), macOS has not been played with them. That goes for the Windows program under Wine or Proton too:
 * nothing is set there unless DES_SPEED=1. Native Linux: on since a tour of all worlds with them on a Steam Deck. All discs since NOTES fix 486; lifted code from before that has no hooks (CMakeLists.txt looks).
 *
 * It runs before main(): every reader of these variables asks at its first use, in the game's own threads. */
#if (defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__) && defined(__x86_64__))) && defined(DS_SPEED_HOOKS)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static void put(const char* k) { _putenv_s(k, "1"); }
#else
static void put(const char* k) { setenv(k, "1", 1); }
#endif

namespace {
const char* const kOn[] = {
    "DES_BREAK_NATIVE",    /* fix 373: the step in which many objects break */
    "DES_DRAW_NATIVE",     /* fixes 372, 380, 396: bones, box test of the view, sine and cosine, memcpy */
    "DES_PHYS_NATIVE",     /* fix 376: broadphase update, sort of the pairs */
    "DES_FX_SPU",          /* fix 377: the SPU particle images */
    "DES_FX_NATIVE",       /* fixes 377, 395: HighGraphics' own particles */
    "DES_LOCK_TICKET",     /* fix 375: the lock of Havok's job queue in turn */
    "DES_JOBS_WAKE",       /* fix 375: its SPU threads woken at once */
    "DES_DISPQ_FAST",      /* fixes 381, 397: the SPU command dispatcher */
    "GCM_DRAIN_TICKS",     /* fix 384: the vblank clock goes on while the FIFO is drained */
    "DES_LATE_FRAME",      /* fix 384: a late frame does not wait for one more vblank */
};
struct Defaults {
    Defaults()
    {
        const char* all = getenv("DES_SPEED");
#ifdef _WIN32
        const HMODULE nt = GetModuleHandleA("ntdll.dll");
        const bool wine = nt && GetProcAddress(nt, "wine_get_version");
#else
        const bool wine = false;
#endif
        const bool off = all && *all ? *all == '0' : wine;          /* the first character: "set DES_SPEED=0 && ..." gives "0 " */
        if (off) { fprintf(stderr, "[speed] the quicker parts are off (%s)\n", all && *all ? "DES_SPEED=0" : "Wine; DES_SPEED=1 = on"); return; }
        int on = 0, n = 0;
        for (const char* k : kOn) {
            const char* had = getenv(k);
            if (!had || !*had) put(k);                            /* set but empty (Linux) = not set, as on Windows */
            const char* v = getenv(k);                              /* as the readers will see it (fix 483) */
            n++;
            if (v && atoi(v)) on++; else fprintf(stderr, "[speed] %s=%s\n", k, v ? v : "(not set)");
        }
        fprintf(stderr, "[speed] %d of the %d quicker parts are on (DES_SPEED=0 = off)\n", on, n);
    }
} g_defaults;
}
#endif
