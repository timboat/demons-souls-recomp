// Android entry point: SDLActivity loads libmain.so and calls SDL_main on its "SDLThread". This does what
// linux/native/play.sh does before it starts the game -- the environment, the HDD1 cache wipe, the log
// files -- and then runs the boot harness's main (runtime/ppu/tests/boot_main.cpp, compiled with
// main=ds_boot_main for this build) on the EBOOT.
//
// Everything lives in the app's external files folder, /sdcard/Android/data/<package>/files (no storage
// permission needed; adb push puts the game there):
//
//   files/game/PS3_GAME/USRDIR/EBOOT.elf   the game, from your own disc (linux/native/build.sh game decrypt);
//                                          else /sdcard/DemonsSoulsRecomp/game (android/termux_build.sh)
//   files/hdd0 hdd1 gamedata no_flash      the console's drives and the saves (made here when missing)
//   files/logs/last_run_out.txt, last_run_err.txt   stdout / stderr of the run (the previous run: *_prev.txt)
//   files/logs/perf/<date>-<time>/         the performance recorder's run (DES_PERF_REC=1; perf_recorder.cpp)
//   files/launcher.ini                     the first screen's choices (LauncherActivity), KEY=VALUE lines
//                                          (DES_GPU_DRIVER=custom: the player's own graphics driver, gpu_driver.cpp)
//   files/game_bossrush, files/bossrush    boss rush's changed files and its timer font and saves
//                                          (android/push_bossrush.sh; DES_BOSS_RUSH=1)
//   files/des.ini                          optional KEY=VALUE lines that override the settings below
//                                          (lines starting with # are comments; KEY= with nothing unsets)
//
// Settings: as play.sh with DES_FPS=30, DES_MOVIES=0 (PS3_NO_SAIL: no FFmpeg on Android yet), full screen,
// DES_SKIP_INTRO=1. A thread logs the process's peak and current resident memory (VmHWM / VmRSS) every
// 10 s to the game log and to logcat (tag "DeS").
#include <android/log.h>
#include <jni.h>
#include <SDL.h>

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <ftw.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "perf_recorder.h"

int ds_boot_main(int argc, char** argv);   // boot_main.cpp's main (C++ linkage: main=ds_boot_main)
extern "C" unsigned ppu_boot_frames_presented(void);   // boot_main.cpp: frames shown at a guest flip
extern "C" void ps3_timer_slack_init(void);   // runtime/diag/timer_slack.c: once; the runner's main calls it too
extern "C" void ps3_pad_touch_set(uint32_t buttons, uint32_t sticks);   // cellPad.c: port 0's touch source
extern "C" void dsmod_touch_ui(int shown);   // ds_modmenu.cpp: the mod menu's panel goes to the middle, clear of the touch controls

// The on-screen controls (TouchControls.java) hand their state over here on every change: the PS3 button
// mask (CELL_PAD_CTRL_*) and the two sticks packed lx | ly << 8 | rx << 16 | ry << 24 (128 = centre).
extern "C" __attribute__((visibility("default"))) JNIEXPORT void JNICALL
Java_io_github_timboat_desrecomp_TouchControls_nativeTouchPad(JNIEnv*, jclass, jint buttons, jint sticks) {
    ps3_pad_touch_set((uint32_t)buttons, (uint32_t)sticks);
}
// The on-screen controls came up (no controller) or went away.
extern "C" __attribute__((visibility("default"))) JNIEXPORT void JNICALL
Java_io_github_timboat_desrecomp_TouchControls_nativeTouchShown(JNIEnv*, jclass, jboolean shown) { dsmod_touch_ui(shown); }

#define TAG "DeS"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

namespace {

int rm_entry(const char* path, const struct stat*, int, struct FTW*) { return remove(path); }

// Opens what the game made to adb too (folders rwx, files rw for everyone), so saves can be pushed in
// and pulled out: the app's own files are otherwise its uid's alone (drwxr-s---), which the shell user
// adb runs as cannot write into. Only the app and adb can reach this folder anyway.
int open_entry(const char* path, const struct stat* st, int type, struct FTW*) {
    chmod(path, type == FTW_D || type == FTW_DP ? 0777 : (st->st_mode & 0777) | 0666);
    return 0;
}
void open_up(const std::string& dir) { nftw(dir.c_str(), open_entry, 16, FTW_PHYS); }

void rm_rf(const std::string& dir) { nftw(dir.c_str(), rm_entry, 16, FTW_DEPTH | FTW_PHYS); }

void mkdirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0775);
}

bool exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }

// des.ini: KEY=VALUE per line, applied before the defaults (which never overwrite what it set).
void apply_ini(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char* s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == ';' || *s == '\n' || *s == '\r' || !*s) continue;
        s[strcspn(s, "\r\n")] = 0;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = s; char* e = eq; while (e > k && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        const char* v = eq + 1; while (*v == ' ' || *v == '\t') v++;
        setenv(k, *v ? v : "\x01", 1);   // "\x01": unset, and the default stays off (clear_unset_markers)
        LOGI("des.ini: %s=%s", k, v);
    }
    fclose(f);
}

// A default: only when des.ini did not set (or unset) the variable.
void def(const char* k, const char* v) { setenv(k, v, 0); }

// Drops the des.ini "unset" markers once the defaults are in.
void clear_unset_markers() {
    std::string drop;
    for (char** e = environ; *e; e++) {
        const char* eq = strchr(*e, '=');
        if (eq && eq[1] == '\x01' && !eq[2]) drop.append(*e, eq - *e).push_back('\n');
    }
    size_t a = 0, b;
    while ((b = drop.find('\n', a)) != std::string::npos) { unsetenv(drop.substr(a, b - a).c_str()); a = b + 1; }
}

// Peak / current resident set, from /proc/self/status.
void rss_kb(long* hwm, long* rss) {
    *hwm = *rss = -1;
    FILE* f = fopen("/proc/self/status", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "VmHWM:", 6)) *hwm = atol(line + 6);
        else if (!strncmp(line, "VmRSS:", 6)) *rss = atol(line + 6);
    }
    fclose(f);
}

void* rss_thread(void*) {
    for (;;) {
        sleep(10);
        long hwm, rss;
        rss_kb(&hwm, &rss);
        fprintf(stderr, "[mem] VmHWM %ld MB, VmRSS %ld MB\n", hwm / 1024, rss / 1024);
        LOGI("[mem] VmHWM %ld MB, VmRSS %ld MB", hwm / 1024, rss / 1024);
    }
    return nullptr;
}

#ifdef DES_PGO_GEN
// An instrumented build (android/build_so.sh DES_PGO_GEN=1): the app is never ended the clean way, so the
// profile is written to files/pgo/des.profraw every 20 s (the whole profile so far each time).
extern "C" { void __llvm_profile_set_filename(const char*); int __llvm_profile_write_file(void); }
void* pgo_thread(void*) {
    for (unsigned n = 1;; n++) {
        sleep(20);
        const int r = __llvm_profile_write_file();
        if (r || n <= 2 || n % 15 == 0) fprintf(stderr, "[android] pgo: profile written (%u)%s\n", n, r ? " -- FAILED" : "");
    }
    return nullptr;
}
#endif

// DES_PIN (des.ini; unset = nothing is pinned): "name=mask;name=mask;..." -- every 2 s, each thread whose
// name contains <name> is kept on the cores of the hex <mask> (bit n = core n). MAIN stands for the game's
// main thread (the first "Thread-3": the boot harness's guest thread has only its Java-given name).
// For finding a placement on a phone: the game's main, character and graphics threads hand a frame to
// one another and each is busy about half the time, which the scheduler spreads over the mid cores at
// a middling clock. Example for a Pixel 10 Pro XL (core 7 the prime core, 5-6 mid):
//   DES_PIN=MAIN=80;ChrInsManTh=80;ChrProxyThr=80;HighGraphic=40;Thread-2=20
void pin_threads(const char* spec) {
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    bool main_seen = false;
    static int said = 0;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const int tid = atoi(e->d_name);
        char path[64], comm[32] = "";
        snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        FILE* f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        comm[strcspn(comm, "\n")] = 0;
        const bool is_main = !main_seen && !strcmp(comm, "Thread-3");
        if (is_main) main_seen = true;
        for (const char* q = spec; q && *q;) {
            const char* eq = strchr(q, '=');
            if (!eq) break;
            const std::string name(q, eq - q);
            const unsigned long mask = strtoul(eq + 1, nullptr, 16);
            const bool hit = name == "MAIN" ? is_main : (strstr(comm, name.c_str()) != nullptr && !(is_main && name == "Thread-3"));
            if (hit && mask) {
                cpu_set_t set;
                CPU_ZERO(&set);
                for (int c = 0; c < 32; c++) if (mask & (1ul << c)) CPU_SET(c, &set);
                const int rc = sched_setaffinity(tid, sizeof set, &set);
                if (said < 24) { said++; fprintf(stderr, "[android] pin %s (tid %d) -> cores %lx%s\n", comm, tid, mask, rc ? " FAILED" : ""); }
                break;
            }
            q = strchr(eq, ';');
            if (q) q++;
        }
    }
    closedir(d);
}

void* pin_thread(void*) {
    const char* spec = getenv("DES_PIN");
    if (!spec || !*spec) return nullptr;
    for (;;) { pin_threads(spec); sleep(2); }
    return nullptr;
}

// Performance hints (ADPF, android/performance_hint.h, API 33; looked up at run time because the APK's
// minimum is 29). The game's work is spread over a dozen threads that are each busy about half of a
// frame, and for that load the phone's governor keeps the cores well below their top frequency (Pixel 10
// Pro XL: 1.2-2.6 GHz seen on cores that reach 3.05 and 3.78) while frames come late. A hint session
// over all of the process's threads says how long a frame took against how long it may take, and the
// system raises or lowers the clocks from that -- both ways, so a frame rate that is held costs no more
// than it needs. Every 100 ms: the mean frame time since the last report; every 5 s the thread list is
// read again (the game makes threads as it goes) and the session made anew when it changed.
// DES_PERF_HINT=0 (des.ini) turns it off; the target is one frame of DES_FPS.
// DES_PERF_HINT=2 (NOTES fix 448): the frame time above never falls below the target at a held frame rate, so it can only
// ask for more speed. This way reports the work: while frames come in time, the CPU time a frame takes on the busiest
// thread and a quarter on top (never more than 95 % of the target); when they come late, the frame time as before. Only the
// threads that do the work are in the session (2 % of the time or more), and it is made anew only when a busy one is missing.
struct hint_work {
    int32_t tid[512]; int64_t cpu[512]; size_t n = 0;      // every thread and its CPU time at the last list
    int32_t in[32]; int64_t last[32]; size_t n_in = 0;     // the session's
    static int64_t cpu_ns(int32_t tid) {                   // the kernel's clock id of another thread's CPU time
        struct timespec t;
        return clock_gettime((clockid_t)((~(unsigned)tid << 3) | 6u), &t) ? -1 : t.tv_sec * 1000000000ll + t.tv_nsec;
    }
    // the new list; true when `in` changed
    bool list(const int32_t* tids, size_t count, int64_t wall_ns) {
        struct { int32_t tid; int64_t d; } top[32]; size_t nt = 0; bool missing = false;
        static int64_t now[512];
        for (size_t i = 0; i < count; i++) {
            now[i] = cpu_ns(tids[i]);
            int64_t was = -1;
            for (size_t k = 0; k < n; k++) if (tid[k] == tids[i]) { was = cpu[k]; break; }
            const int64_t d = was < 0 || now[i] < 0 ? 0 : now[i] - was;
            if (d * 50 < wall_ns) continue;
            bool have = false;
            for (size_t k = 0; k < n_in; k++) have |= in[k] == tids[i];
            if (!have && d * 10 >= wall_ns) missing = true;
            size_t at = nt < 32 ? nt++ : 32;
            for (; at > 0 && top[at - 1].d < d; at--) if (at < 32) top[at] = top[at - 1];
            if (at < 32) { top[at].tid = tids[i]; top[at].d = d; }
        }
        memcpy(tid, tids, count * sizeof *tids); memcpy(cpu, now, count * sizeof *now); n = count;
        for (size_t k = 0; k < n_in; k++) if (cpu_ns(in[k]) < 0) missing = true;   // one has ended
        if (!nt || (n_in && !missing)) return false;
        for (size_t k = 0; k < nt; k++) { in[k] = top[k].tid; last[k] = cpu_ns(in[k]); }
        n_in = nt;
        return true;
    }
    int64_t busiest() {                                    // since the last call
        int64_t m = 0;
        for (size_t k = 0; k < n_in; k++) {
            const int64_t c = cpu_ns(in[k]);
            if (c >= 0 && last[k] >= 0 && c - last[k] > m) m = c - last[k];
            last[k] = c;
        }
        return m;
    }
};
void* hint_thread(void*) {
    const char* off = getenv("DES_PERF_HINT");
    if (off && *off == '0') return nullptr;
    static hint_work work_;
    hint_work* const work = off && *off == '2' ? &work_ : nullptr;
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return nullptr;
    typedef void* (*get_manager_t)();
    typedef void* (*create_t)(void*, const int32_t*, size_t, int64_t);
    typedef int (*report_t)(void*, int64_t);
    typedef void (*close_t)(void*);
    const auto get_manager = (get_manager_t)dlsym(lib, "APerformanceHint_getManager");
    const auto create = (create_t)dlsym(lib, "APerformanceHint_createSession");
    const auto report = (report_t)dlsym(lib, "APerformanceHint_reportActualWorkDuration");
    const auto close_session = (close_t)dlsym(lib, "APerformanceHint_closeSession");
    void* mgr = (get_manager && create && report && close_session) ? get_manager() : nullptr;
    if (!mgr) { fprintf(stderr, "[android] performance hints: not on this system\n"); return nullptr; }
    const char* fps = getenv("DES_FPS");
    int hz = fps ? atoi(fps) : 30;
    if (fps && !strcmp(fps, "unlimited")) hz = 120;
    if (hz < 20 || hz > 240) hz = 30;
    const int64_t target_ns = 1000000000ll / hz;
    void* session = nullptr;
    size_t n_threads = 0;
    unsigned frames0 = ppu_boot_frames_presented(), ticks = 0;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (ticks++ % 50 == 0) {
            int32_t tids[512];
            size_t n = 0;
            if (DIR* d = opendir("/proc/self/task")) {
                while (dirent* e = readdir(d))
                    if (e->d_name[0] != '.' && n < 512) {
                        // the background pipeline list (rsx_vulkan_pipes.h) is no part of a frame's work
                        char p[64], c[16] = "";
                        snprintf(p, sizeof p, "/proc/self/task/%s/comm", e->d_name);
                        if (FILE* f = fopen(p, "r")) { if (!fgets(c, sizeof c, f)) c[0] = 0; fclose(f); }
                        if (strncmp(c, "rsx_vk_list", 11)) tids[n++] = atoi(e->d_name);
                    }
                closedir(d);
            }
            if (work) {
                static struct timespec w0;
                struct timespec w;
                clock_gettime(CLOCK_MONOTONIC, &w);
                const bool fresh = work->list(tids, n, (w.tv_sec - w0.tv_sec) * 1000000000ll + (w.tv_nsec - w0.tv_nsec));
                w0 = w;
                if (fresh) { n = work->n_in; memcpy(tids, work->in, n * sizeof *tids); n_threads = 0; }
                else n = 0;
            }
            if (n && n != n_threads) {
                if (session) close_session(session);
                session = create(mgr, tids, n, target_ns);
                fprintf(stderr, "[android] performance hints: %s, %zu threads, target %.1f ms\n",
                        session ? "session" : "no session", n, target_ns / 1e6);
                n_threads = session ? n : 0;
            }
        }
        usleep(100000);
        const unsigned frames = ppu_boot_frames_presented();
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        int64_t dt = (t.tv_sec - t0.tv_sec) * 1000000000ll + (t.tv_nsec - t0.tv_nsec);
        if (work && frames != frames0) {
            const int64_t k = (int64_t)(frames - frames0);
            int64_t w = work->busiest() * 5 / 4, most = target_ns * k * 95 / 100;
            if (w > most) w = most;
            // a frame count over 100 ms jumps by one either way: late is more than a frame too long
            if (w > 0 && dt < target_ns * (k + 1)) dt = w;
        }
        if (session && frames != frames0 && dt > 0) report(session, dt / (int64_t)(frames - frames0));
        if (frames != frames0 && dt > 0) perfrec::adpf(target_ns, dt / (int64_t)(frames - frames0));
        frames0 = frames;
        t0 = t;
    }
    return nullptr;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) int SDL_main(int, char**) {
    const char* ext = SDL_AndroidGetExternalStoragePath();
    if (!ext) { LOGE("no external files folder: %s", SDL_GetError()); return 1; }
    const std::string F = ext;
    umask(0);   // what the game creates from here on is open to adb as well (open_up)
    if (chdir(F.c_str()) != 0) { LOGE("chdir %s: %s", F.c_str(), strerror(errno)); return 1; }

    // The logs first, unbuffered, so a crash loses nothing (play.sh's > last_run_*.txt).
    const std::string logs = F + "/logs";
    mkdirs(logs);
    open_up(logs);
    for (const char* n : {"out", "err"}) {
        const std::string cur = logs + "/last_run_" + n + ".txt";
        if (exists(cur)) rename(cur.c_str(), (logs + "/last_run_" + n + "_prev.txt").c_str());
    }
    if (!freopen((logs + "/last_run_out.txt").c_str(), "w", stdout)) LOGE("stdout log: %s", strerror(errno));
    if (!freopen((logs + "/last_run_err.txt").c_str(), "w", stderr)) LOGE("stderr log: %s", strerror(errno));
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    // The storage layer gives new files 0660 whatever the umask: open the logs to adb (shell) by hand.
    chmod((logs + "/last_run_out.txt").c_str(), 0666);
    chmod((logs + "/last_run_err.txt").c_str(), 0666);
    LOGI("files: %s; game log: %s/last_run_err.txt", F.c_str(), logs.c_str());

    // The launcher screen's choices (LauncherActivity writes launcher.ini), then des.ini, which wins: a
    // hand-made or test des.ini still decides everything it names.
    apply_ini(F + "/launcher.ini");
    apply_ini(F + "/des.ini");
    ps3_timer_slack_init();   // 1 ns timer slack before any thread of ours starts (DES_TIMER_SLACK=0 in des.ini turns it off)
#ifdef DES_PGO_GEN
    mkdirs((F + "/pgo").c_str());
    __llvm_profile_set_filename((F + "/pgo/des.profraw").c_str());
    fprintf(stderr, "[android] pgo: an instrumented build, recording to %s/pgo/des.profraw (slow: not for playing)\n", F.c_str());
    { pthread_t t; if (pthread_create(&t, nullptr, pgo_thread, nullptr) == 0) pthread_detach(t); }
#endif

    // The game files: the app's own folder (adb push), else the ones termux_build.sh made on the device (the
    // shell APK, with "All files access").
    std::string G = F + "/game";
    if (!exists(G + "/PS3_GAME/USRDIR/EBOOT.elf"))
        if (FILE* f = fopen("/sdcard/DemonsSoulsRecomp/game/PS3_GAME/USRDIR/EBOOT.elf", "rb")) {   // not stat: that
            fclose(f);                                                  // succeeds without the access too
            G = "/sdcard/DemonsSoulsRecomp/game";
        }
    fprintf(stderr, "[android] game files: %s\n", G.c_str());
    const std::string eboot = G + "/PS3_GAME/USRDIR/EBOOT.elf";
    if (!exists(eboot)) {
        fprintf(stderr, "no %s: adb push your game/ folder (from linux/native/build.sh) there first\n", eboot.c_str());
        LOGE("no %s", eboot.c_str());
        return 1;
    }

    // The drives (play.sh: PS3_HDD0_ROOT / PS3_HDD1_ROOT / PS3_DEV_FLASH) and the saves (PS3_GAMEDATA_ROOT;
    // the desktop builds use ./gamedata, which is the same folder here).
    def("PS3_HDD0_ROOT", (F + "/hdd0").c_str());
    def("PS3_HDD1_ROOT", (F + "/hdd1").c_str());
    def("PS3_DEV_FLASH", (F + "/no_flash").c_str());
    // The test level (docs/TEST_LEVEL.md, NOTES fix 366) saves the game in a map no normal game folder has. Its check in
    // ds_modmenu_world.cpp asks for a PS3_GAMEDATA_ROOT, which here is always set (below), to the normal saves: so the
    // folder has to come from des.ini, or the switch does nothing.
    if (getenv("DES_TEST_LEVEL") && !getenv("PS3_GAMEDATA_ROOT")) {
        fprintf(stderr, "[android] DES_TEST_LEVEL ignored: des.ini must also name a save folder of its own (PS3_GAMEDATA_ROOT)\n");
        unsetenv("DES_TEST_LEVEL");
    }
    // DES_BOSS_RUSH=1 (the launcher's "Boss rush"): the 30 files boss rush changes are served from
    // files/game_bossrush over files/game (PS3_GAME_OVERLAY, sys_fs.c; android/push_game.sh bossrush puts them
    // there), its own saves in files/bossrush/gamedata -- the normal saves are never used -- and the run
    // timer's files in files/bossrush, as play.sh does with game_bossrush/ and bossrush/.
    if (const char* br = getenv("DES_BOSS_RUSH"); br && *br == '1') {
        if (exists(F + "/game_bossrush/PS3_GAME/USRDIR/PARAM/GAMEPARAM/gameparamna.parambnd.dcx") &&
            exists(F + "/bossrush/timer_font.bin")) {
            def("PS3_GAME_OVERLAY", (F + "/game_bossrush").c_str());
            def("PS3_GAME_OVERLAY_FROM", G.c_str());
            def("DES_BOSS_RUSH_DIR", (F + "/bossrush").c_str());
            def("PS3_GAMEDATA_ROOT", (F + "/bossrush/gamedata").c_str());
            setenv("PS3_TITLE", "Demon's Souls (ps3recomp) - Boss rush", 1);
            fprintf(stderr, "[android] boss rush: files from %s/game_bossrush, saves in %s\n", F.c_str(), getenv("PS3_GAMEDATA_ROOT"));
        } else {
            fprintf(stderr, "[android] boss rush asked for, but files/game_bossrush or files/bossrush/timer_font.bin "
                            "is not there (android/push_game.sh bossrush): the normal game starts\n");
            unsetenv("DES_BOSS_RUSH");
        }
    }
    def("PS3_GAMEDATA_ROOT", (F + "/gamedata").c_str());
    // The HDD1 cache goes before every run, as in play.sh (a killed run leaves truncated files there).
    for (const char* k : {"PS3_HDD0_ROOT", "PS3_HDD1_ROOT", "PS3_DEV_FLASH", "PS3_GAMEDATA_ROOT"}) {
        const char* d = getenv(k);
        if (!d || *d == '\x01') continue;
        if (!strcmp(k, "PS3_HDD1_ROOT")) rm_rf(std::string(d) + "/cache");
        mkdirs(d);
        open_up(d);
    }

    def("PS3_TITLE", "Demon's Souls (ps3recomp)");
    def("GCM_NO_TITLE_RECYCLE", "1");
    def("PS3_NP_STRICT_OFFLINE", "1");
    def("SPU_INTERP_UNLIFTED", "1");
    def("SPURS_JC_EVENTS", "0");
    def("PAD_KEYMAP", "souls");
    def("OSK_TEXT", "Slayer");
    def("PS3_PRIO_START", "1");
    if (exists(F + "/input.toml")) def("PS3_INPUT_MAP", (F + "/input.toml").c_str());
    // The Vulkan renderer: guest programs, batched draws, a full-screen window.
    def("PS3RECOMP_VK_GUEST_PROGRAMS", "1");
    def("PS3RECOMP_VK_WINDOW", "1");
    def("VK_DRAW_BATCH", "1");
    def("PS3RECOMP_VK_FULLSCREEN", "1");
    def("RSX_VK_ASYNC_SHADERS", "1");
    def("PS3RECOMP_SPIRV_CACHE", (F + "/cache/spirv").c_str());
    // The game's own shader files: their pairs are compiled in the background at the first start (NOTES fix 436).
    def("PS3RECOMP_DISC_SHADERS", (G + "/PS3_GAME/USRDIR/SHADER").c_str());
    // The SPU command dispatcher (NOTES fixes 145, 150).
    def("DES_DISPQ_BATCH", "1");
    def("SPU_DISPQ_WAIT", "1");
    // The native and parallel parts of fixes 372 to 397 (NOTES fix 435); NAME=0 in des.ini turns one back.
    for (const char* k : {"DES_DISPQ_FAST", "DES_LOCK_TICKET", "DES_JOBS_WAKE", "DES_DRAW_NATIVE", "DES_FX_SPU", "DES_FX_NATIVE",
                          "DES_BREAK_NATIVE", "DES_PHYS_NATIVE"}) def(k, "1");
    def("DES_PHYS_THREADS", "3");
    // The cheap report lines (play.sh).
    def("AUDIO_RATE", "1");
    def("DES_STEP_STATS", "1");
    def("EVT_BACKLOG", "1");
    def("HITCH_MS", "100");
    // No movies (no FFmpeg in this build), the console's 30 fps, straight to the title screen.
    def("PS3_NO_SAIL", "1");
    def("DES_FPS", "30");
    def("DES_SKIP_INTRO", "1");
    def("DES_MODMENU_SCALE", "135");   // the mod menu (off unless DES_MODMENU=1): readable on a 6-7 inch screen
    def("PS3_VERBOSE", "0");
    clear_unset_markers();
    // DES_FPS: 30 (the console's), 60 (the 60 fps patch), unlimited, or a whole number 31-240 -- as PLAY.bat's
    // custom rate and mac/play.sh: vblanks at twice the rate, the game's clock scaled to match (at most
    // 200 %), DES_MAX_FPS above 60. For 60 and a custom rate the window also tells Android its frame rate
    // (DES_ANDROID_FRAME_RATE, rsx_vulkan_backend.c), so 40 fps gets a 120 Hz panel.
    if (const char* fps = getenv("DES_FPS")) {
        // Even frame pacing (NOTES fix 434, rsx_vulkan_pace.h): the rate each frame is held for. DES_PACE=0 = as before.
        { const int n = atoi(fps); char v[16];
          if (strcmp(fps, "unlimited") != 0 && n <= 120) { snprintf(v, sizeof v, "%d", n >= 31 ? n : 30); def("DES_PACE_FPS", v); } }
        if (!strcmp(fps, "60")) {
            def("DES_60FPS", "1"); def("PS3_VBLANK_HZ", "120"); def("PS3_CLOCK_SCALE", "200");
            def("DES_ANDROID_FRAME_RATE", "60");
        } else if (!strcmp(fps, "unlimited")) {
            def("DES_60FPS", "1"); def("PS3_VBLANK_HZ", "480"); def("PS3_CLOCK_SCALE", "200"); def("DES_MAX_FPS", "240");
        } else if (strcmp(fps, "30") != 0) {
            const int n = atoi(fps);
            if (n >= 31 && n <= 240) {
                char v[16];
                def("DES_60FPS", "1");
                snprintf(v, sizeof v, "%d", n * 2); def("PS3_VBLANK_HZ", v);
                const int cs = (n * 100 + 15) / 30;
                snprintf(v, sizeof v, "%d", cs > 200 ? 200 : cs); def("PS3_CLOCK_SCALE", v);
                if (n > 60) { snprintf(v, sizeof v, "%d", n); def("DES_MAX_FPS", v); }
                snprintf(v, sizeof v, "%d", n); def("DES_ANDROID_FRAME_RATE", v);
            } else {
                fprintf(stderr, "[android] DES_FPS=%s: use 30, 60, unlimited or a whole number 31-240; 30 it is\n", fps);
            }
        }
        // At 30 (NOTES fix 433). The game leaves the 3D scene out of the frame after one that took more than 36.3 ms; here that
        // frame takes its whole slot all the same, so nothing is won and a picture is lost: DES_FRAME_SKIP=0. The step is a
        // fixed 1/30 s with and without it. And a frame that is late gets its vblank when it is done, not at the next point
        // of the 60 Hz grid, up to 16.7 ms later (fix 384): it is 34 ms long then and not 50. DES_FRAME_SKIP=-1,
        // GCM_DRAIN_TICKS=0 and DES_LATE_FRAME=0 in des.ini turn the three back.
        if (!getenv("DES_60FPS")) {
            def("DES_FRAME_SKIP", "0"); def("GCM_DRAIN_TICKS", "1"); def("DES_LATE_FRAME", "1");
        }
        // The panel rate asked for beside the activity's display mode (rsx_vulkan_backend.c, vk_android_frame_rate).
        if (const char* hz = getenv("DES_DISPLAY_HZ"); !hz || atof(hz) > 0) def("DES_PACE_PANEL", hz ? hz : "120");
    }
    if (getenv("PS3RECOMP_SPIRV_CACHE")) mkdirs(getenv("PS3RECOMP_SPIRV_CACHE"));
    // Landscape only. The backend's window is resizable, and SDL then asks Android for any orientation
    // (SCREEN_ORIENTATION_FULL_USER), which overrides the manifest's sensorLandscape: the Pixel showed the
    // title screen in portrait.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");

    fprintf(stderr, "[android] files %s, DES_FPS=%s\n", F.c_str(), getenv("DES_FPS") ? getenv("DES_FPS") : "30");
    pthread_t th;
    if (pthread_create(&th, nullptr, rss_thread, nullptr) == 0) pthread_detach(th);
    if (pthread_create(&th, nullptr, hint_thread, nullptr) == 0) pthread_detach(th);
    if (pthread_create(&th, nullptr, pin_thread, nullptr) == 0) pthread_detach(th);

    // DES_PERF_REC=1 (the first screen's "Performance recording"): files/logs/perf/<run>/, perf_recorder.cpp.
    if (const char* pr = getenv("DES_PERF_REC"); pr && *pr == '1') {
        const char* fps = getenv("DES_FPS");
        int hz = fps ? atoi(fps) : 30;
        if (fps && !strcmp(fps, "unlimited")) hz = 120;
        if (!perfrec::start(F, hz)) fprintf(stderr, "[android] performance recorder: could not make its folder under %s/logs/perf\n", F.c_str());
    }

    char arg0[] = "DemonsSoulsRecomp";
    std::string a1 = eboot;
    char* argv[] = {arg0, a1.data(), nullptr};
    const int rc = ds_boot_main(2, argv);

    perfrec::stop("game ended", 500);
    long hwm, rss;
    rss_kb(&hwm, &rss);
    fprintf(stderr, "[mem] at exit: VmHWM %ld MB, VmRSS %ld MB\n", hwm / 1024, rss / 1024);
    LOGI("game exited with %d (VmHWM %ld MB)", rc, hwm / 1024);
    return rc;
}
