// Check of project/ds_draw_native.cpp (NOTES fix 372) against the lifted functions it stands in for, on made-up data
// and without the game. test_draw_native.py takes the lifted functions out of port/recompiled, builds and runs this.
//
// Every case starts from the same memory three times: the lifted code, the native code, and the compare mode. After each
// the memory, the registers a caller may rely on and, for the ring, the stream of commands the reader gets are compared.
// The reader of the ring moves only inside the game's usleep(30), so a wait for something held back would never end.
//
// Usage: draw_native_check [cases, default 20000] [seed]. "OK ..." and 0, or the first differences and 1.
#include <chrono>
#include <thread>
#include "../../project/ds_draw_native.cpp"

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

static uint32_t rd(uint32_t a) { uint32_t v = __atomic_load_n((uint32_t*)(vm_base + a), __ATOMIC_ACQUIRE); return __builtin_bswap32(v); }
static void wr(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); __atomic_store_n((uint32_t*)(vm_base + a), v, __ATOMIC_RELEASE); }

// ---- where things are ----
enum : uint32_t {
    TOC = 0x019B5040, CTL = 0x01B51000, PRODUCER = CTL + 0x80, LAST = 0x01B50FC4,
    WIN = 0x00100000, WIN_N = 0x20000,                   // everything the functions work on
    CPAGE = 0x01B50F00, CPAGE_N = 0x200,                 // the ring's control words
    STACK = 0x00200000, STACK_N = 0x10000,               // the lifted code's frames: not compared
    TAB = 0x00300000,                                    // the TOC's tables
    OPTION = 0x00310000,                                 // func_00023958's object
    RING = WIN + 0x10000,
};

// ---- random ----
static uint64_t rng_s = 0x2545F4914F6CDD1Dull;
static uint64_t rnd() { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17; return rng_s; }
static uint32_t rn(uint32_t n) { return (uint32_t)((rnd() >> 16) % n); }
static bool one_in(uint32_t n) { return rn(n) == 0; }
static uint32_t rf(int wild)                             // a float's bits; wild: how many in 64 are odd ones
{
    if ((int)rn(64) < wild) {
        static const uint32_t S[] = { 0, 0x80000000, 1, 0x80000001, 0x007FFFFF, 0x807FFFFF, 0x00800000, 0x7F800000, 0xFF800000,
                                      0x7FC00000, 0xFFC12345, 0x7F800001, 0xFFBFFFFF, 0x7F7FFFFF, 0xFF7FFFFF, 0x3F800000, 0x20000000, 0x9F000000 };
        return S[rn(sizeof S / 4)];
    }
    if ((int)rn(64) < wild) return (0x14000000u + rn(0x18000000u)) | (uint32_t)rnd() << 31;   // small: products near the denormals
    float f = ((float)(int32_t)rnd() / 2147483648.0f) * (float)(1 << rn(6));
    uint32_t u; memcpy(&u, &f, 4); return u;
}
static void fill_f(uint32_t a, uint32_t words, int wild) { for (uint32_t i = 0; i < words; i++) wr(a + 4 * i, rf(wild)); }

// ---- the reader of the ring ----
static uint32_t ring_start, ring_end;
static uint64_t sim_s, stream; static long sleeps, idle_sleeps, commands;
static uint64_t sim_rnd() { sim_s ^= sim_s << 13; sim_s ^= sim_s >> 7; sim_s ^= sim_s << 17; return sim_s; }
static void mix(uint64_t v) { stream = (stream ^ v) * 0x100000001B3ull; stream ^= stream >> 29; }
static bool reader_step()
{
    const uint32_t c = rd(CTL), p = rd(PRODUCER);
    if (c == p) return false;
    const uint32_t w = rd(c), op = w & 0xFF; uint32_t n = 16;
    if (op == 1) { wr(CTL, ring_start); return true; }                       // a skip; not part of the stream
    if (op == 0x13 || op == 0x15) n += w >> 8;
    else if (op != 0x14) { printf("the reader found a command %08X at 0x%08X\n", w, c); exit(1); }
    mix(w); mix(rd(c + 4)); commands++;
    for (uint32_t i = 16; i < n; i += 8) { uint64_t v; memcpy(&v, vm_base + c + i, 8); mix(v); }
    wr(CTL, c + n);
    return true;
}
void func_00B5D8D8(ppu_context* ctx)                      // usleep
{
    if (ctx->gpr[3] != 30) { printf("usleep(%llu)\n", (unsigned long long)ctx->gpr[3]); exit(1); }
    (vm_write64)(ctx->gpr[1] + 0x10, ctx->lr);           // as a real callee does, in its caller's frame
    sleeps++;
    bool any = false;
    for (uint32_t n = 1 + (uint32_t)(sim_rnd() % 24); n && reader_step(); n--) any = true;
    idle_sleeps = any ? 0 : idle_sleeps + 1;
    if (idle_sleeps > 1000) { printf("stuck: waiting for room while the reader has nothing to read\n"); exit(1); }
    ctx->gpr[3] = 0; ctx->gpr[0] = ctx->gpr[4] = ctx->gpr[9] = ctx->gpr[11] = 0xDEAD0000DEADull; ctx->cr = (ctx->cr & 0x00FFF000u) | 0x5A000A5A;
}
void func_00011720(ppu_context* ctx)                      // the stub that ends in the game's memcpy
{
    (vm_write64)(ctx->gpr[1] + 0x28, ctx->gpr[2]);
    memcpy(vm_base + (uint32_t)ctx->gpr[3], vm_base + (uint32_t)ctx->gpr[4], ctx->gpr[5]);
    ctx->gpr[2] += 0x1EB6C;
}
void func_00023958(ppu_context* ctx) { ctx->gpr[3] = vm_read8(vm_read32(vm_read32(vm_read32(ctx->gpr[2] - 0x7F78) - 0x8000)) + 0x6F0); }

extern "C" void ps3_indirect_call(ppu_context* ctx)
{
    switch ((uint32_t)ctx->ctr) {
    case 0x0006DF60: func_0006DF60(ctx); break;
    case 0x000EF3A8: func_000EF3A8(ctx); break;
    case 0x00CFEC70: func_00CFEC70(ctx); break;
    case 0x00B5D8D8: func_00B5D8D8(ctx); break;
    case 0x00A43718: func_00A43718(ctx); break;
    case 0x0094FB58: func_0094FB58(ctx); break;
    case 0x0094FCA8: func_0094FCA8(ctx); break;
    case 0x01666594: func_01666594(ctx); break;
    default: printf("a call of 0x%08X\n", (uint32_t)ctx->ctr); exit(1);
    }
}

// ---- one case, three ways ----
struct Snap { uint8_t win[WIN_N], ctl[CPAGE_N]; };
static void take(Snap& s) { memcpy(s.win, vm_base + WIN, WIN_N); memcpy(s.ctl, vm_base + CPAGE, CPAGE_N); }
static void put(const Snap& s) { memcpy(vm_base + WIN, s.win, WIN_N); memcpy(vm_base + CPAGE, s.ctl, CPAGE_N); }
static long bad, not_compared; static uint64_t changed_bytes;
static void diff_at(const char* what, long k, const char* mode, uint32_t base, const uint8_t* a, const uint8_t* b, uint32_t n)
{
    if (!memcmp(a, b, n)) return;
    uint32_t o = 0; while (a[o] == b[o]) o++;
    o &= ~3u;
    if (bad++ < 10) printf("DIFF %s case %ld, %s: 0x%08X lifted %08X, now %08X\n", what, k, mode, base + o, be32(a + o), be32(b + o));
}
static bool cosine;
static long boxes[3];
static void fn(int part, ppu_context* c)
{
    if (part == PALETTE) func_0006DF60(c); else if (part == BONES) func_000EF3A8(c); else if (part == CONSTS) func_00CFEC70(c);
    else if (part == BOX) func_00A43718(c); else if (part == COPY) func_01666594(c); else if (cosine) func_0094FCA8(c); else func_0094FB58(c);
    drain(c);
}

static void one(int part, long k, const ppu_context& in)
{
    static Snap s0, s1, s2;
    static ppu_context c1, c2;
    const char* what = PART_NAME[part];
    const uint64_t seed = rnd() | 1;
    uint64_t want_stream = 0;
    take(s0);
    static const int ORDER[3] = { 0, 1, 2 };
    for (int mode : ORDER) {
        const char* name = mode == 0 ? "lifted" : mode == 1 ? "native" : "compare mode";
        if (mode) put(s0);
        g_mode = mode; sim_s = seed; stream = 0xCBF29CE484222325ull; idle_sleeps = 0;
        const uint64_t skipped = g_count[part].skipped;
        ppu_context& c = mode ? c2 : c1;
        c = in;
        fn(part, &c);
        if (part == CONSTS) {                                             // everything must have been handed over
            while (reader_step()) { }
            if (!mode) want_stream = stream;
            else if (stream != want_stream && bad++ < 10) printf("DIFF %s case %ld, %s: the reader got other commands\n", what, k, name);
        }
        Snap& s = mode ? s2 : s1;
        take(s);
        if (!mode) for (uint32_t i = 0; i < WIN_N; i += 4) changed_bytes += 4 * (memcmp(s0.win + i, s1.win + i, 4) != 0);
        if (mode) {
            diff_at(what, k, name, WIN, s1.win, s.win, WIN_N);
            diff_at(what, k, name, CPAGE, s1.ctl, s.ctl, CPAGE_N);
        }
        bool abi = c.gpr[1] == in.gpr[1] && c.gpr[2] == in.gpr[2] && c.lr == in.lr && ((c.cr ^ in.cr) & 0x00FFF000u) == 0 && c.vscr == in.vscr;
        for (int r = 14; r < 32; r++) abi = abi && c.gpr[r] == in.gpr[r];
        for (int r = 20; r < 32; r++) abi = abi && !memcmp(&c.vr[r], &in.vr[r], 16);
        if (!abi && bad++ < 10) printf("DIFF %s case %ld, %s: a register the caller keeps\n", what, k, name);
        if (part == BOX || part == SINE || part == COPY) {
            const bool same = part != SINE ? c.gpr[3] == c1.gpr[3] : !memcmp(&c.fpr[1], &c1.fpr[1], 8);
            if (!same && bad++ < 10) printf("DIFF %s case %ld, %s: lifted r3 %d f1 %.9g, now r3 %d f1 %.9g (x %.9g)\n", what, k, name,
                                            (int)c1.gpr[3], c1.fpr[1], (int)c.gpr[3], c.fpr[1], in.fpr[1]);
            if (!mode && part == BOX) boxes[c.gpr[3] % 3]++;
        }
        if (mode == 2) {
            if (g_count[part].skipped != skipped) not_compared++;
            else if (g_count[part].differ && bad++ < 10) printf("DIFF %s case %ld: the compare mode counts a difference\n", what, k);
        }
    }
    put(s1);                                                              // go on from the lifted result
}
static ppu_context base_ctx()
{
    ppu_context c; memset((void*)&c, 0, sizeof c);
    for (int i = 14; i < 32; i++) c.gpr[i] = rnd();
    for (int i = 0; i < 32; i++) for (int b = 0; b < 2; b++) c.vr[i].d[b] = rnd();
    c.gpr[0] = rnd(); c.gpr[11] = rnd(); c.gpr[12] = rnd();
    c.gpr[1] = STACK + STACK_N - 0x400; c.gpr[2] = TOC; c.lr = 0x000F0948; c.cr = (uint32_t)rnd(); c.ctr = rnd();
#ifndef CHECK_NO_NJ                                                       // lift_opt.py's vscr pass takes NJ as 0
    c.vscr = one_in(3) ? VMX_NJ : 0;
#endif
    return c;
}

// ---- made-up data ----
static void constant_k()                                                  // 0 0 0 1 in the game; other values take the last step apart
{
    const bool odd = one_in(8);
    for (int i = 0; i < 4; i++) wr(TAB + 0x9000 + 4 * i, odd ? rf(16) : i == 3 ? 0x3F800000u : 0);
}
static void case_palette(long k)
{
    static uint32_t seq;
    const uint32_t self = WIN + 0x100, S = WIN + 0x140, parts = WIN + 0x180, remap = WIN + 0x1C0, X = WIN + 0x200, C = WIN + 0x1000,
                   B = WIN + 0x2000, tables = WIN + 0x4000, map = WIN + 0x5000, bones = WIN + 0x8000, mat = WIN + 0x6000;
    const int wild = one_in(4) ? 16 : one_in(4) ? 1 : 0;
    const uint32_t off = one_in(16) ? 4 * rn(4) : 0;                       // the vector unit rounds addresses down
    ppu_context c = base_ctx();
    if (seq++ % 5 == 0) { fill_f(WIN, 0x1000 / 4, 2); fill_f(C, 0x700 / 4, wild); fill_f(B, 0x1100 / 4, wild); }
    if (one_in(3)) fill_f(bones, 64 * 12, wild);
    else for (int i = rn(8); i > 0; i--) fill_f(bones + 48 * rn(64), 12, wild);
    if (one_in(4)) for (int i = 0; i < 40; i++) { const uint32_t a = bones + 4 * rn(64 * 12); if (!(rd(a) << 1)) wr(a, rd(a) ^ 0x80000000u); }
    if (one_in(4)) for (int i = 0; i < 40; i++) { const uint32_t a = C + 0x60 + 4 * rn(28 * 12); if (!(rd(a) << 1)) wr(a, rd(a) ^ 0x80000000u); }
    wr(self + 0x1C, X); wr(self + 0x2C, C);
    fill_f(X + 0x1C0, 12, wild ? 8 : 0);
    wr(C + 0x10, one_in(6) ? 0 : B);
    for (int i = 0; i < 8; i++) if (one_in(3)) wr(B + 0x10 + 4 * i, one_in(2) ? 0 : (uint32_t)rnd());
    wr(S + 0xC, bones + off);
    wr(parts + 8, tables);
    const uint32_t part = rn(6), list = tables + part * 0x6C + 0x34, len = one_in(3) ? 28 : rn(29);
    const bool mapped = one_in(2);
    const uint32_t nmap = one_in(4) ? rn(64) : 64;
    for (uint32_t i = 0; i < 28; i += 2)
        wr(list + 2 * i, (i < len ? rn(64) : 0xFFFFu) << 16 | (i + 1 < len ? rn(64) : 0x8000u + rn(0x8000)));
    for (uint32_t i = 0; i < 64; i += 2) wr(map + 2 * i, (one_in(200) ? 0xFFFFu : rn(64)) << 16 | rn(64));
    wr(remap + 4, one_in(50) ? 0xFFFFFFFFu : nmap); wr(remap + 8, map);
    fill_f(mat, 16, wild ? 8 : 0);
    vm_base[OPTION + 0x6F0] = one_in(3) ? 0 : 1;
    constant_k();
    c.gpr[3] = self; c.gpr[4] = S; c.gpr[5] = parts; c.gpr[6] = part; c.gpr[7] = mapped ? remap : 0;
    c.gpr[8] = one_in(3) ? 1 : one_in(3) ? 0x100 : 0;
    c.gpr[9] = one_in(4) ? 0 : mat + (one_in(16) ? 4 * rn(4) : 0);
    one(PALETTE, k, c);
}
static void case_bones(long k)
{
    const uint32_t obj = WIN + 0x100, X = WIN + 0x200, A = WIN + 0x1000, J = WIN + 0x4000, out = WIN + 0x8000;
    const int wild = one_in(3) ? 12 : 0;
    ppu_context c = base_ctx();
    fill_f(WIN, 0x400, 4);
    fill_f(A, 64 * 12 + 4, wild); fill_f(J, 64 * 12 + 4, wild); fill_f(out, 64 * 12 + 4, 4);
    wr(obj + 0x2C, X); wr(X + 0x90, J + (one_in(16) ? 4 * rn(4) : 0));
    wr(obj + 0x3C, one_in(12) ? 0u - rn(3) : rn(65));
    wr(obj + 0x40, A + (one_in(16) ? 4 * rn(4) : 0));
    wr(obj + 0x50, one_in(10) ? A : one_in(20) ? A + 48 : out);            // over its own input as well
    wr(obj + 0x90, (one_in(8) ? 0u : 0x80000000u) | ((uint32_t)rnd() >> 1));
    constant_k();
    c.gpr[3] = obj;
    one(BONES, k, c);
}
static uint32_t dirty_word()
{
    switch (rn(8)) {
    case 0: return 0xFFFFFFFFu;
    case 1: return (uint32_t)(rnd() & rnd() & rnd());
    case 2: return (uint32_t)rnd();
    case 3: { uint32_t a = rn(32), b = rn(32); return (0xFFFFFFFFu >> a) & (0xFFFFFFFFu << b); }
    case 4: return 0x80000000u >> rn(32);
    case 5: return (uint32_t)(rnd() | rnd() | rnd());
    default: return 0;
    }
}
static void ring_init()                                                   // small one-slot commands before and after the producer
{
    static const uint32_t SIZE[] = { 0x1400, 0x1800, 0x2000, 0x4000, 0x8000 };
    const uint32_t n = SIZE[rn(5)] / 16;
    ring_start = RING; ring_end = RING + n * 16;
    for (uint32_t i = 0; i < n; i++) { wr(RING + 16 * i, 0x14); wr(RING + 16 * i + 4, (uint32_t)rnd()); }
    wr(ring_end - 16, 1);
    uint32_t p = one_in(8) ? n : one_in(6) ? n - 1 - rn(4) : rn(n + 1);
    uint32_t c = p;
    if (!one_in(3)) c = one_in(6) ? 0 : p < n - 2 && one_in(2) ? p + 1 + rn(n - 2 - p) : rn(p + 1);
    if (one_in(24)) p = c = 0;                                             // empty, at its start: a long upload fills it itself
    if (p >= n - 1) wr(ring_end - 16, 0x14);
    wr(CTL, RING + 16 * c); wr(CTL + 0x10, ring_start); wr(CTL + 0x14, ring_end); wr(PRODUCER, RING + 16 * p);
}
static void case_upload(long k)
{
    const uint32_t obj = WIN + 0x8000, Q = WIN + 0x100, R16 = WIN + 0x200, V = WIN + 0x1000, V2 = WIN + 0x1040;
    static uint32_t seq;
    ppu_context c = base_ctx();
    if (seq++ % 16 == 0) { fill_f(WIN, 0x10000 / 4, 1); }
    ring_init();
    wr(obj, Q); wr(Q + 0x14, R16); wr(R16 + 0xAC4, (uint32_t)rnd());
    wr(obj + 8, one_in(12) ? 0 : V); wr(V + 0x10, one_in(12) ? 0 : 0x1234);
    wr(obj + 0xC, one_in(12) ? 0 : V2); wr(V2 + 0x10, one_in(12) ? 0 : 0x1234);
    const bool few = one_in(3);                                            // what the game does most: a few short runs
    for (uint32_t P : { obj + 0x10, obj + 0x11F0 })
        for (int w = 0; w < 8; w++) {
            wr(P + 4 * w, few ? (one_in(4) ? dirty_word() : 0) : dirty_word());
            wr(P + 0x20 + 4 * w, one_in(6) ? (uint32_t)rnd() : one_in(20) ? 0 : 0xFFFFFFFFu);
        }
    wr(obj + 0x1050, dirty_word()); wr(obj + 0x1054, dirty_word());
    wr(obj + 0x1160, one_in(2) ? 0 : dirty_word()); wr(obj + 0x1164, one_in(4) ? (uint32_t)rnd() : 0xFFFFFFFFu);
    for (int i = 0; i < 32; i++) wr(obj + 0x1168 + 4 * i, one_in(2) ? 0 : one_in(2) ? 1 : one_in(2) ? 0x80000000u : (uint32_t)rnd());
    fill_f(obj + 0x50 + 16 * rn(200), 200, 4);
    c.gpr[3] = obj;
    one(CONSTS, k, c);
}

static void case_box(long k)
{
    const uint32_t P = WIN + 0x100, B = WIN + 0x200;
    const int wild = one_in(4) ? 12 : 0;
    ppu_context c = base_ctx();
    fill_f(P, 24, wild); fill_f(B, 8, wild);
    float lo[3], size = (float)(1 + rn(400)) / 16.0f;
    for (int i = 0; i < 3; i++) { lo[i] = (float)(int)(rn(4000) - 2000) / 40.0f; }
    auto put_f = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); wr(a, u); };
    if (!wild) for (int i = 0; i < 3; i++) { put_f(B + 4 * i, lo[i]); put_f(B + 16 + 4 * i, lo[i] + size * (float)rn(16)); }
    if (!wild || one_in(2)) for (int p = 0; p < 6; p++) {                  // most planes look away from the box: the later ones count too
        const float m = one_in(3) ? 0.0f : (float)rn(200) / 2.0f;
        put_f(P + 16 * p + 12, -m);
        if (one_in(4)) for (int i = 0; i < 3; i++) if (one_in(2)) wr(P + 16 * p + 4 * i, one_in(2) ? 0u : 0x80000000u);
        if (one_in(8)) {                                                   // a plane through a corner: the sum is 0 or just beside it
            float n[3], d = 0; for (int i = 0; i < 3; i++) { uint32_t u = rd(P + 16 * p + 4 * i); memcpy(&n[i], &u, 4); u = rd(B + 4 * i + (one_in(2) ? 16 : 0)); float q; memcpy(&q, &u, 4); d += n[i] * q; }
            put_f(P + 16 * p + 12, -d);
        }
    }
    const uint32_t off = one_in(16) ? 4 * rn(4) : 0;
    c.gpr[3] = P + off; c.gpr[4] = B + off;
    one(BOX, k, c);
}
static void case_sine(long k)
{
    ppu_context c = base_ctx();
    float x;
    if (one_in(16)) { const uint32_t u = rf(48); memcpy(&x, &u, 4); }      // the odd ones, NaN and infinity as well
    else if (one_in(8)) x = (float)(int)(rn(64) - 32) * 1.57079637f;       // the quarter turns
    else x = ((float)(int32_t)rnd() / 2147483648.0f) * (one_in(4) ? 1000.0f : 7.0f);
    if (one_in(64)) x *= 1e6f;
    c.fpr[1] = (double)x;
    cosine = one_in(2);
    one(SINE, k, c);
}

static void case_copy(long k)                              // any lengths and places, now and then areas that overlap
{
    ppu_context c = base_ctx();
    const uint32_t n = one_in(4) ? rn(64) : one_in(8) ? rn(0x7000) : rn(1200), near_ = one_in(6), to = WIN + (near_ ? 0x7000 : 0) + rn(0x1000), from = near_ ? to + rn(2 * n + 1) - n : WIN + 0x10000 + rn(0x8000);
    for (int i = 0; i < 64; i++) wr(WIN + 4 * rn(WIN_N / 4), (uint32_t)rnd());
    for (uint32_t i = 0; i < n && i < 256; i++) vm_base[from + i] = (uint8_t)rnd();
    c.gpr[3] = to | (one_in(8) ? 0x500000000ull : 0); c.gpr[4] = from; c.gpr[5] = n;
    one(COPY, k, c);
}

// ---- a real second thread as the reader: nothing lost, nothing read early ----
static bool with_reader(uint32_t rounds)
{
    const uint32_t obj = WIN + 0x8000;
    ring_start = RING; ring_end = RING + 0x4000;
    wr(CTL, RING); wr(PRODUCER, RING); wr(CTL + 0x10, ring_start); wr(CTL + 0x14, ring_end);
    wr(obj, WIN + 0x100); wr(WIN + 0x114, WIN + 0x200); wr(obj + 8, WIN + 0x1000); wr(WIN + 0x1010, 1); wr(obj + 0xC, 0);
    for (int w = 0; w < 8; w++) { wr(obj + 0x10 + 4 * w, 0); wr(obj + 0x30 + 4 * w, 0xFFFFFFFFu); }
    wr(obj + 0x1050, 0); wr(obj + 0x1160, 0);
    std::atomic<int> wrong{ 0 };
    std::thread reader([&] {
        uint32_t c = RING;
        for (uint32_t want = 1; want <= rounds; ) {
            if (rd(PRODUCER) == c) { std::this_thread::yield(); continue; }
            const uint32_t w = rd(c);
            if (w == 1) c = ring_start;
            else {
                if ((w & 0xFF) != 0x13 || rd(c + 16) != want || rd(c + 12 + (w >> 8)) != want) { wrong = 1; wr(CTL, c); break; }
                c += 16 + (w >> 8); want++;
            }
            wr(CTL, c);
        }
    });
    ppu_context c = base_ctx();
    g_mode = 1;
    for (uint32_t i = 1; i <= rounds && !wrong; i++) {
        const uint32_t n = 1 + i % 84, at = i % 7;
        for (uint32_t q = at; q < at + n; q++) wr(obj + 0x10 + 4 * (q >> 5), rd(obj + 0x10 + 4 * (q >> 5)) | 0x80000000u >> (q & 31));
        wr(obj + 0x50 + 16 * at, i); wr(obj + 0x50 + 16 * (at + n) - 4, i);
        c.gpr[3] = obj;
        // room is waited for by looking again, not by moving the reader
        uint32_t need = 16 + 16 * n, p = rd(PRODUCER), e = p + need;
        for (;;) {
            const uint32_t r = rd(CTL);
            if (wrong) break;
            if (e >= ring_end) { if (r > p || r == ring_start) { std::this_thread::yield(); continue; } if (r <= ring_start + need) { std::this_thread::yield(); continue; } break; }
            if (p < r && r <= e) { std::this_thread::yield(); continue; }
            break;
        }
        if (!wrong) func_00CFEC70(&c);
    }
    reader.join();
    return !wrong;
}

// ---- rough times, one core ----
static double ns_of(int part, int mode, const ppu_context& in, int n, void (*again)())
{
    static ppu_context c;
    g_mode = mode;
    double best = 1e9;
    for (int rep = 0; rep < 5; rep++) {
        double t = 0;
        for (int i = 0; i < n; i++) {
            again();
            c = in;
            const auto a = std::chrono::steady_clock::now();
            fn(part, &c);
            t += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count();
        }
        if (t / n < best) best = t / n;
    }
    return best;
}
static uint32_t turn;
static void times()
{
    rng_s = 99;
    ppu_context c = base_ctx(); c.vscr = 0;
    const uint32_t self = WIN + 0x100, S = WIN + 0x140, parts = WIN + 0x180, C = WIN + 0x1000, B = WIN + 0x2000, tables = WIN + 0x4000, bones = WIN + 0x8000, mat = WIN + 0x6000;
    fill_f(WIN, 0x10000 / 4, 0);
    wr(self + 0x2C, C); wr(C + 0x10, B); wr(S + 0xC, bones); wr(parts + 8, tables);
    for (uint32_t i = 0; i < 28; i += 2) wr(tables + 0x34 + 2 * i, i << 16 | (i + 1));
    c.gpr[3] = self; c.gpr[4] = S; c.gpr[5] = parts; c.gpr[6] = 0; c.gpr[7] = 0; c.gpr[8] = 0; c.gpr[9] = mat;
    auto move = [] { turn++; for (int i = 0; i < 28; i++) wr(WIN + 0x8000 + 48 * i, 0x3F800000u + (turn & 0xFFFF)); };
    auto rest = [] { };
    printf("ns a call, lifted / native: palette of 28 bones, all changed %.0f / %.0f", ns_of(PALETTE, 0, c, 2000, move), ns_of(PALETTE, 1, c, 2000, move));
    printf(", none changed %.0f / %.0f", ns_of(PALETTE, 0, c, 2000, rest), ns_of(PALETTE, 1, c, 2000, rest));
    const uint32_t obj = WIN + 0x100, X = WIN + 0x200;
    wr(obj + 0x2C, X); wr(X + 0x90, WIN + 0x4000); wr(obj + 0x3C, 28); wr(obj + 0x40, WIN + 0x1000); wr(obj + 0x50, WIN + 0x8000);
    fill_f(WIN + 0x1000, 28 * 12, 0); fill_f(WIN + 0x4000, 28 * 12, 0);
    auto pose = [] { wr(WIN + 0x190, 0x80000000u); };
    c.gpr[3] = obj;
    printf("; 28 bones of a pose %.0f / %.0f", ns_of(BONES, 0, c, 2000, pose), ns_of(BONES, 1, c, 2000, pose));
    ring_start = RING; ring_end = RING + 0x8000;
    wr(CTL, RING); wr(PRODUCER, RING); wr(CTL + 0x10, ring_start); wr(CTL + 0x14, ring_end);
    const uint32_t o = WIN + 0x8000;
    wr(o, WIN + 0x100); wr(WIN + 0x114, WIN + 0x200); wr(o + 8, WIN + 0x1000); wr(WIN + 0x1010, 1); wr(o + 0xC, WIN + 0x1000);
    for (int w = 0; w < 8; w++) { wr(o + 0x30 + 4 * w, 0xFFFFFFFFu); wr(o + 0x1210 + 4 * w, 0xFFFFFFFFu); wr(o + 0x10 + 4 * w, 0); wr(o + 0x11F0 + 4 * w, 0); }
    wr(o + 0x1050, 0); wr(o + 0x1160, 0);
    // a draw: constants 0-3, the 84 of the palette, one more, two runs of pixel constants
    auto draw = [] {
        const uint32_t o = WIN + 0x8000;
        wr(CTL, rd(PRODUCER));
        wr(o + 0x10, 0xF0FFFFFFu); wr(o + 0x14, 0xFFFFFFFFu); wr(o + 0x18, 0xFFFFFFF0u); wr(o + 0x1C, 0x40000000u); wr(o + 0x11F0, 0xC1000000u);
    };
    c.gpr[3] = o;
    printf("; constants of a draw (5 commands, 1.5 KB) %.0f / %.0f", ns_of(CONSTS, 0, c, 4000, draw), ns_of(CONSTS, 1, c, 4000, draw));
    // a box inside all six planes, the longest way
    fill_f(WIN + 0x200, 8, 0);
    for (int p = 0; p < 6; p++) { for (int i = 0; i < 3; i++) wr(WIN + 0x100 + 16 * p + 4 * i, i == p / 2 ? 0x3F800000u | (uint32_t)(p & 1) << 31 : 0); wr(WIN + 0x10C + 16 * p, 0xC47A0000u); }
    c.gpr[3] = WIN + 0x100; c.gpr[4] = WIN + 0x200; c.fpr[1] = 2.5;
    printf("; box %.0f / %.0f", ns_of(BOX, 0, c, 20000, rest), ns_of(BOX, 1, c, 20000, rest));
    printf("; sine %.0f / %.0f", ns_of(SINE, 0, c, 20000, rest), ns_of(SINE, 1, c, 20000, rest));
    for (uint32_t n : { 64u, 512u, 4096u }) {
        c.gpr[3] = WIN; c.gpr[4] = WIN + 0x10000; c.gpr[5] = n;
        printf("; copy of %u bytes %.0f / %.0f", n, ns_of(COPY, 0, c, 20000, rest), ns_of(COPY, 1, c, 20000, rest));
    }
    printf("\n");
}

int main(int argc, char** argv)
{
    const long cases = argc > 1 ? atol(argv[1]) : 20000;
    if (argc > 2) rng_s ^= (uint64_t)strtoull(argv[2], 0, 0) * 0x9E3779B97F4A7C15ull;
    setvbuf(stdout, 0, _IONBF, 0);
    vm_base = (uint8_t*)calloc(1, ppu_vm_size + 0x1000);
    vm_base = (uint8_t*)(((uintptr_t)vm_base + 0xFFF) & ~(uintptr_t)0xFFF);
    g_next_line = ~0ull;                                                   // no 10 s lines
    // the TOC's tables
    wr(TOC - 0x7EE0, TAB + 0x8000); wr(TAB + 0x8000 - 0x7F94, TAB + 0x9000);
    wr(TOC - 0x7D58, TAB + 0x8100); wr(TAB + 0x8100 - 0x7FA0, TAB + 0x9000); wr(TAB + 0x900C, 0x3F800000u);
    wr(TOC - 0x7F78, TAB + 0x18000); wr(TAB + 0x10000, TAB + 0x9100); wr(TAB + 0x9100, OPTION);
    wr(TOC - 0x6600, TAB + 0x20000); wr(TAB + 0x20000 - 0x7FD0, CTL); wr(TAB + 0x20000 - 0x7FCC, LAST);
    // the box's constants: which lanes are the corner's, and its w; the sine's as the game has them (sin and cos series)
    wr(TOC - 0x6C38, TAB + 0x28000); wr(TAB + 0x28000 - 0x7FF0, TAB + 0x9200); wr(TAB + 0x28000 - 0x7FEC, TAB + 0x9210);
    for (int i = 0; i < 4; i++) { wr(TAB + 0x9200 + 4 * i, i < 3 ? 0xFFFFFFFFu : 0); wr(TAB + 0x9210 + 4 * i, i < 3 ? 0 : 0x3F800000u); }
    {
        const uint32_t K = TAB + 0x30000; auto pf = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); wr(a, u); };
        wr(TOC - 0x6E38, K); pf(K - 0x8000, 1.0f); pf(K - 0x7FD4, 6.28318548f); pf(K - 0x7FCC, -6.28318548f);
        static const uint32_t AT[6] = { 0x7FC4, 0x7FC0, 0x7FBC, 0x7FB8, 0x7FB4, 0x7FB0 };
        for (int v = 0; v < 6; v++) {
            wr(K - AT[v], TAB + 0x9300 + 16 * v);
            for (int i = 0; i < 4; i++) { double f = 1; const int n = 2 * (4 * (v % 3) + i) + (v < 3); for (int q = 2; q <= n; q++) f *= q; pf(TAB + 0x9300 + 16 * v + 4 * i, (float)((i & 1 ? -1 : 1) / f)); }
        }
    }
    // lines an SPU has reserved: the producer's, and some of the ring's and of the block's
    static unsigned char bits[(0x02000000u >> 7) >> 3];
    auto reserve = [&](uint32_t a) { bits[a >> 10] |= (unsigned char)(1u << ((a >> 7) & 7)); ppu_pgcls[a >> 12] |= 2; };
    reserve(PRODUCER);
    for (int i = 0; i < 24; i++) reserve(RING + 128 * rn(0x8000 / 128));
    reserve(WIN + 0x8010);
    g_spu_coh_bits = bits;
    uint8_t* all = (uint8_t*)malloc(ppu_vm_size);
    memcpy(all, vm_base, ppu_vm_size);

    uint64_t ch[PARTS];
    for (int part = 0; part < PARTS; part++) {
        const uint64_t before = changed_bytes;
        for (long k = 0; k < cases && bad < 10; k++) part == PALETTE ? case_palette(k) : part == BONES ? case_bones(k) : part == CONSTS ? case_upload(k) : part == BOX ? case_box(k) : part == SINE ? case_sine(k) : case_copy(k);
        ch[part] = changed_bytes - before;
    }
    // nothing written anywhere else
    memcpy(vm_base + WIN, all + WIN, WIN_N); memcpy(vm_base + CPAGE, all + CPAGE, CPAGE_N);
    memcpy(vm_base + STACK, all + STACK, STACK_N); vm_base[OPTION + 0x6F0] = 0;
    for (int i = 0; i < 4; i++) wr(TAB + 0x9000 + 4 * i, i == 3 ? 0x3F800000u : 0);
    if (memcmp(all, vm_base, ppu_vm_size)) { printf("DIFF: a write outside the test's own memory\n"); bad++; }
    // the compare mode must see a native form that is wrong: spoil its result through the constant it reads
    if (!bad) {
        const int shown = g_shown.exchange(1000);
        ppu_context c = base_ctx(); c.vscr = 0;
        const uint32_t C = WIN + 0x1000;
        fill_f(WIN, 0x10000 / 4, 0); wr(WIN + 0x100 + 0x2C, C); wr(C + 0x10, WIN + 0x2000); wr(WIN + 0x14C, WIN + 0x8000); wr(WIN + 0x188, WIN + 0x4000);
        for (uint32_t i = 0; i < 28; i += 2) wr(WIN + 0x4034 + 2 * i, i << 16 | (i + 1));
        c.gpr[3] = WIN + 0x100; c.gpr[4] = WIN + 0x140; c.gpr[5] = WIN + 0x180; c.gpr[9] = WIN + 0x6000;
        Journal* j = journal(); jr_begin(*j); jr_add(*j, C + 0x60, 28 * 48, "shadow");
        g_mode = 1; ds_palette_set(&c); vm_base[C + 0x60 + 5 * 48 + 7] ^= 1; jr_restore(*j); run_lifted(&c, PALETTE);
        if (jr_compare(*j, PALETTE, &c)) { printf("DIFF: the compare did not see a wrong bit\n"); bad++; }
        g_shown = shown;
    }
    if (bad) { printf("%ld differences\n", bad); return 1; }
    if (!with_reader(200000)) { printf("DIFF: the reader thread got a wrong command\n"); return 1; }
    printf("OK %ld cases each; words changed by the lifted code: palette %.1f, bones %.1f, constants %.1f a case; %ld waits, %ld commands, "
           "%llu checked stores; %ld constant cases not compared in mode 2 (no room without waiting)\n", cases,
           ch[0] / 4.0 / cases, ch[1] / 4.0 / cases, ch[2] / 4.0 / cases, sleeps, commands, (unsigned long long)slow_stores, not_compared);
    printf("boxes: %ld outside, %ld cut, %ld inside\n", boxes[0], boxes[1], boxes[2]);
    times();
    return 0;
}
