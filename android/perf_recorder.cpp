// The performance recorder (docs/ANDROID.md "Recording a performance run", NOTES fix 364).
//
// With DES_PERF_REC=1 (the first screen's "Performance recording") every run writes
// files/logs/perf/<date>-<time>/ :
//
//   info.txt        the run: app, device, Android, display, the settings, how the clusters were found
//   frames.csv      one line per presented frame: time, frame number, frame time, draws, the waits and compiles
//                   counted in that frame, the presenting thread's CPU time, game steps, area / block / position
//   events.csv      the game's own perf notes (step lines, position, slow file reads), hitches and marks
//   system.jsonl    every second: per-thread CPU and run-queue wait, the core each ran on, clocks, GPU and
//                   temperatures where the system lets an app read them, memory, thermal status, the
//                   performance hint's target and measured time
//   hitches.jsonl   a frame over 1.5x the target time: what every busy thread did in that window (CPU time,
//                   waiting for a core, state, cores, clusters), from a 20 Hz ring of thread samples
//   marks.jsonl     the player's marks (L3 + R3 held, the MARK touch button, `touch files/perf_mark`): the same
//                   for the 2 s before it, with where the player was
//
// Nothing here blocks the game: the hooks the game's threads call (on_present, on_note, on_add, registered through
// ps3emu/perf_hooks.h; nothing is registered, and no thread made, while the recorder is off)
// take a clock reading and an atomic slot in a bounded ring and return; a writer thread formats and writes the
// rings, a sampler thread reads /proc and /sys. Both run on the little cores at a lower priority. A full ring
// drops the entry and counts it (info "dropped" at the end of system.jsonl lines).
//
// A recording ends when the player stops it (the mark held for 3 seconds), after DES_PERF_REC_MINUTES minutes (60),
// or when the app is closed. The files are complete to the last second at any moment, and at once when the app goes
// to the background; while it is there nothing is sampled, and the first frame after it is flagged "B" with no
// frame time of its own.
#include "perf_recorder.h"
#include "ps3emu/perf_hooks.h"

#include <android/log.h>
#include <jni.h>

#include <atomic>
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <pthread.h>
#include <fcntl.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#define TAG "DeS"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

extern "C" unsigned ppu_boot_frames_presented(void);

namespace {

typedef uint64_t u64;
typedef uint32_t u32;

u64 mono_ns() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000000ull + (u64)t.tv_nsec; }
u64 thread_cpu_us() { struct timespec t; if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return 0; return (u64)t.tv_sec * 1000000ull + (u64)t.tv_nsec / 1000u; }

// ---- a bounded ring: many producers (a CAS claims a slot, never waits), one consumer ----
template <class T, unsigned N>
struct Ring {
    struct Slot { std::atomic<u64> seq; T v; };
    Slot s[N];
    std::atomic<u64> head{0}, tail_pub{0}, dropped{0};
    u64 tail = 0;   // consumer only
    T* claim(u64* h_out) {
        u64 h = head.load(std::memory_order_relaxed);
        for (;;) {
            const u64 t = tail_pub.load(std::memory_order_acquire);
            if (h < t) { h = head.load(std::memory_order_relaxed); continue; }   // h is old: others claimed and the reader passed it
            if (h - t >= N) { dropped.fetch_add(1, std::memory_order_relaxed); return nullptr; }
            if (head.compare_exchange_weak(h, h + 1, std::memory_order_relaxed)) break;
        }
        *h_out = h;
        return &s[h % N].v;
    }
    void publish(u64 h) { s[h % N].seq.store(h + 1, std::memory_order_release); }
    bool pop(T* out) {
        Slot& sl = s[tail % N];
        if (sl.seq.load(std::memory_order_acquire) != tail + 1) return false;
        *out = sl.v;
        tail++;
        tail_pub.store(tail, std::memory_order_release);
        return true;
    }
};

enum { NC = PS3_PERF_COUNTERS };   // the counters on_add takes (PS3_PERF_*), cumulative

struct FrameRec {
    u64 t_ns;
    u32 frame, draws;
    u64 cpu_us;       // CPU time the presenting thread used (cumulative)
    u32 steps, tid, vbl, flipreq;
    u32 back;         // the first frame after the app came back from the background
    u64 ctr_ns[NC];
    u32 ctr_n[NC];
};
struct NoteRec { u64 t_ns; char text[216]; };
struct HitchReq { u64 t_ns; double dt_ms; u32 frame; };
struct MarkReq { u64 t_ns; char src[12]; };

Ring<FrameRec, 8192> g_frames;
Ring<NoteRec, 1024> g_notes;
Ring<HitchReq, 64> g_hitch_q;
Ring<MarkReq, 16> g_mark_q;

std::atomic<int> g_on{0};
std::atomic<int> g_state{0};      // for the Java side: 0 not started (or starting), 1 recording, 2 stopped, 3 could not record
std::atomic<int> g_threads{0};    // the writer and the sampler while they run
std::atomic<int> g_away{0};       // the app is in the background
std::atomic<u32> g_back{0};       // set when it comes back, taken by the next frame
u64 g_max_ns = 60ull * 60ull * 1000000000ull;
std::atomic<u64> g_ctr_ns[NC], g_ctr_n[NC];
std::atomic<u32> g_steps{0}, g_vbl{0}, g_flipreq{0};
std::atomic<double> g_target_ms{33.3};
std::atomic<int64_t> g_adpf_target{0}, g_adpf_actual{0};
// The Java side's readings (DeSActivity.nativePerfEnv)
std::atomic<int> g_th_status{-1}, g_batt_c10{-1000}, g_batt_pct{-1}, g_plugged{-1}, g_lowmem{-1};
std::atomic<float> g_th_head{-1.0f};
std::atomic<int> g_avail_mb{-1};
// Where the player was, from the game's "pos" notes (written by the writer, read by the sampler)
std::atomic<int> g_area{-1}, g_block{-1};
std::atomic<float> g_px{0}, g_py{0}, g_pz{0};
std::atomic<u64> g_pos_ns{0};

std::string g_dir;           // the run folder
std::string g_started;       // its start, local time
u64 g_t0_ns;                 // recorder start (all "t" columns are ms since this)
int g_ncpu = 8;
std::vector<int> g_cluster;  // cpu -> cluster index, 0 = smallest
int g_nclusters = 1;

// A counter that went back is another thread with a dead one's number: nothing is known about it, not 2^64 ns.
double ms_between(u64 before, u64 now) { return now >= before ? (double)(now - before) / 1e6 : 0.0; }
double ms_since(u64 t) { return t >= g_t0_ns ? (double)(t - g_t0_ns) / 1e6 : -(double)(g_t0_ns - t) / 1e6; }

// ---- small file helpers (no stdio on the sampler's hot path) ----
int read_file(const char* path, char* buf, size_t cap) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return (int)n;
}
long read_long(const char* path, long def = -1) {
    char b[64];
    if (read_file(path, b, sizeof b) <= 0) return def;
    return strtol(b, nullptr, 10);
}
bool readable(const char* path) { char b[8]; return read_file(path, b, sizeof b) > 0; }

void pin_little() {
    cpu_set_t set;
    CPU_ZERO(&set);
    bool any = false;
    for (int c = 0; c < g_ncpu && c < (int)g_cluster.size(); c++)
        if (g_cluster[c] == 0) { CPU_SET(c, &set); any = true; }
    if (any) sched_setaffinity(0, sizeof set, &set);
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
}

void set_name(const char* n) { pthread_setname_np(pthread_self(), n); }

// ---- the cluster map: by cpu_capacity, else the highest frequency, else the usual 3+4+1 of an 8-core phone ----
void find_clusters(std::string* how) {
    g_ncpu = (int)sysconf(_SC_NPROCESSORS_CONF);
    if (g_ncpu < 1 || g_ncpu > 32) g_ncpu = 8;
    std::vector<long> key(g_ncpu, -1);
    int have = 0;
    for (int c = 0; c < g_ncpu; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpu_capacity", c);
        key[c] = read_long(p);
        if (key[c] >= 0) have++;
    }
    *how = "cpu_capacity";
    if (have < g_ncpu) {
        have = 0;
        for (int c = 0; c < g_ncpu; c++) {
            char p[96];
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
            key[c] = read_long(p);
            if (key[c] < 0) { snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_max_freq", c); key[c] = read_long(p); }
            if (key[c] >= 0) have++;
        }
        *how = "max frequency";
    }
    g_cluster.assign(g_ncpu, 0);
    if (have < g_ncpu) {
        *how = "guessed (nothing readable): the first 3 cores small, the last core prime";
        for (int c = 0; c < g_ncpu; c++) g_cluster[c] = c < 3 ? 0 : c == g_ncpu - 1 ? 2 : 1;
        g_nclusters = g_ncpu >= 8 ? 3 : 2;
        return;
    }
    std::vector<long> u(key);
    std::sort(u.begin(), u.end());
    u.erase(std::unique(u.begin(), u.end()), u.end());
    for (int c = 0; c < g_ncpu; c++) g_cluster[c] = (int)(std::find(u.begin(), u.end(), key[c]) - u.begin());
    g_nclusters = (int)u.size();
}

// ---- one thread's reading ----
struct TS {
    int tid = 0;
    char name[16] = "";
    u64 run_ns = 0, wait_ns = 0;   // /proc/<pid>/task/<tid>/schedstat: time on a core, time waiting for one
    char state = '?';
    int core = -1;
};

// /proc/<pid>/task/<tid>/{schedstat,stat}: files stay open for the threads the fine ticks follow (pread at 0
// reads them again), so a fine tick is one syscall per file and not three.
struct FdSet { int sched = -1, stat = -1; };
std::map<int, FdSet> g_fds;

int rd_task(int tid, const char* file, int* cached, char* b, size_t cap) {
    int fd = cached ? *cached : -1;
    const bool own = fd < 0;
    if (own) {
        char p[64];
        snprintf(p, sizeof p, "/proc/self/task/%d/%s", tid, file);
        fd = open(p, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        if (cached) *cached = fd;   // kept for the next read
    }
    const ssize_t n = pread(fd, b, cap - 1, 0);
    if (n <= 0) {
        if (cached) { close(fd); *cached = -1; } else if (own) close(fd);
        return -1;
    }
    if (own && !cached) close(fd);
    b[n] = 0;
    return (int)n;
}

bool read_sched(int tid, TS* t, FdSet* fds) {
    char b[128];
    t->tid = tid;
    if (rd_task(tid, "schedstat", fds ? &fds->sched : nullptr, b, sizeof b) <= 0) return false;
    unsigned long long a = 0, w = 0;
    sscanf(b, "%llu %llu", &a, &w);
    t->run_ns = a; t->wait_ns = w;
    return true;
}

bool read_stat(int tid, TS* t, FdSet* fds) {
    char b[1024];
    if (rd_task(tid, "stat", fds ? &fds->stat : nullptr, b, sizeof b) <= 0) return false;
    const char* rp = strrchr(b, ')');
    if (!rp) return false;
    // fields after ")": state is field 3, processor field 39
    const char* q = rp + 1;
    while (*q == ' ') q++;
    t->state = *q;
    int field = 3;
    while (*q && field < 39) { if (*q == ' ') field++; q++; }
    t->core = field == 39 ? atoi(q) : -1;
    return true;
}

void read_comm(int tid, char* out16) {
    char c[32];
    out16[0] = 0;
    if (rd_task(tid, "comm", nullptr, c, sizeof c) > 0) { c[strcspn(c, "\n")] = 0; strncpy(out16, c, 15); out16[15] = 0; }
}

// ---- the sampler's state ----
struct Fine {
    u64 t_ns = 0;
    int n = 0;
    TS th[28];
    int khz[16];   // per cpu, -1 not readable
};
const int kRing = 44;   // 2.2 s at 20 Hz
Fine g_ring[kRing];
int g_ring_n = 0;       // entries written so far

struct Acc { u64 cl_ns[6] = {0, 0, 0, 0, 0, 0}; u32 cores = 0; };   // per tid since the last coarse tick

std::vector<int> g_tracked;                 // tids the fine ticks read
std::map<int, std::string> g_names;
std::map<int, Acc> g_acc;
std::map<int, TS> g_coarse_prev;
u64 g_coarse_prev_t = 0;
std::vector<std::string> g_zone_path, g_zone_type;   // thermal zones an app can read
std::vector<std::string> g_gpu_files;
std::vector<int> g_freq_ok;                 // cpus whose scaling_cur_freq can be read
int g_last_th_status = -2;

std::string json_esc(const char* s) {
    std::string o;
    for (; *s; s++) { if (*s == '"' || *s == '\\') { o += '\\'; o += *s; } else if ((unsigned char)*s >= 32) o += *s; }
    return o;
}
void appf(std::string& s, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void appf(std::string& s, const char* fmt, ...) {
    char b[1024];
    va_list ap; va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) s.append(b, (size_t)std::min<int>(n, (int)sizeof b - 1));
}

std::vector<int> g_freq_fd(16, -1);   // scaling_cur_freq of each readable cpu, kept open

void take_fine(Fine* f) {
    f->t_ns = mono_ns();
    f->n = 0;
    for (int tid : g_tracked) {
        if (f->n >= 28) break;
        TS t;
        FdSet& fds = g_fds[tid];
        if (read_sched(tid, &t, &fds) && read_stat(tid, &t, &fds)) { strncpy(t.name, g_names[tid].c_str(), 15); f->th[f->n++] = t; }
    }
    for (int c = 0; c < 16; c++) f->khz[c] = -1;
    for (int c : g_freq_ok) {
        char b[32];
        if (g_freq_fd[c] < 0) {
            char p[96];
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c);
            g_freq_fd[c] = open(p, O_RDONLY | O_CLOEXEC);
        }
        if (g_freq_fd[c] >= 0) {
            const ssize_t n = pread(g_freq_fd[c], b, sizeof b - 1, 0);
            if (n > 0) { b[n] = 0; f->khz[c] = atoi(b); }
        }
    }
}

int cluster_of(int core) { return core >= 0 && core < (int)g_cluster.size() ? std::min(g_cluster[core], 5) : 0; }

// Attribute the run time since the previous fine entry to the cluster the thread was found on.
void account_fine(const Fine& prev, const Fine& cur) {
    for (int i = 0; i < cur.n; i++) {
        const TS& c = cur.th[i];
        for (int j = 0; j < prev.n; j++)
            if (prev.th[j].tid == c.tid) {
                const u64 d = c.run_ns >= prev.th[j].run_ns ? c.run_ns - prev.th[j].run_ns : 0;
                Acc& a = g_acc[c.tid];
                a.cl_ns[cluster_of(c.core)] += d;
                if (c.core >= 0 && c.core < 32) a.cores |= 1u << c.core;
                break;
            }
    }
}

bool is_key_thread(const std::string& n) {
    static const char* const k[] = { "rsx", "HighGraphic", "spu", "synth", "ChrIns", "ChrProxy", "Havok", "Render", "Thread-3", "SDLThread", "RenderThread", "hlsl", "shader", "pso" };
    for (const char* s : k) if (strstr(n.c_str(), s)) return true;
    return false;
}

std::string window_json(const Fine& a, const Fine& b, int top, double* dt_ms_out) {
    // Per-thread change between two ring entries, busiest first.
    struct Row { const TS* tb; double run, wait; int cores_mask; };
    std::vector<Row> rows;
    const double dt = (double)(b.t_ns - a.t_ns) / 1e6;
    if (dt_ms_out) *dt_ms_out = dt;
    for (int i = 0; i < b.n; i++) {
        const TS& tb = b.th[i];
        const TS* ta = nullptr;
        for (int j = 0; j < a.n; j++) if (a.th[j].tid == tb.tid) { ta = &a.th[j]; break; }
        if (!ta) continue;
        rows.push_back({ &tb, ms_between(ta->run_ns, tb.run_ns), ms_between(ta->wait_ns, tb.wait_ns), 0 });
    }
    std::sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) { return x.run > y.run; });
    std::string s = "[";
    int n = 0;
    for (const Row& r : rows) {
        if (n >= top) break;
        if (n) s += ',';
        appf(s, "{\"tid\":%d,\"name\":\"%s\",\"run_ms\":%.2f,\"wait_ms\":%.2f,\"state\":\"%c\",\"core\":%d}",
             r.tb->tid, json_esc(r.tb->name).c_str(), r.run, r.wait, r.tb->state, r.tb->core);
        n++;
    }
    s += ']';
    return s;
}

// Run time per cluster over a ring window: sums each tracked thread's run time per cluster of the core it was
// found on at each step.
std::string window_clusters(int i0, int i1) {
    double ms[6] = {0, 0, 0, 0, 0, 0};
    for (int i = i0 + 1; i <= i1; i++) {
        const Fine& p = g_ring[(i - 1) % kRing];
        const Fine& c = g_ring[i % kRing];
        for (int x = 0; x < c.n; x++)
            for (int y = 0; y < p.n; y++)
                if (p.th[y].tid == c.th[x].tid) {
                    const u64 d = c.th[x].run_ns >= p.th[y].run_ns ? c.th[x].run_ns - p.th[y].run_ns : 0;
                    ms[cluster_of(c.th[x].core)] += (double)d / 1e6;
                    break;
                }
    }
    std::string s = "[";
    for (int k = 0; k < g_nclusters && k < 6; k++) appf(s, "%s%.1f", k ? "," : "", ms[k]);
    return s + "]";
}

std::string freq_json(const Fine& f) {
    std::string s = "{";
    bool first = true;
    for (int c : g_freq_ok) { appf(s, "%s\"%d\":%d", first ? "" : ",", c, f.khz[c]); first = false; }
    return s + "}";
}

std::string read_env_json(u64 now) {
    std::string s;
    appf(s, "{\"thermal_status\":%d,\"headroom\":%.2f,\"batt_c\":%.1f,\"batt_pct\":%d,\"plugged\":%d,\"lowmem\":%d,\"avail_mb_java\":%d,\"zones\":{",
         g_th_status.load(), (double)g_th_head.load(), g_batt_c10.load() / 10.0, g_batt_pct.load(), g_plugged.load(), g_lowmem.load(), g_avail_mb.load());
    bool first = true;
    for (size_t i = 0; i < g_zone_path.size(); i++) {
        const long v = read_long(g_zone_path[i].c_str());
        if (v < -100000) continue;
        appf(s, "%s\"%s\":%.1f", first ? "" : ",", json_esc(g_zone_type[i].c_str()).c_str(), v > 1000 ? v / 1000.0 : (double)v);
        first = false;
    }
    (void)now;
    return s + "}}";
}

std::string gpu_json() {
    std::string s = "{";
    bool first = true;
    for (const std::string& f : g_gpu_files) {
        char b[128];
        if (read_file(f.c_str(), b, sizeof b) <= 0) continue;
        b[strcspn(b, "\n")] = 0;
        const char* name = strrchr(f.c_str(), '/');
        appf(s, "%s\"%s\":\"%s\"", first ? "" : ",", json_esc(name ? name + 1 : f.c_str()).c_str(), json_esc(b).c_str());
        first = false;
    }
    return s + "}";
}

void mem_values(long* rss, long* hwm, long* avail, long* psi_some) {
    *rss = *hwm = *avail = *psi_some = -1;
    char b[4096];
    if (read_file("/proc/self/status", b, sizeof b) > 0) {
        const char* p = strstr(b, "VmHWM:"); if (p) *hwm = atol(p + 6) / 1024;
        p = strstr(b, "VmRSS:"); if (p) *rss = atol(p + 6) / 1024;
    }
    if (read_file("/proc/meminfo", b, sizeof b) > 0) {
        const char* p = strstr(b, "MemAvailable:"); if (p) *avail = atol(p + 13) / 1024;
    }
    char c[256];
    if (read_file("/proc/pressure/memory", c, sizeof c) > 0) {   // "some avg10=0.00 ..."
        const char* p = strstr(c, "avg10=");
        if (p) *psi_some = (long)(atof(p + 6) * 100);
    }
}

void write_line(FILE* f, const std::string& s) { fwrite(s.data(), 1, s.size(), f); fputc('\n', f); }

// A file that cannot be opened (a full disk): the recording ends and the player is told, instead of a run with holes.
void give_up(const char* what) {
    int was = 1;
    if (!g_state.compare_exchange_strong(was, 3)) return;
    ps3_perf_hooks_set(nullptr);
    g_on.store(0);
    fprintf(stderr, "[android] performance recorder: cannot write %s; the recording ends\n", what);
}
struct Running { ~Running() { g_threads.fetch_sub(1); } };

void* sampler_main(void*) {
    Running running;
    set_name("perf-sampler");
    pin_little();
    FILE* sys = fopen((g_dir + "/system.jsonl").c_str(), "w");
    FILE* hit = fopen((g_dir + "/hitches.jsonl").c_str(), "w");
    FILE* mk = fopen((g_dir + "/marks.jsonl").c_str(), "w");
    for (const char* n : {"system.jsonl", "hitches.jsonl", "marks.jsonl"}) chmod((g_dir + "/" + n).c_str(), 0666);
    if (!sys || !hit || !mk) { give_up("system.jsonl, hitches.jsonl or marks.jsonl"); for (FILE* f : {sys, hit, mk}) if (f) fclose(f); return nullptr; }
    const std::string trig = g_dir + "/../../../perf_mark";   // files/perf_mark
    u64 next = mono_ns();
    int mark_no = 0, hit_n = 0;
    u64 last_hit_ns = 0;
    for (unsigned tick = 0; g_on.load(); tick++) {
        if (g_away.load(std::memory_order_relaxed)) {   // in the background: nothing to see, and no reason to wake
            usleep(250000);
            next = mono_ns();
            g_coarse_prev_t = 0;                        // the next second starts a new measurement
            g_ring_n = 0;                               // no hitch or mark window reaches back over the gap
            tick = 19;                                  // ... at once
            continue;
        }
        if (mono_ns() - g_t0_ns > g_max_ns) { perfrec::stop("time limit"); break; }
        next += 50ull * 1000000ull;
        struct timespec ts = { (time_t)(next / 1000000000ull), (long)(next % 1000000000ull) };
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
        if (mono_ns() > next + 400ull * 1000000ull) next = mono_ns();   // slept through a suspend: no catching up

        const bool coarse = tick % 20 == 0;   // every second
        if (coarse) {
            // schedstat of every thread (cheap), then stat and the name only for the ones that matter
            struct R { TS t; double cpu, wait; };
            std::vector<R> rs;
            if (DIR* d = opendir("/proc/self/task")) {
                while (dirent* e = readdir(d)) {
                    if (e->d_name[0] == '.') continue;
                    TS t;
                    const int tid = atoi(e->d_name);
                    auto fi = g_fds.find(tid);
                    if (!read_sched(tid, &t, fi == g_fds.end() ? nullptr : &fi->second)) continue;
                    auto nm = g_names.find(tid);
                    if (nm == g_names.end()) { read_comm(tid, t.name); g_names[tid] = t.name; }
                    else { strncpy(t.name, nm->second.c_str(), 15); t.name[15] = 0; }
                    auto it = g_coarse_prev.find(tid);
                    R r = { t, 0.0, 0.0 };
                    if (it != g_coarse_prev.end() && g_coarse_prev_t) {
                        r.cpu = ms_between(it->second.run_ns, t.run_ns);
                        r.wait = ms_between(it->second.wait_ns, t.wait_ns);
                    }
                    rs.push_back(r);
                }
                closedir(d);
            }
            {   // names of threads that ended go: a new one may get the number
                std::map<int, std::string> live;
                for (const R& r : rs) live[r.t.tid] = r.t.name;
                g_names.swap(live);
            }
            const u64 now = mono_ns();
            const double dt = g_coarse_prev_t ? (double)(now - g_coarse_prev_t) / 1e6 : 0.0;
            std::sort(rs.begin(), rs.end(), [](const R& a, const R& b) { return a.cpu > b.cpu; });
            std::string s;
            appf(s, "{\"t\":%.1f,\"dt\":%.1f,\"threads\":[", ms_since(now), dt);
            std::vector<int> tracked;
            int shown = 0;
            double tot_cpu = 0;
            for (const R& r : rs) tot_cpu += r.cpu;
            for (R& r : rs) {
                const bool keep = tracked.size() < 16 && dt > 0 && (r.cpu >= 0.01 * dt || is_key_thread(r.t.name));
                if (keep) tracked.push_back(r.t.tid);
                if (dt > 0 && shown < 18 && (r.cpu >= 0.005 * dt || r.wait >= 0.02 * dt)) {
                    FdSet& fds = g_fds[r.t.tid];
                    read_stat(r.t.tid, &r.t, &fds);
                    const Acc& a = g_acc[r.t.tid];
                    if (shown) s += ',';
                    appf(s, "{\"tid\":%d,\"name\":\"%s\",\"cpu_ms\":%.1f,\"wait_ms\":%.1f,\"state\":\"%c\",\"core\":%d,\"cores\":%u,\"cl_ms\":[",
                         r.t.tid, json_esc(r.t.name).c_str(), r.cpu, r.wait, r.t.state, r.t.core, a.cores);
                    for (int k = 0; k < g_nclusters && k < 6; k++) appf(s, "%s%.1f", k ? "," : "", (double)a.cl_ns[k] / 1e6);
                    s += "]}";
                    shown++;
                }
            }
            s += "]";
            // the followed set: close the files of threads no longer followed, open the new ones' on first use
            for (auto it = g_fds.begin(); it != g_fds.end();) {
                if (std::find(tracked.begin(), tracked.end(), it->first) == tracked.end()) {
                    if (it->second.sched >= 0) close(it->second.sched);
                    if (it->second.stat >= 0) close(it->second.stat);
                    it = g_fds.erase(it);
                } else ++it;
            }
            g_tracked = tracked;
            g_acc.clear();
            g_coarse_prev.clear();
            for (const R& r : rs) g_coarse_prev[r.t.tid] = r.t;
            g_coarse_prev_t = now;
            // process CPU in cores, frequencies and caps, memory
            long rss, hwm, avail, psi;
            mem_values(&rss, &hwm, &avail, &psi);
            appf(s, ",\"cpu_cores\":%.2f", dt > 0 ? tot_cpu / dt : 0.0);
            s += ",\"freq_khz\":" + freq_json(g_ring_n ? g_ring[(g_ring_n - 1) % kRing] : g_ring[0]);
            s += ",\"freq_max_khz\":{";
            bool first = true;
            for (int c : g_freq_ok) {
                char p[96];
                snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_max_freq", c);
                appf(s, "%s\"%d\":%ld", first ? "" : ",", c, read_long(p));
                first = false;
            }
            s += "}";
            s += ",\"gpu\":" + gpu_json();
            appf(s, ",\"mem\":{\"rss_mb\":%ld,\"hwm_mb\":%ld,\"avail_mb\":%ld,\"psi_some10_x100\":%ld}", rss, hwm, avail, psi);
            s += ",\"env\":" + read_env_json(now);
            appf(s, ",\"adpf\":{\"target_ms\":%.2f,\"actual_ms\":%.2f}", g_adpf_target.load() / 1e6, g_adpf_actual.load() / 1e6);
            appf(s, ",\"dropped\":{\"frames\":%llu,\"notes\":%llu}", (unsigned long long)g_frames.dropped.load(), (unsigned long long)g_notes.dropped.load());
            s += "}";
            if (dt > 0) { write_line(sys, s); fflush(sys); }
            // file trigger for a mark: `adb shell touch files/perf_mark` (tests; the app deletes it)
            { struct stat tst;
              static long last_m = -1;
              if (stat(trig.c_str(), &tst) == 0) {
                  if ((long)tst.st_mtime != last_m || last_m < 0) { last_m = (long)tst.st_mtime; perfrec::mark("adb"); }
                  unlink(trig.c_str());   // may fail if adb made it in a folder the app cannot change: the time then tells it is the same file
              } }
            const int ths = g_th_status.load();
            if (ths != g_last_th_status) {
                g_last_th_status = ths;
                char note[96]; snprintf(note, sizeof note, "thermal_status %d headroom %.2f", ths, (double)g_th_head.load());
                u64 h; if (NoteRec* n = g_notes.claim(&h)) { n->t_ns = now; snprintf(n->text, sizeof n->text, "%s", note); g_notes.publish(h); }
            }
        }

        // the fine ring
        Fine& slot = g_ring[g_ring_n % kRing];
        take_fine(&slot);
        if (g_ring_n > 0) account_fine(g_ring[(g_ring_n - 1) % kRing], slot);
        g_ring_n++;

        // hitches: the worst one waiting, at most one record every 0.25 s
        HitchReq h, worst = {0, 0, 0};
        int nh = 0;
        while (g_hitch_q.pop(&h)) { nh++; if (h.dt_ms > worst.dt_ms) worst = h; }
        if (nh && hit_n < 800 && worst.t_ns - last_hit_ns > 250ull * 1000000ull && g_ring_n >= 2) {
            last_hit_ns = worst.t_ns;
            hit_n++;
            const u64 t_start = worst.t_ns - (u64)(worst.dt_ms * 1e6);
            int i1 = g_ring_n - 1, i0 = std::max(0, g_ring_n - kRing);
            int ia = i0;
            for (int i = i1; i >= i0; i--) if (g_ring[i % kRing].t_ns <= t_start) { ia = i; break; }
            double win = 0;
            std::string s;
            appf(s, "{\"t\":%.1f,\"frame\":%u,\"dt_ms\":%.1f,\"target_ms\":%.1f,\"queued\":%d,\"area\":%d,\"block\":%d,\"pos\":[%.2f,%.2f,%.2f],",
                 ms_since(worst.t_ns), worst.frame, worst.dt_ms, g_target_ms.load(), nh, g_area.load(), g_block.load(),
                 (double)g_px.load(), (double)g_py.load(), (double)g_pz.load());
            s += "\"threads\":" + window_json(g_ring[ia % kRing], g_ring[i1 % kRing], 12, &win);
            appf(s, ",\"window_ms\":%.1f,\"cluster_run_ms\":", win);
            s += window_clusters(ia, i1);
            s += ",\"freq_khz\":" + freq_json(g_ring[i1 % kRing]);
            appf(s, ",\"thermal_status\":%d,\"adpf_actual_ms\":%.2f}", g_th_status.load(), g_adpf_actual.load() / 1e6);
            write_line(hit, s);
            fflush(hit);
        }
        // marks: the 2 s before, thread by thread
        MarkReq m;
        while (g_mark_q.pop(&m)) {
            mark_no++;
            int i1 = g_ring_n - 1, i0 = std::max(0, g_ring_n - kRing);
            std::string s;
            appf(s, "{\"t\":%.1f,\"n\":%d,\"src\":\"%s\",\"frame\":%u,\"area\":%d,\"block\":%d,\"pos\":[%.2f,%.2f,%.2f],",
                 ms_since(m.t_ns), mark_no, m.src, ppu_boot_frames_presented(), g_area.load(), g_block.load(),
                 (double)g_px.load(), (double)g_py.load(), (double)g_pz.load());
            double win = 0;
            s += "\"threads\":" + window_json(g_ring[i0 % kRing], g_ring[i1 % kRing], 14, &win);
            appf(s, ",\"window_ms\":%.1f,\"cluster_run_ms\":", win);
            s += window_clusters(i0, i1);
            s += ",\"freq_khz\":" + freq_json(g_ring[i1 % kRing]);
            appf(s, ",\"thermal_status\":%d}", g_th_status.load());
            write_line(mk, s);
            fflush(mk);
            u64 hh; if (NoteRec* n = g_notes.claim(&hh)) { n->t_ns = m.t_ns; snprintf(n->text, sizeof n->text, "mark %d %s", mark_no, m.src); g_notes.publish(hh); }
        }
    }
    fclose(sys); fclose(hit); fclose(mk);
    for (auto& f : g_fds) { if (f.second.sched >= 0) close(f.second.sched); if (f.second.stat >= 0) close(f.second.stat); }
    g_fds.clear();
    for (int& fd : g_freq_fd) if (fd >= 0) { close(fd); fd = -1; }
    return nullptr;
}

// ---- the writer: frames.csv and events.csv ----
void* writer_main(void*) {
    Running running;
    set_name("perf-writer");
    pin_little();
    FILE* ff = fopen((g_dir + "/frames.csv").c_str(), "w");
    FILE* fe = fopen((g_dir + "/events.csv").c_str(), "w");
    chmod((g_dir + "/frames.csv").c_str(), 0666);
    chmod((g_dir + "/events.csv").c_str(), 0666);
    if (!ff || !fe) { give_up("frames.csv or events.csv"); if (ff) fclose(ff); if (fe) fclose(fe); return nullptr; }
    fputs("t_ms,frame,dt_ms,draws,steps,vbl,flipreq,pso_n,pso_ms,shader_n,shader_ms,texup_n,texup_ms,texnew_n,texnew_ms,gpuwait_n,gpuwait_ms,spuwait_ms,thr_cpu_ms,tid,area,block,x,y,z,flag\n", ff);
    fputs("t_ms,what\n", fe);
    FrameRec prev = {};
    bool have_prev = false;
    u64 last_flush = mono_ns();
    for (;;) {
        const bool on = g_on.load();   // before the rings are read: what was put in before a stop is still written
        bool any = false;
        FrameRec f;
        while (g_frames.pop(&f)) {
            any = true;
            if (f.back) have_prev = false;   // the time in the background is not a frame
            const double dt = have_prev ? (double)(f.t_ns - prev.t_ns) / 1e6 : 0.0;
            const double target = g_target_ms.load();
            const bool hitch = have_prev && dt > 1.5 * target;
            char line[512];
            const FrameRec& p = have_prev ? prev : f;
            int len = snprintf(line, sizeof line,
                "%.2f,%u,%.2f,%u,%u,%u,%u,%u,%.2f,%u,%.2f,%u,%.2f,%u,%.2f,%u,%.2f,%.2f,%.2f,%u,%d,%d,%.1f,%.1f,%.1f,%s\n",
                ms_since(f.t_ns), f.frame, dt, f.draws, f.steps - p.steps, f.vbl - p.vbl, f.flipreq - p.flipreq,
                f.ctr_n[0] - p.ctr_n[0], (f.ctr_ns[0] - p.ctr_ns[0]) / 1e6,
                f.ctr_n[1] - p.ctr_n[1], (f.ctr_ns[1] - p.ctr_ns[1]) / 1e6,
                f.ctr_n[2] - p.ctr_n[2], (f.ctr_ns[2] - p.ctr_ns[2]) / 1e6,
                f.ctr_n[3] - p.ctr_n[3], (f.ctr_ns[3] - p.ctr_ns[3]) / 1e6,
                f.ctr_n[4] - p.ctr_n[4], (f.ctr_ns[4] - p.ctr_ns[4]) / 1e6,
                (f.ctr_ns[5] - p.ctr_ns[5]) / 1e6,
                have_prev && f.tid == prev.tid ? (double)(f.cpu_us - prev.cpu_us) / 1e3 : 0.0, f.tid,
                g_area.load(), g_block.load(), (double)g_px.load(), (double)g_py.load(), (double)g_pz.load(), hitch ? "H" : f.back ? "B" : "");
            if (len > 0) fwrite(line, 1, (size_t)std::min<int>(len, (int)sizeof line - 1), ff);
            if (hitch) { u64 h; if (HitchReq* q = g_hitch_q.claim(&h)) { q->t_ns = f.t_ns; q->dt_ms = dt; q->frame = f.frame; g_hitch_q.publish(h); } }
            prev = f; have_prev = true;
        }
        NoteRec n;
        while (g_notes.pop(&n)) {
            any = true;
            if (!strncmp(n.text, "pos ", 4)) {
                int a, b; float x, y, z;
                if (sscanf(n.text + 4, "%d,%d %f %f %f", &a, &b, &x, &y, &z) == 5) {
                    g_area.store(a); g_block.store(b); g_px.store(x); g_py.store(y); g_pz.store(z); g_pos_ns.store(n.t_ns);
                }
            }
            fprintf(fe, "%.2f,%s\n", ms_since(n.t_ns), n.text);
        }
        const u64 now = mono_ns();
        if (now - last_flush > 1000ull * 1000000ull || (any && g_away.load())) { fflush(ff); fflush(fe); last_flush = now; }
        if (!any) {
            if (!on) break;
            usleep(g_away.load() ? 250000 : 60000);
        }
    }
    fclose(ff); fclose(fe);
    return nullptr;
}

// ---- run info ----
std::string slurp(const std::string& p) {
    std::string s;
    if (FILE* f = fopen(p.c_str(), "r")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f); }
    return s;
}

// info.txt is meant to be sent to someone: no co-op address, online name or console id, typed name, password or key in it.
bool private_key(const std::string& k) {
    for (const char* s : { "COOP_JOIN", "MAILBOX", "PSNR", "ONLINE_ID", "HOST_ID", "PASSWORD", "TOKEN", "SECRET", "OSK_", "DES_NAME", "RIF_KEY", "PSID" })
        if (k.find(s) != std::string::npos) return true;
    return false;
}
std::string without_private(const std::string& text) {
    std::string out;
    for (size_t a = 0; a < text.size();) {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        const std::string line = text.substr(a, b - a);
        const size_t eq = line.find('=');
        out += eq != std::string::npos && private_key(line.substr(0, eq)) ? line.substr(0, eq) + "=(left out)" : line;
        out += '\n';
        a = b + 1;
    }
    return out;
}

std::string prop(const char* key) {
    char b[160];
    FILE* p = nullptr;
    std::string cmd = std::string("getprop ") + key;
    p = popen(cmd.c_str(), "r");
    if (!p) return "";
    if (!fgets(b, sizeof b, p)) b[0] = 0;
    pclose(p);
    b[strcspn(b, "\r\n")] = 0;
    return b;
}

void write_info(const std::string& F, const std::string& how) {
    FILE* f = fopen((g_dir + "/info.txt").c_str(), "w");
    if (!f) return;
    fprintf(f, "recorder: perf_recorder.cpp v1 (built %s %s)\n", __DATE__, __TIME__);
    fprintf(f, "started: %s\n", g_started.c_str());
    fprintf(f, "target_frame_ms: %.2f\n", g_target_ms.load());
    fprintf(f, "cpus: %d\ncluster_of_cpu:", g_ncpu);
    for (int c = 0; c < g_ncpu; c++) fprintf(f, " %d", g_cluster[c]);
    fprintf(f, "\nclusters: %d (found by %s)\n", g_nclusters, how.c_str());
    fprintf(f, "cpu_freq_readable:");
    for (int c : g_freq_ok) fprintf(f, " %d", c);
    fprintf(f, "%s\n", g_freq_ok.empty() ? " none" : "");
    fprintf(f, "gpu_files_readable:");
    for (const std::string& s : g_gpu_files) fprintf(f, " %s", s.c_str());
    fprintf(f, "%s\n", g_gpu_files.empty() ? " none (the system does not let an app read the GPU clock or load)" : "");
    fprintf(f, "thermal_zones_readable:");
    for (size_t i = 0; i < g_zone_type.size(); i++) fprintf(f, " %s", g_zone_type[i].c_str());
    fprintf(f, "%s\n", g_zone_type.empty() ? " none" : "");
    fprintf(f, "proc_pressure_memory: %s\n", readable("/proc/pressure/memory") ? "readable" : "not readable");
    fprintf(f, "ro.product.model: %s\nro.build.fingerprint: %s\nro.build.version.release: %s\nro.build.version.sdk: %s\nro.soc.model: %s\nro.board.platform: %s\n",
            prop("ro.product.model").c_str(), prop("ro.build.fingerprint").c_str(), prop("ro.build.version.release").c_str(),
            prop("ro.build.version.sdk").c_str(), prop("ro.soc.model").c_str(), prop("ro.board.platform").c_str());
    fprintf(f, "\n[java]\n%s", slurp(F + "/perf_info_java.txt").c_str());
    fprintf(f, "\n[environment]\n");
    for (char** e = environ; *e; e++)
        if (!strncmp(*e, "DES_", 4) || !strncmp(*e, "PS3", 3) || !strncmp(*e, "VK_", 3) || !strncmp(*e, "RSX", 3) || !strncmp(*e, "SPU", 3) ||
            !strncmp(*e, "LD_", 3) || !strncmp(*e, "GCM_", 4) || !strncmp(*e, "HITCH", 5) || !strncmp(*e, "AUDIO", 5))
            fputs(without_private(*e).c_str(), f);
    fprintf(f, "\n[launcher.ini]\n%s\n[des.ini]\n%s", without_private(slurp(F + "/launcher.ini")).c_str(), without_private(slurp(F + "/des.ini")).c_str());
    fclose(f);
    chmod((g_dir + "/info.txt").c_str(), 0666);
}

void mkdirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0777);
}

// Called before a new run is made: with it, the newest 8 run folders stay.
int rm_cb(const char* path, const struct stat*, int, struct FTW*) { return remove(path); }

void prune_old(const std::string& perf) {
    std::vector<std::string> names;
    if (DIR* d = opendir(perf.c_str())) {
        while (dirent* e = readdir(d)) if (e->d_name[0] >= '0' && e->d_name[0] <= '9') names.push_back(e->d_name);
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    while (names.size() > 7) {
        nftw((perf + "/" + names.front()).c_str(), rm_cb, 8, FTW_DEPTH | FTW_PHYS);
        names.erase(names.begin());
    }
}

// ---- the hooks the game's threads call (ps3emu/perf_hooks.h). One may still arrive just after a stop: g_on ----
// PS3_PERF_*: pipeline build, shader translate, texture upload, texture create, GPU / fence wait, SPU dispatcher wait
void on_add(int id, unsigned long long ns) {
    if (!g_on.load(std::memory_order_relaxed) || id < 0 || id >= NC) return;
    g_ctr_ns[id].fetch_add(ns, std::memory_order_relaxed);
    g_ctr_n[id].fetch_add(1, std::memory_order_relaxed);
}

// One call per presented guest frame (boot_main.cpp's present_guest_frame), on the presenting thread.
void on_present(unsigned draws) {
    if (!g_on.load(std::memory_order_relaxed) || g_away.load(std::memory_order_acquire)) return;
    u64 h;
    FrameRec* f = g_frames.claim(&h);
    if (!f) return;
    f->t_ns = mono_ns();
    f->frame = ppu_boot_frames_presented();
    f->draws = draws;
    f->cpu_us = thread_cpu_us();
    f->steps = g_steps.load(std::memory_order_relaxed);
    f->vbl = g_vbl.load(std::memory_order_relaxed);
    f->flipreq = g_flipreq.load(std::memory_order_relaxed);
    f->tid = (u32)syscall(SYS_gettid);
    f->back = g_back.exchange(0, std::memory_order_relaxed);
    for (int i = 0; i < NC; i++) { f->ctr_ns[i] = g_ctr_ns[i].load(std::memory_order_relaxed); f->ctr_n[i] = (u32)g_ctr_n[i].load(std::memory_order_relaxed); }
    g_frames.publish(h);
}

// ps3_perf_note(fmt, ...) of the game: the step lines, the player's position, slow reads.
void on_note(const char* fmt, va_list ap) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    // Counted, not logged: 120 vblank and 60 flip lines a second would be most of events.csv.
    if (!strncmp(fmt, "step ", 5)) g_steps.fetch_add(1, std::memory_order_relaxed);
    else if (!strncmp(fmt, "vb ", 3)) { g_vbl.fetch_add(1, std::memory_order_relaxed); return; }
    else if (!strncmp(fmt, "vbh", 3)) return;   // the same vblank reaching the game: counted once
    else if (!strncmp(fmt, "flipreq", 7)) { g_flipreq.fetch_add(1, std::memory_order_relaxed); return; }
    else if (!strncmp(fmt, "fdone", 5)) return;
    u64 h;
    NoteRec* n = g_notes.claim(&h);
    if (!n) return;
    n->t_ns = mono_ns();
    vsnprintf(n->text, sizeof n->text, fmt, ap);
    g_notes.publish(h);
}

const ps3_perf_hooks kHooks = { on_present, on_note, on_add };

}  // namespace

extern "C" {

// The Java side: thermal status (-1 unknown), headroom (NaN / negative: none), battery temperature in 0.1 C,
// battery percent, plugged (0 / 1 / 2), low-memory flag, available memory in MB. Returns g_state.
JNIEXPORT jint JNICALL Java_io_github_timboat_desrecomp_DeSActivity_nativePerfEnv(JNIEnv*, jclass, jint status, jfloat headroom,
        jint batt_c10, jint batt_pct, jint plugged, jint lowmem, jint avail_mb) {
    g_th_status.store(status); g_th_head.store(headroom); g_batt_c10.store(batt_c10); g_batt_pct.store(batt_pct);
    g_plugged.store(plugged); g_lowmem.store(lowmem); g_avail_mb.store(avail_mb);
    return g_state.load();
}

JNIEXPORT void JNICALL Java_io_github_timboat_desrecomp_DeSActivity_nativePerfStop(JNIEnv*, jclass) { perfrec::stop("player"); }

// The app came to the front (1) or left it (0).
JNIEXPORT void JNICALL Java_io_github_timboat_desrecomp_DeSActivity_nativePerfFront(JNIEnv*, jclass, jboolean front) {
    if (!front) { g_away.store(1); return; }
    if (!g_away.load()) return;
    g_back.store(1);      // first, or a frame right after the next line would carry the whole absence
    g_away.store(0);
}

JNIEXPORT void JNICALL Java_io_github_timboat_desrecomp_DeSActivity_nativePerfMark(JNIEnv*, jclass, jint src) {
    perfrec::mark(src == 1 ? "chord" : src == 2 ? "touch" : "other");
}

}  // extern "C"

namespace perfrec {

void adpf(int64_t target_ns, int64_t actual_ns) { g_adpf_target.store(target_ns); g_adpf_actual.store(actual_ns); }

void mark(const char* src) {
    if (!g_on.load()) return;
    u64 h;
    if (MarkReq* m = g_mark_q.claim(&h)) {
        m->t_ns = mono_ns();
        snprintf(m->src, sizeof m->src, "%s", src);
        g_mark_q.publish(h);
    }
}

void stop(const char* why, int wait_ms) {
    int was = 1;
    if (!g_state.compare_exchange_strong(was, 2)) return;   // not recording, or stopped already
    u64 h;
    if (NoteRec* n = g_notes.claim(&h)) { n->t_ns = mono_ns(); snprintf(n->text, sizeof n->text, "stopped %s", why); g_notes.publish(h); }
    ps3_perf_hooks_set(nullptr);
    g_on.store(0);      // the two threads write what is left, close their files and end
    LOGI("perf recorder: stopped (%s)", why);
    fprintf(stderr, "[android] performance recorder stopped (%s)\n", why);
    for (int ms = 0; ms < wait_ms && g_threads.load() > 0; ms += 10) usleep(10000);
}

bool start(const std::string& F, int fps) {
    static std::atomic<int> once{0};
    if (once.exchange(1)) return false;      // once per run of the app
    // g_state stays 0 until this is through: the Java side asks every second, and takes 3 for the end of it
    const std::string perf = F + "/logs/perf";
    mkdirs(perf);
    chmod(perf.c_str(), 0777);
    chmod((F + "/logs").c_str(), 0777);
    prune_old(perf);
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char name[48];
    strftime(name, sizeof name, "%Y%m%d-%H%M%S", &tmv);
    g_dir = perf + "/" + name;
    mkdirs(g_dir);
    chmod(g_dir.c_str(), 0777);
    if (access(g_dir.c_str(), W_OK) != 0) { LOGI("perf recorder: cannot write %s", g_dir.c_str()); g_state.store(3); return false; }
    { char b[64]; strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tmv); g_started = b; }
    if (FILE* f = fopen((perf + "/latest.txt").c_str(), "w")) { fprintf(f, "%s\n", name); fclose(f); chmod((perf + "/latest.txt").c_str(), 0666); }
    g_t0_ns = mono_ns();
    g_target_ms.store(1000.0 / (fps >= 20 && fps <= 240 ? fps : 30));

    std::string how;
    find_clusters(&how);
    for (int c = 0; c < g_ncpu && c < 16; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c);
        if (readable(p)) g_freq_ok.push_back(c);
    }
    for (const char* f : { "/sys/class/kgsl/kgsl-3d0/gpuclk", "/sys/class/kgsl/kgsl-3d0/gpubusy", "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq",
                           "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",
                           "/sys/class/kgsl/kgsl-3d0/temp", "/sys/class/kgsl/kgsl-3d0/thermal_pwrlevel", "/sys/class/kgsl/kgsl-3d0/max_gpuclk" })
        if (readable(f)) g_gpu_files.push_back(f);
    for (int z = 0; z < 80; z++) {
        char p[96], t[96], ty[64];
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", z);
        snprintf(t, sizeof t, "/sys/class/thermal/thermal_zone%d/type", z);
        if (!readable(p)) continue;
        if (read_file(t, ty, sizeof ty) <= 0) snprintf(ty, sizeof ty, "zone%d", z);
        ty[strcspn(ty, "\n")] = 0;
        if (strstr(ty, "cpu") || strstr(ty, "gpu") || strstr(ty, "skin") || strstr(ty, "battery") || strstr(ty, "soc") || strstr(ty, "xo") || strstr(ty, "quiet"))
            { g_zone_path.push_back(p); g_zone_type.push_back(std::string(ty) + "-" + std::to_string(z)); }
        if (g_zone_path.size() >= 24) break;
    }
    write_info(F, how);
    setenv("DES_PERF", "1", 0);   // the game's step loop reports its steps and the player's position (ps3_perf_note)
    if (const char* m = getenv("DES_PERF_REC_MINUTES")) { const int v = atoi(m); if (v >= 1 && v <= 1440) g_max_ns = (u64)v * 60ull * 1000000000ull; }
    g_state.store(1);
    g_on.store(1);
    ps3_perf_hooks_set(&kHooks);
    pthread_t t;
    // DES_PERF_REC_WRITER=0 / DES_PERF_REC_SAMPLER=0 (tests of the recorder's own cost): leave that thread out
    const char* ew = getenv("DES_PERF_REC_WRITER");
    const char* es = getenv("DES_PERF_REC_SAMPLER");
    for (void* (*fn)(void*) : { !(ew && *ew == '0') ? writer_main : nullptr, !(es && *es == '0') ? sampler_main : nullptr }) {
        if (!fn) continue;
        g_threads.fetch_add(1);
        if (pthread_create(&t, nullptr, fn, nullptr) == 0) pthread_detach(t);
        else g_threads.fetch_sub(1);
    }
    LOGI("perf recorder: %s (clusters by %s)", g_dir.c_str(), how.c_str());
    fprintf(stderr, "[android] performance recorder on: %s\n", g_dir.c_str());
    return true;
}

}  // namespace perfrec
