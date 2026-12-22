/* The unit test of project/ds_phys_native.cpp (NOTES fix 376), run by test_phys_native.py. Two copies of a made-up guest memory: the
 * program's own lifted functions work on one, the native code on the other, and the results must be the same bytes, addresses too.
 * No game runs and no game data is read; the lifted functions come from the build folder of whoever runs this.
 *   argument 1 = native against lifted, 2 = the compare mode itself, 3 = what is left to the lifted code, 4 and 5 = the switches,
 *   6 = through the hooks, with 1 or 2 */
#include "../../project/ds_phys_native.cpp"
#include <algorithm>
#include <chrono>

/* ------------------------------------------------------------------------------------------------ a small guest */
extern "C" {
uint8_t* vm_base; int vm_inline_ok = 1, vm_inline_st_ok = 1; uint32_t ppu_vm_size = 0x08000000u, ppu_hle_inject_base = 0x07FF0000u;
uint32_t g_barrier_sync_watch, g_null_sweep_hi; const unsigned char* g_spu_coh_bits;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
int ppu_vmx_fma = 1;
#ifdef LIFT_OPT                                                   /* the memory model and the call end of tools/lift_opt.py's copy */
uint8_t ppu_pgcls[1u << 20];
void ppu_drain_slow(void* c) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
#endif
void ds_toc_check(void*) {}
unsigned long long ps3_qpc_us(void) { return (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
[[noreturn]] static void outside(uint64_t a) { fprintf(stderr, "access outside the made-up memory: %08llX\n", (unsigned long long)a); abort(); }
uint8_t vm_read8(uint64_t a) { outside(a); }
uint16_t vm_read16(uint64_t a) { outside(a); }
uint32_t vm_read32(uint64_t a) { if (a == 0xC0) return 0x51; outside(a); }                     /* the number of "no body" */
uint64_t vm_read64(uint64_t a) { outside(a); }
void vm_write8(uint64_t a, uint8_t) { outside(a); }
void vm_write16(uint64_t a, uint16_t) { outside(a); }
void vm_write32(uint64_t a, uint32_t) { outside(a); }
void vm_write64(uint64_t a, uint64_t) { outside(a); }
}
#define vm_read8(a) vm_read8_inl(a)
#define vm_read16(a) vm_read16_inl(a)
#define vm_read32(a) vm_read32_inl(a)
#define vm_read64(a) vm_read64_inl(a)
#define vm_write8(a, v) vm_write8_inl(a, v)
#define vm_write16(a, v) vm_write16_inl(a, v)
#define vm_write32(a, v) vm_write32_inl(a, v)
#define vm_write64(a, v) vm_write64_inl(a, v)
void func_0FFF0001(ppu_context* ctx);
void func_0FFF0002(ppu_context* ctx);
void func_0FFF0011(ppu_context* ctx);                               /* the same two and func_0123DB40 with the hooks of the patch */
void func_0FFF0012(ppu_context* ctx);
void func_0FFF0013(ppu_context* ctx);
static bool g_hooks;

static uint8_t* g_mem[2];
static uint32_t g_top[2];
static int g_side;
static const uint32_t FIXED = 0x01000000, STACK = 0x01F00000, HEAP = 0x02000000;
static void side(int s) { g_side = s; vm_base = g_mem[s]; }
static uint32_t alloc(uint32_t n) { const uint32_t p = g_top[g_side]; g_top[g_side] += (n + 31) & ~31u; if (g_top[g_side] > 0x07000000u) { fprintf(stderr, "made-up memory full\n"); abort(); } return p; }
static void fresh()
{
    static uint32_t used = 0x07000000u;
    for (auto m : g_mem) memset(m + FIXED, 0, used - FIXED);
    used = 0x07000000u; g_top[0] = g_top[1] = HEAP; side(0);
}
static void copy_side() { memcpy(g_mem[1] + FIXED, g_mem[0] + FIXED, g_top[0] - FIXED); g_top[1] = g_top[0]; }

static uint64_t g_seed = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return (uint32_t)(g_seed >> 16); }
static int rnd(int n) { return (int)(rnd() % (uint32_t)n); }
static double rndf(double lo, double hi) { return lo + (hi - lo) * (double)(rnd() & 0xFFFFFF) / 16777216.0; }

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { if (g_bad++ < 20) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)

/* everything but what lies on the stack */
static bool same_memory(const char* what)
{
    CHECK(g_top[0] == g_top[1], "%s: lists grew at other moments", what);
    const uint32_t part[2][2] = { { FIXED, STACK - 0x20000 }, { STACK, g_top[0] } };
    for (auto& p : part) if (memcmp(g_mem[0] + p[0], g_mem[1] + p[0], p[1] - p[0])) {
        uint32_t a = p[0];
        while (g_mem[0][a] == g_mem[1][a]) a++;
        CHECK(false, "%s: other bytes at %08X", what, a);
        return false;
    }
    return true;
}

static long long g_grown;
static void grow_one(ppu_context* c)                               /* func_01099730: r3 the list, r4 the size of an element */
{
    const uint32_t l = (uint32_t)c->gpr[3], elem = (uint32_t)c->gpr[4], old = vm_read32(l), n = vm_read32(l + 4);
    const uint32_t cap = n ? 2 * n : 1, to = alloc(cap * elem);
    CHECK(n == (vm_read32(l + 8) & 0x3FFFFFFFu), "a list grows that is not full");
    if (n) { memcpy(vm_base + to, vm_base + old, n * elem); memset(vm_base + old, 0xEE, n * elem); }
    vm_write32(l, to); vm_write32(l + 8, (vm_read32(l + 8) & 0x40000000u) | cap);
    g_grown++;
    for (int r = 3; r <= 12; r++) c->gpr[r] = 0xBAD0BAD0u;
}
void func_0117F548(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); grow_one(c); }
static void (*g_sort_reference)(ppu_context*) = func_011DDB58;
extern "C" void ps3_indirect_call(ppu_context* c)
{
    const uint32_t f = (uint32_t)c->ctr;
    CHECK((c->gpr[1] & 15) == 0, "stack not aligned");
    if (f == 0x01099730) { CHECK((uint32_t)c->gpr[2] == FIXED + 0xFFFE1494u, "a list grows with the r2 of another module"); grow_one(c); }
    else if (f == 0x011DC480) func_011DC480(c);
    else if (f == 0x011DDB58) g_sort_reference(c);
    else { fprintf(stderr, "call of %08X\n", f); abort(); }
}
static ppu_context fresh_ctx()
{
    ppu_context c; memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) c.gpr[i] = 0x1111000000000000ull * (uint64_t)(i & 7) + (uint64_t)i;
    c.gpr[1] = STACK - 0x1000; c.gpr[2] = FIXED; c.gpr[13] = 0x01010000; c.lr = 0x12345678; c.cr = 0x24242424;
    return c;
}
static void same_abi(const ppu_context& a, const ppu_context& b, const char* what)
{
    for (int i = 1; i < 32; i++) if (i < 3 || i > 12) CHECK(a.gpr[i] == b.gpr[i], "%s: r%d", what, i);
    CHECK(a.lr == b.lr, "%s: lr", what);
}

/* ------------------------------------------------------------------------------------------------ the broadphase */
static const uint32_t SAP = 0x01100000, GAINED = 0x01101000, LOST = 0x01101010, BODIES = 0x01110000, BOXES = 0x01120000, MARKS = 0x01108000, HANDLES = 0x01200000;

struct Place { double c[3], e[3]; };                                /* middle and half size, in places of 16 bits */
struct Quant { uint32_t lo[3], hi[3]; };                            /* the box as the program gets it */
static std::vector<Place> g_place;                                  /* by node */
static int g_marks;

static Quant quant(const Place& p, int grid)
{
    Quant q;
    for (int a = 0; a < 3; a++) {
        double lo = p.c[a] - p.e[a], hi = p.c[a] + p.e[a];
        if (grid) { lo = (double)((int)(lo / grid) * grid); hi = lo + grid; }
        const auto clamp = [](double v) { return (uint32_t)(v < 0 ? 0 : v > 65533 ? 65533 : v); };
        q.lo[a] = clamp(lo) << 15 | (rnd() & 0x7FFF); q.hi[a] = clamp(hi) << 15 | (rnd() & 0x7FFF);
        if (q.hi[a] < q.lo[a]) q.hi[a] = q.lo[a];
    }
    return q;
}
static uint32_t low(uint32_t v) { return v >> 15 & 0xFFFE; }
static uint32_t high(uint32_t v) { v >>= 15; return v == 0xFFFF ? v : (v + 1) | 1; }

static const int kField[3][2] = { { 8, 10 }, { 0, 4 }, { 2, 6 } };
static void world(int n, int marks, int cap, const std::vector<Quant>& q)          /* side 0: nodes 0 (the world), 1..marks, then the bodies */
{
    fresh();
    g_marks = marks;
    const uint32_t total = (uint32_t)(1 + marks + n), nodes = alloc(16 * total);
    vm_write32(SAP + 0xA0, nodes); vm_write32(SAP + 0xA4, total); vm_write32(SAP + 0xA8, 0x80000000u | total);
    vm_write32(SAP + 0xD0, (uint32_t)marks); vm_write32(SAP + 0xD8, MARKS);
    for (int a = 0; a < 3; a++) {
        std::vector<std::pair<uint32_t, uint32_t>> v;               /* position and node, and a random order among equals */
        const auto add = [&](uint32_t pos, uint32_t node) { v.push_back({ pos, (uint32_t)rnd(1 << 15) << 16 | node }); };
        for (int m = 1; !a && m <= marks; m++) { const uint32_t at = (uint32_t)rnd(30000) & ~1u; add(at, (uint32_t)m); add(at + 1 + 2 * (uint32_t)rnd(16000), (uint32_t)m); }
        for (int i = 0; i < n; i++) { add(low(q[(size_t)i].lo[a]), (uint32_t)(1 + marks + i)); add(high(q[(size_t)i].hi[a]), (uint32_t)(1 + marks + i)); }
        std::sort(v.begin(), v.end());
        v.insert(v.begin(), { 0, 0 }); v.push_back({ 0xFFFF, 0 });
        const uint32_t l = SAP + 0xAC + 12 * (uint32_t)a, p = alloc(4 * (uint32_t)v.size());
        vm_write32(l, p); vm_write32(l + 4, (uint32_t)v.size()); vm_write32(l + 8, 0x80000000u | (uint32_t)v.size());
        for (uint32_t i = 0; i < v.size(); i++) {
            vm_write32(p + 4 * i, v[i].first << 16 | (v[i].second & 0xFFFF));
            vm_write16(nodes + 16 * (v[i].second & 0xFFFF) + (uint32_t)kField[a][v[i].first & 1], (uint16_t)i);
        }
        if (a) for (int m = 1; m <= marks; m++) { vm_write16(nodes + 16 * (uint32_t)m + (uint32_t)kField[a][0], 0); vm_write16(nodes + 16 * (uint32_t)m + (uint32_t)kField[a][1], (uint16_t)(v.size() - 1)); }
    }
    for (int m = 1; m <= marks; m++) {                              /* a marker knows whom it overlaps on x */
        const uint32_t e = MARKS + 16 * (uint32_t)(m - 1), me = nodes + 16 * (uint32_t)m;
        std::vector<uint16_t> in;
        for (uint32_t i = 1 + (uint32_t)marks; i < total; i++)
            if (vm_read16(nodes + 16 * i + 8) < vm_read16(me + 10) && vm_read16(me + 8) < vm_read16(nodes + 16 * i + 10)) in.push_back((uint16_t)i);
        const uint32_t d = alloc(2 * (uint32_t)in.size() + 2);
        vm_write16(e, (uint16_t)m); vm_write32(e + 4, d); vm_write32(e + 8, (uint32_t)in.size()); vm_write32(e + 12, (uint32_t)in.size() + (uint32_t)rnd(2));
        for (uint32_t i = 0; i < in.size(); i++) vm_write16(d + 2 * i, in[i]);
        vm_write32(me + 12, 16 * (uint32_t)(m - 1) | 1);
    }
    for (int i = 0; i < n; i++) {
        const uint32_t id = (uint32_t)(1 + marks + i);
        vm_write32(nodes + 16 * id + 12, HANDLES + 32 * id); vm_write32(HANDLES + 32 * id, id);
    }
    for (uint32_t l : { GAINED, LOST }) { vm_write32(l, cap ? alloc(8 * (uint32_t)cap) : 0); vm_write32(l + 4, 0); vm_write32(l + 8, 0x80000000u | (uint32_t)cap); }
}

static ppu_context arguments(const std::vector<uint32_t>& ids, const std::vector<Quant>& q)
{
    for (uint32_t i = 0; i < ids.size(); i++) {
        vm_write32(BODIES + 4 * i, HANDLES + 32 * ids[i]);
        for (uint32_t a = 0; a < 3; a++) { vm_write32(BOXES + 32 * i + 4 * a, q[i].lo[a]); vm_write32(BOXES + 32 * i + 16 + 4 * a, q[i].hi[a]); }
        vm_write32(BOXES + 32 * i + 12, 0x12345678); vm_write32(BOXES + 32 * i + 28, 0x9ABCDEF0);
    }
    ppu_context c = fresh_ctx();
    c.gpr[3] = SAP; c.gpr[4] = BODIES; c.gpr[5] = BOXES; c.gpr[6] = ids.size(); c.gpr[7] = GAINED; c.gpr[8] = LOST;
    return c;
}

/* Places, order and numbers fit together. Boxes the wrong way round: the program itself then leaves its lists out of order. */
static void check_world(bool ordered)
{
    const uint32_t nodes = vm_read32(SAP + 0xA0);
    for (int a = 0; a < 3; a++) {
        const uint32_t p = vm_read32(SAP + 0xAC + 12 * (uint32_t)a), n = vm_read32(SAP + 0xB0 + 12 * (uint32_t)a);
        for (uint32_t i = 1; i + 1 < n; i++) {
            const uint32_t w = vm_read32(p + 4 * i);
            CHECK(vm_read16(nodes + 16 * (w & 0xFFFF) + (uint32_t)kField[a][w >> 16 & 1]) == i, "axis %d, place %u: its node is elsewhere", a, i);
            if (ordered) CHECK(vm_read32(p + 4 * i - 4) >> 16 <= w >> 16, "axis %d, place %u: out of order", a, i);
        }
    }
}

struct Times { double lifted = 0, native = 0; long long bodies = 0, gained = 0, lost = 0, passed = 0; int calls = 0; };

static long long passed_points(const std::vector<uint8_t>& before)   /* a lower bound: how far the moved places moved */
{
    const uint32_t nodes = vm_read32(SAP + 0xA0), n = vm_read32(SAP + 0xA4);
    long long s = 0;
    for (uint32_t i = 0; i < n; i++) for (uint32_t k = 0; k < 6; k++) s += abs((int)vm_read16(nodes + 16 * i + 2 * k) - (int)be16(before.data() + 16 * i + 2 * k));
    return s / 2;
}

/* one call on both sides */
static void step(const std::vector<uint32_t>& ids, const std::vector<Quant>& q, bool ordered, Times& t)
{
    ppu_context c[2];
    double us[2];
    const std::vector<uint8_t> before(g_mem[0] + vm_read32(SAP + 0xA0), g_mem[0] + vm_read32(SAP + 0xA0) + 16 * vm_read32(SAP + 0xA4));
    for (int s : { t.calls & 1, ~t.calls & 1 }) {                    /* turn about: who comes second finds a warmer cache */
        side(s);
        c[s] = arguments(ids, q);
        const auto t0 = std::chrono::steady_clock::now();
        if (!s) func_0123DB40(&c[s]); else if (g_hooks) func_0FFF0013(&c[s]); else CHECK(ds_phys_sweep(&c[s], func_0123DB40) == 1, "left to the lifted code");
        us[s] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    }
    same_abi(c[0], c[1], "broadphase update");
    side(0);
    t.lifted += us[0]; t.native += us[1]; t.calls++; t.bodies += (long long)ids.size();
    t.gained += vm_read32(GAINED + 4); t.lost += vm_read32(LOST + 4); t.passed += passed_points(before);
    if (same_memory("broadphase update")) check_world(ordered);
}

static bool g_forget;                                               /* the markers' lists lack bodies that will leave them */
static void run(int n, int marks, double area, double size, double move, int grid, int wrong, int few, int steps, Times& t)
{
    g_place.assign((size_t)n, Place{});
    std::vector<Quant> q;
    for (Place& p : g_place) {
        for (int a = 0; a < 3; a++) { p.c[a] = 30000 + rndf(-area, area) * (a == 1 ? .2 : 1); p.e[a] = rndf(.2, 1) * size; }
        q.push_back(quant(p, grid));
    }
    world(n, marks, rnd(3) * rnd(9), q);
    if (g_forget) for (int m = 0; m < marks; m++) { const uint32_t size = MARKS + 16 * (uint32_t)m + 8; vm_write32(size, vm_read32(size) / 2); }
    copy_side();
    for (int k = 0; k < steps && !g_bad; k++) {
        std::vector<uint32_t> ids; std::vector<Quant> qs;
        for (int i = 0; i < n; i++) {
            if (few && rnd(n) >= few) continue;
            Place& p = g_place[(size_t)i];
            for (int a = 0; a < 3; a++) p.c[a] += rndf(-move, move);
            if (!rnd(300)) for (int a = 0; a < 3; a++) p.c[a] = rndf(-3000, 69000);         /* far away, or out of the world */
            Quant b = quant(p, grid);
            if (wrong && !rnd(wrong)) { const int a = rnd(3); std::swap(b.lo[a], b.hi[a]); }
            if (!rnd(200)) b.hi[rnd(3)] = 0x7FFFFFFF;
            if (!rnd(200)) b.lo[rnd(3)] = 0;
            ids.push_back((uint32_t)(1 + marks + i)); qs.push_back(b);
            if (!rnd(100)) { ids.push_back(ids.back()); qs.push_back(quant(p, grid)); }     /* twice in one call */
        }
        if (ids.empty()) continue;
        for (size_t i = ids.size(); i > 1; i--) { const size_t j = (size_t)rnd((int)i); std::swap(ids[i - 1], ids[j]); std::swap(qs[i - 1], qs[j]); }
        if (rnd(2)) for (int s = 0; s < 2; s++) { side(s); vm_write32(GAINED + 4, 0); vm_write32(LOST + 4, 0); }      /* or the lists go on */
        side(0);
        step(ids, qs, !wrong, t);
    }
}

static void test_sweep()
{
    Times all;
    int worlds = 0;
    for (int marks = 0; marks <= 3; marks++)
        for (int grid : { 0, 3, 40 })
            for (double area : { 60., 900., 20000. })
                for (int few : { 0, 5 }) {
                    run(20 + rnd(500), marks, area, 80, rnd(2) ? 6 : 200, grid, 0, few, 12, all); worlds++;
                }
    run(16300, 1, 20000, 2000, 400, 0, 0, 1500, 4, all); worlds++;  /* places up to 32603: near the end of what 16 bits with a sign hold */
    printf("broadphase update: %d worlds, %d calls, %lld bodies moved, %lld pairs gained and %lld lost, lists grew %lld times, %s\n",
           worlds, all.calls, all.bodies, all.gained, all.lost, g_grown / 2, g_bad ? "DIFFERENT" : "all the same");
    Times bad;
    for (int k = 0; k < 40 && !g_bad; k++) run(5 + rnd(200), k & 3, 400, 60, 30, k % 3 * 9, 6, 0, 12, bad);
    for (int k = 0; k < 100 && !g_bad; k++) run(1 + k % 5, k & 1, 40, 60, 50, 0, 2, 0, 30, bad);
    printf("  with boxes the wrong way round: %d calls, %lld bodies, %lld pairs gained and %lld lost, %s\n", bad.calls, bad.bodies, bad.gained, bad.lost, g_bad ? "DIFFERENT" : "all the same");
    if (g_bad || g_hooks) return;
    Times gone;                                                     /* (the compare mode calls this a difference, on purpose) */
    g_forget = true;
    for (int k = 0; k < 40 && !g_bad; k++) run(20 + rnd(200), 1 + k % 3, 20000, 80, 3000, 0, 0, 0, 12, gone);
    g_forget = false;
    printf("  with markers that never knew a body they lose: %d calls, %lld bodies, %s\n", gone.calls, gone.bodies, g_bad ? "DIFFERENT" : "all the same");
    if (g_bad) return;
    printf("times, a heap of pieces that all move a little (rough, on a PC in use):\n");
    for (int n : { 700, 3800 }) for (double move : { 2., 12. }) {   /* the world's side is taken as 400 m: 164 places a metre */
        Times warm, t;
        const double r = 164 * (n < 1000 ? 6 : 12);
        run(n, 0, r, 25, move, 0, 0, 0, 3, warm);
        for (int k = 0; k < 20; k++) {
            std::vector<uint32_t> ids; std::vector<Quant> qs;
            for (int i = 0; i < n; i++) { Place& p = g_place[(size_t)i]; for (int a = 0; a < 3; a++) p.c[a] += rndf(-move, move); ids.push_back((uint32_t)(1 + i)); qs.push_back(quant(p, 0)); }
            for (int s = 0; s < 2; s++) { side(s); vm_write32(GAINED + 4, 0); vm_write32(LOST + 4, 0); }
            side(0);
            step(ids, qs, true, t);
        }
        printf("  %d bodies, up to %.0f mm a step: %.0f us lifted, %.0f us native a call; %.0f+ end points passed, %.0f pairs gained, %.0f lost\n", n, move / 164 * 1000,
               t.lifted / t.calls, t.native / t.calls, (double)t.passed / t.calls, (double)t.gained / t.calls, (double)t.lost / t.calls);
    }
    {
        Times t;                                                    /* one body among many, as in a time of impact step */
        run(3800, 0, 2000, 25, 3, 0, 0, 1, 200, t);
        printf("  one body or a few among 3800: %.2f us lifted, %.2f us native a call\n", t.lifted / t.calls, t.native / t.calls);
    }
}

/* What the native code does not take has to stay untouched: the hook says 0 and nothing has changed. */
static void test_left()
{
    int cases = 0;
    const auto left = [&](const char* what, auto&& change) {
        std::vector<Quant> q; std::vector<uint32_t> ids;
        g_place.assign(30, Place{});
        for (Place& p : g_place) { for (int a = 0; a < 3; a++) { p.c[a] = 30000 + rndf(-200, 200); p.e[a] = 30; } q.push_back(quant(p, 0)); }
        world(30, 0, 2, q);
        for (int i = 0; i < 30; i++) ids.push_back((uint32_t)(1 + i));
        for (Quant& b : q) for (int a = 0; a < 3; a++) { b.lo[a] += 50 << 15; b.hi[a] += 50 << 15; }
        ppu_context c = arguments(ids, q);
        change(c);
        copy_side();
        const ppu_context before = c;
        CHECK(ds_phys_sweep(&c, func_0123DB40) == 0, "%s: was taken", what);
        CHECK(!memcmp(&before, &c, sizeof c), "%s: registers", what);
        same_memory(what);
        cases++;
    };
    left("a max beyond the world", [](ppu_context&) { vm_write32(BOXES + 32 * 7 + 16, 0x80000000u); });
    left("an unknown node", [](ppu_context&) { vm_write32(HANDLES + 32 * 5, 31); });
    left("one list for both", [](ppu_context& c) { c.gpr[8] = c.gpr[7]; });
    left("no bodies", [](ppu_context& c) { c.gpr[6] = 0; });
    left("a body without a place", [](ppu_context&) { vm_write16(vm_read32(SAP + 0xA0) + 16 * 3 + 6, 0); });
    left("too many end points", [](ppu_context&) { vm_write32(SAP + 0xB0, 32769); });
    static std::vector<unsigned char> held(0x08000000u >> 10);      /* a line an SPU holds: hands off */
    left("a line an SPU holds", [](ppu_context&) { const uint32_t l = vm_read32(SAP + 0xB8) >> 7; held[l >> 3] = (unsigned char)(1 << (l & 7)); g_spu_coh_bits = held.data(); });
    const uint32_t l = vm_read32(SAP + 0xB8) >> 7;
    CHECK(!plain(l << 7, 4) && plain((l + 1) << 7, 1 << 20) && !plain((l - 700) << 7, 128 * 1000) && plain((l - 700) << 7, 128 * 700) && !plain((l - 700) << 7, 128 * 701), "SPU lines");
    g_spu_coh_bits = nullptr;
    CHECK(!plain(0x100, 4) && !plain(0x07FFFFFF, 2), "outside");
    printf("left to the lifted code, nothing changed: %d cases\n", cases);
}

/* ------------------------------------------------------------------------------------------------ the sort */
static const uint32_t PAIRS = 0x01180000, CMP = 0x01101100;

static uint32_t sort_world(int n, int bodies, int kind)              /* returns the address of the pairs */
{
    fresh();
    vm_write32(FIXED - 0xA90 + 0, CMP); vm_write32(CMP, 0x011DC480); vm_write32(CMP + 4, FIXED);
    std::vector<uint32_t> handle;
    for (int i = 0; i < bodies; i++) {                              /* handle -> collidable -> body, over signed offsets of a byte */
        const uint32_t body = alloc(0x200) + 0x40;
        const uint32_t coll = body + 0x10 + 16 * (uint32_t)rnd(3), h = coll + 0x20 + 16 * (uint32_t)rnd(3);
        vm_write8(h + 5, (uint8_t)(coll - h)); vm_write8(coll + 0x18, (uint8_t)(rnd(20) ? 1 : 2)); vm_write8(coll + 0x10, (uint8_t)(body - coll));
        vm_write32(body + 0xC0, rnd(10) ? (uint32_t)rnd(1 << 20) : rnd());         /* negative ones too */
        handle.push_back(h);
    }
    const uint32_t d = alloc(8 * (uint32_t)n + 8);
    for (int i = 0; i < n; i++) {
        const int a = kind == 1 ? i * bodies / n : kind == 2 ? (n - 1 - i) * bodies / n : kind == 3 ? 0 : rnd(bodies);
        vm_write32(d + 8 * (uint32_t)i, handle[(size_t)a]); vm_write32(d + 8 * (uint32_t)i + 4, handle[(size_t)(kind == 3 ? 0 : rnd(bodies))]);
    }
    vm_write32(PAIRS, d); vm_write32(PAIRS + 4, (uint32_t)n);
    return d;
}

static void test_sort()
{
    int lists = 0; long long pairs = 0;
    double us[2] = {};
    for (int k = 0; k < 400 && !g_bad; k++) {
        const int n = k < 60 ? k : 1 + rnd(k < 380 ? 900 : 6000), which = k & 1, off = which ? 0xD70 : 0xD78;
        const uint32_t d = sort_world(n, 1 + rnd(k % 3 ? 400 : 4), k % 7 < 3 ? 0 : k % 7 - 3);
        copy_side();
        ppu_context c[2];
        for (int s = 0; s < 2; s++) {
            side(s);
            c[s] = fresh_ctx();
            const auto t0 = std::chrono::steady_clock::now();
            if (!s || g_hooks) {                                   /* the lines of func_011DE908 on a frame of its size */
                c[s].gpr[1] = STACK - 0x2000;
                vm_write32(FIXED - 0xA90, CMP);                     /* below what copy_side copies */
                vm_write64(c[s].gpr[1] + (uint32_t)off, PAIRS);
                (!s ? which ? func_0FFF0002 : func_0FFF0001 : which ? func_0FFF0012 : func_0FFF0011)(&c[s]);
                while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(&c[s]); }
            } else {
                const ppu_context before = c[s];
                CHECK(ds_phys_sort(&c[s], d, n, CMP) == (n > 1), "sort: the answer");
                CHECK(!memcmp(&before, &c[s], sizeof before), "sort: registers");
            }
            us[s] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
        same_memory("sort");
        for (int i = 1; i < n; i++) CHECK(pair_key(vm_read32(d + 8 * (uint32_t)i - 8), vm_read32(d + 8 * (uint32_t)i - 4)) <= pair_key(vm_read32(d + 8 * (uint32_t)i), vm_read32(d + 8 * (uint32_t)i + 4)), "sort: out of order");
        lists++; pairs += n;
    }
    printf("sort: %d lists, %lld pairs, %s; %.3f us lifted, %.3f us native a pair\n", lists, pairs, g_bad ? "DIFFERENT" : "all the same", us[0] / (double)pairs, us[1] / (double)pairs);
}

/* ------------------------------------------------------------------------------------------------ the compare mode */
static int g_fault;
static void sweep_wrong(ppu_context* c)                             /* the lifted function, with one thing changed after it */
{
    func_0123DB40(c);
    const uint32_t nodes = vm_read32(SAP + 0xA0);
    const auto bump = [](uint32_t ea) { vm_write32(ea, vm_read32(ea) + 1); };
    if (g_fault == 0) bump(nodes + 16 * 9);
    if (g_fault == 1) bump(vm_read32(SAP + 0xC4) + 40);
    if (g_fault == 2) bump(GAINED + 4);
    if (g_fault == 3) bump(vm_read32(LOST) + 8 * vm_read32(LOST + 4) - 4);
    if (g_fault == 4) vm_write32(MARKS + 8, vm_read32(MARKS + 8) - 1);
    if (g_fault == 5) { const uint32_t p = vm_read32(GAINED), a = vm_read32(p), b = vm_read32(p + 4); vm_write32(p, b); vm_write32(p + 4, a); }
}
static void sort_wrong(ppu_context* c)
{
    const uint32_t d = (uint32_t)c->gpr[3];
    func_011DDB58(c);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); }
    vm_write32(d + 12, vm_read32(d + 12) + 32);
}

static void test_compare()
{
    int runs = 0;
    for (g_fault = 0; g_fault < 6; g_fault++) for (int wrong = 0; wrong < 2; wrong++) for (int k = 0; k < 4; k++) {
        std::vector<Quant> q; std::vector<uint32_t> ids;
        g_place.assign(120, Place{});
        for (Place& p : g_place) { for (int a = 0; a < 3; a++) { p.c[a] = 30000 + rndf(-200, 200); p.e[a] = 40; } q.push_back(quant(p, 0)); }
        world(120, 1, 1, q);
        const uint32_t e = MARKS;                                   /* this marker has to be passed: put a body inside, by moving all of them over it */
        for (int i = 0; i < 120; i++) { ids.push_back((uint32_t)(2 + i)); Place& p = g_place[(size_t)i]; for (int a = 0; a < 3; a++) p.c[a] += rndf(-60, 60); if (i % 3 == 0) p.c[0] = rndf(0, 65000); q[(size_t)i] = quant(p, 0); }
        ppu_context c = arguments(ids, q);
        const unsigned long long before = g_count[SWEEP].bad;
        CHECK(ds_phys_sweep(&c, wrong ? sweep_wrong : func_0123DB40) == 1, "compare: not done");
        CHECK(vm_read32(GAINED + 4) > 20 && vm_read32(LOST + 4) > 20 && (int32_t)vm_read32(e + 8) >= 0, "compare: too few pairs");
        CHECK(g_count[SWEEP].bad - before == (unsigned)wrong, "compare: %s (%d)", wrong ? "a made fault not found" : "a difference where there is none", g_fault);
        runs++;
    }
    for (int wrong = 0; wrong < 2; wrong++) for (int k = 0; k < 10; k++) {
        const uint32_t d = sort_world(50, 40, 0);
        ppu_context c = fresh_ctx();
        const unsigned long long before = g_count[SORT].bad;
        g_sort_reference = wrong ? sort_wrong : func_011DDB58;
        CHECK(ds_phys_sort(&c, d, 50, CMP) == 1 && g_count[SORT].bad - before == (unsigned)wrong, "compare sort: %s", wrong ? "a made fault not found" : "a difference where there is none");
        runs++;
    }
    printf("compare mode: %d runs, every made fault found and no other\n", runs);
}

int main(int argc, char** argv)
{
    const int what = argc > 1 ? atoi(argv[1]) : 1;
    for (auto& m : g_mem) if (!(m = (uint8_t*)calloc(1, 0x08000000u))) return 2;
#ifdef LIFT_OPT
    for (uint32_t p = 0; p < 1u << 20; p++) ppu_pgcls[p] = p < 0x10 || p >= 0x08000000u >> 12 ? 3 : 0;
#endif
    if (what == 1) { test_sweep(); test_sort(); }
    if (what == 2) test_compare();
    if (what == 3) test_left();
    if (what == 6) {
        g_hooks = true;
        test_sweep(); test_sort();
        for (int i = 0; i < NSWITCH; i++) CHECK(g_count[i].calls > 300 && !g_count[i].bad && !g_count[i].lifted, "through the hooks: %s", kWhat[i]);
    }
    if (what == 4 || what == 5) {
        const uint32_t d = sort_world(9, 9, 0);
        ppu_context c = fresh_ctx();
        copy_side();
        CHECK(ds_phys_sort(&c, d, 9, CMP) == 0, "switch: the sort is off");
        c.gpr[6] = 0;
        CHECK(ds_phys_sweep(&c, func_0123DB40) == 0, "switch: nothing to move");
        same_memory("switches");
    }
    if (g_bad) fprintf(stderr, "%d checks failed\n", g_bad);
    return g_bad != 0;
}
