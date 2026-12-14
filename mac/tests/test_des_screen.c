// DES_SCREEN state (des_screen.c): run by ctest with the environment of each case, argv[1] = the case.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "des_screen.h"

int main(int argc, char** argv)
{
    const char* c = argc > 1 ? argv[1] : "off";
    int aw = 0, ah = 0;
    if (!strcmp(c, "off")) {                          // no DES_SCREEN: everything off, nothing hooked needed
        assert(g_des_screen_aspect == 0.0f && !g_des_screen_horplus);
        assert(des_screen_picture(&aw, &ah) == 0);
        des_screen_set_window(1024, 768);             // ignored
        assert(g_des_screen_aspect == 0.0f);
    } else if (!strcmp(c, "unhooked")) {              // DES_SCREEN=4:3 but the lifted code has no hunks: no picture change
        assert(fabsf(g_des_screen_aspect - 4.0f / 3.0f) < 1e-6f && !g_des_screen_hooked);
        assert(des_screen_picture(&aw, &ah) == 0);
    } else if (!strcmp(c, "fixed")) {                 // DES_SCREEN=4:3 DES_SCREEN_FOV=horplus DES_SCREEN_FORCE=1
        assert(fabsf(g_des_screen_aspect - 4.0f / 3.0f) < 1e-6f && g_des_screen_horplus && g_des_screen_hooked);
        assert(des_screen_picture(&aw, &ah) == 1 && aw == 4 && ah == 3);
        des_screen_set_window(1920, 1080);            // a fixed shape does not follow the window
        assert(fabsf(g_des_screen_aspect - 4.0f / 3.0f) < 1e-6f);
        assert(des_screen_picture(&aw, &ah) == 1 && aw == 4 && ah == 3);
    } else if (!strcmp(c, "window")) {                // DES_SCREEN=window DES_SCREEN_FORCE=1
        assert(g_des_screen_aspect == 0.0f);          // until the first window report: the game's own 16:9
        assert(des_screen_picture(&aw, &ah) == 2 && aw == 16 && ah == 9);
        des_screen_set_window(1024, 768);
        assert(fabsf(g_des_screen_aspect - 4.0f / 3.0f) < 1e-6f);
        assert(des_screen_picture(&aw, &ah) == 2 && aw == 1024 && ah == 768);
        des_screen_set_window(2560, 1080);
        assert(fabsf(g_des_screen_aspect - 2560.0f / 1080.0f) < 1e-6f);
        des_screen_set_window(0, 5);                  // garbage is ignored
        assert(fabsf(g_des_screen_aspect - 2560.0f / 1080.0f) < 1e-6f);
    } else if (!strcmp(c, "movie")) {                 // DES_SCREEN=4:3 DES_SCREEN_FORCE=1: a movie letterboxes at 16:9
        const unsigned long long ms = 1000000ull, t0 = 5000ull * ms;
        assert(des_screen_picture(&aw, &ah) == 1 && aw == 4 && ah == 3 && !des_frame16x9_at(t0));
        des_screen_movie_at(1, t0);
        assert(des_frame16x9_at(t0 + 1500 * ms));
        assert(!des_frame16x9_at(t0 + 2500 * ms));    // the 2 s watchdog (the game thread died)
        des_screen_movie_at(1, t0 + 2400 * ms);       // a repeat tick keeps it on
        assert(des_frame16x9_at(t0 + 4000 * ms));
        des_screen_movie_at(0, t0 + 3000 * ms);       // end: held for the default 60 ms, then 4:3 again
        assert(des_frame16x9_at(t0 + 3050 * ms) && !des_frame16x9_at(t0 + 3061 * ms));
        des_screen_movie_at(0, t0 + 9000 * ms);       // an off without an on changes nothing
        assert(!des_frame16x9_at(t0 + 9001 * ms));
        des_screen_movie_at(1, t0 + 10000 * ms);      // on again clears a pending hold
        assert(des_frame16x9_at(t0 + 10100 * ms));
        assert(g_des_screen_aspect > 1.33f && g_des_screen_aspect < 1.34f);   // the world's aspect is not touched
        des_screen_movie_at(0, t0 + 10200 * ms);
        // the real clock: on -> picture is code 3, 16:9
        des_screen_movie(1);
        assert(des_screen_picture(&aw, &ah) == 3 && aw == 16 && ah == 9);
        des_screen_movie(0);
        // the title screen's per-tick pulse holds the 16:9 frame for 150 ms (real clock; the movie hold of 60 ms is over)
        { struct timespec z = {0, 80 * 1000000L}; nanosleep(&z, NULL); }
        assert(!des_frame16x9());
        des_screen_title_pulse();
        assert(des_frame16x9() && des_screen_picture(&aw, &ah) == 3 && aw == 16 && ah == 9);
        { struct timespec z = {0, 200 * 1000000L}; nanosleep(&z, NULL); }
        assert(!des_frame16x9() && des_screen_picture(&aw, &ah) == 1);
    } else if (!strcmp(c, "movie_off")) {             // no DES_SCREEN: a movie changes nothing
        des_screen_movie(1);
        des_screen_title_pulse();
        assert(!des_frame16x9() && des_screen_picture(&aw, &ah) == 0);
    } else if (!strcmp(c, "hud")) {                   // the HUD fit of one quad (4:3: s = 0.75; DES_SCREEN_HUD=fix default)
        assert(des_ui_fit_mode() && fabsf(des_ui_fit_scale() - 0.75f) < 1e-4f);
        float a[4][2] = {{100, 200}, {100, 240}, {160, 200}, {160, 240}};   // 60 x 40 px at px = 1
        float* v[4] = { a[0], a[1], a[2], a[3] };
        assert(des_ui_fit_quad(v, 1.0f, 0.75f) == 1);
        assert(a[0][0] == 100 && a[2][0] == 160 && fabsf(a[0][1] - 205.0f) < 1e-4f && fabsf(a[1][1] - 235.0f) < 1e-4f);
        float b[4][2] = {{0, 0}, {0, 80}, {50, 0}, {50, 80}};               // 80 px tall: kept
        float e[4][2] = {{0, 0}, {0, 20}, {500, 0}, {500, 20}};             // 500 px wide bar: fitted like its small caps
        float* ev[4] = { e[0], e[1], e[2], e[3] };
        assert(des_ui_fit_quad(ev, 1.0f, 0.75f) == 1 && fabsf(e[1][1] - 17.5f) < 1e-4f && e[2][0] == 500);
        float* w[4] = { b[0], b[1], b[2], b[3] };
        assert(des_ui_fit_quad(w, 1.0f, 0.75f) == 0 && b[1][1] == 80);
        float c[4][2] = {{0, 0}, {0, 8}, {50, 0}, {50, 8}};                 // 1/8 px units: 8 -> 1 px
        float* x[4] = { c[0], c[1], c[2], c[3] };
        assert(des_ui_fit_quad(x, 0.125f, 0.75f) == 1 && fabsf(c[0][1] - 1.0f) < 1e-4f);
        float d[4][2] = {{0, 0}, {5, 30}, {50, 0}, {50, 30}};               // skewed: kept
        float* y[4] = { d[0], d[1], d[2], d[3] };
        assert(des_ui_fit_quad(y, 1.0f, 0.75f) == 0);
        // wider than 16:9 (s = 1.3125): x / s about column 640, full-width quads kept
        float g[4][2] = {{740, 0}, {740, 40}, {840, 0}, {840, 40}};
        float* gv[4] = { g[0], g[1], g[2], g[3] };
        assert(des_ui_fit_quad(gv, 1.0f, 1.3125f) == 1 && fabsf(g[0][0] - (640 + 100 / 1.3125f)) < 1e-3f && g[1][1] == 40);
        float k[4][2] = {{0, 0}, {0, 720}, {1280, 0}, {1280, 720}};
        float* kv[4] = { k[0], k[1], k[2], k[3] };
        assert(des_ui_fit_quad(kv, 1.0f, 1.3125f) == 0 && k[2][0] == 1280);
    } else if (!strcmp(c, "hud_squeeze")) {           // DES_SCREEN_HUD=squeeze: nothing to fit
        assert(!des_ui_fit_mode() && des_ui_fit_scale() == 0.0f);
    } else { fprintf(stderr, "unknown case %s\n", c); return 2; }
    puts("des_screen: ok");
    return 0;
}
