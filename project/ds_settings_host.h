/* The live switches behind the in-game Settings menu (NOTES 497): what project/ds_settings.cpp calls and what calls it.
 * C and C++. Input is libs/input/settings_input.h, the renderer and full screen are libs/video/rsx_options.h.
 *
 * "game thread" = the guest thread of the game's step (br_step -> ds_settings_step). Setters may be called from any thread;
 * they store one value and return. Nothing is set until the player (or the start rule) changes something: every switch then
 * reads its variable as before.
 *
 * A change of rate is made in one step, in this order: ps3_clock_scale_set, ps3_vblank_hz_set, ds_rate_set, and on Windows
 * rsx_opts_publish with interval and pace. */
#ifndef DS_SETTINGS_HOST_H
#define DS_SETTINGS_HOST_H
#ifdef __cplusplus
extern "C" {
#endif

/* ---- owner SPEED ---------------------------------------------------------------------------------------------- */
/* sys_timer.c. The guest clock's speed in percent (PS3_CLOCK_SCALE), 10..1000. The guest's time must not jump: the clock
 * goes on from its present value, for the timebase, sys_time_get_current_time and sys_time_get_system_time
 * (ppu_sysprx.cpp) alike. Only Windows runs these at the scale; elsewhere they stay real, as at the start, and the number
 * sets the frame skip's limits. get: the percent in use. */
void ps3_clock_scale_set(int percent);
int  ps3_clock_scale_get(void);

/* boot_main.cpp. The guest's vblank rate in Hz (PS3_VBLANK_HZ), 10..1000; taken over at the ticker's next vblank, and the
 * lock to the display (LD_VBLANK_LOCK) looks again whether it can hold. */
void   ps3_vblank_hz_set(double hz);
double ps3_vblank_hz_get(void);

/* cellAudio.c. 1 = silence (AUDIO_MUTE); the game's audio goes on in time, both output paths follow. */
void ps3_audio_mute_set(int on);
int  ps3_audio_mute_get(void);

/* ds_settings_play.cpp: values between the menu and the lifted code. The lifted code asks with the value it read from its
 * variable and uses the answer. ds_rate_sixty() is asked by EVERY place that keeps DES_60FPS in a static, func_00A16360
 * included, on all six discs: a stale 1 there at 30 fps runs the game at half speed. */
void ds_rate_set(int sixty, int max_fps);        /* game thread */
int  ds_rate_sixty(int from_env);                /* 1 = adaptive step, 0 = fixed 1/30 s */
int  ds_rate_max_fps(int from_env);              /* the step's floor is 1 / this */

enum { DS_PLAY_GOD = 0, DS_PLAY_EASY = 1, DS_PLAY_MANA = 2, DS_PLAY_ROLL = 3, DS_PLAY_COUNT = 4 };
void ds_play_set(int which, int on);             /* the menu asks for a new value */
int  ds_play_get(int which);                     /* the value in use or asked for; -1 = the lifted code has not run yet */
/* Lifted code, game thread, with its present value (after its hotkeys): returns the value to use from now on. When that is
 * another one, do what the hotkey does (title text, clear_flag). So F9 / F7 show in the menu and the other way round. */
int  ds_play_poll(int which, int now);

/* The player's health, for "in the world" and for closing the menu when it drops. want: the menu asks while it is open;
 * the lifted code then looks the player up even with every play switch off. report: once per step while wanted, -1 = there
 * is no player character. get: -1 = none, or not wanted. */
void ds_player_want(int on);
int  ds_player_wanted(void);
void ds_player_report(int hp);
int  ds_player_hp(void);

/* ---- owner STATE: project/ds_settings.cpp --------------------------------------------------------------------- */
/* The start rule, before anything reads the variables: boot_main.cpp's main (desktop), android_main.cpp after launcher.ini
 * and BEFORE des.ini. file: the path of menu_settings.ini, NULL = DES_MENU_FILE, else the port's folder. The first call in
 * a process counts, later ones do nothing. Also sets g_ps3_host_closing_hook. */
void ds_settings_boot(const char* file);
/* Game thread, once per step of the game: br_step, before its early return. */
void ds_settings_step(void);
/* Game thread, each step in which the title screen is up: br_mark(3), before its early return. */
void ds_settings_title_pulse(void);
/* A normal end: the trial marks and pid=0. Any thread; the first call counts; writes one small file. Called by the closing
 * hook, by "Close the game" and from atexit. */
void ds_settings_closed(void);

#ifdef __cplusplus
}
#endif
#endif
