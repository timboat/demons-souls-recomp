/* The in-game Settings menu (NOTES 497): what it knows, without the game. Pure code: no host calls, no globals, no
 * threads of its own. project/ds_settings.cpp (the state) is the only user in the game; mac/tests/test_settings_model.cpp
 * tests it. The launchers have the same rules in their own languages (settings_menu/CONTRACT.md has the table).
 *
 *   1. Host       the platform and what the start rule needs to know of the PC
 *   2. Rows       ids, variables, values, labels, help, page, group, platforms, live or at the next start, defaults
 *   3. Raw values canon(): one spelling per value, so that "0.5" = "0.50" = 360p and unset = the value it means
 *   4. Rates      the numbers of PLAY.bat / play.sh for a frame rate, and their variables
 *   5. File       menu_settings.ini: parser, writer
 *   6. Rules      at the start, a change by the player, trials, the end
 *   7. Texts      notes, reasons, questions
 *
 * A "raw value" is a variable's text; "" = the variable is not set. All raw values in this header are canon() ones
 * unless a parameter says otherwise. */
#ifndef DS_SETTINGS_MODEL_H
#define DS_SETTINGS_MODEL_H
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dsset {

/* ---- 1. host ------------------------------------------------------------------------------------------------ */
enum Platform : unsigned { PL_WIN = 1, PL_LINUX = 2, PL_MAC = 4, PL_ANDROID = 8, PL_DESKTOP = 7, PL_ALL = 15 };
constexpr Platform this_platform()
{
#if defined(DSSET_TEST_PLATFORM)      /* test_settings_live.cpp: the menu of Windows on every system */
    return DSSET_TEST_PLATFORM;
#elif defined(_WIN32)
    return PL_WIN;
#elif defined(__ANDROID__)
    return PL_ANDROID;
#elif defined(__APPLE__)
    return PL_MAC;
#else
    return PL_LINUX;
#endif
}
struct Host {
    Platform pl = this_platform();
    int refresh = 60;      /* DES_REFRESH (PLAY.bat), Hz as Windows says it (99 for 99.98); only used on Windows */
    bool vrr = false;      /* DES_VRR=1; only used on Windows */
    int auto_fps = 0;      /* DES_FPS_AUTO: the start script's own "auto" (linux/play.sh: 30 on a Deck), 0 = auto_rate() */
    bool launcher = true;  /* DES_LAUNCHER=1, a launcher started this run (Android: always); else a play script by hand */
};
/* getenv, or a map in the tests. May return NULL. */
using Env = std::function<const char*(const char*)>;
using Vars = std::vector<std::pair<std::string, std::string>>;    /* variable, value; "" = unset it */
inline std::string env_str(const Env& e, const char* k) { const char* v = e(k); return v ? std::string(v) : std::string(); }
inline Host host_from_env(const Env& e, Platform pl = this_platform())
{
    Host h; h.pl = pl;
    const int r = atoi(env_str(e, "DES_REFRESH").c_str());
    if (r >= 20 && r <= 1000) h.refresh = r;
    h.vrr = env_str(e, "DES_VRR") == "1";
    const int a = atoi(env_str(e, "DES_FPS_AUTO").c_str());
    if (a >= 30 && a <= 240) h.auto_fps = a;
    h.launcher = pl == PL_ANDROID || env_str(e, "DES_LAUNCHER") == "1";
    return h;
}

/* ---- 2. rows ------------------------------------------------------------------------------------------------ */
enum RowId {
    ROW_FULLSCREEN, ROW_RESOLUTION, ROW_SHAPE, ROW_RATE,                                        /* Display */
    ROW_AA, ROW_SHARPEN, ROW_ANISO, ROW_GRADE, ROW_VIBRANCE, ROW_CONTRAST, ROW_VIGNETTE, ROW_GRAIN, ROW_HDR,  /* Picture */
    ROW_SOUND, ROW_MOUSE, ROW_EASY, ROW_GOD, ROW_MANA, ROW_ROLL,                                /* Game */
    ROW_COUNT,
    ROW_CLOSE_GAME = ROW_COUNT,   /* not a setting: "Close the game", on the title while a change waits for the next start */
    ROW_NONE = -1
};
enum Page { PAGE_DISPLAY, PAGE_PICTURE, PAGE_GAME, PAGE_COUNT };
inline const char* page_title(int p) { static const char* const t[PAGE_COUNT] = { "Display", "Picture", "Game" }; return p >= 0 && p < PAGE_COUNT ? t[p] : ""; }

struct Choice {
    const char* raw;      /* the variable's text; "" = unset */
    const char* label;    /* in the value box */
    const char* brief;    /* in the note "at the next start, now <brief>"; NULL = label */
    unsigned pl;          /* platforms that offer it */
};
struct Row {
    RowId id;
    const char* var;            /* the variable the file names; see var_of() for macOS */
    const char* label;
    const char* help;           /* the help bar, one line */
    const char* group;          /* heading, in capitals */
    Page page;
    unsigned pl;                /* platforms that have the row */
    unsigned next;              /* platforms where it always takes effect at the next start (elsewhere at once) */
    bool trial;                 /* the first use of a new value is a trial (section 6) */
    bool gauge;                 /* drawn as a bar */
    bool play;                  /* changes play: grey in co-op, boss rush and with the mod menu on */
    const Choice* choices; int n;
};

namespace tab {
constexpr unsigned D = PL_DESKTOP, A = PL_ANDROID, L = PL_ALL;
inline constexpr Choice onoff[]  = { { "0", "OFF", nullptr, L }, { "1", "ON", nullptr, L } };
inline constexpr Choice macfs[]  = { { "", "OFF", nullptr, L }, { "fullscreen", "ON", nullptr, L } };
inline constexpr Choice res[]    = {
    { "0.5", "360p  (640 x 360)", "360p", PL_WIN | PL_LINUX | A }, { "0.6667", "480p  (854 x 480)", "480p", PL_WIN | PL_LINUX | A },
    { "", "1x  (1280 x 720)", "1x", L }, { "1.25", "1.25x  (1600 x 900)", "1.25x", D }, { "1.5", "1.5x  (1920 x 1080)", "1.5x", L },
    { "2", "2x  (2560 x 1440)", "2x", L }, { "3", "3x  (3840 x 2160)", "3x", D }, { "4", "4x  (5120 x 2880)", "4x", D } };
inline constexpr Choice shape[]  = { { "letterbox", "Letterbox", nullptr, L }, { "stretch", "Stretch", nullptr, L }, { "crop", "Crop", nullptr, L } };
/* 50: offered only on a 99 to 101 Hz screen (choices()) */
inline constexpr Choice rate[]   = { { "30", "30", nullptr, L }, { "40", "40", nullptr, A }, { "50", "50", nullptr, PL_WIN },
    { "60", "60", nullptr, L }, { "unlimited", "Unlimited", nullptr, PL_WIN | PL_LINUX } };
inline constexpr Choice aa[]     = { { "", "OFF", nullptr, L }, { "fxaa", "FXAA", nullptr, L }, { "smaa", "SMAA", nullptr, L } };
/* the steps of launcher_ini.rs PICS and launcher.py PICS; Android has LauncherActivity's */
inline constexpr Choice sharp[]  = { { "", "OFF", nullptr, L }, { "0.25", "Light", nullptr, D }, { "0.50", "Medium", nullptr, D },
    { "0.75", "Strong", nullptr, D }, { "1.00", "Maximum", nullptr, D }, { "0.3", "Light", nullptr, A }, { "0.6", "Strong", nullptr, A } };
inline constexpr Choice aniso[]  = { { "", "Original", nullptr, L }, { "2", "2x", nullptr, D }, { "4", "4x", nullptr, L },
    { "8", "8x", nullptr, D }, { "16", "16x", nullptr, L } };
inline constexpr Choice grade[]  = { { "", "OFF", nullptr, L }, { "warm", "Warm", nullptr, L }, { "cool", "Cool", nullptr, L },
    { "film", "Film", nullptr, L }, { "vivid", "Vivid", nullptr, L } };
inline constexpr Choice vibr[]   = { { "-0.50", "Much less", nullptr, L }, { "-0.25", "Less", nullptr, L }, { "", "OFF", nullptr, L },
    { "0.25", "More", nullptr, L }, { "0.50", "Much more", nullptr, L } };
inline constexpr Choice contr[]  = { { "0.90", "Lower", nullptr, L }, { "", "OFF", nullptr, L }, { "1.10", "Higher", nullptr, L }, { "1.20", "Much higher", nullptr, L } };
inline constexpr Choice light3[] = { { "", "OFF", nullptr, L }, { "0.25", "Light", nullptr, L }, { "0.50", "Medium", nullptr, L }, { "0.75", "Strong", nullptr, L } };
inline constexpr Choice hdr[]    = { { "", "OFF", nullptr, L }, { "200", "ON", nullptr, L }, { "300", "ON (brighter)", nullptr, L }, { "120", "ON (dimmer)", nullptr, L } };
inline constexpr Choice sound[]  = { { "", "ON", nullptr, L }, { "1", "OFF", nullptr, L } };    /* AUDIO_MUTE: any text mutes */
inline constexpr Choice mouse[]  = { { "0.25", "25%", nullptr, L }, { "0.5", "50%", nullptr, L }, { "0.75", "75%", nullptr, L },
    { "1", "100%", nullptr, L }, { "1.25", "125%", nullptr, L }, { "1.5", "150%", nullptr, L }, { "2", "200%", nullptr, L },
    { "3", "300%", nullptr, L }, { "4", "400%", nullptr, L } };
#define DSSET_N(a) a, (int)(sizeof(a) / sizeof((a)[0]))
inline constexpr Row rows[ROW_COUNT] = {
    { ROW_FULLSCREEN, "DES_FULLSCREEN", "Full Screen", "Fills the whole screen. F11 does the same.", "SCREEN", PAGE_DISPLAY, D, PL_MAC, false, false, false, DSSET_N(onoff) },
    { ROW_RESOLUTION, "DES_RES_SCALE", "Resolution", "How sharp the world is drawn. Higher needs a faster graphics card.", "SCREEN", PAGE_DISPLAY, L, 0, true, false, false, DSSET_N(res) },
    { ROW_SHAPE, "DES_ASPECT", "Picture Shape", "What happens when the window is not 16:9.", "SCREEN", PAGE_DISPLAY, PL_WIN | PL_LINUX, 0, false, false, false, DSSET_N(shape) },
    { ROW_RATE, "DES_FPS", "Frame Rate", "How many pictures a second. 30 is the console's own rate.", "SPEED", PAGE_DISPLAY, L, A, false, false, false, DSSET_N(rate) },
    { ROW_AA, "PS3_AA", "Anti-aliasing", "Smooths jagged edges. SMAA keeps more detail.", "QUALITY", PAGE_PICTURE, L, 0, false, false, false, DSSET_N(aa) },
    { ROW_SHARPEN, "PS3_SHARPEN", "Sharpening", "Makes the picture crisper.", "QUALITY", PAGE_PICTURE, L, 0, false, false, false, DSSET_N(sharp) },
    /* this row, Resolution and HDR Output: at the next start when the renderer lacks RSX_CAP_ANISO_LIVE, _RES_LIVE, _HDR_LIVE
     * (rsx_options.h): the state decides */
    { ROW_ANISO, "PS3_ANISO", "Texture Filtering", "Keeps floors and walls sharp at a distance.", "QUALITY", PAGE_PICTURE, L, 0, false, false, false, DSSET_N(aniso) },
    { ROW_GRADE, "PS3_LUT_PRESET", "Colour Grade", "A colour look over the whole picture.", "COLOUR", PAGE_PICTURE, D, 0, false, false, false, DSSET_N(grade) },
    { ROW_VIBRANCE, "PS3_VIBRANCE", "Vibrance", "Strengthens dull colours.", "COLOUR", PAGE_PICTURE, D, 0, false, false, false, DSSET_N(vibr) },
    { ROW_CONTRAST, "PS3_CONTRAST", "Contrast", "The difference between dark and bright.", "COLOUR", PAGE_PICTURE, D, 0, false, false, false, DSSET_N(contr) },
    { ROW_VIGNETTE, "PS3_VIGNETTE", "Vignette", "Darkens the corners.", "EFFECTS", PAGE_PICTURE, D, 0, false, false, false, DSSET_N(light3) },
    { ROW_GRAIN, "PS3_GRAIN", "Film Grain", "A fine moving grain.", "EFFECTS", PAGE_PICTURE, D, 0, false, false, false, DSSET_N(light3) },
    { ROW_HDR, "DES_HDR", "HDR Output", "For HDR screens.", "HDR", PAGE_PICTURE, PL_WIN, 0, true, false, false, DSSET_N(hdr) },
    { ROW_SOUND, "AUDIO_MUTE", "Sound", "Turns all sound off. Separate levels are in the game's Options.", "SOUND", PAGE_GAME, L, 0, false, false, false, DSSET_N(sound) },
    { ROW_MOUSE, "PS3_MOUSE_SENS", "Mouse Speed", "How far the camera turns with the mouse.", "MOUSE", PAGE_GAME, D, 0, false, true, false, DSSET_N(mouse) },
    { ROW_EASY, "DES_EASY", "Easy Mode", "Hits take half as much of your health.", "PLAY", PAGE_GAME, D, 0, false, false, true, DSSET_N(onoff) },
    { ROW_GOD, "DES_GOD", "God Mode", "You cannot die, and health, magic and stamina stay full.", "PLAY", PAGE_GAME, D, 0, false, false, true, DSSET_N(onoff) },
    { ROW_MANA, "DES_MANA_REGEN", "Mana Regeneration", "Your magic comes back slowly.", "PLAY", PAGE_GAME, D, 0, false, false, true, DSSET_N(onoff) },
    { ROW_ROLL, "DES_OMNIROLL", "Roll Any Direction", "Rolls follow the stick while you are locked on.", "PLAY", PAGE_GAME, D, 0, false, false, true, DSSET_N(onoff) },
};
inline constexpr Row mac_fullscreen = { ROW_FULLSCREEN, "PS3_WINDOW_MODE", "Full Screen", "Fills the whole screen.", "SCREEN", PAGE_DISPLAY, PL_MAC, PL_MAC, false, false, false, DSSET_N(macfs) };
inline constexpr Row close_game = { ROW_CLOSE_GAME, "", "Close the game", "Your changes are there when you start it again.", "", PAGE_DISPLAY, L, 0, false, false, false, nullptr, 0 };
#undef DSSET_N
}   // namespace tab

/* The row as this platform has it. id: 0 .. ROW_COUNT (ROW_CLOSE_GAME too). */
inline const Row& row_of(RowId id, Platform pl)
{
    if (id == ROW_CLOSE_GAME) return tab::close_game;
    return id == ROW_FULLSCREEN && pl == PL_MAC ? tab::mac_fullscreen : tab::rows[id];
}
inline const char* var_of(RowId id, Platform pl) { return row_of(id, pl).var; }
/* The platform's row with that variable, else ROW_NONE. */
inline RowId row_by_var(const std::string& var, Platform pl)
{
    for (int i = 0; i < ROW_COUNT; i++) { const Row& r = row_of((RowId)i, pl); if ((r.pl & pl) && var == r.var) return (RowId)i; }
    return ROW_NONE;
}
/* Tabs: 3 on the desktop; 1 on Android, where page 0 has all rows and no tab is drawn. */
inline int page_count(Platform pl) { return pl == PL_ANDROID ? 1 : (int)PAGE_COUNT; }
/* The rows of a page, in order. close_row: append ROW_CLOSE_GAME (the state asks for it on the title, on each page
 * that has a row waiting for the next start). */
inline std::vector<RowId> page_rows(Platform pl, int page, bool close_row = false)
{
    std::vector<RowId> v;
    for (int i = 0; i < ROW_COUNT; i++) {
        const Row& r = row_of((RowId)i, pl);
        if ((r.pl & pl) && (pl == PL_ANDROID ? page == 0 : (int)r.page == page)) v.push_back((RowId)i);
    }
    if (close_row) v.push_back(ROW_CLOSE_GAME);
    return v;
}

/* ---- 3. raw values ------------------------------------------------------------------------------------------ */
#define DS_RAW_AUTO "auto"        /* ROW_RATE on Windows: no choice, PLAY.bat picks an even rate for the screen */
#define DS_RAW_OWN_LUT "file"     /* ROW_GRADE: no preset, PS3_LUT names the player's own file */

inline std::string lower_trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    std::string r = s.substr(a, b - a);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return r;
}
/* The whole text is a finite number. */
inline bool number(const std::string& s, double* v)
{
    if (s.empty()) return false;
    char* end = nullptr;
    *v = strtod(s.c_str(), &end);
    return end != s.c_str() && !*end && isfinite(*v);
}
inline std::string fmt(const char* f, double v) { char b[48]; snprintf(b, sizeof b, f, v); return b; }
/* PLAY.bat :auto_fps: an even rate for the screen. */
inline int auto_rate(int refresh, bool vrr)
{
    if (vrr) return 60;
    if (refresh % 60 == 0 || (refresh + 1) % 60 == 0) return 60;
    if (refresh >= 95 && refresh <= 105) return 50;
    for (int r = refresh; r <= refresh + 1; r++) {
        int best = 0;
        for (int k = 1; k <= 5; k++) if (r % k == 0 && r / k >= 45 && r / k <= 75 && r / k > best) best = r / k;
        if (best) return best;
    }
    return 60;
}
/* What "auto" comes to in this run. */
inline int auto_rate(const Host& h) { return h.auto_fps ? h.auto_fps : auto_rate(h.refresh, h.vrr); }
/* rsx_res_scale.h rrs_parse, in twelfths of 1280 x 720 (12 = 1x); text it does not understand = 1x. */
inline int res_twelfths(std::string s)
{
    s = lower_trim(s);
    if (s.empty()) return 12;
    char* end = nullptr;
    double v = strtod(s.c_str(), &end);
    if (end == s.c_str()) return 12;
    if (*end == 'p') { v /= 720.0; end++; }
    else if (!*end && v >= 100.0) v /= 720.0;
    else if (*end == '/') { char* e2 = nullptr; const double d = strtod(end + 1, &e2); if (e2 == end + 1 || d == 0.0) return 12; v /= d; end = e2; }
    if (*end == 'x') end++;
    if (*end || !(v > 0.0)) return 12;
    if (v > 4.0) return 48;
    const int q = (int)(v * 12.0 + 0.5);
    return q < 6 ? 6 : q > 48 ? 48 : q;
}
inline std::string res_raw(int q) { return q == 12 ? std::string() : q == 8 ? std::string("0.6667") : fmt("%.4g", q / 12.0); }

/* One spelling per value. `raw` may be anything a launcher, play script or player writes; "" = not set. Two raw texts
 * mean the same value when canon() of them is the same text. The result is one of the row's raw values, or a value the
 * row does not list (a launcher's slider, a custom rate). */
inline std::string canon(RowId id, const Host& h, const std::string& raw)
{
    const std::string s = lower_trim(raw);
    double v = 0;
    const auto slider = [&](double neutral, double lo, double hi) -> std::string {
        if (!number(s, &v)) return "";
        v = v < lo ? lo : v > hi ? hi : v;
        if (fabs(v - neutral) < 0.005) return "";
        const Row& r = row_of(id, h.pl);
        for (int i = 0; i < r.n; i++) { double c; if ((r.choices[i].pl & h.pl) && number(r.choices[i].raw, &c) && fabs(c - v) < 0.005) return r.choices[i].raw; }
        return fmt("%.2f", v);
    };
    switch (id) {
    case ROW_FULLSCREEN:
        if (h.pl == PL_MAC) return s == "fullscreen" || s == "borderless" ? "fullscreen" : "";
        [[fallthrough]];
    case ROW_EASY: case ROW_GOD: case ROW_MANA: case ROW_ROLL:
        return !s.empty() && s[0] == '1' ? "1" : "0";
    case ROW_RESOLUTION: { int q = res_twelfths(s); if (h.pl == PL_MAC && q < 12) q = 12; return res_raw(q); }
    case ROW_SHAPE:      /* rsx_present_fit.h rpf_parse_policy; unset: D3D12 letterboxes, the Linux renderer stretches */
        if (s == "stretch" || s == "wide" || s == "squeeze" || s == "1") return "stretch";
        if (s == "crop" || s == "fill" || s == "full" || s == "cover" || s == "zoom" || s == "2") return "crop";
        if (s == "letterbox" || s == "fit" || s == "bars" || s == "pillarbox" || s == "0") return "letterbox";
        return h.pl == PL_LINUX ? "stretch" : "letterbox";
    case ROW_RATE:
        if (s == "unlimited") return s;
        if (number(s, &v) && v == floor(v) && v >= 30 && v <= 240) return fmt("%.0f", v);
        return h.pl == PL_WIN ? DS_RAW_AUTO : h.pl == PL_ANDROID ? "30" : "60";
    case ROW_AA: return s == "fxaa" || s == "smaa" ? s : "";
    case ROW_SHARPEN: case ROW_VIGNETTE: case ROW_GRAIN: return slider(0.0, 0.0, 1.0);
    case ROW_VIBRANCE: return slider(0.0, -1.0, 1.0);
    case ROW_CONTRAST: return slider(1.0, 0.5, 1.5);
    case ROW_ANISO: { const int a = atoi(s.c_str()); return a <= 1 ? "" : fmt("%.0f", a > 16 ? 16 : a); }
    case ROW_GRADE: return s == "warm" || s == "cool" || s == "film" || s == "vivid" || s == DS_RAW_OWN_LUT ? s : "";
    case ROW_HDR:
        if (s.empty() || s[0] == '0' || s == "off") return "";
        if (s == "force") return s;
        return number(s, &v) && v >= 80 && v <= 600 ? fmt("%.0f", v) : std::string("200");
    case ROW_SOUND: return raw.empty() ? "" : "1";
    case ROW_MOUSE: if (!number(s, &v) || !(v > 0.0)) return "1"; return fmt("%.4g", v < 0.05 ? 0.05 : v > 10.0 ? 10.0 : v);
    default: return "";
    }
}
inline bool same(RowId id, const Host& h, const std::string& a, const std::string& b) { return canon(id, h, a) == canon(id, h, b); }

/* What the LAUNCHER (or the player in a terminal) chose for this start, canon: the "was" of the file. It must be asked
 * before the start rule changes the environment. The frame rate is the raw choice DES_FPS_ASKED, which PLAY.bat and the
 * play.sh scripts set ("auto" = none) before they work out DES_FPS; DES_FPS itself when a script does not. */
inline std::string launcher_raw(RowId id, const Host& h, const Env& e)
{
    if (id == ROW_RATE) { const std::string a = env_str(e, "DES_FPS_ASKED"); if (!a.empty()) return canon(id, h, a); }
    const std::string c = canon(id, h, env_str(e, var_of(id, h.pl)));
    return id == ROW_GRADE && c.empty() && !env_str(e, "PS3_LUT").empty() ? std::string(DS_RAW_OWN_LUT) : c;
}
/* The value a run with this environment uses, canon: as launcher_raw(), but the frame rate is a rate (never "auto") and
 * the LD_ names of the renderers win where they do. */
inline std::string running_raw(RowId id, const Host& h, const Env& e)
{
    if (id == ROW_RATE) { const std::string r = canon(id, h, env_str(e, "DES_FPS")); return r == DS_RAW_AUTO ? fmt("%.0f", auto_rate(h)) : r; }
    const char* ld = id == ROW_RESOLUTION ? "LD_RES_SCALE" : id == ROW_SHAPE ? "LD_ASPECT" : nullptr;
    if (ld) { const std::string v = env_str(e, ld); if (!v.empty()) return canon(id, h, v); }
    return launcher_raw(id, h, e);
}
/* The launcher's own default, canon: "Reset this row". */
inline std::string default_raw(RowId id, const Host& h)
{
    if (id == ROW_SHAPE) return "letterbox";                       /* Linux too: the launchers' default there */
    return canon(id, h, "");
}
/* A variable outside the launcher decides this row: grey, TXT_OUTSIDE, and its line in the file is left alone.
 * (Android's des.ini is not seen here: ds_settings.cpp compares the environment after it was read.) */
inline bool forced_outside(RowId id, const Host& h, const Env& e)
{
    switch (id) {
    case ROW_RESOLUTION: return !env_str(e, "LD_RES_SCALE").empty();
    case ROW_SHAPE: return !env_str(e, "LD_ASPECT").empty();
    case ROW_ANISO: return h.pl == PL_WIN && !env_str(e, "LD_ANISO").empty();
    default: return false;
    }
}

/* Boss rush and co-op: the menu locks the `play` rows there, so the start rule leaves their lines alone. The tests of br_on()
 * and coop_mode(), which cannot be asked this early. */
inline bool play_locked(const Env& e)
{
    const std::string b = env_str(e, "DES_BOSS_RUSH"), c = env_str(e, "DES_COOP");
    return (!b.empty() && b[0] != '0') || (!c.empty() && strchr("hHgGjJ", c[0]));
}

/* What the value box can show: the row's values on this platform, plus each of `extra` (canon: the value this run started
 * with, the launcher's) that the row does not list, in its place by size. */
struct Item { std::string raw, label, brief; };
inline std::string extra_label(RowId id, const std::string& raw)
{
    double v = 0; const bool num = number(raw, &v);
    switch (id) {
    case ROW_RESOLUTION: { const int q = res_twelfths(raw); char b[64];
        snprintf(b, sizeof b, "%.4gx  (%d x %d)", q / 12.0, (1280 * q + 11) / 12, (720 * q + 11) / 12); return b; }
    case ROW_RATE: return (raw == "unlimited" ? std::string("Unlimited") : raw) + " (from the launcher)";
    case ROW_GRADE: return "Own file";
    case ROW_ANISO: return raw + "x";
    case ROW_HDR: return num ? "ON (" + raw + ")" : std::string("ON");
    case ROW_VIBRANCE: return num ? fmt("%+.0f%%", v * 100.0) : raw;
    default: return num ? fmt("%.0f%%", v * 100.0) : raw;
    }
}
inline std::vector<Item> choices(RowId id, const Host& h, const std::vector<std::string>& extra)
{
    std::vector<Item> v;
    const Row& r = row_of(id, h.pl);
    if (id == ROW_CLOSE_GAME) return v;
    for (int i = 0; i < r.n; i++) {
        const Choice& c = r.choices[i];
        if (!(c.pl & h.pl)) continue;
        if (id == ROW_RATE && !strcmp(c.raw, "50") && !(h.refresh >= 99 && h.refresh <= 101)) continue;
        v.push_back({ c.raw, c.label, c.brief ? c.brief : c.label });
    }
    for (const std::string& start : extra) {
        bool have = false;
        for (const Item& i : v) have = have || i.raw == start;
        if (have) continue;
        Item x = { start, extra_label(id, start), extra_label(id, start) };
        if (id == ROW_RESOLUTION) x.brief = fmt("%.4gx", res_twelfths(start) / 12.0);
        if (id == ROW_RATE) x.brief = start == "unlimited" ? "Unlimited" : start;
        size_t at = v.size();
        double s = 0;
        if (id != ROW_HDR && number(start, &s)) {
            const double unset = id == ROW_RESOLUTION || id == ROW_CONTRAST ? 1.0 : 0.0;
            for (at = 0; at < v.size(); at++) { double c = unset; if (!v[at].raw.empty() && !number(v[at].raw, &c)) break; if (c > s) break; }
        }
        v.insert(v.begin() + (std::ptrdiff_t)at, x);
    }
    return v;
}
inline std::vector<Item> choices(RowId id, const Host& h, const std::string& start) { return choices(id, h, std::vector<std::string>{ start }); }
/* Its place in choices(); 0 when it is not there. */
inline int choice_index(const std::vector<Item>& v, const std::string& raw)
{
    for (size_t i = 0; i < v.size(); i++) if (v[i].raw == raw) return (int)i;
    return 0;
}
/* Left / right (dir -1 / +1) stops at the ends, Cross (0) goes round. A switch of two values turns over at every press,
 * but not again while the direction is held. -1 = stay. */
inline int step_index(int n, int i, int dir, bool repeat)
{
    if (n < 2 || (n == 2 && repeat)) return -1;
    const int k = n == 2 ? 1 - i : dir ? i + dir : (i + 1) % n;
    return k < 0 || k >= n ? -1 : k;
}
/* The bar of a gauge row, 0..1. */
inline float gauge_of(int index, int n) { return n > 1 ? (float)index / (float)(n - 1) : 0.0f; }

/* ---- 4. rates ----------------------------------------------------------------------------------------------- */
struct Rate {
    bool sixty = false;       /* DES_60FPS: the adaptive step (else a fixed 1/30 s) */
    double vblank_hz = 60;    /* PS3_VBLANK_HZ */
    int clock_pct = 100;      /* PS3_CLOCK_SCALE */
    int max_fps = 60;         /* DES_MAX_FPS: the shortest step is 1 / max_fps s */
    int interval = -1;        /* LD_PRESENT_INTERVAL; Windows only, -1 = not set (elsewhere: leave the present alone) */
    double pace = -1;         /* LD_PRESENT_PACE; the same */
};
/* The numbers for a rate (canon; "auto" is worked out). Windows: PLAY.bat's table and :custom_fps, with interval and pace
 * always given. Linux and macOS: play.sh's. Android: not used (android_main.cpp works its own out, at the start). */
inline Rate rate_of(const std::string& raw_in, const Host& h)
{
    std::string raw = canon(ROW_RATE, h, raw_in);
    if (raw == DS_RAW_AUTO) raw = fmt("%.0f", auto_rate(h));
    Rate r;
    const bool win = h.pl == PL_WIN;
    if (win) { r.interval = 1; r.pace = 0.85; }
    if (raw == "30") return r;
    r.sixty = true;
    if (raw == "unlimited") { r.vblank_hz = 480; r.clock_pct = 200; r.max_fps = 240; if (win) { r.interval = 0; r.pace = 0; } return r; }
    const int n = atoi(raw.c_str());
    r.vblank_hz = n * 2;
    r.clock_pct = (n * 100 + 15) / 30 > 200 ? 200 : (n * 100 + 15) / 30;
    r.max_fps = n > 60 ? n : 60;
    if (!win) return r;
    if (n == 60) { if (h.vrr) r.interval = 0; return r; }
    r.pace = 0;
    if (n == 50) { r.interval = 2; return r; }
    r.interval = 0;
    if ((h.refresh + 1) / n >= 1 && (h.refresh + 1) % n == 0) r.interval = (h.refresh + 1) / n;
    if (h.refresh / n >= 1 && h.refresh % n == 0) r.interval = h.refresh / n;
    if (r.interval > 4) r.interval = 1;                            /* as the renderer reads a larger one */
    return r;
}
/* The variables of a rate, for the start rule ("" = unset, as the play scripts leave them). */
inline Vars rate_vars(const std::string& raw_in, const Host& h)
{
    std::string raw = canon(ROW_RATE, h, raw_in);
    if (raw == DS_RAW_AUTO) raw = fmt("%.0f", auto_rate(h));
    Vars v = { { "DES_FPS", raw } };
    if (h.pl == PL_ANDROID) return v;
    const Rate r = rate_of(raw, h);
    v.push_back({ "DES_60FPS", r.sixty ? "1" : "" });
    v.push_back({ "PS3_VBLANK_HZ", r.sixty ? fmt("%.0f", r.vblank_hz) : "" });
    v.push_back({ "PS3_CLOCK_SCALE", r.sixty ? fmt("%.0f", r.clock_pct) : "" });
    v.push_back({ "DES_MAX_FPS", r.max_fps != 60 ? fmt("%.0f", r.max_fps) : "" });
    if (h.pl == PL_WIN) { v.push_back({ "LD_PRESENT_INTERVAL", fmt("%.0f", r.interval) }); v.push_back({ "LD_PRESENT_PACE", fmt("%.2f", r.pace) }); }
    return v;
}
/* The numbers this run started with: what going back to the start's rate uses. */
inline Rate rate_from_env(const Host& h, const Env& e)
{
    Rate r; double v = 0;
    const auto get = [&](const char* k, double lo, double hi, double def) { return number(lower_trim(env_str(e, k)), &v) && v >= lo && v <= hi ? v : def; };
    r.sixty = env_str(e, "DES_60FPS").substr(0, 1) == "1";
    r.vblank_hz = get("PS3_VBLANK_HZ", 10, 1000, 60);
    r.clock_pct = (int)get("PS3_CLOCK_SCALE", 10, 1000, 100);
    r.max_fps = (int)get("DES_MAX_FPS", 30, 1000, 60);
    if (h.pl == PL_WIN) { r.interval = (int)get("LD_PRESENT_INTERVAL", 0, 4, 1); r.pace = get("LD_PRESENT_PACE", 0, 1, 0); }
    return r;
}

/* The variables a value stands for (the start rule; "" = unset). */
inline Vars vars_of(RowId id, const Host& h, const std::string& raw)
{
    const std::string c = canon(id, h, raw);
    if (id == ROW_RATE) return rate_vars(c, h);
    Vars v = { { var_of(id, h.pl), c } };
    if (id == ROW_FULLSCREEN && h.pl == PL_LINUX) v.push_back({ "PS3RECOMP_VK_FULLSCREEN", c == "1" ? "1" : "" });
    if (id == ROW_GRADE) { if (c == DS_RAW_OWN_LUT) v[0].second = ""; else v.push_back({ "PS3_LUT", "" }); }
    return v;
}

/* ---- 5. the file -------------------------------------------------------------------------------------------- *
 * menu_settings.ini in the port's folder (the parent of PS3_HDD0_ROOT; Android: the app's files folder), or DES_MENU_FILE.
 * UTF-8, "\n" (the parser takes CRLF and a BOM). Only settings changed in the menu:
 *     # comment
 *     pid=1234                                the game that is running with this file; 0 or no line = none
 *     VARIABLE=value;was                      value: the player's choice in the menu; was: the launcher's at that time
 *     VARIABLE=value;was;mark;prev            mark: new | started (a trial, section 6); prev: the value to go back to
 *     ...;direct                              last field of either form: "was" is what a play script started by hand gave,
 *                                             no launcher (DES_LAUNCHER=1). A reader that does not know it finds the
 *                                             other fields where they always are.
 * Values are canon() texts, "" = not set. A line with an unknown variable is kept as it is.
 *
 * What a LAUNCHER does with it (all of them; no other program writes the file):
 *   - pid is a running game (on Windows also: its image is DemonsSoulsRecomp.exe): touch nothing, a value may be shown.
 *   - a line with a mark, a line with was = file, a variable the launcher has no setting for: leave it.
 *   - "direct": take the value over whatever `was` is, delete the line (no such choice in the launcher: leave it).
 *   - otherwise: canon(own setting) == was: take the value over, delete the line. Not equal: the player changed the
 *     setting in the launcher since, delete the line.
 *   - PS3_MOUSE_SENS=1;1: 100% against another speed in input.toml. Leave it unless the launcher then sets the variable.
 *   - write by temporary file and rename; no lines left = delete the file.
 *   - the launcher's token for the rate on Windows: "auto" when it sets no DES_FPS. */
enum Mark { MARK_NONE, MARK_NEW, MARK_STARTED };
struct Line {
    std::string var, value, was; Mark mark = MARK_NONE; std::string prev;
    bool direct = false;
    bool idle = false;             /* not in the file: kept, but this run does not use it (start_rule) */
};
struct File { long long pid = 0; std::vector<Line> lines; };

inline File parse_file(const std::string& text)
{
    File f;
    size_t at = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string s = text.substr(at, end - at);
        at = end + 1;
        while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        const size_t eq = s.find('=');
        if (s.empty() || s[0] == '#' || eq == std::string::npos || eq == 0) continue;
        const std::string key = s.substr(0, eq), rest = s.substr(eq + 1);
        bool ok = true;
        for (const char c : key) ok = ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
        if (!ok) continue;
        if (key == "pid") { f.pid = strtoll(rest.c_str(), nullptr, 10); if (f.pid < 0) f.pid = 0; continue; }
        std::vector<std::string> p;
        for (size_t a = 0;;) { const size_t b = rest.find(';', a); p.push_back(rest.substr(a, b == std::string::npos ? b : b - a)); if (b == std::string::npos) break; a = b + 1; }
        Line l;
        if (p.size() > 2 && p.back() == "direct") { l.direct = true; p.pop_back(); }
        if (p.size() < 2) continue;                                       /* no "was": cannot be judged */
        l.var = key; l.value = p[0]; l.was = p[1];
        if (p.size() > 2) l.mark = p[2] == "new" ? MARK_NEW : p[2] == "started" ? MARK_STARTED : MARK_NONE;
        if (p.size() > 3 && l.mark != MARK_NONE) l.prev = p[3];
        bool seen = false;
        for (Line& o : f.lines) if (o.var == key) { o = l; seen = true; }  /* the last one counts */
        if (!seen) f.lines.push_back(l);
    }
    return f;
}
inline std::string write_file(const File& f)
{
    std::string s = "# Changed in the game's Settings menu. The launcher takes these over when the game has ended.\n";
    s += "pid=" + std::to_string(f.pid) + "\n";
    const auto bad = [](const std::string& t) { return t.find_first_of(";\r\n") != std::string::npos; };
    for (const Line& l : f.lines) {
        if (bad(l.value) || bad(l.was) || bad(l.prev)) continue;
        s += l.var + "=" + l.value + ";" + l.was;
        if (l.mark != MARK_NONE) s += std::string(l.mark == MARK_NEW ? ";new;" : ";started;") + l.prev;
        if (l.direct) s += ";direct";
        s += "\n";
    }
    return s;
}
inline Line* find_line(File& f, const std::string& var) { for (Line& l : f.lines) if (l.var == var) return &l; return nullptr; }
inline const Line* find_line(const File& f, const std::string& var) { for (const Line& l : f.lines) if (l.var == var) return &l; return nullptr; }
inline void drop_line(File& f, const std::string& var)
{
    for (size_t i = 0; i < f.lines.size(); i++) if (f.lines[i].var == var) { f.lines.erase(f.lines.begin() + (std::ptrdiff_t)i); return; }
}

/* ---- 6. rules ----------------------------------------------------------------------------------------------- *
 * Trials (rows with `trial`: Resolution, HDR). A new value is written with mark "new". Before its first use the mark becomes
 * "started", on disk: by trial_begin() where the renderer can change it while the game runs, else by the next start, before
 * anything is drawn. The mark goes away
 *   Resolution: when it has been in use for TITLE_OK_MS (a value from the file: when the title has been drawn for that
 *               long) and the renderer still answers, or at a normal close with a renderer that answers
 *   HDR:        when the player answers "Keep". "Go back", no answer in HDR_ANSWER_MS, or a normal close with HDR on the
 *               screen: the old value, at once or at the next start.
 * A normal close before the renderer had the value makes it "new" again: the next start tries it. A renderer that had it and
 * did not get there, or that answers no more: the old value (normal_close).
 * A start that finds "started" knows that the run that tried it died: it uses prev and says so (texts, trial_failed()). */
constexpr int TITLE_OK_MS = 5000;
constexpr int HDR_ANSWER_MS = 20000;

struct Failed { RowId id; std::string tried, back; };
struct StartResult {
    Vars vars;                      /* to set / unset in the environment, in this order */
    std::vector<RowId> applied;     /* rows whose value came from the file */
    std::vector<Failed> failed;     /* trials whose start died */
    bool ask_hdr = false;           /* HDR is on for the first time: ask on the title screen */
    bool save = false;              /* f was changed: write it now, before the game goes on */
};
/* The start rule. Once per process, before anything reads the variables (ds_settings_boot). A line counts while the
 * launcher's own choice is still what it was; else the launcher wins and the line goes. That can only be told between two
 * starts of the same kind (launcher, or a play script by hand: `direct`): between the two kinds a difference says nothing,
 * so the line stays, unused, for its own kind of start and for the launcher to take over. The cases:
 * mac/tests/settings_start_cases.txt. other_runs: f.pid is another living game (its trial is not a dead one). Applying the
 * same file twice in one process would take the first pass's value for a change in the launcher: hence once. */
inline StartResult start_rule(File& f, const Host& h, const Env& e, bool other_runs)
{
    StartResult r;
    std::vector<Line> keep;
    for (Line l : f.lines) {
        const RowId id = row_by_var(l.var, h.pl);
        if (id == ROW_NONE || forced_outside(id, h, e) || (row_of(id, h.pl).play && play_locked(e))) { l.idle = true; keep.push_back(l); continue; }
        if (launcher_raw(id, h, e) != canon(id, h, l.was)) {
            if (l.direct == h.launcher) { l.idle = true; keep.push_back(l); }
            else r.save = true;
            continue;
        }
        if (l.mark == MARK_STARTED && !other_runs) {
            r.failed.push_back({ id, canon(id, h, l.value), canon(id, h, l.prev) });
            l.value = l.prev; l.mark = MARK_NONE; l.prev.clear(); r.save = true;
        }
        /* the launcher's own value again; not a mouse speed of 100% when no variable is set: input.toml has another one */
        if (same(id, h, l.value, l.was) && !(id == ROW_MOUSE && env_str(e, "PS3_MOUSE_SENS").empty())) { r.save = true; continue; }
        if (l.mark == MARK_NEW) { l.mark = MARK_STARTED; r.save = true; }
        if (id == ROW_HDR && l.mark == MARK_STARTED) r.ask_hdr = true;
        const Vars v = vars_of(id, h, l.value);
        r.vars.insert(r.vars.end(), v.begin(), v.end());
        r.applied.push_back(id);
        keep.push_back(l);
    }
    f.lines = keep;
    return r;
}

/* The player chose `value` in the menu (canon; "auto" is allowed for the rate, "Reset this row" on Windows).
 *   was       launcher_raw() at this start (used when the file has no line yet)
 *   launcher  running_raw() at this start BEFORE the start rule: what the launcher's choice comes to. The mouse speed
 *             without a variable: input.toml's, and only this one is compared
 *   running   the value this run uses; for a row with `trial` the last one that proved itself: a trial's way back
 * HDR: only turning it on is a trial, another brightness is not. Choosing the launcher's own value deletes the line. Returns
 * true when f changed. */
inline bool player_change(File& f, const Host& h, RowId id, const std::string& value, const std::string& was,
                          const std::string& launcher, const std::string& running)
{
    const std::string var = var_of(id, h.pl);
    Line* l = find_line(f, var);
    if ((value == was && id != ROW_MOUSE) || value == launcher) { if (l) drop_line(f, var); return l != nullptr; }
    Line n; n.var = var; n.value = value; n.was = l && !l->idle ? l->was : was; n.direct = !h.launcher;
    if (row_of(id, h.pl).trial && value != running && !(id == ROW_HDR && (value.empty() || !running.empty()))) { n.mark = MARK_NEW; n.prev = running; }
    if (l && l->value == n.value && l->was == n.was && l->mark == n.mark && l->prev == n.prev && l->direct == n.direct) return false;
    if (l) *l = n; else f.lines.push_back(n);
    return true;
}
/* The row's line if its trial runs in this run of the game. */
inline Line* trial_line(File& f, const Host& h, RowId id)
{
    Line* l = find_line(f, var_of(id, h.pl));
    return l && l->mark == MARK_STARTED && !l->idle ? l : nullptr;
}
/* The new value is about to be used while the game runs: its mark becomes "started". Returns true when f changed; it has to be on
 * the disk before the renderer gets the value. */
inline bool trial_begin(File& f, const Host& h, RowId id)
{
    Line* l = find_line(f, var_of(id, h.pl));
    if (!l || l->idle || l->mark != MARK_NEW) return false;
    l->mark = MARK_STARTED;
    return true;
}
/* The trial has not taken place yet (the renderer never had the value, the screen is not in HDR): "new" again. Returns true when f
 * changed. */
inline bool trial_later(File& f, const Host& h, RowId id)
{
    Line* l = trial_line(f, h, id);
    if (!l) return false;
    l->mark = MARK_NEW;
    return true;
}
/* Resolution: in use for TITLE_OK_MS. HDR: the player said "Keep". Returns true when f changed. */
inline bool trial_ok(File& f, const Host& h, RowId id)
{
    Line* l = trial_line(f, h, id);
    if (!l) return false;
    l->mark = MARK_NONE; l->prev.clear();
    return true;
}
/* The old value counts from the next start: a trial that went wrong before a normal close; HDR without RSX_CAP_HDR_LIVE when the
 * answer is "Go back" or none. */
inline bool trial_back(File& f, const Host& h, RowId id)
{
    Line* l = trial_line(f, h, id);
    if (!l) return false;
    l->value = l->prev; l->mark = MARK_NONE; l->prev.clear();
    if (same(id, h, l->value, l->was)) drop_line(f, var_of(id, h.pl));
    return true;
}
/* A normal end (the window was closed, or ps3_host_quit): how far each trial of this run got. The caller also sets pid = 0. */
enum Tried { TRIED_GOOD, TRIED_NOT, TRIED_BAD };      /* it works; the renderer never had it; it does not work, or HDR was not kept */
inline bool normal_close(File& f, const Host& h, Tried res, Tried hdr)
{
    const auto end = [&](RowId id, Tried t) { return t == TRIED_GOOD ? trial_ok(f, h, id) : t == TRIED_NOT ? trial_later(f, h, id) : trial_back(f, h, id); };
    const bool c = end(ROW_RESOLUTION, res);
    return end(ROW_HDR, hdr) || c;
}

/* ---- 7. texts ----------------------------------------------------------------------------------------------- */
#define DS_TXT_NO_PAUSE  "The game does not pause"
#define DS_TXT_COOP      "Not available in co-op."
#define DS_TXT_BOSSRUSH  "Not available in boss rush."
#define DS_TXT_MODMENU   "Set in the mod menu (F10)."
#define DS_TXT_OUTSIDE   "Set outside the launcher."
#define DS_TXT_SCREEN    "The launcher's screen shape decides this."            /* ROW_SHAPE with DES_SCREEN on */
#define DS_TXT_NO_WINDOW "Not available here."                                  /* ROW_FULLSCREEN: ps3_host_fullscreen_get() = -1 */
#define DS_TXT_NO_GPU    "Not available on this graphics card."
#define DS_TXT_GPU_FAIL  "Your graphics card could not do that."
#define DS_TXT_NO_SAVE   "Could not save. This lasts until you quit."
#define DS_TXT_HDR_OFF   "Turn on HDR for this screen in Windows first."       /* ROW_HDR, off: the screen is not in HDR */
#define DS_TXT_HDR_WAITS "On, but HDR is off for this screen in Windows."
/* ROW_EASY with DES_EASY_DAMAGE on (percent of a hit that the player takes); 50 is the row's own help. */
inline std::string easy_help(int pct) { return "Hits take " + std::to_string(pct) + "% of the health they normally do."; }
/* Right of the value box of a row that waits for the next start: always there; with the running value once changed. */
inline std::string next_note(bool changed, const std::string& running_brief)
{
    return changed ? "at the next start, now " + running_brief : std::string("at the next start");
}
struct Question { std::vector<std::string> lines; std::string yes, no; bool default_yes = false; };   /* Circle = no */
inline Question god_question() { return { { "God mode: you cannot die, and health,", "magic and stamina stay full.", "Turn it on?" }, "YES", "NO", false }; }
inline Question hdr_question(int seconds_left)
{
    return { { "HDR output is on now.", "Keep it?", "Going back in " + std::to_string(seconds_left) + " s" }, "KEEP", "GO BACK", false };
}
/* A message with one button (no = ""), at the title after a trial that died, in a start or in the running game. */
inline Question trial_failed(RowId id, const std::string& tried_brief, const std::string& back_brief)
{
    return { { "Last time the game closed by itself", std::string(id == ROW_HDR ? "with HDR output " : id == ROW_RESOLUTION ? "with the resolution at " : "with ") + tried_brief + ".", "It is back at " + back_brief + "." }, "OK", "", true };
}
inline Question hdr_back_message() { return { { "HDR output goes back", "at the next start." }, "OK", "", true }; }

}   // namespace dsset
#endif
