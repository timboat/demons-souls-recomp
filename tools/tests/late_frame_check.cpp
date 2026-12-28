/* The guest's vblank clock (NOTES fix 384) without the game: the clock's own text from boot_main.cpp (CLOCK_TEXT, cut out by
 * test_late_frame.py) and cellGcm_late_frame's from cellGcmSys.c, with a made-up time, a frame loop that works for some
 * time and then waits for two vblanks as the game's does (func_00A16360 / func_00A164B8), and a FIFO thread that is in a pass for
 * part of every frame. Prints the frame times and checks them. usage: late_frame_check <drain ticks 0/1> <late frame 0/1> <locked 0/1> */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned long long ULONGLONG;
static double T = 1e6;                                             /* us */
static int g_locked;
static const double PERIOD = 1e6 / 240, DISPLAY = 1e6 / 120.02;
static double vblank_period_us(void) { return PERIOD; }             /* the Settings menu changes it (NOTES 497) */
unsigned long long ps3_qpc_us(void) { return (unsigned long long)T; }
static int rsx_live_draw_display_vblank(unsigned long long* vb, double* dp)
{
    if (!g_locked) return 0;
    *vb = (unsigned long long)(floor(T / DISPLAY) * DISPLAY); *dp = DISPLAY; return 1;
}
/* the game's side: the handler posts a binary semaphore when the count has reached the target */
static unsigned s_count, s_target; static int s_sem, s_ticks, s_new;
static void ppu_gcm_pump(void) { if (s_count >= s_target) s_sem = 1; }
static void cellGcmTickVBlank(void) { s_count++; s_ticks++; s_new = 1; }
static void cellGcmTickFlip(void) {}
void (*g_gcm_drain_tick)(void);
#include LATE_TEXT

/* The game: works, waits for two vblanks, hands the frame over. One step of 5 us. */
struct Part { const char* what; double work, pass; int frames; };
static const Part g_parts[] = { { "light", 3.0, 2.0, 200 }, { "8 ms", 8.0, 6.0, 200 }, { "9 ms", 9.0, 7.5, 200 }, { "13 ms", 13.0, 11.0, 200 }, { "light again", 3.0, 2.0, 200 } };
static int g_part, g_frame, g_waits, g_asked, g_late, g_done;
static double g_out, g_took[5][200];
static void game()
{
    T += 5;
    if (g_done) return;
    if (s_new) { s_new = 0; ppu_gcm_pump(); }
    const Part& p = g_parts[g_part];
    if (T < g_out + 1000 * (p.work + (g_frame % 7) * 0.02)) return;
    if (g_late && !g_asked) { g_asked = 1; cellGcm_late_frame(); }
    if (!s_sem) return;
    s_sem = 0; g_asked = 0;
    if (++g_waits < 2) return;
    g_waits = 0;
    g_took[g_part][g_frame] = T - g_out;
    g_out = T; s_target = s_count + 1; cellGcm_frame_out();
    if (++g_frame == p.frames) { g_frame = 0; g_done = ++g_part == 5; }
}
/* The FIFO thread's pass: from 1 ms after the start of a frame there are commands for `pass` ms,
 * in pieces of 0.1 to 0.9 ms: a tick can come between two pieces, and then the clock's own loop starts the next one. */
static void cellGcm_rsx_process_fifo()
{
    double word = T + 30; const double end = T + 100 + rand() % 800;
    while (!g_done && T < end && T >= g_out + 1000 && T < g_out + 1000 * (1 + g_parts[g_part].pass)) {
        game();
        if (g_gcm_drain_tick && T >= word) { word = T + 30; g_gcm_drain_tick(); }
    }
}

int main(int argc, char** argv)
{
    (void)argc;
    const int drain = atoi(argv[1]); g_late = atoi(argv[2]); g_locked = atoi(argv[3]);
    static char env[64]; snprintf(env, sizeof env, "GCM_DRAIN_TICKS=%s", argv[1]); putenv(env);
    const auto vb_now_us = [] { return (ULONGLONG)T; };
    const auto present_pending = [] {};
    double vb_period_us = PERIOD, next_tick = T; const int rsx_ok = 1;
#include CLOCK_TEXT
    g_out = T; s_target = s_count + 1; cellGcm_frame_out();
    while (!g_done) {
        game();
#include LOOP_TEXT
        cellGcm_rsx_process_fifo();
    }
    int bad = 0;
    for (int k = 0; k < 5; k++) {
        const Part& p = g_parts[k];
        double sum = 0, lo = 1e9, hi = 0;
        for (int f = 5; f < p.frames; f++) { const double d = g_took[k][f]; sum += d; if (d < lo) lo = d; if (d > hi) hi = d; }
        const double avg = sum / (p.frames - 5) / 1000, want = p.work < 8.33 ? 8.333 : p.work + 0.06;
        printf("  %-12s %6.2f ms a frame, %.2f to %.2f\n", p.what, avg, lo / 1000, hi / 1000);
        if (drain && g_late) {
            if (fabs(avg - want) > (g_locked ? 0.9 : 0.1)) { bad++; printf("  expected %.2f\n", want); }
            if (lo < 1000 * (g_locked ? 6.6 : 8.2)) { bad++; printf("  a frame that is too short\n"); }
        }
        if (p.work < 8.0 && fabs(avg - 8.333) > 0.1) { bad++; printf("  a light frame has to keep its two vblanks\n"); }
    }
    return bad != 0;
}
