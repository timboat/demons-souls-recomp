/* The in-game Settings menu: its state (NOTES 497). Rows, file and rules are ds_settings_model.h, the look ds_settings_ui.h,
 * the live switches ds_settings_host.h, input libs/input/settings_input.h, the renderer libs/video/rsx_options.h.
 *
 * Who runs here:
 *   ds_settings_boot    main, once, before anything reads a variable: menu_settings.ini -> the environment
 *   ds_settings_step    the game's step (br_step): input, values, setters, the picture. Closed it is a few loads
 *   a save thread       one per save, 1 s after the last change: temporary file, then rename
 *   ds_settings_closed  the closing hook, "Close the game", atexit: any thread
 * g_mu guards the file's contents (g.file) and what goes with it; everything else belongs to the game thread.
 *
 * DES_SETTINGS_MENU=0   no menu; menu_settings.ini is neither read nor written
 * Tests:
 *   DES_SETTINGS_TEST="<sec>:<what>;..."   seconds from the first step; what is open | close | page,<1..3> |
 *       set,<VARIABLE>,<value> (as if the player had picked it; no question for god mode; DES_HDR needs the menu open, and
 *       "force" there also turns it on when the screen is not in HDR) |
 *       key,<up|down|left|right|ok|back|reset|prev|next> | click,<x>,<y> | point,<x>,<y> (picture units, 1280 x 720)
 *       Not together with LD_RES_SEQ / DES_RES_SEQ / DES_HDR_SEQ on the same row: such a row is grey, the sequence has it
 *   DES_SETTINGS_LOG=1      openings, changes, what the renderer took, saves
 *   DES_SETTINGS_DUMP=<file.tga>   every picture drawn (premultiplied RGBA); "%d" in the name counts them */
#include "ds_settings_host.h"
#include "ds_settings_model.h"
#include "ds_settings_ui.h"
#include "ds_modmenu.h"
#include "ds_overlay.h"
#include "../deps/ps3recomp/libs/input/settings_input.h"
#include "../deps/ps3recomp/libs/video/rsx_options.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
#endif

extern "C" {
extern const char* ppu_vfs_root;                 /* the folder with PS3_GAME */
extern volatile int g_ps3_present_black;         /* DES_SKIP_INTRO's black window */
extern volatile int g_ps3_modmenu_open;
unsigned long long ps3_qpc_us(void);
void ps3_host_quit(const char* why);             /* cellSysutil.c */
int  ps3_host_quitting(void);
int  coop_mode(void);
int  br_on(void);
int  des_screen_picture(int* aw, int* ah);       /* 0 = DES_SCREEN is off */
}

namespace {
using namespace dsset;
using U64 = unsigned long long;

/* A spin lock, not std::mutex (see ds_boss_rush.cpp). take() gives up after a while: at the end of the process its holder
 * may be a thread that no longer runs. */
struct Spin {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    bool take(int ms)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (f.test_and_set(std::memory_order_acquire)) {
            if (std::chrono::steady_clock::now() >= end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    void lock() { while (f.test_and_set(std::memory_order_acquire)) std::this_thread::yield(); }
    void unlock() { f.clear(std::memory_order_release); }
};
struct Hold { Spin& s; explicit Hold(Spin& x) : s(x) { s.lock(); } ~Hold() { s.unlock(); } };

enum Ask { ASK_NONE, ASK_GOD, ASK_HDR, ASK_FAILED, ASK_HDR_BACK };
struct TestStep { U64 at; std::string what; };

/* Resolution and HDR Output where the renderer can change them now. Each new value makes it build new pictures, so
 *   - a value goes out SEND_AFTER_US after the last change. A held direction first repeats after 380 ms (MM_REPEAT_DELAY_MS), read
 *     at the game's own pace: a little longer than that, and no value on the way is ever sent;
 *   - its trial's mark is on the disk before that: the next start finds a crash or a hang in the change;
 *   - it is good after TITLE_OK_MS in use (Resolution), or when the player keeps it (HDR). Until then it can go back.
 * "In use" is what the renderer said once, after the switch. One that died since says nothing more, and the game goes on behind a
 * dead picture. So while a resolution is on trial the options are published again every LIFE_ASK_US: a living renderer takes
 * them at its next picture. */
constexpr U64 SEND_AFTER_US = 450000ull, RES_ANSWER_US = 5000000ull, HDR_ON_US = 3000000ull, LIFE_ASK_US = 250000ull, LIFE_DEAD_US = 2000000ull;
struct Life {
    U64 asked = 0;                           /* the last question; 0 = none yet */
    uint32_t gen = 0;                        /* rsx_opts_taken_gen() then: another one now = answered */
    bool seen = false;                       /* one was answered with the resolution on trial in use */
};
struct Sent { bool on = false; std::string value; uint32_t gen = 0; };      /* the last value sent in this run, rsx_opts_taken_gen() then */
struct Late {
    U64 due = 0;                             /* cur goes out then; 0 = nothing waits */
    bool again = false;                      /* also when it is the value in use: the screen is in HDR now */
    bool marked = false;                     /* the mark is on its way to the disk */
    U64 sent = 0;                            /* when run went out; 0 = it is the start's */
    uint32_t gen = 0;                        /* rsx_opts_taken_gen() then */
    bool trial = false;                      /* run is not good yet */
    U64 since = 0;                           /* Resolution: in use since; HDR: the renderer has taken it at; 0 = not yet */
};

struct State {
    /* ---- set by boot, then only read ---- */
    bool on = false;
    Host host;
    std::string path;                        /* menu_settings.ini */
    std::string was[ROW_COUNT];              /* launcher_raw() of this start */
    std::string launcher[ROW_COUNT];         /* running_raw() before the start rule */
    std::string start[ROW_COUNT];            /* running_raw() after it: what this run started with */
    bool outside[ROW_COUNT] = {};            /* set outside the launcher */
    bool mouse_unset = false;                /* no PS3_MOUSE_SENS at the start: input.toml's speed counts */
    Rate start_rate;                         /* the numbers of start[ROW_RATE] */
    /* ---- g_mu ---- */
    File file;
    bool on_disk = false;                    /* there is a file of ours, or one we read */
    U64 dirty_us = 0;                        /* the last change that is not written yet, 0 = none */
    Life life;                               /* these three: for the closing hook too */
    Sent sent_res, sent_hdr;
    /* ---- the game thread ---- */
    std::string cur[ROW_COUNT];              /* what the menu shows */
    std::string run[ROW_COUNT];              /* what the game uses */
    std::string good[ROW_COUNT];             /* the last value that proved itself: rsx_opts_failed(), trials */
    U64 changed[ROW_COUNT] = {};
    Late late[ROW_COUNT];                    /* ROW_RESOLUTION and ROW_HDR only */
    U64 looked = 0;                          /* when the renderer was last asked to look at the screen; 0 = not in this opening */
    bool hdr_there = false;                  /* RSX_CAP_HDR_DISPLAY as of then */
    rsx_opts opts = {};
    uint32_t taken = 0;
    std::vector<Failed> failed;              /* to be told at the title */
    bool ask_hdr = false;
    U64 t0 = 0, now = 0, last_step = 0;
    U64 title_ms = 0;                        /* how long the game has gone on since the title came up */
    U64 title_near = 0;                      /* when that was nearly TITLE_OK_MS */
    bool title_done = false;
    bool start_trial = false;                /* this start's resolution is on trial */
    unsigned blocked = 0;
    bool open = false;
    uint32_t serial = 0;
    U64 open_us = 0, ask_at = 0;
    int page = 0;
    int cursor[PAGE_COUNT] = {};
    Ask ask = ASK_NONE;
    Failed ask_failed = {};
    bool ask_yes = false, ask_opened = false;   /* ask_opened: the menu is only open for the question */
    U64 ask_until = 0;
    U64 ask_quiet = 0;                       /* a question that came by itself takes no answer before this */
    int hp = -1;
    std::string message; U64 message_until = 0;
    std::string kept; RowId kept_row = ROW_NONE;      /* a message from while the menu was closed: shown when the cursor is on that row */
    bool life_only = false;                  /* the last thing published was Life's question (the log) */
    int device = -1; setui::Keys keys;
    std::string shown, hint_shown;           /* signatures of the pictures that are up; empty = none */
    setui::View view;                        /* the one drawn last: what the mouse points at */
    bool can_draw = true;
    int log = 0;
    std::string dump; int dumps = 0;
    std::vector<TestStep> test; size_t test_at = 0;
};
/* Never destroyed: the game's threads may still run while exit() destroys the statics. */
State& g = *new State;
Spin g_mu, g_io;                             /* g_io: one writer of the file at a time */
std::atomic<int> g_state{ 0 };               /* 0 = off, -1 = boot is done, 1 = the first step has run */
std::atomic<bool> g_booted{ false }, g_closed{ false }, g_saving{ false }, g_save_bad{ false };
std::atomic<U64> g_title_us{ 0 };            /* the title's last pulse */
std::atomic<bool> g_title_seen{ false };

void say(const char* f, ...)
{
    if (!g.log) return;
    char b[600];
    va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    fprintf(stderr, "[settings] %s\n", b);
}

/* ---- the environment, processes, files ---------------------------------------------------------------------- */
const char* env_get(const char* k)
{
    const char* v = getenv(k);
    return v && v[0] == '\x01' && !v[1] ? nullptr : v;      /* android_main.cpp's mark for "unset" */
}
void env_put(const std::string& k, const std::string& v)
{
#ifdef _WIN32
    _putenv_s(k.c_str(), v.c_str());
#else
    if (v.empty()) unsetenv(k.c_str()); else setenv(k.c_str(), v.c_str(), 1);
#endif
}
std::string folder_of(std::string p)
{
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    const size_t cut = p.find_last_of("/\\");
    return cut == std::string::npos ? std::string(".") : p.substr(0, cut);
}
std::string port_folder() { const char* h = env_get("PS3_HDD0_ROOT"); return h && *h ? folder_of(h) : std::string("."); }

long long own_pid()
{
#ifdef _WIN32
    return (long long)GetCurrentProcessId();
#else
    return (long long)getpid();
#endif
}
#ifndef __ANDROID__
std::string program_of(long long pid)        /* the program's file name, "" = no such process (or not to be seen) */
{
    char b[4096]; b[0] = 0;
#ifdef _WIN32
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!p) return "";
    DWORD code = 0, n = sizeof b;
    if (!GetExitCodeProcess(p, &code) || code != STILL_ACTIVE || !QueryFullProcessImageNameA(p, 0, b, &n)) b[0] = 0;
    CloseHandle(p);
#elif defined(__APPLE__)
    if (proc_pidpath((int)pid, b, sizeof b) <= 0) b[0] = 0;
#else
    char l[64]; snprintf(l, sizeof l, "/proc/%lld/exe", pid);
    const ssize_t n = readlink(l, b, sizeof b - 1);
    b[n > 0 ? n : 0] = 0;
#endif
    const std::string s = b;
    const size_t cut = s.find_last_of("/\\");
    return cut == std::string::npos ? s : s.substr(cut + 1);
}
#endif
bool other_game(long long pid)               /* pid is another running copy of the game */
{
    if (pid <= 0 || pid == own_pid()) return false;
#ifdef __ANDROID__
    return false;                            /* one game per app, and the number may be anybody's by now */
#else
    const std::string p = program_of(pid);
    return !p.empty() && p == program_of(own_pid());
#endif
}

bool read_text(const std::string& path, std::string* out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char b[4096];
    out->clear();
    for (size_t n; out->size() < (1u << 20) && (n = fread(b, 1, sizeof b, f)) > 0;) out->append(b, n);
    fclose(f);
    return true;
}
bool write_text(const std::string& path, const std::string& text)    /* temporary file, then rename */
{
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fflush(f) == 0 && ok;
#ifndef _WIN32
    ok = fsync(fileno(f)) == 0 && ok;
#endif
    ok = fclose(f) == 0 && ok;
    for (int k = 0; ok && k < 6; k++) {      /* a virus scanner or a launcher may have it open for a moment */
        if (k) std::this_thread::sleep_for(std::chrono::milliseconds(20));
#ifdef _WIN32
        if (MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
#else
        if (rename(tmp.c_str(), path.c_str()) == 0) return true;
#endif
    }
    remove(tmp.c_str());
    return false;
}
/* g_io held. No lines left: no file. */
bool put_file(const File& f, bool on_disk)
{
    if (!f.lines.empty()) return write_text(g.path, write_file(f));
    std::string t;
    if (!on_disk || !read_text(g.path, &t)) return true;
    return remove(g.path.c_str()) == 0;
}

void save_thread()
{
    File f; bool disk;
    { Hold l(g_mu); f = g.file; disk = g.on_disk; if (!f.lines.empty()) g.on_disk = true; }
    bool ok = true;
    {
        Hold l(g_io);
        if (!g_closed.load()) ok = put_file(f, disk);
    }
    if (!ok) { g_save_bad.store(true); fprintf(stderr, "[settings] could not write %s\n", g.path.c_str()); }
    else say("saved: %d lines", (int)f.lines.size());
    g_saving.store(false);
}
void save_soon(U64 now) { Hold l(g_mu); g.dirty_us = now ? now : 1; }
void save_step(bool at_once)
{
    if (g_saving.load(std::memory_order_acquire)) return;
    {
        Hold l(g_mu);
        if (!g.dirty_us || (!at_once && g.now - g.dirty_us < 1000000ull)) return;
        g.dirty_us = 0;
    }
    g_saving.store(true);
    std::thread(save_thread).detach();
}

/* How far the trials of this run got, at a normal close. Any thread: f and the rest are copies. */
Tried res_tried(File& f, const Life& life, const Sent& s)
{
    const Line* l = trial_line(f, g.host, ROW_RESOLUTION);
    if (!l) return TRIED_NOT;
    const uint32_t taken = rsx_opts_taken_gen();
    if (s.on && (s.value != l->value || taken == s.gen)) return TRIED_NOT;      /* not sent yet, or not taken */
    if (rsx_opts_res_now() != res_twelfths(l->value)) return s.on ? TRIED_BAD : TRIED_NOT;
    if (life.asked && taken == life.gen && ps3_qpc_us() - life.asked >= LIFE_DEAD_US) return TRIED_BAD;
    return life.seen || (life.asked && taken != life.gen) ? TRIED_GOOD : TRIED_NOT;
}
Tried hdr_tried(File& f, const Sent& s)      /* a line that still has the mark: nobody said "Keep" */
{
    const Line* l = trial_line(f, g.host, ROW_HDR);
    if (!l) return TRIED_NOT;
    return rsx_opts_hdr_now() > 0 || (s.on && s.value == l->value && rsx_opts_taken_gen() != s.gen) ? TRIED_BAD : TRIED_NOT;
}
void closed(bool normal)
{
    if (!g_booted.load() || !g.on || g_closed.exchange(true)) return;
    if (!g_mu.take(500)) return;
    File f = g.file; const bool disk = g.on_disk;
    const Life life = g.life; const Sent res = g.sent_res, hdr = g.sent_hdr;
    g_mu.unlock();
    if (normal) normal_close(f, g.host, res_tried(f, life, res), hdr_tried(f, hdr));
    f.pid = 0;
    if (f.lines.empty() && !disk) return;
    if (!g_io.take(1500)) return;
    std::string t;                           /* another copy of the game has taken the file over: it is that one's now */
    if (!(read_text(g.path, &t) && other_game(parse_file(t).pid))) (void)put_file(f, disk);
    g_io.unlock();
}
/* exit() also ends a start that failed (no renderer, ...): only a run that got to the game's steps counts as good. */
void at_exit() { closed(g_state.load() == 1); }

/* ---- rows ---------------------------------------------------------------------------------------------------- */
Platform pl() { return g.host.pl; }
bool shown_here(RowId id) { return (row_of(id, pl()).pl & pl()) != 0; }
bool late_row(RowId id) { return id == ROW_RESOLUTION || id == ROW_HDR; }
bool at_next_start(RowId id)
{
    if (id == ROW_ANISO) return !rsx_opts_aniso_live();
    if (late_row(id)) return !(rsx_opts_caps() & (id == ROW_HDR ? RSX_CAP_HDR_LIVE : RSX_CAP_RES_LIVE));
    return (row_of(id, pl()).next & pl()) != 0;
}
bool title_up() { const U64 t = g_title_us.load(std::memory_order_relaxed); return t && g.now < t + 250000ull; }
int play_of(RowId id) { return id == ROW_GOD ? DS_PLAY_GOD : id == ROW_EASY ? DS_PLAY_EASY : id == ROW_MANA ? DS_PLAY_MANA : id == ROW_ROLL ? DS_PLAY_ROLL : -1; }
unsigned opt_of(RowId id)
{
    switch (id) {
    case ROW_AA: return RSX_OPT_AA;
    case ROW_SHARPEN: return RSX_OPT_SHARPEN;
    case ROW_ANISO: return RSX_OPT_ANISO;
    case ROW_GRADE: return RSX_OPT_LUT;
    case ROW_VIBRANCE: return RSX_OPT_VIBRANCE;
    case ROW_CONTRAST: return RSX_OPT_CONTRAST;
    case ROW_VIGNETTE: return RSX_OPT_VIGNETTE;
    case ROW_GRAIN: return RSX_OPT_GRAIN;
    case ROW_SHAPE: return RSX_OPT_ASPECT;
    case ROW_RESOLUTION: return RSX_OPT_RES;
    case ROW_HDR: return RSX_OPT_HDR;
    default: return 0;
    }
}
std::vector<Item> items(RowId id)
{
    std::vector<Item> v = choices(id, g.host, std::vector<std::string>{ g.start[id], g.launcher[id], g.cur[id] });
    if (id == ROW_AA && !(rsx_opts_caps() & RSX_CAP_SMAA) && g.cur[id] != "smaa")
        for (size_t i = 0; i < v.size(); i++) if (v[i].raw == "smaa") { v.erase(v.begin() + (std::ptrdiff_t)i); break; }
    return v;
}
std::string brief(RowId id, const std::string& raw)
{
    const std::vector<Item> v = choices(id, g.host, raw);
    return v[(size_t)choice_index(v, raw)].brief;
}
/* The window's screen is not in HDR. The renderer was asked when the menu opened; its answer takes a moment. */
bool no_hdr_screen()
{
    return (rsx_opts_caps() & (RSX_CAP_HDR_LIVE | RSX_CAP_HDR_DISPLAY)) == RSX_CAP_HDR_LIVE && g.open && g.now - g.open_us > 500000ull;
}
/* Why the row cannot be changed; "" = it can. */
std::string grey(RowId id)
{
    if (id >= ROW_COUNT) return "";
    if (g.outside[id]) return DS_TXT_OUTSIDE;
    const uint32_t caps = rsx_opts_caps();
    if (row_of(id, pl()).play) {
        if (coop_mode()) return DS_TXT_COOP;
        if (br_on()) return DS_TXT_BOSSRUSH;
        if (id != ROW_ROLL && dsmod_on()) return DS_TXT_MODMENU;      /* the mod menu has no roll switch */
        return "";
    }
    if (id == ROW_FULLSCREEN && !at_next_start(id) && ps3_host_fullscreen_get() < 0) return DS_TXT_NO_WINDOW;
    if (id == ROW_SHAPE && des_screen_picture(nullptr, nullptr)) return DS_TXT_SCREEN;
    if (id == ROW_SHAPE) return caps & RSX_CAP_ASPECT ? "" : DS_TXT_NO_GPU;
    if (id == ROW_ANISO) return caps & RSX_CAP_ANISO ? "" : DS_TXT_NO_GPU;
    if (id == ROW_RESOLUTION) return "";
    if (id == ROW_HDR) return g.cur[id].empty() && no_hdr_screen() ? DS_TXT_HDR_OFF : "";      /* on: it can be turned off */
    if (opt_of(id)) return caps & RSX_CAP_POST ? "" : DS_TXT_NO_GPU;
    return "";
}
void tell(const std::string& text, int seconds) { g.message = text; g.message_until = g.now + (U64)seconds * 1000000ull; }
void tell_row(RowId id, const std::string& text) { if (g.open) tell(text, 6); else { g.kept = text; g.kept_row = id; } }

/* ---- setters ------------------------------------------------------------------------------------------------- */
float num(const std::string& raw, float unset) { double v = 0; return number(raw, &v) ? (float)v : unset; }
void publish(unsigned bits) { g.opts.set |= bits; g.life_only = false; rsx_opts_publish(&g.opts); }
void set_rate(const std::string& raw)
{
    const Rate r = raw == g.start[ROW_RATE] ? g.start_rate : rate_of(raw, g.host);
    ps3_clock_scale_set(r.clock_pct);
    ps3_vblank_hz_set(r.vblank_hz);
    ds_rate_set(r.sixty ? 1 : 0, r.max_fps);
    if (r.interval >= 0) { g.opts.interval = r.interval; g.opts.pace = (float)r.pace; publish(RSX_OPT_INTERVAL | RSX_OPT_PACE); }
    say("rate %s: step %s, vblank %.0f Hz, clock %d%%, max %d, interval %d, pace %.2f", raw.c_str(), r.sixty ? "adaptive" : "1/30",
        r.vblank_hz, r.clock_pct, r.max_fps, r.interval, r.pace);
}
void set_live(RowId id, const std::string& v)
{
    switch (id) {
    case ROW_FULLSCREEN: ps3_host_fullscreen_set(v == "1"); return;
    case ROW_RATE: set_rate(v); return;
    case ROW_SOUND: ps3_audio_mute_set(v == "1"); return;
    case ROW_MOUSE: ps3_settings_mouse_speed_set(num(v, 1.0f)); return;
    case ROW_EASY: case ROW_GOD: case ROW_MANA: case ROW_ROLL: ds_play_set(play_of(id), v == "1"); return;
    case ROW_AA: g.opts.aa = v == "smaa" ? RSX_AA_SMAA : v == "fxaa" ? RSX_AA_FXAA : RSX_AA_OFF; break;
    case ROW_SHARPEN: g.opts.sharpen = num(v, 0.0f); break;
    case ROW_VIBRANCE: g.opts.vibrance = num(v, 0.0f); break;
    case ROW_CONTRAST: g.opts.contrast = num(v, 1.0f); break;
    case ROW_VIGNETTE: g.opts.vignette = num(v, 0.0f); break;
    case ROW_GRAIN: g.opts.grain = num(v, 0.0f); break;
    case ROW_GRADE: g.opts.lut = v == "warm" ? 1 : v == "cool" ? 2 : v == "film" ? 3 : v == "vivid" ? 4 : v == DS_RAW_OWN_LUT ? RSX_LUT_OWN_FILE : 0; break;
    case ROW_ANISO: g.opts.aniso = atoi(v.c_str()); break;
    case ROW_SHAPE: g.opts.aspect = v == "stretch" ? 1 : v == "crop" ? 2 : 0; break;
    case ROW_RESOLUTION: g.opts.res = res_twelfths(v); break;
    case ROW_HDR: g.opts.hdr = v == "force" ? RSX_HDR_FORCE : atoi(v.c_str()); break;
    default: return;
    }
    publish(opt_of(id));
}

/* The player's new value: canon, or "auto" for the rate. */
void change(RowId id, const std::string& value)
{
    std::string v = value;
    if (id == ROW_RATE && v == DS_RAW_AUTO) v = fmt("%.0f", auto_rate(g.host));
    if (id == ROW_MOUSE && g.mouse_unset) g.launcher[id] = canon(id, g.host, fmt("%.4g", ps3_settings_mouse_speed_file()));
    bool dirty;
    {
        Hold l(g_mu);
        dirty = player_change(g.file, g.host, id, value, g.was[id], g.launcher[id], late_row(id) ? g.good[id] : g.run[id]);
        if (dirty) g.dirty_us = g.now ? g.now : 1;
    }
    say("%s = \"%s\" (was \"%s\")%s%s", var_of(id, pl()), value.c_str(), g.cur[id].c_str(), at_next_start(id) ? ", at the next start" : "", dirty ? "" : ", the file stays");
    if (g.cur[id] == v) return;
    g.cur[id] = v;
    g.changed[id] = g.now;
    if (id == g.kept_row) g.kept.clear();
    if (at_next_start(id)) return;
    if (late_row(id)) {
        /* another brightness for a screen that is not in HDR: nothing to try. When the screen changes, look_at_screen() sends it */
        if (id == ROW_HDR && !v.empty() && !g.run[id].empty() && g.good[id].empty() && !g.late[id].trial && no_hdr_screen()) {
            g.run[id] = v; g.changed[id] = 0; g.late[id].due = 0;
            g.ask_hdr = false;
            return;
        }
        /* another brightness costs nothing: at once */
        const bool quick = id == ROW_HDR && !v.empty() && !g.run[id].empty() && !g.good[id].empty();
        g.late[id].due = g.now + (quick ? 0 : SEND_AFTER_US);
        g.late[id].marked = false;
        if (id == ROW_HDR) g.ask_hdr = false;      /* the title's question was about the value before */
        return;
    }
    g.run[id] = v;
    set_live(id, v);
}

/* ---- Resolution and HDR Output (struct Late) ------------------------------------------------------------------- */
void send(RowId id)
{
    Late& l = g.late[id];
    const bool again = l.again;
    l = Late();
    g.run[id] = g.cur[id];
    g.changed[id] = l.sent = g.now;
    l.gen = rsx_opts_taken_gen();
    l.trial = id == ROW_HDR ? !g.run[id].empty() && g.good[id].empty() : g.run[id] != g.good[id];
    {
        Hold h(g_mu);
        Sent& s = id == ROW_HDR ? g.sent_hdr : g.sent_res;
        s.on = true; s.value = g.run[id]; s.gen = l.gen;
        if (id == ROW_RESOLUTION) { g.life = Life(); g.start_trial = false; }
    }
    say("%s = \"%s\" goes to the renderer%s", var_of(id, pl()), g.run[id].c_str(), l.trial ? ", on trial" : "");
    set_live(id, g.run[id]);
    if (again) rsx_opts_ask_display();       /* after the value: the renderer lets the output follow the screen */
}
/* v was in use before: no trial, no wait. */
void go_back(RowId id, const std::string& v)
{
    change(id, v);
    if (g.cur[id] != g.run[id]) send(id);
    else { g.late[id].due = 0; g.late[id].trial = false; }
}
void proved(RowId id)
{
    g.good[id] = g.run[id];
    g.late[id].trial = false;
    Hold l(g_mu);
    const bool begun = g.cur[id] == g.run[id] && trial_begin(g.file, g.host, id);      /* a value picked again meanwhile */
    if (trial_ok(g.file, g.host, id) || begun) g.dirty_us = g.now ? g.now : 1;
}
/* While a resolution on trial is in use, every step: has the renderer taken what was published at `from` or later? */
bool renderer_lives(U64 from)
{
    const uint32_t taken = rsx_opts_taken_gen();
    Hold l(g_mu);
    Life& a = g.life;
    const bool answered = a.asked && taken != a.gen;
    if (answered) { a.seen = true; if (a.asked >= from) return true; }
    if (!a.asked || (answered && g.now - a.asked >= LIFE_ASK_US)) { a.asked = g.now; a.gen = taken; g.life_only = true; rsx_opts_publish(&g.opts); }
    return false;
}
/* HDR was turned on and the player has not said yet that there is a picture. */
bool hdr_waits()
{
    const Late& l = g.late[ROW_HDR];
    return (l.due || l.trial) && !g.cur[ROW_HDR].empty() && g.good[ROW_HDR].empty();
}
/* The renderer could not do run and has kept what it had. */
void switch_failed(RowId id)
{
    std::string v = g.good[id];
    if (id == ROW_HDR) v = rsx_opts_hdr_now() > 0 ? canon(id, g.host, std::to_string(rsx_opts_hdr_now())) : std::string();
    else if (rsx_opts_res_now()) v = canon(id, g.host, res_raw(rsx_opts_res_now()));
    if (g.late[id].due && g.cur[id] != g.run[id] && g.cur[id] != v) { g.run[id] = v; g.late[id].trial = false; }      /* the player's next choice is on its way */
    else go_back(id, v);
    if (id != ROW_HDR) return;
    g.ask_opened = false;
    if (g.ask == ASK_HDR) g.ask = ASK_NONE;
}
/* What is due goes out, its mark first. */
void late_send()
{
    for (const RowId id : { ROW_RESOLUTION, ROW_HDR }) {
        Late& l = g.late[id];
        if (!l.due || g.now < l.due) continue;
        if (g.cur[id] == g.run[id] && !l.again) {      /* there and back; still on trial: its mark again */
            l.due = 0;
            Hold h(g_mu);
            if (l.trial && trial_begin(g.file, g.host, id)) g.dirty_us = g.now ? g.now : 1;
            continue;
        }
        /* one resolution at a time: a failure does not say which one it was */
        if (id == ROW_RESOLUTION && l.sent && g.now - l.sent < RES_ANSWER_US && rsx_opts_res_now() != res_twelfths(g.run[id])) continue;
        if (!l.marked) {
            Hold h(g_mu);
            l.marked = trial_begin(g.file, g.host, id);
            if (l.marked) g.dirty_us = g.now ? g.now : 1;
        }
        if (l.marked) {                      /* a file that cannot be written does not stop it: g_save_bad says so */
            save_step(true);
            if (g_saving.load(std::memory_order_acquire)) continue;
            Hold h(g_mu);
            if (g.dirty_us) continue;
        }
        send(id);
    }
}
void start_ask(Ask a, bool yes, bool by_itself = false)
{
    g.ask = a; g.ask_yes = yes; g.message.clear();
    g.ask_quiet = by_itself ? g.now + 500000ull : 0;
    if (a == ASK_HDR) g.ask_until = g.now + (U64)HDR_ANSWER_MS * 1000ull;
}
void request_change(RowId id, const std::string& v)
{
    g.ask_opened = false;                    /* the player uses the menu */
    if (id == ROW_GOD && v == "1" && g.cur[id] != "1") { start_ask(ASK_GOD, god_question().default_yes); return; }
    change(id, v);
}
void step_value(RowId id, int dir, bool repeat)
{
    const std::vector<Item> v = items(id);
    const int k = step_index((int)v.size(), choice_index(v, g.cur[id]), dir, repeat);
    if (k >= 0) request_change(id, v[(size_t)k].raw);
}

/* ---- the open menu -------------------------------------------------------------------------------------------- */
/* "Close the game": on the title (its menus too: bit 8 of the game's mask), on a page where a change waits. */
bool close_row(int page)
{
    if (!title_up() && !((ps3_settings_game_menus() & 0x8u) && g.hp < 0)) return false;
    for (const RowId id : page_rows(pl(), page)) if (at_next_start(id) && g.cur[id] != g.run[id]) return true;
    return false;
}
std::vector<RowId> rows_now() { return page_rows(pl(), g.page, close_row(g.page)); }
void close_menu() { ps3_settings_request(PS3_SET_REQ_CLOSE); }
/* Back, or CLOSE clicked. HDR that was just turned on is asked about first; the answer then closes the menu. Not on a screen
 * that is not in HDR: there would be no question. */
void leave()
{
    if (!hdr_waits() || !((rsx_opts_caps() & RSX_CAP_HDR_DISPLAY) || g.cur[ROW_HDR] == "force")) { close_menu(); return; }
    g.ask_opened = true;
    if (g.late[ROW_HDR].due) g.late[ROW_HDR].due = g.now;
}

void answer(bool yes)
{
    const Ask a = g.ask;
    g.ask = ASK_NONE;
    if (a == ASK_GOD) { if (yes) change(ROW_GOD, "1"); return; }
    if (a == ASK_HDR) {
        const bool now = !at_next_start(ROW_HDR);
        say("HDR: %s", yes ? "kept" : now ? "goes back" : "goes back at the next start");
        if (yes) proved(ROW_HDR);
        else if (now) go_back(ROW_HDR, g.good[ROW_HDR]);
        else {
            {
                Hold l(g_mu);
                if (trial_back(g.file, g.host, ROW_HDR)) g.dirty_us = g.now ? g.now : 1;
                const Line* k = find_line(g.file, var_of(ROW_HDR, pl()));
                g.cur[ROW_HDR] = k ? canon(ROW_HDR, g.host, k->value) : g.launcher[ROW_HDR];
            }
            start_ask(ASK_HDR_BACK, true);
            return;
        }
    }
    if (g.ask_opened && g.failed.empty() && !g.ask_hdr) close_menu();      /* it was only open for this */
}

void activate(RowId id, int dir, bool repeat = false)      /* repeat: the direction is held */
{
    if (id == ROW_CLOSE_GAME) {
        if (dir) return;
        fprintf(stderr, "[settings] Close the game\n");
        ds_settings_closed();
        close_menu();
        ps3_host_quit("Settings: Close the game");
        return;
    }
    if (!grey(id).empty()) { g.message.clear(); return; }      /* the help bar says why */
    step_value(id, dir, repeat);
}
void reset_row(RowId id)
{
    if (id >= ROW_COUNT) return;
    if (!grey(id).empty()) { g.message.clear(); return; }
    request_change(id, default_raw(id, g.host));
}
void turn_page(int to)
{
    const int n = page_count(pl());
    g.page = ((to % n) + n) % n;
    g.message.clear();
}

setui::Hit hit(float x, float y)
{
    rsx_picture p;
    if (!g.shown.empty() && rsx_picture_get(&p)) setui::picture_to_menu(p.w, p.h, p.u0, p.v0, p.u1, p.v1, x, y, &x, &y);
    return g.shown.empty() ? setui::Hit() : setui::hit_test(g.view, x, y);
}
void handle(const ps3_set_event& e)
{
    const bool mouse = e.type == PS3_SET_POINT || e.type == PS3_SET_CLICK;
    const setui::Hit h = mouse ? hit(e.x, e.y) : setui::Hit();
    if (g.log && e.type != PS3_SET_POINT) say("event %d (%.0f, %.0f)", e.type, e.x, e.y);
    /* meant for what was there before a question came or went by itself */
    if (g.now < g.ask_quiet && (e.type == PS3_SET_OK || e.type == PS3_SET_BACK || e.type == PS3_SET_CLICK)) return;
    if (g.ask != ASK_NONE) {
        const bool one = g.ask == ASK_FAILED || g.ask == ASK_HDR_BACK;
        if (mouse) {
            if (h.kind != setui::HIT_YES && h.kind != setui::HIT_NO) return;
            g.ask_yes = one || h.kind == setui::HIT_YES;
            if (e.type == PS3_SET_CLICK) answer(g.ask_yes);
        }
        else if ((e.type == PS3_SET_LEFT || e.type == PS3_SET_RIGHT) && !one) g.ask_yes = e.type == PS3_SET_LEFT;
        else if (e.type == PS3_SET_OK) answer(g.ask_yes);
        else if (e.type == PS3_SET_BACK) answer(one);          /* the safe answer */
        return;
    }
    const std::vector<RowId> rows = rows_now();
    const int n = (int)rows.size();
    int& c = g.cursor[g.page];
    c = modui::clampi(c, 0, n > 0 ? n - 1 : 0);
    const auto sel = [&]() { return n > 0 ? rows[(size_t)c] : ROW_CLOSE_GAME; };
    if (!n) return;
    switch (e.type) {
    case PS3_SET_UP:   c = (c + n - 1) % n; g.message.clear(); break;
    case PS3_SET_DOWN: c = (c + 1) % n; g.message.clear(); break;
    case PS3_SET_LEFT:  activate(sel(), -1, e.repeat != 0); break;
    case PS3_SET_RIGHT: activate(sel(), +1, e.repeat != 0); break;
    case PS3_SET_OK:    activate(sel(), 0); break;
    case PS3_SET_RESET: reset_row(sel()); break;
    case PS3_SET_BACK:  leave(); break;
    case PS3_SET_TAB_PREV: turn_page(g.page - 1); break;
    case PS3_SET_TAB_NEXT: turn_page(g.page + 1); break;
    case PS3_SET_POINT: case PS3_SET_CLICK: {
        const bool row = (h.kind == setui::HIT_ROW || h.kind == setui::HIT_PREV || h.kind == setui::HIT_NEXT) && h.index >= 0 && h.index < n;
        if (row) { if (c != h.index) g.message.clear(); c = h.index; }
        if (e.type == PS3_SET_POINT) break;
        if (row && sel() == ROW_CLOSE_GAME) activate(sel(), 0);
        else if (row && h.kind != setui::HIT_ROW) activate(sel(), h.kind == setui::HIT_PREV ? -1 : +1);
        else if (h.kind == setui::HIT_TAB && h.index >= 0 && h.index < page_count(pl())) turn_page(h.index);
        else if (h.kind == setui::HIT_RESET) reset_row(sel());
        else if (h.kind == setui::HIT_CLOSE) leave();
        break; }
    default: break;
    }
}

/* What others may have changed: F7 / F9 / F11, the mod menu. */
void read_live()
{
    const int fs = (row_of(ROW_FULLSCREEN, pl()).next & pl()) || !shown_here(ROW_FULLSCREEN) ? -1 : ps3_host_fullscreen_get();
    if (fs >= 0 && g.now - g.changed[ROW_FULLSCREEN] > 700000ull) g.cur[ROW_FULLSCREEN] = g.run[ROW_FULLSCREEN] = fs ? "1" : "0";
    for (const RowId id : { ROW_EASY, ROW_GOD, ROW_MANA, ROW_ROLL }) {
        if (!shown_here(id)) continue;
        int v = ds_play_get(play_of(id));
        if (id != ROW_ROLL && dsmod_on()) v = id == ROW_GOD ? g_dsmod.god : id == ROW_EASY ? g_dsmod.easy_pct < 100 : g_dsmod.mana;
        if (v >= 0) g.cur[id] = g.run[id] = v ? "1" : "0";
    }
}
std::string help_of(RowId id)
{
    static const int pct = [] { const char* e = env_get("DES_EASY_DAMAGE"); const int p = e ? atoi(e) : 50; return p >= 1 && p <= 99 ? p : 50; }();
    if (id == g.kept_row && !g.kept.empty()) { tell(g.kept, 6); g.kept.clear(); }
    if (g.now < g.message_until && !g.message.empty()) return g.message;
    const std::string why = grey(id);
    if (!why.empty()) return why;
    if (id == ROW_HDR && g.cur[id] != "force" && no_hdr_screen() && !rsx_opts_hdr_now()) return DS_TXT_HDR_WAITS;
    return id == ROW_EASY && pct != 50 ? easy_help(pct) : std::string(row_of(id, pl()).help);
}
void read_device()
{
    const int d = ps3_settings_device();
    if (d == g.device) return;
    g.device = d; g.keys = setui::Keys();
    if (d != PS3_SET_DEV_KBM) return;
    char b[32];
    const auto key = [&](int action) { b[0] = 0; return ps3_settings_key_text(action, b, (int)sizeof b) ? std::string(b) : std::string(); };
    g.keys.back = key(PS3_SET_BACK); g.keys.reset = key(PS3_SET_RESET);
    g.keys.tab_prev = key(PS3_SET_TAB_PREV); g.keys.tab_next = key(PS3_SET_TAB_NEXT);
}
setui::View make_view()
{
    setui::View v;
    if (page_count(pl()) > 1) for (int i = 0; i < page_count(pl()); i++) v.tabs.push_back(page_title(i));
    v.tab = g.page;
    const std::vector<RowId> rows = rows_now();
    int& c = g.cursor[g.page];
    c = modui::clampi(c, 0, rows.empty() ? 0 : (int)rows.size() - 1);
    for (const RowId id : rows) {
        const Row& r = row_of(id, pl());
        setui::RowView w;
        w.label = r.label; w.group = r.group;
        if (id < ROW_COUNT) {
            const std::vector<Item> it = items(id);
            const int i = choice_index(it, g.cur[id]);
            w.value = it[(size_t)i].label;
            if (r.gauge) w.gauge = gauge_of(i, (int)it.size());
            if (at_next_start(id)) w.note = next_note(g.cur[id] != g.run[id], brief(id, g.run[id]));
            w.enabled = grey(id).empty();
        }
        v.rows.push_back(w);
    }
    v.cursor = c;
    if (!rows.empty()) v.help = help_of(rows[(size_t)c]);
    if (g.hp >= 0) v.right = DS_TXT_NO_PAUSE;
    v.device = g.device; v.keys = g.keys;
    v.backdrop = title_up() || (ps3_settings_game_menus() & 0x48u) ? 220 : 100;      /* 0x40 the START menu, 8 the title's */
    if (g.ask != ASK_NONE) {
        const Question q = g.ask == ASK_GOD ? god_question()
                         : g.ask == ASK_HDR ? hdr_question(g.ask_until > g.now ? (int)((g.ask_until - g.now + 999999ull) / 1000000ull) : 0)
                         : g.ask == ASK_FAILED ? trial_failed(g.ask_failed.id, brief(g.ask_failed.id, g.ask_failed.tried), brief(g.ask_failed.id, g.ask_failed.back))
                         : hdr_back_message();
        v.question.on = true; v.question.lines = q.lines; v.question.yes = q.yes; v.question.no = q.no;
        v.question.yes_selected = g.ask_yes || q.no.empty();
    }
    return v;
}
/* Everything the picture is made of. */
std::string signature(const setui::View& v, const rsx_picture& p, float scale)
{
    const char S = '\x1f';
    std::string s = v.title + S + std::to_string(v.tab) + S + std::to_string(v.cursor) + S + v.help + S + v.right + S + std::to_string(v.device) + S +
                    std::to_string(v.backdrop) + S + v.keys.back + S + v.keys.reset + S + v.keys.tab_prev + S + v.keys.tab_next + S;
    for (const setui::RowView& r : v.rows) s += r.label + S + r.value + S + r.note + S + r.group + S + (r.enabled ? '1' : '0') + std::to_string((int)(r.gauge * 1000.0f)) + S;
    if (v.question.on) { for (const std::string& l : v.question.lines) s += l + S; s += v.question.yes + S + v.question.no + S + (v.question.yes_selected ? '1' : '0'); }
    char b[160];
    snprintf(b, sizeof b, "@%d %d %.4f %.4f %.4f %.4f %.2f %d", p.w, p.h, p.u0, p.v0, p.u1, p.v1, scale, setui::art_state());
    return s + b;
}
void dump_picture(const modui::Image& im)
{
    char name[1024];
    const size_t at = g.dump.find("%d");
    if (at == std::string::npos) snprintf(name, sizeof name, "%s", g.dump.c_str());
    else snprintf(name, sizeof name, "%s%d%s", g.dump.substr(0, at).c_str(), g.dumps, g.dump.substr(at + 2).c_str());
    g.dumps++;
    FILE* f = fopen(name, "wb");
    if (!f) return;
    const unsigned char h[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, (unsigned char)im.w, (unsigned char)(im.w >> 8), (unsigned char)im.h, (unsigned char)(im.h >> 8), 32, 0x28 };
    fwrite(h, 1, sizeof h, f);
    std::vector<unsigned char> o(im.px.begin(), im.px.end());
    for (size_t i = 0; i + 3 < o.size(); i += 4) { const unsigned char t = o[i]; o[i] = o[i + 2]; o[i + 2] = t; }
    fwrite(o.data(), 1, o.size(), f);
    fclose(f);
    say("picture %s", name);
}
rsx_picture picture(float* scale)
{
    rsx_picture p = {};
    if (!rsx_picture_get(&p)) { p.w = 1280; p.h = 720; p.u0 = p.v0 = 0.0f; p.u1 = p.v1 = 1.0f; }
    *scale = setui::draw_scale(p.w, p.h, pl() == PL_ANDROID);
    return p;
}
void want_art()
{
    static bool done;
    if (done) return;
    done = true;
    std::vector<std::string> t;
    const char* e = env_get("DES_MODMENU_FONT");
    if (e && *e) t.push_back(e);
    t.push_back("fonts/modmenu/Oswald-Variable.ttf");
    t.push_back(port_folder() + "/fonts/modmenu/Oswald-Variable.ttf");
    std::string font = t.back();
    for (const std::string& p : t) if (FILE* f = fopen(p.c_str(), "rb")) { fclose(f); font = p; break; }
    setui::art_start(ppu_vfs_root ? ppu_vfs_root : ".", font);
}
void hide_menu() { if (!g.shown.empty()) { ds_overlay_image(DS_OV_SETTINGS, nullptr, 0, 0, 0, 0, 0); g.shown.clear(); } }
void hide_hint() { if (!g.hint_shown.empty()) { ds_overlay_image(DS_OV_HINT, nullptr, 0, 0, 0, 0, 0); g.hint_shown.clear(); } }
void draw_menu()
{
    want_art();
    if (setui::art_state() == 0 && g.now - g.open_us < 700000ull) return;      /* the art is being read: do not flash the plain look */
    float scale = 1.0f;
    const rsx_picture p = picture(&scale);
    const setui::View v = make_view();
    std::string s = signature(v, p, scale);
    if (s == g.shown) return;
    modui::Image im;
    const U64 t = ps3_qpc_us();
    if (!setui::draw(v, scale, im) || im.w <= 0 || im.h <= 0) {
        fprintf(stderr, "[settings] the menu cannot be drawn (no font): it stays closed\n");
        g.can_draw = false;
        ps3_settings_allow(0);
        close_menu();
        hide_menu();
        return;
    }
    const setui::Place at = setui::place_menu(p.w, p.h, p.u0, p.v0, p.u1, p.v1);
    ds_overlay_image(DS_OV_SETTINGS, im.px.data(), im.w, im.h, at.cx, at.bottom, at.height);
    say("drawn %d x %d in %llu us", im.w, im.h, ps3_qpc_us() - t);
    if (!g.dump.empty()) dump_picture(im);
    g.view = v; g.shown.swap(s);
}
/* "SELECT: Settings" on the title and in the game's START menu. */
void draw_hint()
{
    /* exactly the START menu's first screen (cellPad.c's gate leaves out bits that are no menu): its sub-pages have a button
     * line of their own there */
    const bool title = title_up();
    if (g.blocked || !g.can_draw || !(title || (ps3_settings_game_menus() & 0x7FFF777Fu) == 0x40u)) { hide_hint(); return; }
    want_art();                              /* also without a hint: read before the menu opens */
    char key[32] = "";
    const int how = ps3_settings_opener(key, (int)sizeof key);
    if (!how) { hide_hint(); return; }
    const int art = setui::art_state();
    if (!art) return;
    float scale = 1.0f;
    (void)picture(&scale);
    const int dev = ps3_settings_device();
    std::string s = std::to_string(dev) + key + std::to_string(how) + "@" + std::to_string(scale) + std::to_string(art) + (title ? "t" : "");
    if (s == g.hint_shown) return;
    modui::Image im; setui::Place at;
    if (setui::draw_hint(dev, key, how == 2, scale, im, &at) && im.w > 0 && im.h > 0) {
        if (title) at.bottom = setui::HINT_TITLE;
        ds_overlay_image(DS_OV_HINT, im.px.data(), im.w, im.h, at.cx, at.bottom, at.height);
    } else ds_overlay_image(DS_OV_HINT, nullptr, 0, 0, 0, 0, 0);
    g.hint_shown.swap(s);
}

/* ---- per step --------------------------------------------------------------------------------------------------- */
void opened(uint32_t serial)
{
    g.open = true; g.serial = serial; g.open_us = g.now; g.looked = 0;
    g.ask = ASK_NONE; g.ask_opened = false; g.hp = -1; g.message.clear(); g.device = -1;
    ds_player_want(1);
    if (shown_here(ROW_MOUSE) && !g.changed[ROW_MOUSE]) {      /* input.toml's, when no variable gives one */
        const std::string m = canon(ROW_MOUSE, g.host, fmt("%.4g", ps3_settings_mouse_speed_get()));
        g.cur[ROW_MOUSE] = g.run[ROW_MOUSE] = m;
    }
    hide_hint();
    say("open (%u)", serial);
}
void shut()
{
    const bool asked = g.ask == ASK_HDR;
    g.open = false; g.ask = ASK_NONE; g.ask_opened = false; g.message.clear();
    ds_player_want(0);
    hide_menu();
    /* nobody said "Keep". The title's question about this start's HDR too; when it cannot change now, the next start asks again */
    if (hdr_waits() || (asked && !at_next_start(ROW_HDR))) go_back(ROW_HDR, g.good[ROW_HDR]);
    else if (asked) { Hold l(g_mu); if (trial_later(g.file, g.host, ROW_HDR)) g.dirty_us = g.now ? g.now : 1; }
    for (const RowId id : { ROW_RESOLUTION, ROW_HDR }) if (g.late[id].due) g.late[id].due = g.now;
    save_step(true);
    say("closed");
}
/* While the menu is open: Windows' HDR switch, and the screen the window is on. A look takes the renderer a few ms. */
void look_at_screen()
{
    const uint32_t caps = rsx_opts_caps();
    if (!(caps & RSX_CAP_HDR_LIVE)) return;
    if (!g.looked || (g.page == (int)row_of(ROW_HDR, pl()).page && g.now - g.looked > 2000000ull)) { g.looked = g.now; rsx_opts_ask_display(); }
    const bool there = (caps & RSX_CAP_HDR_DISPLAY) != 0;
    Late& l = g.late[ROW_HDR];
    if (there && !g.hdr_there && !l.due && !g.run[ROW_HDR].empty() && g.cur[ROW_HDR] == g.run[ROW_HDR] && !rsx_opts_hdr_now()) { l.due = g.now; l.again = true; }
    g.hdr_there = there;
}
/* How the trials of the running game go on. */
void late_trials()
{
    Late& r = g.late[ROW_RESOLUTION];
    if (r.trial && !r.due) {
        if (rsx_opts_res_now() != res_twelfths(g.run[ROW_RESOLUTION])) r.since = 0;
        else {
            if (!r.since) r.since = g.now;
            const U64 end = r.since + (U64)TITLE_OK_MS * 1000ull;
            if (renderer_lives(end - LIFE_ASK_US) && g.now >= end) { proved(ROW_RESOLUTION); say("the new resolution works"); }
        }
    }
    Late& h = g.late[ROW_HDR];
    if (!h.trial || h.due || g.ask == ASK_HDR) return;
    if (!h.since && rsx_opts_taken_gen() != h.gen) h.since = g.now;
    if (rsx_opts_hdr_now() > 0) {
        if (!g.open) { say("HDR: nobody can be asked, back"); go_back(ROW_HDR, g.good[ROW_HDR]); }
        else if (g.ask == ASK_NONE) start_ask(ASK_HDR, hdr_question(0).default_yes, true);
    } else if (h.since && g.now - h.since > HDR_ON_US) {      /* not in HDR after all */
        say("HDR: it did not come on, back");
        go_back(ROW_HDR, g.good[ROW_HDR]);
        g.ask_opened = false;
        tell_row(ROW_HDR, DS_TXT_HDR_OFF);
    }
}
void renderer_answers()
{
    const uint32_t bad = rsx_opts_failed_take() & g.opts.set;      /* the rest is a test sequence's (rsx_options.h) */
    if (!g.opts.set) return;
    if (g.log) { const uint32_t t = rsx_opts_taken_gen(); if (t != g.taken) { g.taken = t; if (!g.life_only) say("the renderer took change %u", t); } }
    for (int i = 0; i < ROW_COUNT; i++) {
        const RowId id = (RowId)i;
        const unsigned bit = opt_of(id);
        if (!bit || !g.changed[i]) continue;
        if (bad & bit) {
            fprintf(stderr, "[settings] the renderer could not do %s=%s\n", var_of(id, pl()), g.run[i].c_str());
            if (late_row(id)) switch_failed(id);
            else if (g.run[i] != g.good[i]) change(id, g.good[i]);
            tell_row(id, DS_TXT_GPU_FAIL);
        } else if (g.run[i] != g.good[i] && g.now - g.changed[i] > 1000000ull) {
            if (late_row(id) && (at_next_start(id) || g.late[i].trial || g.late[i].due)) continue;
            g.good[i] = g.run[i];
        }
    }
}
void run_test()
{
    while (g.test_at < g.test.size() && g.now - g.t0 >= g.test[g.test_at].at) {
        const std::string w = g.test[g.test_at++].what;
        fprintf(stderr, "[settings] test: %s\n", w.c_str());
        const size_t c1 = w.find(','), c2 = c1 == std::string::npos ? c1 : w.find(',', c1 + 1);
        const std::string k = w.substr(0, c1), a = c1 == std::string::npos ? "" : w.substr(c1 + 1, c2 == std::string::npos ? c2 : c2 - c1 - 1),
                          b = c2 == std::string::npos ? "" : w.substr(c2 + 1);
        ps3_set_event e = { PS3_SET_NONE, ps3_settings_device(), 0.0f, 0.0f, 0 };
        if (k == "open") ps3_settings_request(PS3_SET_REQ_OPEN);
        else if (k == "close") close_menu();
        else if (k == "page") turn_page(atoi(a.c_str()) - 1);
        else if (k == "set") {
            const RowId id = row_by_var(a, pl());
            const std::string why = id == ROW_NONE ? "no such row" : id == ROW_HDR && b == "force" && !g.outside[id] ? "" : grey(id);
            if (!why.empty()) { fprintf(stderr, "[settings] test: %s: %s\n", a.c_str(), why.c_str()); continue; }
            change(id, id == ROW_RATE && b == DS_RAW_AUTO && pl() == PL_WIN ? b : canon(id, g.host, b));
        } else if (k == "key") {
            static const char* const names[] = { "", "up", "down", "left", "right", "ok", "back", "reset", "prev", "next" };
            for (int i = 1; i < 10; i++) if (a == names[i]) e.type = PS3_SET_UP + i - 1;
        } else if (k == "click" || k == "point") { e.type = k == "click" ? PS3_SET_CLICK : PS3_SET_POINT; e.x = (float)atof(a.c_str()); e.y = (float)atof(b.c_str()); }
        if (e.type != PS3_SET_NONE && g.open) handle(e);
    }
}
void first_step()
{
    g.log = [] { const char* e = env_get("DES_SETTINGS_LOG"); return e && *e && *e != '0'; }();
    { const char* e = env_get("DES_SETTINGS_DUMP"); if (e) g.dump = e; }
    g.t0 = g.last_step = g.now;
    g.opts.contrast = 1.0f;
    if (const char* e = env_get("DES_SETTINGS_TEST")) {
        std::string s = e;
        for (size_t at = 0; at < s.size();) {
            size_t end = s.find(';', at); if (end == std::string::npos) end = s.size();
            const std::string one = s.substr(at, end - at);
            const size_t c = one.find(':');
            if (c != std::string::npos) g.test.push_back({ (U64)(atof(one.c_str()) * 1e6), one.substr(c + 1) });
            at = end + 1;
        }
    }
    /* Android's des.ini came after boot: what it says is what the game uses */
    if (pl() == PL_ANDROID) for (int i = 0; i < ROW_COUNT; i++) if (g.outside[i]) g.start[i] = running_raw((RowId)i, g.host, env_get);
    for (int i = 0; i < ROW_COUNT; i++) g.cur[i] = g.run[i] = g.good[i] = g.start[i];
    if (g.ask_hdr) { Hold h(g_mu); if (const Line* l = trial_line(g.file, g.host, ROW_HDR)) g.good[ROW_HDR] = canon(ROW_HDR, g.host, l->prev); }
    { Hold h(g_mu); g.start_trial = trial_line(g.file, g.host, ROW_RESOLUTION) != nullptr; }
    ps3_settings_allow(1);
    g_state.store(1);
    say("on; %s: %d lines", g.path.c_str(), (int)g.file.lines.size());
}
/* The title came up: the resolution of this start works, if the renderer still answers. */
void title_check(U64 dt)
{
    if (g.title_done) return;
    if (g_title_seen.load(std::memory_order_relaxed)) g.title_ms += (dt > 100000ull ? 100000ull : dt) / 100ull;      /* tenths of a ms */
    const bool near_end = (g.title_ms + LIFE_ASK_US / 100ull) >= (U64)TITLE_OK_MS * 10ull;
    if (near_end && !g.title_near) g.title_near = g.now;
    /* asked from the first step on: the game may be closed before the title. A renderer that never drew has no RSX_CAP_READY */
    const bool own = g.start_trial && !g.late[ROW_RESOLUTION].due && !g.late[ROW_RESOLUTION].trial;
    const bool lives = own && (rsx_opts_caps() & RSX_CAP_READY) && renderer_lives(near_end ? g.title_near : ~0ull);
    if (g.title_ms < (U64)TITLE_OK_MS * 10ull || (own && !lives)) return;
    g.title_done = true;
    if (g.late[ROW_RESOLUTION].due || g.late[ROW_RESOLUTION].trial) return;      /* another one is on trial by now: late_trials() */
    bool c;
    { Hold l(g_mu); c = trial_ok(g.file, g.host, ROW_RESOLUTION); }
    if (c) { say("the new resolution works"); save_soon(g.now); }
}
/* What has to be said or asked at the title. */
void title_questions()
{
    if ((g.failed.empty() && !g.ask_hdr) || g.ask != ASK_NONE || !title_up() || g.title_ms < 10000ull) return;
    if (g.ask_hdr && !at_next_start(ROW_HDR) && !rsx_opts_hdr_now()) {      /* the screen is not in HDR: asked when it is */
        g.ask_hdr = false;
        Hold l(g_mu);
        if (trial_later(g.file, g.host, ROW_HDR)) g.dirty_us = g.now ? g.now : 1;
    }
    if (g.failed.empty() && !g.ask_hdr) return;
    if (!g.open) {
        if (g.now < g.ask_at) return;
        g.ask_at = g.now + 1000000ull;
        ps3_settings_request(PS3_SET_REQ_OPEN);
        uint32_t s = 0;
        if (!ps3_settings_open(&s)) return;
        opened(s);
        g.ask_opened = true;
    }
    RowId id = ROW_HDR;
    if (!g.failed.empty()) { g.ask_failed = g.failed.front(); g.failed.erase(g.failed.begin()); id = g.ask_failed.id; start_ask(ASK_FAILED, true, true); }
    else { g.ask_hdr = false; start_ask(ASK_HDR, hdr_question(0).default_yes, true); }
    g.page = row_of(id, pl()).page;
    const std::vector<RowId> r = rows_now();
    for (size_t i = 0; i < r.size(); i++) if (r[i] == id) g.cursor[g.page] = (int)i;
}

/* des.ini beside the file (Android), read after boot: the variables it names win over the menu. false: it turns the menu off. */
bool read_des_ini()
{
    std::string t;
    bool on = true;
    if (!read_text(folder_of(g.path) + "/des.ini", &t)) return on;
    for (size_t at = 0; at < t.size();) {
        size_t end = t.find('\n', at); if (end == std::string::npos) end = t.size();
        std::string s = t.substr(at, end - at);
        at = end + 1;
        const size_t a = s.find_first_not_of(" \t"), eq = s.find('=');
        if (a == std::string::npos || eq == std::string::npos || s[a] == '#' || s[a] == ';' || eq <= a) continue;
        const size_t v = s.find_first_not_of(" \t", eq + 1);
        const char first = v == std::string::npos ? 0 : s[v];
        s = s.substr(a, eq - a);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
        if (s == "DES_SETTINGS_MENU") on = first != '0';
        const RowId id = row_by_var(s, pl());
        if (id != ROW_NONE) g.outside[id] = true;
    }
    return on;
}
}   // namespace

extern "C" {
void ds_settings_boot(const char* file)
{
    if (g_booted.exchange(true)) return;
    { const char* e = env_get("DES_SETTINGS_MENU"); if (e && *e == '0') return; }
    const Env env = env_get;
    g.host = host_from_env(env);
    { const char* e = env_get("PS3_MOUSE_SENS"); g.mouse_unset = !e || !*e; }
    const char* named = env_get("DES_MENU_FILE");
    g.path = file && *file ? std::string(file) : named && *named ? std::string(named) : port_folder() + "/menu_settings.ini";
    if (pl() == PL_ANDROID && !read_des_ini()) return;
    for (int i = 0; i < ROW_COUNT; i++) {
        const RowId id = (RowId)i;
        if (!(row_of(id, pl()).pl & pl())) continue;
        g.was[i] = launcher_raw(id, g.host, env);
        g.launcher[i] = running_raw(id, g.host, env);
        g.outside[i] = g.outside[i] || forced_outside(id, g.host, env);
    }
    /* a test sequence's value wins over the menu's in the renderer (rsx_options.c) */
    if (!env_str(env, "LD_RES_SEQ").empty() || !env_str(env, "DES_RES_SEQ").empty()) g.outside[ROW_RESOLUTION] = true;
    if (!env_str(env, "DES_HDR_SEQ").empty()) g.outside[ROW_HDR] = true;
    std::string text;
    g.on_disk = read_text(g.path, &text);
    g.file = parse_file(text);
    const bool other = other_game(g.file.pid);
    const StartResult r = start_rule(g.file, g.host, env, other);
    for (const auto& v : r.vars) {
        /* the player's own LUT file gives way: the renderer still learns its name, so the menu can go back to it */
        const char* own = v.first == "PS3_LUT" && v.second.empty() ? env_get("PS3_LUT") : nullptr;
        if (own && *own) env_put("PS3_LUT_OWN", own);
        env_put(v.first, v.second);
    }
    g.failed = r.failed; g.ask_hdr = r.ask_hdr;
    for (int i = 0; i < ROW_COUNT; i++) if (row_of((RowId)i, pl()).pl & pl()) g.start[i] = running_raw((RowId)i, g.host, env);
    g.start_rate = rate_from_env(g.host, env);
    g.file.pid = own_pid();
    /* a trial's mark has to be on the disk before the game goes on; the launchers keep off while the pid is a running game */
    if (g.on_disk && (r.save || !g.file.lines.empty()) && !put_file(g.file, true)) fprintf(stderr, "[settings] could not write %s\n", g.path.c_str());
    for (const RowId id : r.applied) fprintf(stderr, "[settings] %s=%s (from the Settings menu)\n", var_of(id, pl()), g.start[id].c_str());
    for (const Failed& f : r.failed) fprintf(stderr, "[settings] the last run with %s=%s ended by itself: back to \"%s\"\n", var_of(f.id, pl()), f.tried.c_str(), f.back.c_str());
    g.on = true;
    g_ps3_host_closing_hook = ds_settings_closed;
    atexit(at_exit);
    g_state.store(-1);
}

void ds_settings_step(void)
{
    const int state = g_state.load(std::memory_order_relaxed);
    if (__builtin_expect(state == 0, 1)) return;
    g.now = ps3_qpc_us();
    if (state < 0) {
        const char* e = env_get("DES_SETTINGS_MENU");             /* Android: des.ini came after boot */
        if (e && *e == '0') { g_state.store(0); return; }
        first_step();
    }
    const U64 dt = g.now - g.last_step;
    g.last_step = g.now;
    title_check(dt);

    uint32_t serial = 0;
    int open = ps3_settings_open(&serial);
    unsigned b = 0;
    if (g_ps3_present_black || (!g_title_seen.load(std::memory_order_relaxed) && !ps3_settings_game_menus())) b |= PS3_SET_BLOCK_INTRO;
    if (g_ps3_modmenu_open && !open) b |= PS3_SET_BLOCK_MODMENU;      /* open here: the mod menu waits (dsmod_step) */
    if (ps3_host_quitting() || g_closed.load(std::memory_order_relaxed)) b |= PS3_SET_BLOCK_QUIT;
    if (b != g.blocked) { g.blocked = b; ps3_settings_block(b); open = ps3_settings_open(&serial); }

    if (g.open && (!open || serial != g.serial)) shut();
    if (open && !g.open) opened(serial);
    if (!b) title_questions();
    if (g.test_at < g.test.size()) run_test();
    renderer_answers();
    late_trials();

    if (g.open) {
        const int hp = ds_player_hp();
        if (hp >= 0 && g.hp >= 0 && hp < g.hp) { say("hit (%d -> %d): closing", g.hp, hp); close_menu(); }
        g.hp = hp;
        read_live();
        read_device();
        look_at_screen();
        ps3_set_event e;
        for (int k = 0; k < 64 && ps3_settings_open(nullptr) && ps3_settings_input_next(&e); k++) handle(e);
        if (g.ask == ASK_HDR && g.now >= g.ask_until) { answer(false); g.ask_quiet = g.now + 500000ull; }
        if (g_save_bad.exchange(false)) tell(DS_TXT_NO_SAVE, 8);
        if (ps3_settings_open(&serial) && serial == g.serial) draw_menu();
        else shut();
    }
    if (!g.open) draw_hint();
    late_send();
    save_step(false);
}

void ds_settings_title_pulse(void)
{
    if (__builtin_expect(g_state.load(std::memory_order_relaxed) == 0, 1)) return;
    g_title_us.store(ps3_qpc_us(), std::memory_order_relaxed);
    if (!g_title_seen.load(std::memory_order_relaxed)) g_title_seen.store(true);
}

void ds_settings_closed(void) { closed(true); }
}
