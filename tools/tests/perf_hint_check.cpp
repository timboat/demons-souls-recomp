/* Android's performance hints without Android: the arithmetic of android/android_main.cpp (HINT_TEXT, cut out by test_perf_hint.py).
 *   perf_hint_check                      the checks
 *   perf_hint_check replay <fps> < f     flip times in ms, one a line: what is reported every 100.2 ms, and what was before */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <vector>
static std::map<int, int64_t> g_cpu;                                  /* the threads' CPU time */
static int64_t hint_cpu_ns(int32_t tid) { auto i = g_cpu.find(tid); return i == g_cpu.end() ? -1 : i->second; }
#include HINT_TEXT

static int g_bad;
#define CHECK(c) do { if (!(c)) { g_bad++; printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)
static const int64_t MS = 1000000;

struct Result { unsigned reports = 0, late = 0, over = 0, old_long = 0, old_late = 0; double worst = 0; std::vector<double> late_at; };
/* As the hint thread does it: looks every 100.2 ms, takes the flips that came. Before: the frames in the window by their number,
 * reported as they were (mode 1: too long over 5 %), late in mode 2 from a frame too long on. */
static Result replay(const std::vector<double>& flip, double fps, double first = 0)
{
    Result r; hint_late h; const int64_t target = (int64_t)(1e9 / fps);
    size_t i = 1, i0 = 0;
    for (double t = flip[0] + first; i < flip.size(); t += 100.2) {
        while (i < flip.size() && flip[i] <= t) i++;
        const unsigned n = (unsigned)(i - 1 - i0);
        if (!n) continue;
        const int64_t dt = (int64_t)((flip[i - 1] - flip[i0]) * 1e6);
        i0 = i - 1;
        const int64_t win = (int64_t)(100.2 * MS);
        if (win / n > target * 105 / 100) r.old_long++;
        if (win >= target * (n + 1)) r.old_late++;
        if (dt <= 0 || dt > 1000 * MS) { h.over = 0; continue; }
        bool late = false;
        const int64_t a = h.frame_ns(dt, n, target, &late);
        r.reports++;
        if (late) { r.late++; r.late_at.push_back(flip[i - 1]); }
        if (a > target) { r.over++; if (a / 1e6 > r.worst) r.worst = a / 1e6; }
        CHECK(late ? a >= target : a == target);                          /* never less: scatter is not room */
    }
    return r;
}
static double rnd() { return rand() / (double)RAND_MAX * 2 - 1; }
/* `n` frames of `ms`, each flip up to `scatter` ms early or late */
static std::vector<double> even(int n, double ms, double scatter)
{ std::vector<double> f; for (int i = 0; i < n; i++) f.push_back(1000 + i * ms + scatter * rnd()); return f; }

static void lateness()
{
    /* A held rate is never late, wherever the 100 ms begin: 30, 29.5 (the 118 Hz panel) and 60, with 5.5 ms (60: 2.5) of scatter */
    struct { double fps, ms, scatter; } held[] = { { 30, 1000 / 30.0, 0 }, { 30, 1000 / 30.0, 5.5 }, { 30, 1000 / 29.5, 5.5 }, { 30, 1000 / 29.24, 3 },
                                                   { 60, 1000 / 60.0, 2.5 }, { 60, 1000 / 59.0, 2.5 }, { 40, 25, 4 } };
    for (auto& h : held)
        for (int k = 0; k < 10; k++) {
            const Result r = replay(even(20000, h.ms, h.scatter), h.fps, k * 3.7);
            CHECK(r.reports > 1000 && r.late == 0 && r.over == 0);
            if (!k) printf("held %.2f fps, target %.0f, scatter %.1f ms: %u reports, %u late (before: %u too long, %u late)\n",
                           1000 / h.ms, h.fps, h.scatter, r.reports, r.late, r.old_long, r.old_late);
        }
    /* A really late stretch is: 25 and 27 fps for 5 s in the middle of an even 30, from half a second on until its end */
    for (double slow : { 40.0, 37.0, 50.0 }) {
        std::vector<double> f = even(300, 1000 / 30.0, 4);
        double t = f.back(); const double from = t;
        while (t < from + 5000) f.push_back(t += slow + rnd());
        const double to = t;
        for (int i = 0; i < 300; i++) f.push_back(t += 1000 / 30.0);
        const Result r = replay(f, 30);
        unsigned in = 0, after = 0, before = 0;
        for (double x : r.late_at) { if (x <= from) before++; else if (x <= to) in++; else after++; }
        printf("5 s of %.0f ms: %u of 50 reports late, %u before it, %u after it, longest %.1f ms\n", slow, in, before, after, r.worst);
        CHECK(before == 0 && in >= 42 && after <= 4 && r.worst > slow * 0.98);
    }
    /* One frame of 50 ms: late in some phases only, and never for long */
    for (int k = 0; k < 10; k++) {
        std::vector<double> f = even(100, 1000 / 30.0, 0);
        double t = f.back() + 50; f.push_back(t);
        for (int i = 0; i < 100; i++) f.push_back(t += 1000 / 30.0);
        const Result r = replay(f, 30, k * 10.02);
        if (!k) printf("one frame of 50 ms, late reports by phase:");
        printf(" %u%s", r.late, k == 9 ? "\n" : "");
        CHECK(r.late <= 1);
    }
    /* One frame of two slots (67 ms) and one of 120 ms: said at once */
    for (double one : { 66.7, 120.0 }) {
        std::vector<double> f = even(100, 1000 / 30.0, 0);
        double t = f.back() + one; f.push_back(t);
        for (int i = 0; i < 100; i++) f.push_back(t += 1000 / 30.0);
        const Result r = replay(f, 30);
        printf("one frame of %.0f ms: %u reports late\n", one, r.late);
        CHECK(r.late >= 1 && r.late <= 4 && r.late_at[0] - f[99] < one + 110);
    }
}

static void threads()
{
    hint_work* const w = new hint_work();
    std::vector<hint_thread_row> t;
    auto add = [&](int tid, const char* name, int64_t cpu = 0) { hint_thread_row r; r.tid = tid; snprintf(r.name, sizeof r.name, "%.15s", name); t.push_back(r); g_cpu[tid] = cpu; };
    auto gone = [&](int tid) { g_cpu.erase(tid); for (size_t i = 0; i < t.size(); i++) if (t[i].tid == tid) t.erase(t.begin() + i); };
    /* the Thor's medians in the Palace at 30, ms a frame (testenv: long1) */
    struct { int tid; const char* name; double ms; } thor[] = {
        { 1, "Thread-3", 7.4 }, { 2, "spu _synth2 Group", 7.9 }, { 3, "ppu HighGraphics", 5.6 }, { 4, "spu job", 4.6 }, { 5, "ppu main", 4.9 },
        { 6, "ppu ChrInsManThread", 3.5 }, { 7, "ppu ChrProxyThreadMan", 2.0 }, { 8, "ppu Havok PPU Thread", 1.3 }, { 9, "ppu Havok PPU Thread", 1.2 },
        { 10, "spu job", 1.7 }, { 11, "SDLActivity", 0.3 }, { 12, "ppu Core.Res.CacheDevice", 0.0 }, { 13, "audio mix", 0.6 } };
    for (auto& x : thor) add(x.tid, x.name, 500 * MS);
    auto run = [&](double frames) { for (auto& x : thor) if (g_cpu.count(x.tid)) g_cpu[x.tid] += (int64_t)(x.ms * frames * 1e6); };
    CHECK(!w->list(t.data(), t.size(), 10000 * MS) && w->n_in == 0);       /* the first: only times to compare with */
    run(30);
    CHECK(w->list(t.data(), t.size(), 1000 * MS));                         /* the session */
    CHECK(w->n_in == 10 && w->in[0] == 2 && w->in[1] == 1);                /* 2 % and more, the busiest first */
    run(3);
    const int64_t c = w->frame_cpu();
    printf("the way: %.2f ms a frame (main, ChrInsMan, ChrProxy, Havok in turn), the busiest thread 7.9\n", c / 3e6);
    CHECK(c > (int64_t)(3 * 11.69 * MS) && c < (int64_t)(3 * 11.71 * MS));
    CHECK(llabs(hint_work::report_ns(c, 100 * MS, 33333333, 33333333) - (int64_t)(11.7 * 1.25 * MS)) < 20000);
    CHECK(hint_work::report_ns(c, 100200000, 33333333, 33333333) < hint_work::report_ns(c, 100 * MS, 33333333, 33333333));
    CHECK(hint_work::report_ns(95 * MS, 100 * MS, 33333333, 33333333) == 33333333ll * 95 / 100);
    CHECK(hint_work::report_ns(0, 100 * MS, 33333333, 33333333) == 0);
    g_cpu[2] += 90 * MS; g_cpu[12] += 90 * MS; g_cpu[4] += 60 * MS; run(1);    /* sound and a loader do not count, the dispatcher does */
    CHECK(llabs(w->frame_cpu() - (int64_t)(64.6 * MS)) < 1000);
    /* threads that come and go without much work: no new session */
    for (int k = 0; k < 40; k++) {
        const int tid = 100 + k;
        add(tid, "spu job"); run(150); g_cpu[tid] += 250 * MS;                 /* 5 % */
        if (k) gone(tid - 1);
        CHECK(!w->list(t.data(), t.size(), 5000 * MS));
    }
    gone(10); run(150); CHECK(!w->list(t.data(), t.size(), 5000 * MS));    /* one of the session's own that did little */
    gone(6); run(3); w->frame_cpu(); CHECK(w->ended);                      /* ChrInsMan ends (an area is left): list again */
    run(150); CHECK(w->list(t.data(), t.size(), 5000 * MS));               /* it was busy: a new session */
    CHECK(!w->ended);
    run(150); add(200, "ppu ChrInsManThread", 520 * MS);                   /* and its successor, 10.4 % of the time since it began */
    CHECK(w->list(t.data(), t.size(), 5000 * MS));
    bool have = false; for (size_t i = 0; i < w->n_in; i++) have |= w->in[i] == 200;
    CHECK(have);
    run(150); g_cpu[200] = 3 * MS;                                         /* its number on a new thread: no time that runs backwards */
    CHECK(!w->list(t.data(), t.size(), 5000 * MS));
    /* a loading screen: the frame's threads are quiet, a loader is busy; then the frames go on. One session, not two */
    const size_t n0 = w->n_in;
    add(300, "ppu Core.Res.Cach"); g_cpu[300] += 3000 * MS;
    CHECK(w->list(t.data(), t.size(), 5000 * MS) && w->n_in == n0 + 1 && w->in[0] == 300);
    for (int k = 0; k < 3; k++) { run(150); g_cpu[200] += 500 * MS; CHECK(!w->list(t.data(), t.size(), 5000 * MS)); }
    /* more threads than the lists hold */
    for (int k = 0; k < 400; k++) add(1000 + k, k & 1 ? "spu job" : "binder", 1);
    for (int k = 0; k < 400; k++) g_cpu[1000 + k] += (200 + k) * MS;
    CHECK(w->list(t.data(), t.size(), 1000 * MS) && w->n_in == 32 && w->n_way == 48);
    delete w;
}

int main(int argc, char** argv)
{
    if (argc > 2 && !strcmp(argv[1], "replay")) {
        std::vector<double> f; double x;
        while (scanf("%lf", &x) == 1) f.push_back(x);
        if (f.size() < 10) return 2;
        Result s;
        for (int k = 0; k < 10; k++) {
            const Result r = replay(f, atof(argv[2]), k * 10.02);
            s.reports += r.reports; s.late += r.late; s.over += r.over; s.old_long += r.old_long; s.old_late += r.old_late;
            if (!k) for (double at : r.late_at) printf("late %.1f\n", at);
        }
        printf("%zu flips, 10 phases: %.1f reports, late %.1f; before: over 5 %% too long %.1f, late by the old rule %.1f\n",
               f.size(), s.reports / 10.0, s.late / 10.0, s.old_long / 10.0, s.old_late / 10.0);
        return 0;
    }
    lateness(); threads();
    printf("%s\n", g_bad ? "FAIL" : "PASS");
    return g_bad != 0;
}
