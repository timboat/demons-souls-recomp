/* The unit test of project/ds_break_native.cpp (NOTES fix 373), run by test_break_native.py. Two copies of a made-up guest memory: the
 * program's own lifted functions work on one, the native code on the other, and the results must be the same bytes.
 * No game runs and no game data is read; the lifted functions come from the build folder of whoever runs this. Names and addresses of the
 * program are the US ones here; for another disc's code test_break_native.py puts in that disc's before it builds this.
 *   argument 1 = native against lifted, 2 = the compare mode itself, 3 = only the queue (needs no lifted code) */
#include "../../project/ds_break_native.cpp"
#include <algorithm>
#include <chrono>
#include <limits>
#include <map>

#ifndef QUEUE_ONLY
#define QUEUE_ONLY 0
#endif

/* ------------------------------------------------------------------------------------------------ a small guest */
extern "C" {
uint8_t* vm_base; int vm_inline_ok = 1, vm_inline_st_ok = 1; uint32_t ppu_vm_size = 0x08000000u, ppu_hle_inject_base = 0x07FF0000u;
uint32_t g_barrier_sync_watch, g_null_sweep_hi; const unsigned char* g_spu_coh_bits;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
int ppu_vmx_fma = 1;                                              /* ppu_vmx.h: this PC has FMA */
#ifdef LIFT_OPT                                                   /* the memory model and the call end of tools/lift_opt.py's copy */
uint8_t ppu_pgcls[1u << 20];
void ppu_drain_slow(void* c) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
#endif
void ds_toc_check(void*) {}
void ds_break_count_queue(ppu_context*) {}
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
uint32_t vm_read32(uint64_t a) { outside(a); }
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

static uint8_t* g_mem[2];
static uint32_t g_top[2];
static int g_side;
static void side(int s) { g_side = s; vm_base = g_mem[s]; }
static uint32_t alloc(uint32_t n) { const uint32_t p = g_top[g_side]; g_top[g_side] += (n + 31) & ~31u; if (g_top[g_side] > 0x07000000u) { fprintf(stderr, "made-up memory full\n"); abort(); } return p; }
static void fresh() { memset(g_mem[0], 0, 0x07100000u); g_top[0] = g_top[1] = 0x02000000u; side(0); }
static void copy_side() { memcpy(g_mem[1], g_mem[0], 0x07100000u); g_top[1] = g_top[0]; }
static void wf(uint32_t ea, float f) { vm_write32(ea, bits(f)); }

static uint64_t g_seed = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return (uint32_t)(g_seed >> 16); }
static int rnd(int n) { return (int)(rnd() % (uint32_t)n); }
static float rndf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() & 0xFFFFFF) / 16777216.0f; }

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { if (g_bad++ < 20) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)

static void grow(uint32_t l, uint32_t cap, uint32_t elem)          /* func_01099730 / func_01099810 */
{
    const uint32_t old = vm_read32(l), n = vm_read32(l + 4), to = alloc(cap * elem);
    memcpy(vm_base + to, vm_base + old, n * elem);
    memset(vm_base + old, 0xEE, n * elem);                         /* nobody may read the old place again */
    vm_write32(l, to); vm_write32(l + 8, (vm_read32(l + 8) & 0x40000000u) | cap);
}
static void grow_one(uint32_t l, uint32_t elem) { const uint32_t n = vm_read32(l + 4); grow(l, n ? 2 * n : 1, elem); }
/* calls into another module: they leave the caller's r2 on the stack, and the caller takes it back from there */
void func_0117F548(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); grow_one((uint32_t)c->gpr[3], (uint32_t)c->gpr[4]); }
void func_01180A68(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); grow((uint32_t)c->gpr[3], (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]); }
void func_0117F948(ppu_context* c) { vm_write64(c->gpr[1] + 0x28, c->gpr[2]); }

static std::vector<uint64_t> g_heard[2];
static std::vector<uint32_t> g_pushed;
static int g_wrong_answer;                                         /* the filter's answer to the call with this number is turned round */
extern "C" void ps3_indirect_call(ppu_context* c)
{
    const uint32_t f = (uint32_t)c->ctr;
    CHECK((c->gpr[1] & 15) == 0, "stack not aligned");
    if (f == 0x01099730 || f == 0x01099810) CHECK((uint32_t)c->gpr[2] == 0x01000000u + 0xFFFE1494u, "a list grows with the r2 of another module: %08X", (uint32_t)c->gpr[2]);
    if (f == 0x01099730) grow_one((uint32_t)c->gpr[3], (uint32_t)c->gpr[4]);
    else if (f == 0x01099810) grow((uint32_t)c->gpr[3], (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]);
#if !QUEUE_ONLY
    else if (f == 0x0131A590) { func_0131A590(c); while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
    else if (f == 0x7800) c->gpr[3] = vm_read32((uint32_t)c->gpr[3] + 4);                               /* the kind of a constraint */
    else if (f == 0x001CAD70 || f == 0x001CAD78 || f == 0x0102F478) {
        const uint32_t out = (uint32_t)c->gpr[3];
        if (f == 0x0102F478) func_0102F478(c); else if (f == 0x001CAD70) func_001CAD70(c); else func_001CAD78(c);
        while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); }
        if (f != 0x001CAD78 && g_wrong_answer && !--g_wrong_answer) vm_write8(out, !vm_read8(out));
    }
#endif
    else if (f >= 0x7700 && f < 0x7800) {                          /* a pair listener: may use every volatile register */
        g_heard[g_side].push_back(c->gpr[3] << 32 | (uint32_t)c->gpr[4]);
        g_heard[g_side].push_back(f); g_heard[g_side].push_back(c->gpr[1]); g_heard[g_side].push_back(c->gpr[2]);
        for (int r = 3; r <= 12; r++) c->gpr[r] = 0xBAD0BAD0u;
    } else if (f == 0x001E79E0) {                                  /* the push: once, and the flag is set */
        const uint32_t q = (uint32_t)c->gpr[3], o = (uint32_t)c->gpr[4], fl = vm_read32(o + 4);
        CHECK(!(fl & 0x8000u), "pushed twice");
        vm_write32(o + 4, fl | 0x8000u);
        const uint32_t e = vm_read32(q + 0x10); vm_write32(e, o); vm_write32(q + 0x10, e + 4);
        g_pushed.push_back(o);
    } else { fprintf(stderr, "call of %08X\n", f); abort(); }
}

static ppu_context fresh_ctx()
{
    ppu_context c; memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) c.gpr[i] = 0x1111000000000000ull * (uint64_t)(i & 7) + (uint64_t)i;
    c.gpr[1] = 0x01F00000; c.gpr[2] = 0x01000000; c.gpr[13] = 0x01010000; c.lr = 0x12345678; c.cr = 0x24242424;
    return c;
}
/* what every caller counts on: the stack, the module, the return address and the registers a function has to keep */
static void same_abi(const ppu_context& a, const ppu_context& b, const char* what)
{
    for (int i = 0; i < 32; i++) if (i < 3 || i > 12) if (i) CHECK(a.gpr[i] == b.gpr[i], "%s: r%d", what, i);
    CHECK(a.lr == b.lr, "%s: lr", what);
}

#if !QUEUE_ONLY
/* ------------------------------------------------------------------------------------------------ the broadphase */
static const uint32_t SAP = 0x01100000, PAIRLIST = 0x01101000, BODIES = 0x01102000, BOXES = 0x01103000, MARKS = 0x01110000, TOC = 0x01000000;

static void world_start(int marks)
{
    fresh();
    const uint32_t table = 0x01200000, field[6] = { 8, 10, 0, 4, 2, 6 };
    for (int i = 0; i < 6; i++) vm_write32(table + 4 * (uint32_t)i, field[i]);
    for (int i = 0; i < 32; i++) vm_write32(table + 0x100 + 4 * (uint32_t)i, 1u << i);
    for (int i = 0; i < 4; i++) { wf(table + 0x200 + 4 * (uint32_t)i, 65532.f); wf(table + 0x210 + 4 * (uint32_t)i, 0.f); wf(table + 0x220 + 4 * (uint32_t)i, 65536.f); }
    vm_write32(TOC + 0x50, table); vm_write32(TOC + 0x54, table + 0x100);
    vm_write32(TOC + 0x94, table + 0x200); vm_write32(TOC + 0x9C, table + 0x210); vm_write32(TOC + 0x98, table + 0x220);
    for (int i = 0; i < 4; i++) {
        wf(SAP + 0x40 + 4 * (uint32_t)i, 500.f - .05f); wf(SAP + 0x50 + 4 * (uint32_t)i, 500.f + .05f); wf(SAP + 0x60 + 4 * (uint32_t)i, 65.536f);
    }
    const uint32_t tm = 0x01201000;                                /* the thread's memory, with room and not at its base */
    vm_write32((uint32_t)(0x01010000 - 28100), tm); vm_write32(tm + 0x18, 0x01300000); vm_write32(tm + 0x10, 0x01300100); vm_write32(tm + 0x1C, 0x01E00000);
    /* node 0 is the world's; then the markers: somewhere on x, the whole world on y and z */
    const uint32_t nodes = alloc(16 * 8);
    vm_write32(SAP + 0xA0, nodes); vm_write32(SAP + 0xA4, 1 + (uint32_t)marks); vm_write32(SAP + 0xA8, 0x80000008u);
    std::vector<uint32_t> x = { 0 };
    for (int m = 1; m <= marks; m++) { const uint32_t at = (uint32_t)rnd(30000) & ~1u; x.push_back(at << 16 | (uint32_t)m); x.push_back((at + 1 + 2 * (uint32_t)rnd(16000)) << 16 | (uint32_t)m); }
    x.push_back(0xFFFF0000u);
    std::sort(x.begin(), x.end());
    for (int a = 0; a < 3; a++) {
        const uint32_t l = SAP + 0xAC + 12 * (uint32_t)a, p = alloc(4 * 16);
        const std::vector<uint32_t> v = a ? std::vector<uint32_t>{ 0, 0xFFFF0000u } : x;
        vm_write32(l, p); vm_write32(l + 4, (uint32_t)v.size()); vm_write32(l + 8, 16);
        for (size_t i = 0; i < v.size(); i++) {
            vm_write32(p + 4 * (uint32_t)i, v[i]);
            vm_write16(nodes + 16 * (v[i] & 0xFFFF) + field[2 * a + (v[i] >> 16 & 1)], (uint16_t)i);
        }
    }
    vm_write32(SAP + 0xD0, (uint32_t)marks); vm_write32(SAP + 0xD8, MARKS);
    for (int m = 1; m <= marks; m++) {
        const uint32_t e = MARKS + 16 * (uint32_t)(m - 1);
        vm_write16(e, (uint16_t)m); vm_write32(e + 4, alloc(4)); vm_write32(e + 8, 0); vm_write32(e + 12, 2);
        vm_write32(nodes + 16 * (uint32_t)m + 12, 16 * (uint32_t)(m - 1) | 1);
        vm_write16(nodes + 16 * (uint32_t)m + 4, 1); vm_write16(nodes + 16 * (uint32_t)m + 6, 1);
    }
    vm_write32(PAIRLIST, alloc(8 * 4)); vm_write32(PAIRLIST + 4, 0); vm_write32(PAIRLIST + 8, 0x80000004u);
}

static void same_list(uint32_t la, uint32_t lb, uint32_t elem, const char* what)
{
    side(0); const uint32_t a = vm_read32(la), na = vm_read32(la + 4), ca = vm_read32(la + 8);
    side(1); const uint32_t b = vm_read32(lb), nb = vm_read32(lb + 4), cb = vm_read32(lb + 8);
    CHECK(na == nb && ca == cb, "%s: %u of %08X, native %u of %08X", what, na, ca, nb, cb);
    CHECK(na != nb || !memcmp(g_mem[0] + a, g_mem[1] + b, na * elem), "%s: other contents", what);
}

struct Times { double lifted = 0, native = 0; int n = 0; long long pairs = 0; };

static void batches(int upto, int marks, float where, float size, int grid, int fixed_n, int sync, std::map<int, Times>* t)
{
    world_start(marks);
    copy_side();
    int nodes = 1 + marks;
    uint32_t handles = 0x04000000;
    while (nodes < upto) {
        const int n = fixed_n ? fixed_n : rnd(10) ? 1 + rnd(64) : 64;
        const float cx = rndf(-where, where), cz = rndf(-where, where);
        for (int s = 0; s < 2; s++) {
            side(s);
            vm_write32(PAIRLIST + 4, 0);
            vm_write32(0x01104000, BODIES); vm_write32(0x01104004, (uint32_t)n); vm_write32(0x01104010, BOXES); vm_write32(0x01104014, (uint32_t)n);
        }
        for (int i = 0; i < n; i++) {
            float lo[3] = { cx + rndf(-size, size), rndf(0, 1.5f), cz + rndf(-size, size) }, hi[3];
            for (int a = 0; a < 3; a++) { if (grid) lo[a] = (float)(int)(lo[a] * (float)grid) / (float)grid; hi[a] = lo[a] + (grid ? .25f : rndf(.05f, .6f)); }
            if (!rnd(40)) hi[1] = 1e30f;                           /* out of the world */
            if (!rnd(40)) lo[0] = -1e30f;
            if (!rnd(60)) for (int a = 0; a < 3; a++) hi[a] = lo[a];
            if (!rnd(50)) {                                        /* rare values; the min stays below the max */
                typedef std::numeric_limits<float> L;
                const int a = rnd(3);
                switch (rnd(5)) {
                case 0: lo[a] = hi[a] = L::quiet_NaN(); break;
                case 1: lo[a] = hi[a] = f32(0xFFA12345u); break;    /* a signalling NaN with a sign */
                case 2: lo[a] = -L::infinity(); hi[a] = L::infinity(); break;
                case 3: lo[a] = -0.0f; hi[a] = 0.0f; break;
                case 4: lo[a] = -L::denorm_min(); hi[a] = L::min() / 2; break;
                }
            }
            for (int s = 0; s < 2; s++) {
                side(s);
                vm_write32(BODIES + 4 * (uint32_t)i, handles);
                for (int a = 0; a < 3; a++) { wf(BOXES + 32 * (uint32_t)i + 4 * (uint32_t)a, lo[a]); wf(BOXES + 32 * (uint32_t)i + 16 + 4 * (uint32_t)a, hi[a]); }
            }
            handles += 0x20;
        }
        ppu_context c[2];
        double us[2];
        for (int s = 0; s < 2; s++) {
            side(s);
            c[s] = fresh_ctx();
            c[s].gpr[3] = SAP; c[s].gpr[4] = 0x01104000; c[s].gpr[5] = 0x01104010; c[s].gpr[6] = PAIRLIST;
            const auto t0 = std::chrono::steady_clock::now();
            if (!s) func_01242970(&c[s]);
            else CHECK(ds_brk_batch_add(&c[s], func_01242970) == 1, "left to the lifted code");
            us[s] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
        same_abi(c[0], c[1], "batch add");
        side(0);
        if (t) { Times& q = (*t)[nodes < 500 ? 500 : nodes < 1000 ? 1000 : nodes < 2000 ? 2000 : nodes < 4000 ? 4000 : 8000]; q.lifted += us[0]; q.native += us[1]; q.n++; q.pairs += vm_read32(PAIRLIST + 4); }
        nodes += n;
        same_list(SAP + 0xA0, SAP + 0xA0, 16, "nodes");
        for (uint32_t a = 0; a < 3; a++) same_list(SAP + 0xAC + 12 * a, SAP + 0xAC + 12 * a, 4, "end points");
        same_list(PAIRLIST, PAIRLIST, 8, "pairs");
        for (int m = 0; m < marks; m++) same_list(MARKS + 16 * (uint32_t)m + 4, MARKS + 16 * (uint32_t)m + 4, 2, "a marker's list");
        CHECK(!memcmp(g_mem[0] + 0x04000000, g_mem[1] + 0x04000000, handles - 0x04000000), "the bodies' node numbers");
        side(0); CHECK((int)vm_read32(SAP + 0xA4) == nodes, "number of nodes");
        if (g_bad) return;
        (void)sync;
    }
}

/* Boxes the wrong way round. A new one: the lifted code does it and nothing has changed. An old one: no pair may be lost. */
static void test_wrong_boxes()
{
    const auto add = [](uint32_t n, float x0, int bad) {
        vm_write32(PAIRLIST + 4, 0);
        vm_write32(0x01104000, BODIES); vm_write32(0x01104004, n); vm_write32(0x01104010, BOXES); vm_write32(0x01104014, n);
        const uint32_t first = vm_read32(SAP + 0xA4);
        for (uint32_t i = 0; i < n; i++) {
            vm_write32(BODIES + 4 * i, 0x04000000 + 32 * (first + i));
            for (uint32_t a = 0; a < 3; a++) { const float v = rndf(0, 3); wf(BOXES + 32 * i + 4 * a, v + x0); wf(BOXES + 32 * i + 16 + 4 * a, v + x0 + rndf(.1f, 1)); }
        }
        if (bad == 1) wf(BOXES + 32 * 3 + 16, std::numeric_limits<float>::quiet_NaN());
        if (bad == 2) wf(BOXES + 32 * 3 + 16, -20.f);
        ppu_context c = fresh_ctx();
        c.gpr[3] = SAP; c.gpr[4] = 0x01104000; c.gpr[5] = 0x01104010; c.gpr[6] = PAIRLIST;
        return ds_brk_batch_add(&c, func_01242970);
    };
    for (int bad = 1; bad <= 2; bad++) {
        world_start(0); CHECK(add(20, 40, 0) == 1, "wrong box: a good batch was left");
        copy_side();
        CHECK(add(20, 40, bad) == 0, "wrong box: a new box the wrong way round was taken");
        CHECK(!memcmp(g_mem[0] + SAP, g_mem[1] + SAP, 0x1000) && !memcmp(g_mem[0] + 0x04000000, g_mem[1] + 0x04000000, 0x1000), "wrong box: something changed");
    }
    int pairs = 0;
    for (int k = 0; k < 60; k++) {
        world_start(0);
        add(60, 0, 0);
        const uint32_t x = vm_read32(SAP + 0xAC), nodes = vm_read32(SAP + 0xA0), sick = 1 + (uint32_t)rnd(60);
        const uint32_t i = vm_read16(nodes + 16 * sick + 8), j = vm_read16(nodes + 16 * sick + 10);     /* this world's table: x min, x max */
        const uint32_t pi = vm_read32(x + 4 * i), pj = vm_read32(x + 4 * j);
        CHECK((pi & 0xFFFF) == sick && (pj & 0xFFFF) == sick, "wrong box: the test looks in the wrong place");
        vm_write32(x + 4 * i, (pi & 0xFFFE0000u) | (pj & 0x1FFFFu)); vm_write32(x + 4 * j, (pj & 0xFFFE0000u) | (pi & 0x1FFFFu));       /* first the max, then the min */
        CHECK(add(40, 0, 0) == 1, "wrong box: an old one stopped the batch");
        const uint32_t now = vm_read32(SAP + 0xA0), n = vm_read32(SAP + 0xA4), pd = vm_read32(PAIRLIST), np = vm_read32(PAIRLIST + 4);
        std::map<uint64_t, int> got;
        for (uint32_t q = 0; q < np; q++) { const uint32_t a = vm_read32(pd + 8 * q), b = vm_read32(pd + 8 * q + 4); got[(uint64_t)std::min(a, b) << 32 | std::max(a, b)]++; }
        for (uint32_t b = 61; b < n; b++) for (uint32_t a = 1; a < b; a++) {        /* every pair, worked out the plain way */
            if (a == sick) continue;
            bool hit = true;
            for (uint32_t f : { 8u, 0u, 2u }) {                    /* min of x, y, z; max = 2, 4, 4 further */
                const uint32_t g = f == 8 ? 10 : f + 4;
                hit = hit && vm_read16(now + 16 * a + f) <= vm_read16(now + 16 * b + g) && vm_read16(now + 16 * b + f) <= vm_read16(now + 16 * a + g);
            }
            const uint32_t ha = vm_read32(now + 16 * a + 12), hb = vm_read32(now + 16 * b + 12);
            const auto it = got.find((uint64_t)std::min(ha, hb) << 32 | std::max(ha, hb));
            CHECK((it != got.end() ? it->second : 0) == (int)hit, "wrong box: bodies %u and %u: %d pairs, should be %d", a, b, it != got.end() ? it->second : 0, hit);
            pairs += hit;
        }
        if (g_bad) return;
    }
    printf("boxes the wrong way round: a new one is left to the lifted code, an old one costs no pair (%d pairs counted the plain way)\n", pairs);
}

static void test_batches()
{
    int worlds = 0;
    for (int marks = 0; marks <= 3; marks++)
        for (int grid : { 0, 1, 4 })                               /* on a grid many end points are equal */
            for (float where : { 0.5f, 6.f, 60.f }) { batches(700, marks, where, 3.f, grid, 0, 1, nullptr); worlds++; }
    for (int n = 1; n <= 64; n++) { batches(n * 3 + 2, n & 1, 2.f, 1.5f, n % 3, n, 1, nullptr); worlds++; }
    std::map<int, Times> t;
    batches(8000, 0, 60.f, 4.f, 0, 64, 1, &t);
    printf("broadphase batch add: %d worlds of up to 700 bodies and one of 8000, %s\n", worlds, g_bad ? "DIFFERENT" : "all the same");
    for (auto& q : t) printf("  up to %d bodies: %d batches of 64, %lld pairs, %.1f us lifted, %.1f us native each\n", q.first, q.second.n, q.second.pairs, q.second.lifted / q.second.n, q.second.native / q.second.n);
}

static void add_wrong(ppu_context* c)                              /* the lifted function, with one thing changed after it */
{
    const uint32_t pairs = (uint32_t)c->gpr[6];
    static int n;
    func_01242970(c);
    const int what = n++ % 5;
    if (what == 0) { const uint32_t p = vm_read32(SAP + 0xA0) + 16 * (vm_read32(SAP + 0xA4) - 1); vm_write16(p + 2, (uint16_t)(vm_read16(p + 2) + 1)); }
    if (what == 1) { const uint32_t p = vm_read32(SAP + 0xB8) + 4; vm_write16(p, (uint16_t)(vm_read16(p) + 2)); }
    if (what == 2) vm_write32(pairs + 4, vm_read32(pairs + 4) + 1);
    if (what == 3) { const uint32_t l = MARKS + 4; vm_write32(l + 4, vm_read32(l + 4) - 1); }
    if (what == 4) vm_write32(0x04000000, 0);
}

static void compare_batches()
{
    int runs = 0;
    for (int wrong = 0; wrong < 2; wrong++) {
        for (int k = 0; k < 10; k++) {
            world_start(1);
            vm_write16(vm_read32(SAP + 0xAC) + 4, 2); vm_write16(vm_read32(SAP + 0xAC) + 8, 0xFFFD);       /* the marker over everything */
            vm_write32(0x01104000, BODIES); vm_write32(0x01104004, 40); vm_write32(0x01104010, BOXES); vm_write32(0x01104014, 40);
            for (uint32_t i = 0; i < 40; i++) {
                vm_write32(BODIES + 4 * i, 0x04000000 + 32 * i);
                for (uint32_t a = 0; a < 3; a++) { const float v = rndf(0, 2); wf(BOXES + 32 * i + 4 * a, v); wf(BOXES + 32 * i + 16 + 4 * a, v + .5f); }
            }
            ppu_context c = fresh_ctx();
            c.gpr[3] = SAP; c.gpr[4] = 0x01104000; c.gpr[5] = 0x01104010; c.gpr[6] = PAIRLIST;
            const unsigned long long before = g_count[BATCHADD].bad;
            CHECK(ds_brk_batch_add(&c, wrong ? add_wrong : func_01242970) == 1, "compare: not done");
            CHECK(vm_read32(PAIRLIST + 4) > 20, "compare: too few pairs");
            CHECK(g_count[BATCHADD].bad - before == (unsigned)wrong, "compare: %s, run %d", wrong ? "a made fault not found" : "a difference where there is none", k);
            runs++;
        }
    }
    printf("compare mode, broadphase: %d runs, every made fault found and no other\n", runs);
}

/* ------------------------------------------------------------------------------------------------ the pair filter */
static bool g_joints; static uint32_t g_filter = 0x01400008;        /* the game's filter, or the list */
static void pair_world(int npairs)
{
    fresh();
    const uint32_t f = 0x01400000, opd = 0x01400800;
    vm_write32(f + 8, kFilterVtable); vm_write32(kFilterVtable + 8, opd); vm_write32(opd, kFilterSlot); vm_write32(opd + 4, TOC);
    for (uint32_t i = 0; i < 64; i++) vm_write64(f + 0x30 + 8 * i, (uint64_t)rnd() << 40 ^ (uint64_t)rnd() << 20 ^ rnd());
    for (uint32_t i = 0; i < 64; i++) {
        const uint32_t l = 0x01401000 + 0x40 * i;
        vm_write32(0x01400C00 + 4 * i, l); vm_write32(l, l + 0x10); vm_write32(l + 0x18, l + 0x20); vm_write32(l + 0x20, 0x7700 + i); vm_write32(l + 0x24, TOC);
    }
    for (uint32_t i = 0; i < 40; i++) {                            /* bodies */
        const uint32_t b = 0x01410000 + 0x200 * i, c = b + 0x10, h = c + 0x20, ud = 0x01420000 + 0x40 * i;
        vm_write8(h + 4, (uint8_t)(1 + rnd(3))); vm_write8(h + 5, (uint8_t)-0x20);
        vm_write8(c + 0x18, (uint8_t)rnd(4)); vm_write8(c + 0x10, (uint8_t)-0x10);
        vm_write32(c + 0x1C, (uint32_t)rnd(4) << 24 | (uint32_t)rnd(4) << 6 | (uint32_t)rnd(64) | (uint32_t)rnd(65536) << 8);
        if (rnd(4)) vm_write32(b + 0xC, ud);
        if (rnd(4)) vm_write32(ud, ud + 0x10);
        vm_write32(ud + 0x18, (uint32_t)rnd(3));
    }
    /* the list of a map: the filter for joined bodies, then the game's */
    const uint32_t l = 0x01400A00, j = 0x01400A80, op = 0x01400B00;
    vm_write32(l + 8, kListVtable); vm_write32(kListVtable + 8, op); vm_write32(op, kListSlot); vm_write32(op + 4, TOC);
    vm_write32(j, kJoinVtable); vm_write32(kJoinVtable + 0x10, op + 8); vm_write32(op + 8, kJoinSlot); vm_write32(op + 12, TOC);
    vm_write32(f, kFilterVtable - 0x34); vm_write32(kFilterVtable - 0x34 + 0x10, op + 16); vm_write32(op + 16, kFilterSlot + 8); vm_write32(op + 20, TOC);
    vm_write32(l + 0x30, l + 0x40); vm_write32(l + 0x34, 2); vm_write32(l + 0x40, j); vm_write32(l + 0x44, f);
    if (g_joints) for (uint32_t i = 0; i < 40; i++) {              /* constraints: some gone, some contacts (kind 11) */
        const uint32_t k = 0x01440000 + 0x40 * i, a = 0x01410000 + 0x200 * (uint32_t)rnd(12), b = 0x01410000 + 0x200 * (uint32_t)rnd(12), vt = 0x01445000;
        vm_write32(vt + 0x14, vt + 0x20); vm_write32(vt + 0x20, 0x7800); vm_write32(vt + 0x24, TOC);
        vm_write32(k + 0xC, k + 0x20); vm_write32(k + 0x20, vt); vm_write32(k + 0x24, rnd(3) ? (uint32_t)rnd(11) : 11u);
        vm_write32(k + 0x14, a); vm_write32(k + 0x18, b); vm_write8(a + 0x28, 1);
        const uint32_t own = 0x01450000 + ((a - 0x01410000) << 2), refs = 0x01460000 + (b - 0x01410000);
        vm_write32(a + 0x98, own); vm_write32(own + 0x30 * vm_read16(a + 0x9C), rnd(8) ? k : 0); vm_write16(a + 0x9C, (uint16_t)(vm_read16(a + 0x9C) + 1));
        vm_write32(b + 0xA0, refs); vm_write32(refs + 4 * vm_read32(b + 0xA4), k); vm_write32(b + 0xA4, vm_read32(b + 0xA4) + 1);
    }
    for (int i = 0; i < npairs; i++) for (uint32_t k = 0; k < 2; k++) vm_write32(0x01430000 + 8 * (uint32_t)i + 4 * k, 0x01410000 + 0x200 * (uint32_t)rnd(g_joints && i & 1 ? 12 : 40) + 0x30);
}
static ppu_context pair_ctx(int n)
{
    ppu_context c = fresh_ctx();
    c.gpr[3] = 0x01400C00; c.gpr[4] = 0x01430000; c.gpr[5] = (uint64_t)(int64_t)n; c.gpr[6] = g_filter;
    return c;
}
static void test_pairs(bool list)
{
    g_filter = list ? 0x01400A08 : 0x01400008; g_joints = list;
    const unsigned long long asked = g_asked;
    size_t yes = 0; int all = 0; double us[2] = { 0, 0 };
    for (int k = 0; k < 60; k++) {
        const int n = k == 0 ? 0 : 1 + rnd(400);
        pair_world(n);
        copy_side();
        ppu_context c[2];
        for (int s = 0; s < 2; s++) {
            side(s); g_heard[s].clear(); c[s] = pair_ctx(n);
            const auto t0 = std::chrono::steady_clock::now();
            if (!s) func_015C1CD0(&c[s]); else CHECK(ds_brk_pairs(&c[s]) == 1, "pair filter: left to the lifted code");
            us[s] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
        CHECK(g_heard[0] == g_heard[1], "pair filter: other listeners called");
        same_abi(c[0], c[1], "pair filter");
        yes += g_heard[0].size() / 4; all += n;
    }
    CHECK(yes > 1000 && (int)yes < all - 1000, "pair filter: %d of %d is no test", (int)yes, all);
    if (list) CHECK(g_asked > asked + 100, "pair filter: %d joined pairs is no test", (int)(g_asked - asked)); else CHECK(g_asked == asked, "pair filter: asked");
    printf("pair filter%s: %d pairs, %d may collide, %s; %.3f us lifted, %.3f us native each\n", list ? " in a list" : "", all, (int)yes, g_bad ? "DIFFERENT" : "all the same", us[0] / all, us[1] / all);
    /* another filter class: the lifted code does it */
    pair_world(5); vm_write32(list ? 0x01400A80 : 0x01400008, 0x01400900);
    ppu_context c = pair_ctx(5);
    CHECK(ds_brk_pairs(&c) == 0, "pair filter: an unknown filter was taken");
    if (!list) return;
    pair_world(5); vm_write32(0x01400A80 + 0x34, 0x01400000); c = pair_ctx(5);
    CHECK(ds_brk_pairs(&c) == 0, "pair filter: a filter behind the one for joined bodies was taken");
    pair_world(5); vm_write32(0x01400A00 + 0x34, 5); c = pair_ctx(5);
    CHECK(ds_brk_pairs(&c) == 0, "pair filter: a long list was taken");
}
static void compare_pairs(bool list)
{
    g_filter = list ? 0x01400A08 : 0x01400008; g_joints = list;
    const unsigned long long calls = g_count[PAIRS].calls, bad = g_count[PAIRS].bad;
    for (int k = 0; k < 20; k++) { pair_world(300); ppu_context c = pair_ctx(300); g_heard[0].clear(); CHECK(ds_brk_pairs(&c) == 1, "compare pairs"); }
    CHECK(g_count[PAIRS].bad == bad && g_count[PAIRS].calls == calls + 20, "compare pairs: %llu differ", g_count[PAIRS].bad.load());
    g_wrong_answer = 77; pair_world(300); ppu_context c = pair_ctx(300);
    CHECK(ds_brk_pairs(&c) == 1 && g_count[PAIRS].bad == bad + 1, "compare pairs: a made fault not found");
    printf("compare mode, pair filter: 21 runs, the made fault found and no other\n");
}

/* ------------------------------------------------------------------------------------------------ the clone's set-up */
static ppu_context clone_world(int flag, int n)
{
    fresh();
    const uint32_t t = 0x01500000, table = 0x01501000, self = 0x01502000, sys = 0x01503000, tm = 0x01504000;
    vm_write32(TOC + ds_r2<-0x7BA4>(), t); vm_write32(t - kClone.steps, table);
    wf(t - kClone.half, .5f); wf(t - kClone.four, 4.f); wf(t - kClone.tenth, .1f); wf(t - kClone.fifth, .2f);
    if (DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN) {                /* these programs read the four keys, the others have them in the code */
        vm_write32(t - 0x7F34, 0x3FA0D97C); vm_write32(t - 0x7F28, 0x40400000); vm_write32(t - 0x7F18, 0x41490FDB); vm_write32(t - 0x7F08, 0x41F00000);
    }
    std::vector<float> v(256);
    for (float& f : v) f = rnd(3) ? rndf(0, 60) : (float)rnd(40);
    if (!rnd(3)) for (int i = 0; i < 8; i++) v[(size_t)rnd(256)] = i & 1 ? 3.0f : 30.0f;                    /* the very keys */
    if (!rnd(6)) for (float& f : v) f = rnd(2) ? 0.f : 1.f;                                                 /* all below them */
    if (!rnd(6)) for (float& f : v) f = 1000.f + f;                                                         /* all above */
    std::sort(v.begin(), v.end());
    for (uint32_t i = 0; i < 256; i++) wf(table + 4 * i, v[i]);
    vm_write32(self + 0x10, tm); vm_write32(self + 0x14, sys);
    vm_write32(sys + 8, 0x01505000); vm_write32(sys + 0xC, (uint32_t)n); vm_write32(tm + 8, 0x01506000);
    for (uint32_t i = 0; i < (uint32_t)n; i++) {
        const uint32_t b = 0x01600000 + 0x220 * i, m = 0x01700000 + 0x220 * i;
        vm_write32(0x01505000 + 4 * i, b); vm_write32(0x01506000 + 4 * i, m);
        for (uint32_t k = 0; k < 0x220; k += 4) { vm_write32(b + k, rnd()); vm_write32(m + k, rnd()); }
        vm_write8(b + 0xD8, (uint8_t)rnd(9));
        static const uint32_t rare[] = { 0, 0x80000000u, 0x7F61B1E6u /* 3e38 */, 1, 0x807FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC12345u, 0x7FA12345u };
        vm_write32(m + 0x58, rnd(4) ? bits(rndf(0, 1)) : rare[rnd(10)]);
    }
    ppu_context c = fresh_ctx();
    c.gpr[3] = self; c.gpr[4] = 0xAABB0000u | 13; c.gpr[5] = 0xCCDD0000u | 14; c.gpr[6] = 0x7700u | (uint32_t)flag;
    return c;
}
static void test_clone()
{
    int bodies = 0; double us[2] = { 0, 0 };
    for (int k = 0; k < 200; k++) {
        const int n = k < 2 ? 0 : 1 + rnd(60);
        ppu_context c[2]; c[0] = c[1] = clone_world(k & 1, n);
        copy_side();
        for (int s = 0; s < 2; s++) {
            side(s);
            const auto t0 = std::chrono::steady_clock::now();
            if (!s) func_001E19F8(&c[s]); else CHECK(ds_brk_clone_setup(&c[s], func_001E19F8) == 1, "clone: left to the lifted code");
            us[s] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
        same_abi(c[0], c[1], "clone");
        CHECK(!memcmp(g_mem[0] + 0x01500000, g_mem[1] + 0x01500000, 0x300000), "clone: other contents (run %d, %d bodies)", k, n);
        bodies += n;
    }
    printf("clone set-up: 200 runs, %d bodies, %s; %.3f us lifted, %.3f us native a body\n", bodies, g_bad ? "DIFFERENT" : "all the same", us[0] / bodies, us[1] / bodies);
    ppu_context c = clone_world(1, 5); vm_write32(0x01503018, 1);
    CHECK(ds_brk_clone_setup(&c, func_001E19F8) == 0, "clone: a system with constraints was taken");
    c = clone_world(0, 5); vm_write32(0x01503030, 1);
    CHECK(ds_brk_clone_setup(&c, func_001E19F8) == 0, "clone: a system with phantoms was taken");
}
static void clone_wrong(ppu_context* c) { func_001E19F8(c); for (uint32_t i = 0; i < 30; i++) vm_write8(0x01600000 + 0x220 * i + 0x18C, 0xFE); }
static void compare_clone()
{
    for (int k = 0; k < 20; k++) { ppu_context c = clone_world(k & 1, 30); CHECK(ds_brk_clone_setup(&c, func_001E19F8) == 1, "compare clone"); }
    CHECK(g_count[CLONE].bad == 0, "compare clone: %llu differ", g_count[CLONE].bad.load());
    ppu_context c = clone_world(1, 30); ds_brk_clone_setup(&c, clone_wrong);
    CHECK(g_count[CLONE].bad == 1, "compare clone: a made fault not found");
    printf("compare mode, clone set-up: 21 runs, the made fault found and no other\n");
}
#endif

/* ------------------------------------------------------------------------------------------------ the queue */
static const uint32_t QUEUE = 0x01800000, VEC = 0x01801000;
static std::vector<uint32_t> g_flushed;
static void flush(ppu_context* c)                                  /* what func_001E80F8 does with the queue, in short */
{
    const uint32_t q = (uint32_t)c->gpr[3];
    for (uint32_t p = vm_read32(q + 0xC); p != vm_read32(q + 0x10); p += 4) {
        const uint32_t o = vm_read32(p);
        g_flushed.push_back(o);
        if (!o) continue;
        const uint32_t sys = vm_read32(o + 0x14), n = vm_read32(sys + 0xC), b = vm_read32(sys + 8), st = vm_read32(o + 0x18);
        for (uint32_t i = 0; i < n; i++) vm_write32(vm_read32(b + 4 * i) + 8, (vm_read32(st + 8 * i + 4) & 0xC000u) == 0x8000u);
        vm_write32(o + 4, vm_read32(o + 4) & 7);
    }
    vm_write32(q + 0x10, vm_read32(q + 0xC));
}
static uint32_t object(int n, bool want, bool there, uint32_t more = 0, uint32_t runs = 0x001DFD58)
{
    const uint32_t o = alloc(0x40), table = alloc(0x10), entry = alloc(8), sys = alloc(0x40), list = alloc(4 * (uint32_t)n), st = alloc(8 * (uint32_t)n);
    vm_write32(o, table); vm_write32(table + 8, entry); vm_write32(entry, runs);         /* its class: the function the queue calls */
    vm_write32(o + 4, 0xC000u | more | 5); vm_write32(o + 0x14, sys); vm_write32(o + 0x18, st); vm_write32(sys + 8, list); vm_write32(sys + 0xC, (uint32_t)n);
    for (uint32_t i = 0; i < (uint32_t)n; i++) { const uint32_t b = alloc(0x20); vm_write32(list + 4 * i, b); vm_write32(b + 8, there); vm_write32(st + 8 * i + 4, want ? 0x8000u : 0); }
    return o;
}
static void queue(std::initializer_list<uint32_t> v) { for (uint32_t o : v) { const uint32_t e = vm_read32(QUEUE + 0x10); vm_write32(e, o); vm_write32(QUEUE + 0x10, e + 4); } }
static int one_step()
{
    ppu_context c = fresh_ctx(); c.gpr[3] = QUEUE;
    const ppu_context before = c;
    g_flushed.clear(); g_pushed.clear();
    const int r = ds_brk_queue(&c, flush);
    if (!r) flush(&c);
    same_abi(before, c, "queue");
    return r;
}
static void step_is(float s) { uint32_t w; memcpy(&w, &s, 4); vm_write32(0x018C8DB4, w); }
static void test_queue()                                           /* DES_BREAK_SPREAD=200, steps of 1/60 s */
{
    typedef std::vector<uint32_t> V;
    const auto reset = [] { fresh(); step_is(1.0f / 60); vm_write32(QUEUE + 4, 1); vm_write32(QUEUE + 0xC, VEC); vm_write32(QUEUE + 0x10, VEC); };
    reset();                                                       /* 300 waiting: all at once */
    uint32_t a = object(150, true, false), b = object(150, true, false);
    queue({ a, 0, b });
    CHECK(one_step() == 0 && g_flushed == V({ a, 0, b }), "queue: 300 pieces were held back");
    reset(); step_is(1.0f / 120);                                  /* at 120 steps a second half as many a step */
    a = object(100, true, false); b = object(100, true, false);
    queue({ a, b });
    CHECK(one_step() == 1 && g_flushed == V({ a }) && g_pushed == V({ b }) && one_step() == 0 && g_flushed == V({ b }), "queue: 120 fps");
    reset();                                                       /* eight objects of 100: two a step while more than 300 wait */
    V o; for (int i = 0; i < 8; i++) o.push_back(object(100, true, false));
    const uint32_t gone = object(100, false, true), system = object(50, true, false, 0x1000), rest = object(100, false, false);
    queue({ o[0], o[1], o[2], gone, 0, o[3], system, o[4], rest, o[5], o[6], o[7] });
    CHECK(one_step() == 1 && g_flushed == V({ o[0], o[1], gone, 0, system, rest }), "queue: first step");
    CHECK(g_pushed == V({ o[2], o[3], o[4], o[5], o[6], o[7] }), "queue: held");
    CHECK(vm_read32(o[3] + 4) == 0xC005u, "queue: flags of a held object");
    const uint32_t late = object(100, true, false);                /* broken in the meantime: after those that wait */
    queue({ late });
    CHECK(one_step() == 1 && g_flushed == V({ o[2], o[3] }) && g_pushed == V({ o[4], o[5], o[6], o[7], late }), "queue: second step");
    CHECK(one_step() == 1 && g_flushed == V({ o[4], o[5] }) && g_pushed == V({ o[6], o[7], late }), "queue: third step");
    CHECK(one_step() == 0 && g_flushed == V({ o[6], o[7], late }), "queue: 300 left, all at once");
    CHECK(one_step() == 0 && g_flushed.empty(), "queue: empty");
    reset();                                                       /* one object larger than the budget goes in whole */
    a = object(700, true, false); b = object(30, true, false);
    queue({ a, b });
    CHECK(one_step() == 1 && g_flushed == V({ a }) && one_step() == 0 && g_flushed == V({ b }), "queue: a large object");
    reset();                                                       /* entries of another class have other fields: not read, never held back */
    const uint32_t other = object(100, true, false, 0, 0x001DE550); a = object(200, true, false); b = object(200, true, false);
    vm_write32(vm_read32(other + 0x14) + 8, 0xD0000000u); vm_write32(vm_read32(other + 0x14) + 0xC, 0x01800000u);
    CHECK(waiting(other).add == 0 && waiting(other).other, "queue: another class was read as pieces");
    reset(); vm_write32(QUEUE + 4, 0); queue({ a });
    ppu_context c = fresh_ctx(); c.gpr[3] = QUEUE;
    CHECK(ds_brk_queue(&c, flush) == 0, "queue: no world");
    printf("queue: whole objects, in order, removals at once\n");
}

int main(int argc, char** argv)
{
    const int what = argc > 1 ? atoi(argv[1]) : 1;
    for (auto& m : g_mem) if (!(m = (uint8_t*)calloc(1, 0x08000000u))) return 2;
#ifdef LIFT_OPT
    for (uint32_t p = 0; p < 1u << 20; p++) ppu_pgcls[p] = p < 0x10 || p >= 0x08000000u >> 12 ? 3 : 0;
#endif
    if (what == 3) test_queue();
#if !QUEUE_ONLY
    if (what == 1) { test_batches(); test_wrong_boxes(); test_pairs(false); test_pairs(true); test_clone(); }
    if (what == 2) { compare_batches(); compare_pairs(false); compare_pairs(true); compare_clone(); }
    if (what == 1 && !g_bad) {                                     /* a line an SPU holds: hands off */
        std::vector<unsigned char> held(0x08000000u >> 10);
        world_start(0);
        vm_write32(0x01104000, BODIES); vm_write32(0x01104004, 1); vm_write32(0x01104010, BOXES); vm_write32(0x01104014, 1); vm_write32(BODIES, 0x04000000);
        const uint32_t line = vm_read32(SAP + 0xA0) >> 7; held[line >> 3] = (unsigned char)(1 << (line & 7));
        vm_inline_st_ok = 1; g_spu_coh_bits = held.data();
        CHECK(!plain(line << 7, 4) && plain((line + 1) << 7, 4096) && !plain((line - 40) << 7, 128 * 100) && plain((line - 40) << 7, 128 * 40), "SPU lines");
        g_spu_coh_bits = nullptr;
        CHECK(!plain(0x100, 4) && !plain(0x07FFFFFF, 2), "outside");
    }
#endif
    if (g_bad) fprintf(stderr, "%d checks failed\n", g_bad);
    return g_bad != 0;
}
