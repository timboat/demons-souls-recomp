// Check of project/ds_fx_native.cpp (NOTES fixes 377, 395) against the two lifted functions it stands in for, on made-up data and
// without the game. test_fx_native.py takes the lifted functions out of port/recompiled, builds and runs this.
// For any disc: the header of the lifted code defines DS_DISC, the addresses come from project/ds_disc.h, and the names of the lifted
// functions, which follow from them, as FN_... on the command line. The memory is made up; the numbers lie where that disc's code
// looks for them, and everything beside them is filled with one that belongs nowhere:
// 42 itself among the numbers, a pointer to it beside the pointers.
//
// Every case is an emitter with up to 60 particles, now and then 250: curves of all twelve known classes and of one unknown class, plain
// and sorted order, the vector unit's NJ bit on and off, and now and then odd numbers (zeros of both signs, denormals,
// infinities, NaNs), times before the first one, division by 0. It starts from the same memory three times: the lifted
// code, the native code, the compare mode. Afterwards the memory and the registers a caller may rely on must be equal.
// A native form that never runs would have no differences either: counted are the emitters it leaves to the lifted code, and for each of the
// twelve classes the calls of its lifted function, which the native form needs only now and then.
//
// Usage: fx_native_check [cases, default 20000] [seed]. "OK ..." and 0, or the first differences and 1.
#include <math.h>
#include <chrono>
#define ds_fx_billboards native_fx_billboards              // the lifted code gets the check's own ds_..., see asked()
#define ds_fx_billboards_own native_fx_billboards_own
#include "../../project/ds_fx_native.cpp"
#undef ds_fx_billboards
#undef ds_fx_billboards_own

uint8_t* vm_base;
int ppu_vmx_fma = 1;
extern "C" {
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
int vm_inline_ok = 1, vm_inline_st_ok = 1;
uint32_t ppu_vm_size = 0x02000000u, ppu_hle_inject_base = 0x01F00000u, g_barrier_sync_watch, g_null_sweep_hi;
const unsigned char* g_spu_coh_bits;
uint64_t g_ppu_resv_filter[PPU_RESV_FILTER_WORDS];
uint8_t ppu_pgcls[1u << 20];
void ds_toc_check(void*) { printf("a TOC the game does not have\n"); exit(1); }
void ppu_drain_slow(void* ctx) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); } }
unsigned long long ps3_qpc_us(void)
{ return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}
static uint64_t slow_stores;
extern "C" uint8_t (vm_read8)(uint64_t a) { return vm_base[(uint32_t)a]; }
extern "C" uint16_t (vm_read16)(uint64_t a) { uint16_t v; memcpy(&v, vm_base + (uint32_t)a, 2); return __builtin_bswap16(v); }
extern "C" uint32_t (vm_read32)(uint64_t a) { uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); }
extern "C" uint64_t (vm_read64)(uint64_t a) { uint64_t v; memcpy(&v, vm_base + (uint32_t)a, 8); return __builtin_bswap64(v); }
extern "C" void (vm_write8)(uint64_t a, uint8_t v) { slow_stores++; vm_base[(uint32_t)a] = v; }
extern "C" void (vm_write16)(uint64_t a, uint16_t v) { slow_stores++; v = __builtin_bswap16(v); memcpy(vm_base + (uint32_t)a, &v, 2); }
extern "C" void (vm_write32)(uint64_t a, uint32_t v) { slow_stores++; v = __builtin_bswap32(v); std::atomic_thread_fence(std::memory_order_seq_cst); __atomic_store_n((uint32_t*)(vm_base + (uint32_t)a), v, __ATOMIC_RELEASE); }
extern "C" void (vm_write64)(uint64_t a, uint64_t v) { slow_stores++; v = __builtin_bswap64(v); memcpy(vm_base + (uint32_t)a, &v, 8); }

static void wr(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); __atomic_store_n((uint32_t*)(vm_base + a), v, __ATOMIC_RELEASE); }

// ---- where things are ----
enum : uint32_t {
    TOC = DS.toc_fx, K = 0x0191A288, K2 = 0x01900000, K3 = 0x01908000, YOUNG = 0x01C5A570,
    CLASSES = 0x018BD000, STACK = 0x00200000, STACK_N = 0x10000,
    WIN = 0x00300000, WIN_N = 0x60000,
    SELF = WIN + 0x100, MA = WIN + 0x400, MB = WIN + 0x480, CURVES = WIN + 0x1000, LISTS = WIN + 0xC000, VERTEX = WIN + 0x20000, SORT = WIN + 0x500,
};
// Asia and Japan 1.00: the numbers stand elsewhere behind their pointers. Written down here once more, not taken from the native code
constexpr bool EARLY = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN;
// ---- random ----
static uint64_t rng_s = 0x2545F4914F6CDD1Dull;
static uint64_t rnd() { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17; return rng_s; }
static uint32_t rn(uint32_t n) { return (uint32_t)((rnd() >> 16) % n); }
static bool one_in(uint32_t n) { return rn(n) == 0; }
static int wild_now;                                       // how many in 256 numbers are odd ones
static float unit() { return (float)(rnd() >> 40) / 16777216.0f; }
static uint32_t rf(float lo, float hi, bool endless = true)
{
    if ((int)rn(256) < wild_now) {
        static const uint32_t S[] = { 0, 0x80000000, 1, 0x80000001, 0x007FFFFF, 0x00800000, 0x80800000, 0x20000000, 0x9F000000, 0x7FC00000, 0xFFC12345, 0x7F800001,
                                      0x7F800000, 0xFF800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x4F000000, 0xCF000000, 0x5F000000 };
        if (endless && one_in(4)) return (uint32_t)rnd();
        if (one_in(4)) return rn(2) << 31 | rn(40) << 23 | rn(1 << 23);
        return S[rn(endless ? sizeof S / 4 : 12)];
    }
    return bits(lo + (hi - lo) * unit());
}

// ---- the curves' classes: a table of functions, each a pointer to { code, TOC } ----
static uint32_t class_of(int what, int kind) { return CLASSES + 0x200 * (uint32_t)(what * 5 + kind); }
enum : uint32_t { UNKNOWN_FN = 0x01390000 };
static void func_unknown(ppu_context* ctx, bool colour)    // a class the native code does not know
{
    const uint32_t obj = (uint32_t)ctx->gpr[colour ? 4 : 3], at = (uint32_t)ctx->gpr[colour ? 6 : 5];
    const float x = ffrom((vm_read32)(at)), y = x * 0.75f + (float)(obj & 0xFF);
    if ((uint32_t)ctx->gpr[2] != TOC) { printf("an unknown curve with another TOC\n"); exit(1); }
    if (colour) for (uint32_t i = 0; i < 4; i++) (vm_write32)((uint32_t)ctx->gpr[3] + 4 * i, bits(y / (float)(8 + i)));
    ctx->fpr[1] = y; if (!colour) ctx->gpr[3] = (uint64_t)(int64_t)to_i32(y);
    for (int r = 4; r < 13; r++) ctx->gpr[r] = 0xDEAD0000DEADull;
    for (int r = 2; r < 14; r++) ctx->fpr[r] = 1e30;
    ctx->ctr = 0x5A5A; ctx->cr = (ctx->cr & 0x00FFF000u) | 0x5A000A5A;
}
static long unknown_calls;
static uint64_t curve_calls[3][4];
static uint64_t did_it[2], left_it[2];                     // [with a matrix]; 0 from the native form: the lifted body runs
static int asked(bool own, int did) { (did ? did_it : left_it)[own]++; return did; }
extern "C" int ds_fx_billboards(ppu_context* c) { return asked(false, native_fx_billboards(c)); }
extern "C" int ds_fx_billboards_own(ppu_context* c) { return asked(true, native_fx_billboards_own(c)); }
extern "C" void ps3_indirect_call(ppu_context* ctx)
{
    switch ((uint32_t)ctx->ctr) {
    case DS.fx_addr: FN_PLAIN(ctx); break;
    case DS.fx_own: FN_OWN_MATRIX(ctx); break;
#define F(w, k) case DS.curve[w][k]: curve_calls[w][k]++; FN_CURVE_##w##k(ctx); break;
    F(0, 0) F(0, 1) F(0, 2) F(0, 3) F(1, 0) F(1, 1) F(1, 2) F(1, 3) F(2, 0) F(2, 1) F(2, 2) F(2, 3)
    case UNKNOWN_FN: unknown_calls++; func_unknown(ctx, false); break;
    case UNKNOWN_FN + 8: unknown_calls++; func_unknown(ctx, true); break;
    default: printf("a call of 0x%08X\n", (uint32_t)ctx->ctr); exit(1);
    }
}
static void tables()
{
    const uint32_t NONE = K + 0x140 - (K & 15);           // what nobody may read: 42, and before the four pointers one to 42 42 42 42
    for (uint32_t i = 0; i < 4; i++) wr(NONE + 4 * i, 0x42280000);
    for (uint32_t i = 0x7E40; i > 0x7D90; i -= 4) wr(K - i, 0x42280000);
    for (uint32_t i = 0x7F90; i > 0x7EC0; i -= 4) { wr(K2 - i, 0x42280000); wr(K3 - i, 0x42280000); }
    wr(K - 0x7E14 + (EARLY ? 0x2C : 0), NONE);
    static const struct { uint32_t off, v; } T[] = { { 0x7E30, 0x3F800000 }, { 0x7E28, 0x447FC000 }, { 0x7E20, 0x43FF8000 }, { 0x7E18, 0x437F0000 }, { 0x7E00, 0xC0490FDB },
        { 0x7DF8, 0x40C90FDB }, { 0x7DF0, 0x40490FDB }, { 0x7DE0, 0x3F000000 }, { 0x7DD8, 0xBF000000 }, { 0x7DD0, 0 }, { 0x7DE8, 0x3FE00000 }, { 0x7DE4, 0 },
        { 0x7E10, K + 0x100 }, { 0x7E04, YOUNG }, { 0x7E0C, K + 0x110 - (K & 15) }, { 0x7E08, K + 0x120 - (K & 15) } };
    // 0x2C nearer there, and 0x24 behind the double at 0x7DE8, which that code does not have
    for (auto& t : T) if (!EARLY || t.off > 0x7DE8) wr(K - t.off + (EARLY ? 0x2C : 0), t.v); else if (t.off <= 0x7DE0) wr(K - t.off + 0x24, t.v);
    static const float C[4] = { 1.0f, -0.49538f, 0.0388f, -0.00092f }, S[4] = { 1.0f, -0.16652f, 0.00821f, -0.00016f };   // of the game's kind
    for (uint32_t i = 0; i < 4; i++) { wr(K + 0x110 - (K & 15) + 4 * i, bits(C[i])); wr(K + 0x120 - (K & 15) + 4 * i, bits(S[i])); }
    wr(K + 0x100, 0x3F000000); wr(YOUNG, 0);
    wr(TOC + 0x2434, K); wr(TOC + 0x23E8, K2); wr(TOC + 0x23BC, K3);
    const uint32_t A = EARLY ? 0x2C : 0;
    wr(K2 - 0x7F18 + A, 0); wr(K2 - 0x7F20 + A, 0x3F000000); wr(K2 - 0x7F28 + A, 0x447A0000); wr(K2 - (EARLY ? 0x7F24 : 0x7F48), 0x3F800000); wr(K3 - (EARLY ? 0x7F0C : 0x7F78), 0x3F800000);
    for (int w = 0; w < 3; w++) for (int k = 0; k < 5; k++) {
        const uint32_t c = class_of(w, k);
        wr(c + 0x20, c + 0x100); wr(c + 0x100, k < 4 ? CURVE_FN[w][k] : w == COLOUR ? UNKNOWN_FN + 8 : UNKNOWN_FN); wr(c + 0x104, TOC);
    }
}

// ---- one made-up emitter ----
static uint32_t heap;
static uint32_t take(uint32_t n, uint32_t align) { heap = (heap + align - 1) & ~(align - 1); const uint32_t a = heap; heap += n; if (heap > WIN + 0x8000) { printf("curves too long\n"); exit(1); } return a; }
// the speed curve has no two equal times: a division by 0 makes the speed, then the angle endless; known: no unknown class
static uint32_t make_curve(int what, float lo, float hi, bool simple, bool speed = false, bool known = false)
{
    const int kind = simple || known ? (int)rn(4) : (int)rn(5);
    const uint32_t n = simple ? 2 + rn(6) : one_in(40) ? 33 + rn(4) : 1 + rn(8), obj = take(16, 4), t = take(4 * n, 4), v = take((what == COLOUR ? 16 : 4) * n, what == COLOUR ? 16 : 4);
    wr(obj, class_of(what, kind)); wr(obj + 4, t); wr(obj + 8, v); wr(obj + 12, n);
    float at = one_in(16) && !simple ? 0.3f : 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        wr(t + 4 * i, (int)rn(256) < wild_now ? rf(0, 3) : bits(at));
        if (speed || !one_in(20)) at += 0.05f + unit();
        if (what == COLOUR) for (uint32_t c = 0; c < 4; c++) wr(v + 16 * i + 4 * c, rf(lo, hi));
        else wr(v + 4 * i, what == WHOLE ? rn(64) : rf(lo, hi));
    }
    return obj;
}
static ppu_context make(bool simple, uint32_t count)
{
    ppu_context c; memset((void*)&c, 0, sizeof c);
    for (int i = 14; i < 32; i++) { c.gpr[i] = rnd(); c.fpr[i] = unit(); }
    for (int i = 0; i < 32; i++) for (int b = 0; b < 2; b++) c.vr[i].d[b] = rnd();
    c.gpr[0] = rnd(); c.gpr[11] = rnd(); c.gpr[12] = rnd();
    c.gpr[1] = STACK + STACK_N - 0x800; c.gpr[2] = TOC; c.lr = 0x01482474; c.cr = (uint32_t)rnd(); c.ctr = rnd();
#ifndef CHECK_NO_NJ                                        // lift_opt.py's vscr pass takes NJ as 0
    c.vscr = one_in(3) ? VMX_NJ : 0;
#endif
    wild_now = simple ? 0 : one_in(3) ? 1 + (int)rn(6) : 0;
    const bool tiny = !simple && one_in(20);               // sums that are denormals
    const uint32_t n = count ? count : one_in(20) ? 0 : 1 + rn(one_in(6) ? 250 : 60), first = one_in(3) ? rn(40) : 0, total = first + n + 40;
    for (uint32_t i = 0; i < 0x140; i += 4) wr(SELF + i, (uint32_t)rnd());
    for (uint32_t i = 0; i < 16; i++) { wr(MA + 4 * i, rf(-1, 1)); wr(MB + 4 * i, rf(-1, 1)); }
    heap = CURVES;
    const bool endless = one_in(2);                        // births at infinity
    uint32_t at = LISTS;
    const auto floats = [&](uint32_t words, float lo, float hi, bool endless) { const uint32_t a = at; for (uint32_t i = 0; i < words; i++) wr(at + 4 * i, rf(lo, hi, endless)); at = (at + 4 * words + 15) & ~15u; return a; };
    vm_base[SELF + 0x34] = one_in(3); vm_base[SELF + 0xDC] = one_in(2);
    wr(SELF + 0x28, one_in(2)); wr(SELF + 0x70, rf(0, 6, false)); wr(SELF + 0x74, tiny ? rf(1e-38f, 9e-38f) : rf(0.1f, 3)); wr(SELF + 0x78, tiny ? rf(1e-38f, 9e-38f) : rf(0.1f, 3));
    const uint32_t cols = !simple && one_in(20) ? 0 : 1 + rn(8), rows = 1 + rn(8);
    wr(SELF + 0xD8, rf(-1, 4)); wr(SELF + 0xF0, wild_now && one_in(4) ? rf(-1, 1) : bits(1.0f / (float)(cols + !cols))); wr(SELF + 0xF4, wild_now && one_in(4) ? rf(-1, 1) : bits(1.0f / (float)rows)); wr(SELF + 0xF8, cols);
    wr(SELF + 0x100, !simple && one_in(20) ? 0 : cols * rows);
    wr(SELF + 0xB0, tiny ? floats(4 * total, -5e-38f, 5e-38f, true) : floats(4 * total, -200, 200, true)); wr(SELF + 0xB4, floats(total, -1, 7, endless));
    wr(SELF + 0x110, floats(total, 0.5f, 2, true)); wr(SELF + 0x11C, floats(total, 0.5f, 2, true)); wr(SELF + 0x138, floats(total, -9, 9, false));
    wr(SELF + 0x104, at); for (uint32_t i = 0; i < total; i++) wr(at + 4 * i, rn(40));
    at += 4 * total;
    wr(SELF + 0x13C, at); for (uint32_t i = 0; i < total; i++) vm_base[at + i] = one_in(2);
    wr(SELF + 0xEC, make_curve(WHOLE, 0, 0, simple)); wr(SELF + 0x10C, make_curve(NUMBER, 0.1f, 4, simple)); wr(SELF + 0x118, make_curve(NUMBER, 0.1f, 4, simple));
    wr(SELF + 0x108, make_curve(COLOUR, simple ? 0.0f : -0.2f, 1.5f, simple));
    if (!simple && one_in(4)) for (uint32_t i = 0; i < total; i++) {        // on and beside the ends of the circle
        static const uint32_t E[] = { 0x40490FDB, 0x40490FDC, 0x40490FDA, 0xC0490FDB, 0xC0490FDC, 0xC0490FDA, 0x40C90FDB, 0xC0C90FDB, 0x80000000 };
        if (one_in(2)) wr(rd(SELF + 0x138) + 4 * i, E[rn(9)]);
    }
    // an angle far away takes the lifted loop forever (on the console, too): its curve gets ordinary numbers
    const int w = wild_now; wild_now = 0; wr(SELF + 0x124, make_curve(NUMBER, -3, 3, simple, true, endless)); wild_now = w;
    wr(SELF + 0x130, one_in(6) ? rd(SELF + 0x70) : rf(0, 6, false));
    c.gpr[3] = SELF; c.gpr[4] = VERTEX + 4 * rn(4); c.gpr[5] = MA; c.gpr[6] = MB; c.gpr[7] = first; c.gpr[8] = (uint64_t)((int64_t)(first + n) - 1);
    if (!simple && one_in(50)) c.gpr[4] = LISTS + 0x40 - n * VERTS;        // the last vertices over the first places: the lifted code's
    if (one_in(2)) {                                       // the sorted list
        c.gpr[9] = 1;
        wr(SELF + 0x20, SORT + 0x100 - 0x53000); wr(SORT + 0x124, SORT + 0x200); wr(SORT + 0x128, SORT + 0x200 + 8 * n);
        for (uint32_t i = 0; i < n; i++) { wr(SORT + 0x200 + 8 * i, simple ? n - 1 - i : rn(total)); wr(SORT + 0x204 + 8 * i, (uint32_t)rnd()); }
    }
    return c;
}

// The least number of n cases a form must do whose share of them is `real`: that, less five times what chance makes of it. A share of 1 has none
static uint64_t least(uint64_t n, double real) { const double m = real * (double)n - 5.0 * sqrt((double)n * real * (1.0 - real)); return m > 0 ? (uint64_t)ceil(m) : 0; }
// The real shares, measured over seeds: emitters left to the lifted code [with a matrix][with odd numbers]; and calls of a class's lifted
// function in the native form for one in the lifted form (a time before the first one, more than 32 values), in all twelve the same but for
// chance, which is in the emitters and not in the single calls: 0.8 / sqrt(cases), taken five times.
static const double LEFT[2][2] = { { 0.013, 0.36 }, { 0.014, 0.40 } };
static double CURVE_MOST(long cases) { return 0.061 + 5 * 0.8 / sqrt((double)cases); }
static const char* const CURVE_NAME[3] = { "number", "whole number", "colour" };

static long bad;
static void call(bool own, ppu_context* c) { if (own) FN_OWN_MATRIX(c); else FN_PLAIN(c); drain(c); }
int main(int argc, char** argv)
{
    const long cases = argc > 1 ? atol(argv[1]) : 20000;
    if (argc > 2) rng_s = strtoull(argv[2], nullptr, 0) | 1;
    vm_base = (uint8_t*)calloc(1, 0x02000000);
    static uint8_t s0[WIN_N], s1[WIN_N], s2[WIN_N];
    tables();
    long particles = 0, owns = 0;
    static const char* const NAME[3] = { "lifted", "native", "compare mode" };
    uint64_t left[2] = { 0, 0 }, of[2][2] = {}, alone[2][2] = {}, compared[2][2] = {};      // [with a matrix][odd numbers]
    uint64_t by_lifted[3][4] = {}, by_native[3][4] = {};                                     // calls of the curves for the emitters the native form did
    for (long k = 0; k < cases; k++) {
        const ppu_context in = make(false, 0);
        const bool own = one_in(2);
        const bool odd = wild_now != 0;
        owns += own; of[own][odd]++;
        uint64_t in_lifted[3][4];
        particles += in.gpr[9] ? (rd(SORT + 0x128) - rd(SORT + 0x124)) / 8 : (long)(in.gpr[8] - in.gpr[7] + 1);
        memcpy(s0, vm_base + WIN, WIN_N);
        for (int mode = 0; mode < 3; mode++) {
            if (mode) memcpy(vm_base + WIN, s0, WIN_N);
            g_mode = mode;
            const uint64_t l0 = g_left, d0 = g_differ, n0 = g_calls, did = did_it[own], gave = left_it[own];
            uint64_t c0[3][4]; memcpy(c0, curve_calls, sizeof c0);
            ppu_context c = in;
            call(own, &c);
            if (mode == 0) for (int i = 0; i < 12; i++) in_lifted[i / 4][i % 4] = curve_calls[i / 4][i % 4] - c0[i / 4][i % 4];
            if (mode == 1 && did_it[own] == did + 1 && left_it[own] == gave) {
                alone[own][odd]++;
                for (int i = 0; i < 12; i++) { by_lifted[i / 4][i % 4] += in_lifted[i / 4][i % 4]; by_native[i / 4][i % 4] += curve_calls[i / 4][i % 4] - c0[i / 4][i % 4]; }
            }
            if (mode == 2) compared[own][odd] += g_calls == n0 + 1 && g_left == l0;
            memcpy(mode ? s2 : s1, vm_base + WIN, WIN_N);
            if (mode && memcmp(s1, s2, WIN_N)) {
                uint32_t o = 0; while (s1[o] == s2[o]) o++;
                o &= ~3u;
                if (bad++ < 10) printf("DIFF case %ld%s, %s: window + 0x%X (vertices at 0x%X) lifted %08X, now %08X\n", k, own ? " with a matrix" : "", NAME[mode], o, VERTEX - WIN, be32(s1 + o), be32(s2 + o));
            }
            bool abi = c.gpr[1] == in.gpr[1] && c.gpr[2] == in.gpr[2] && c.gpr[3] == 1 && c.lr == in.lr && ((c.cr ^ in.cr) & 0x00FFF000u) == 0 && c.vscr == in.vscr;
            for (int r = 14; r < 32; r++) abi = abi && c.gpr[r] == in.gpr[r] && c.fpr[r] == in.fpr[r];
            for (int r = 20; r < 32; r++) abi = abi && !memcmp(&c.vr[r], &in.vr[r], 16);
            if (!abi && bad++ < 10) printf("DIFF case %ld, %s: a register the caller keeps\n", k, NAME[mode]);
            if (mode == 2 && g_differ != d0 && bad++ < 10) printf("DIFF case %ld: the compare mode counts a difference\n", k);
            if (mode == 2) left[wild_now != 0] += g_left - l0;
        }
        memcpy(vm_base + WIN, s1, WIN_N);
    }
    // a native form that never runs has no differences either
    if (g_calls != (uint64_t)cases) { printf("DIFF: the native form was asked in %llu of %ld cases\n", (unsigned long long)g_calls, cases); bad++; }
    for (int own = 0; own < 2; own++) for (int odd = 0; odd < 2; odd++) for (int mode = 1; mode < 3; mode++) {
        const uint64_t n = of[own][odd], d = (mode == 1 ? alone : compared)[own][odd], min = least(n, 1 - LEFT[own][odd]);
        if (d < min) { printf("DIFF: billboards%s, %s numbers: %s only %llu of %llu emitters, at least %llu are right; the lifted code did the others\n", own ? " with a matrix" : "", odd ? "odd" : "ordinary", mode == 1 ? "switched on, the native form did" : "the compare mode compared", (unsigned long long)d, (unsigned long long)n, (unsigned long long)min); bad++; }
    }
    for (int i = 0; i < 12; i++) {
        const uint64_t n = by_native[i / 4][i % 4], l = by_lifted[i / 4][i % 4];
        if ((double)n <= CURVE_MOST(cases) * (double)l && (l || cases < 1000)) continue;
        printf("DIFF: curve %s %d (func_%08X): the native form called the lifted one %llu times, the lifted form %llu times, at most %.1f%% of that are right\n", CURVE_NAME[i / 4], i % 4, DS.curve[i / 4][i % 4], (unsigned long long)n, (unsigned long long)l, 100 * CURVE_MOST(cases)); bad++;
    }
    printf("curves called by the native form / by the lifted one:"); for (int i = 0; i < 12; i++) printf(" %s %llu/%llu", i % 4 ? "" : CURVE_NAME[i / 4], (unsigned long long)by_native[i / 4][i % 4], (unsigned long long)by_lifted[i / 4][i % 4]); printf("\n");
    printf("emitters the native form did / compared / all, ordinary and odd:"); for (int o = 0; o < 4; o++) printf(" %s%llu/%llu/%llu", o == 2 ? "with a matrix " : "", (unsigned long long)alone[o / 2][o % 2], (unsigned long long)compared[o / 2][o % 2], (unsigned long long)of[o / 2][o % 2]); printf("\n");
    double t[2][2] = { { 0, 0 }, { 0, 0 } };               // time: 200 ordinary particles, the best of 30
    const uint32_t N = 200;
    for (int e = 0; e < 16; e++) {
        const ppu_context in = make(true, N);
        ppu_context c = in;
        double m[2] = { 1e9, 1e9 };
        for (int i = 0; i < 60; i++) {
            c = in; g_mode = i & 1;
            const auto a = std::chrono::steady_clock::now();
            call(e & 1, &c);
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / N;
            if (ns < m[i & 1]) m[i & 1] = ns;
        }
        t[e & 1][0] += m[0] / 8; t[e & 1][1] += m[1] / 8;
    }
    printf("%s: %ld emitters (%ld with a matrix), %ld particles, %ld calls of unknown curves, left to the lifted code %llu of the ordinary, %llu of the odd ones; %ld differences; a particle lifted %.0f ns, native %.0f ns; with a matrix %.0f and %.0f ns\n",
           bad ? "FAILED" : "OK", cases, owns, particles, unknown_calls, (unsigned long long)left[0], (unsigned long long)left[1], bad, t[0][0], t[0][1], t[1][0], t[1][1]);
    return bad != 0;
}
