/* The unit test of project/ds_mopp_native.cpp (NOTES fix 462), run by test_mopp_native.py. Two copies of a made-up guest memory: the
 * program's own lifted query works on one, the hooked one with the native code on the other; keys, list, query object and registers
 * must be the same. No game runs. The trees are made up; with a file of trees out of the player's own maps they are used as well.
 *   argument 1 = native against lifted, 2 = the compare mode itself, 3 = what is left to the lifted code, 4 = time, 5 = switched off;
 *   argument 2 = the file of trees or -, argument 3 = the first seed */
#include "../../project/ds_mopp_native.cpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>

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
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
[[noreturn]] static void outside(uint64_t a) { fprintf(stderr, "access outside the made-up memory: %08llX\n", (unsigned long long)a); abort(); }
static uint32_t g_slow_stores;                                    /* stores to a line that an SPU has reserved come here */
static uint32_t g_marked;                                         /* its page: with lift_opt.py's memory model all stores to that come here */
static bool marked(uint64_t a) { return g_marked && (uint32_t)a >> 12 == g_marked >> 12; }
uint8_t vm_read8(uint64_t a) { outside(a); }
uint16_t vm_read16(uint64_t a) { outside(a); }
uint32_t vm_read32(uint64_t a) { outside(a); }
uint64_t vm_read64(uint64_t a) { outside(a); }
void vm_write8(uint64_t a, uint8_t) { outside(a); }
void vm_write16(uint64_t a, uint16_t) { outside(a); }
void vm_write32(uint64_t a, uint32_t v) { if (!marked(a)) outside(a); g_slow_stores++; v = __builtin_bswap32(v); memcpy(vm_base + (uint32_t)a, &v, 4); }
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

static const uint32_t MEM = 0x02000000u;                          /* what is really there of the 128 MB */
static const uint32_t TOC = 0x01000000, FLAG = 0x01000800, TREE = 0x00100000, CODE = 0x01001000, BOX = 0x01001100, OBJ = 0x01002000, LIST = 0x01002100,
                      SHAPE = 0x01003000, TLS = 0x01020000, KEYS = 0x01100000, STACK = 0x01F00000, STACK_END = 0x01A00000;
static uint8_t* g_mem[2];
static uint32_t g_top[2];
static int g_side, g_grown;
static void side(int s) { g_side = s; vm_base = g_mem[s]; }

static uint64_t g_seed = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return (uint32_t)(g_seed >> 16); }
static int rnd(int n) { return (int)(rnd() % (uint32_t)n); }

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { if (g_bad++ < 20) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)

/* The list grows with the program's own func_01099730 (twice as long, somewhere else); only the memory it asks for is made up. This is the
 * way to it: the r2 of the caller stays on the stack. */
static bool g_growing;
void func_0117F548(ppu_context* c)
{
    const uint32_t l = (uint32_t)c->gpr[3];
    CHECK((c->gpr[1] & 15) == 0 && c->gpr[4] == 4 && (uint32_t)c->gpr[2] == TOC, "the list grows with r1 %08X r2 %08X r4 %u", (uint32_t)c->gpr[1], (uint32_t)c->gpr[2], (uint32_t)c->gpr[4]);
    vm_write64(c->gpr[1] + 0x28, c->gpr[2]);
    CHECK(vm_read32(l + 4) == (vm_read32(l + 8) & 0x3FFFFFFFu), "the list grows before it is full");
    c->gpr[2] = 0xBAD;
    g_growing = true; func_01099730(c); while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } g_growing = false;
    for (int r = 3; r <= 12; r++) c->gpr[r] = 0xBAD0BAD0u;
    c->ctr = 0xBAD;
    g_grown++;
}
void func_010A7648(ppu_context* c)                                 /* memory for the list */
{
    const uint32_t to = g_top[g_side];
    g_top[g_side] += ((uint32_t)c->gpr[4] + 127) & ~127u;
    if (g_top[g_side] > STACK_END) { fprintf(stderr, "made-up memory full\n"); abort(); }
    c->gpr[3] = to;
}
void func_00011720(ppu_context* c)                                 /* memcpy */
{
    vm_write64(c->gpr[1] + 0x28, c->gpr[2]);
    memcpy(vm_base + (uint32_t)c->gpr[3], vm_base + (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]);
}
void func_015EFA30(ppu_context* c) { c->gpr[3] = 4; }              /* Havok's check of its key */
static void never(const char* w) { fprintf(stderr, "%s: the lifted code met a command without a meaning\n", w); abort(); }
void func_0117F668(ppu_context*) { never("0117F668"); }
void func_01180AB8(ppu_context*) { never("01180AB8"); }
void func_011805B8(ppu_context*) { never("011805B8"); }
void func_010A7A50(ppu_context* c)                                 /* memory back: by the wrapper, or a list's old place, which nobody may read again */
{
    if (g_growing) memset(vm_base + (uint32_t)c->gpr[4], 0xEE, (uint32_t)c->gpr[5]);
}
extern "C" void ps3_indirect_call(ppu_context*) { never("indirect call"); }
void func_0FFF0021(ppu_context* c);                                /* func_01286120 with the hook; func_01286120 is without here */
static void drain(ppu_context* c) { while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); } }
void func_00010DF0(ppu_context* c)                                 /* the way from the wrapper's module into Havok's */
{
    vm_write64(c->gpr[1] + 0x28, c->gpr[2]);
    c->gpr[2] = TOC;
    if (g_side) func_0FFF0021(c); else func_01286120(c);
    drain(c);
}

static ppu_context fresh_ctx()
{
    ppu_context c; memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) c.gpr[i] = 0x1111000000000000ull * (uint64_t)(i & 7) + (uint64_t)i;
    c.gpr[1] = STACK; c.gpr[2] = TOC; c.gpr[13] = TLS; c.lr = 0x12345678; c.cr = 0x24242424;
    return c;
}
static void same_abi(const ppu_context& a, const ppu_context& b, const char* what)
{
    for (int i = 0; i < 32; i++) if ((i < 3 || i > 12) && i) CHECK(a.gpr[i] == b.gpr[i], "%s: r%d", what, i);
    CHECK(a.lr == b.lr, "%s: lr", what);
}

/* ------------------------------------------------------------------------------------------------ made-up trees */
typedef std::vector<uint8_t> Bytes;
static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
static uint8_t byte() { return (uint8_t)rnd(); }
struct Maker {
    int scales = 0; bool fourth = false; int chunks = 0; int wide = 0;  /* wide: cuts that let most boxes through, of 8 */
    uint8_t low() { return rnd(8) < wide ? (uint8_t)rnd(90) : byte(); }
    uint8_t high() { return rnd(8) < wide ? (uint8_t)(160 + rnd(96)) : byte(); }
    Bytes leaf()
    {
        switch (rnd(chunks ? 8 : 7)) {
        case 0: return { 0x50, byte() };
        case 1: return { 0x51, byte(), byte() };
        case 2: return { 0x52, byte(), byte(), byte() };
        case 3: return { 0x53, byte(), byte(), byte(), byte() };
        case 4: if (!rnd(8)) return { 0x00 }; [[fallthrough]];
        default: return { (uint8_t)(0x30 + rnd(32)) };
        case 7: { const int c = 128 + 2 * rnd(chunks); return { 0x0C, (uint8_t)(c >> 8), (uint8_t)c }; }
        }
    }
    Bytes one()                                                    /* a command that does not split */
    {
        switch (rnd(12)) {
        case 0: case 1: if (scales && !rnd(3)) { scales--; return { (uint8_t)(1 + rnd(4)), (uint8_t)rnd(rnd(2) ? 256 : 4), (uint8_t)rnd(rnd(2) ? 256 : 4), (uint8_t)rnd(rnd(2) ? 256 : 4) }; } [[fallthrough]];
        case 2: { Bytes b = { 0x05, (uint8_t)rnd(20) }; for (int i = b[1]; i--;) b.push_back(byte()); return b; }
        case 3: { const int n = rnd(rnd(4) ? 20 : 600); Bytes b = { 0x06, (uint8_t)(n >> 8), (uint8_t)n }; for (int i = n; i--;) b.push_back(byte()); return b; }
        case 4: { const int n = rnd(300); Bytes b = { 0x07, 0, (uint8_t)(n >> 8), (uint8_t)n }; for (int i = n; i--;) b.push_back(byte()); return b; }
        case 5: return { 0x09, byte() };
        case 6: return { 0x0A, byte(), byte() };
        case 7: return { 0x0B, byte(), byte(), byte(), byte() };
        case 8: return { 0x0D, byte(), byte(), byte(), byte() };
        case 9: { const int k = rnd(3), i = fourth ? rnd(4) : rnd(3); Bytes b = { (uint8_t)(0x60 + 4 * k + i) }; for (int n = 1 << k; n--;) b.push_back(byte()); return b; }
        case 10: return { (uint8_t)(0x26 + rnd(3)), low(), high() };
        default: return { (uint8_t)(0x29 + rnd(3)), low(), byte(), byte(), high(), byte(), byte() };
        }
    }
    Bytes tree(int nodes)
    {
        Bytes b;
        while (!rnd(3)) b = b + one();
        if (nodes <= 1) return b + leaf();
        const int left = 1 + rnd(nodes - 1), before = scales;
        const Bytes l = tree(left); scales = before;               /* scales are counted along a path */
        const Bytes r = tree(nodes - left);
        const int kind = l.size() > 255 ? 2 : rnd(3);
        if (kind == 0) return b + Bytes{ (uint8_t)(0x10 + rnd(13)), high(), low(), (uint8_t)l.size() } + l + r;
        if (kind == 1) return b + Bytes{ (uint8_t)(0x20 + rnd(3)), byte(), (uint8_t)l.size() } + l + r;
        const uint8_t op = (uint8_t)(0x23 + rnd(3));
        const size_t n = rnd(2) ? l.size() : r.size();             /* either part may stand in front */
        if (n == l.size()) return b + Bytes{ op, high(), low(), 0, 0, (uint8_t)(n >> 8), (uint8_t)n } + l + r;
        return b + Bytes{ op, high(), low(), (uint8_t)(n >> 8), (uint8_t)n, 0, 0 } + r + l;
    }
};
static float g_scale, g_origin[3];
static uint32_t g_size;
static void put_tree(const Bytes& t, const float info[4])
{
    if (t.size() > 0x00D00000u) { fprintf(stderr, "tree too large\n"); abort(); }
    for (int s = 0; s < 2; s++) {
        side(s);
        memcpy(vm_base + TREE, t.data(), t.size());
        for (int i = 0; i < 4; i++) { uint32_t v; memcpy(&v, info + i, 4); vm_write32(CODE + 0x10 + 4 * (uint32_t)i, v); }
        vm_write32(CODE + 0x20, TREE); vm_write32(CODE + 0x24, (uint32_t)t.size()); vm_write32(CODE + 0x28, (uint32_t)t.size());
    }
    memcpy(g_origin, info, 12); g_scale = info[3]; g_size = (uint32_t)t.size();
}
static void made_up_tree(int nodes)
{
    Maker m;
    m.wide = rnd(9); m.fourth = !rnd(40);
    Bytes t, more;
    if (!rnd(4)) t = { 0x0D, byte(), byte(), byte(), byte() };      /* first byte 0D: keys with the number of the chunk */
    const int chunks = rnd(3) ? 0 : 1 + rnd(4);
    for (int i = 0; i < chunks; i++) { m.scales = rnd(4); m.chunks = i; Bytes b = m.tree(1 + rnd(20)); if (b.size() > 1024) b = m.leaf(); b.resize(1024); more = more + b; }
    m.chunks = chunks; m.scales = rnd(20);
    for (;;) { const Bytes b = m.tree(nodes); if (b.size() < 65000) { t = t + b; break; } }
    if (chunks) { t.resize(65536); t = t + more; }
    const bool even = rnd(2);                                      /* then places in the tree are exact numbers in the world */
    const float info[4] = { even ? 0.f : (float)rnd(2000) / 7.f - 100.f, even ? 0.f : (float)rnd(2000) / 9.f - 100.f, even ? 0.f : (float)rnd(2000) / 11.f, even ? 65536.f : 1000.f + (float)rnd(1000000) };
    put_tree(t, info);
}

/* ------------------------------------------------------------------------------------------------ one query on both sides */
struct Box { float v[8]; };
static float world(int axis, float u) { return g_origin[axis] + u * 65536.f / g_scale; }
static Box a_box(float size)
{
    Box b;
    const bool whole = !rnd(3);                                    /* limits that are whole numbers of the tree, and next to it */
    for (int i = 0; i < 3; i++) {
        float lo = (float)rnd(65536) / 256.f, hi = lo + (float)rnd(65536) / 65536.f * size;
        if (whole) {
            const float near_[5] = { 0.f, 1.f / 65536.f, -1.f / 65536.f, 1.f / 256.f, -1.f / 256.f };
            lo = std::floor(lo) + near_[rnd(5)]; hi = std::floor(hi) + near_[rnd(5)];
        }
        if (!rnd(200)) std::swap(lo, hi);
        b.v[i] = world(i, lo); b.v[4 + i] = world(i, hi);
    }
    b.v[3] = b.v[7] = std::numeric_limits<float>::quiet_NaN();     /* nobody reads them */
    if (!rnd(200)) {
        const float odd[8] = { std::numeric_limits<float>::quiet_NaN(), INFINITY, -INFINITY, 1e30f, -1e30f, 1e-40f, -0.f, -std::numeric_limits<float>::quiet_NaN() };
        for (int n = 1 + rnd(3); n--;) b.v[rnd(4) + 4 * rnd(2)] = odd[rnd(8)];
    }
    return b;
}
static void put_box(const Box& b)
{
    for (int i = 0; i < 8; i++) { uint32_t v; memcpy(&v, &b.v[i], 4); v = __builtin_bswap32(v); for (int s = 0; s < 2; s++) memcpy(g_mem[s] + BOX + 4 * i, &v, 4); }
}
static void put_list(uint32_t have, uint32_t cap, uint32_t flags = 0x80000000u)
{
    for (int s = 0; s < 2; s++) {
        side(s);
        g_top[s] = KEYS + std::max(0x2000u, (4 * cap + 127) & ~127u);
        vm_write32(LIST, KEYS); vm_write32(LIST + 4, have); vm_write32(LIST + 8, cap | (cap ? flags : 0));
        for (uint32_t i = 0; i < have; i++) vm_write32(KEYS + 4 * i, 0x5A5A0000u + i);
    }
}
static ppu_context query(int s)
{
    side(s);
    ppu_context c = fresh_ctx();
    c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST;
    if (s) func_0FFF0021(&c); else func_01286120(&c);
    drain(&c);
    return c;
}
static uint32_t same_result(const ppu_context& a, const ppu_context& b, const char* what)
{
    same_abi(a, b, what);
    const uint8_t *const x = g_mem[0], *const y = g_mem[1];
    const uint32_t la = be32(x + LIST), n = be32(x + LIST + 4);
    CHECK(!memcmp(x + LIST, y + LIST, 12), "%s: list of %u of %08X, native %u of %08X", what, n, be32(x + LIST + 8), be32(y + LIST + 4), be32(y + LIST + 8));
    CHECK(!memcmp(x + la, y + la, 4 * n), "%s: other keys (%u)", what, n);
    CHECK(!memcmp(x + OBJ, y + OBJ, 0x50), "%s: the query object", what);
    CHECK(g_top[0] == g_top[1], "%s: grown at other moments", what);
    return n;
}
static void same_memory(const char* what)                          /* everything but the stack */
{
    if (!memcmp(g_mem[0], g_mem[1], STACK_END)) return;
    uint32_t i = 0; while (g_mem[0][i] == g_mem[1][i]) i++;
    CHECK(false, "%s: memory at %08X", what, i);
}
static void start()
{
    for (int s = 0; s < 2; s++) {
        memset(g_mem[s], 0, MEM); side(s);
        vm_write32(TOC + 0x650, FLAG); vm_write8(FLAG, 4);
        /* the jump tables of the two functions, offsets as the lifter wrote them down */
        extern const uint32_t mopp_table_a[108], mopp_table_b[108];
        vm_write32(TOC + 0x658, 0x01005000); vm_write32(TOC + 0x668, 0x01005200);
        for (uint32_t i = 0; i < 108; i++) { vm_write32(0x01005000 + 4 * i, mopp_table_a[i] - 0x01005000); vm_write32(0x01005200 + 4 * i, mopp_table_b[i] - 0x01005200); }
    }
}

struct Tree { float info[4]; Bytes b; };
static std::vector<Tree> g_real;
static void read_trees(const char* name)
{
    FILE* f = name && strcmp(name, "-") ? fopen(name, "rb") : nullptr;
    if (!f) return;
    uint32_t n; uint8_t info[16];
    while (fread(&n, 4, 1, f) == 1 && fread(info, 16, 1, f) == 1) {
        Tree t; t.b.resize(n);
        for (int i = 0; i < 4; i++) t.info[i] = bef(info + 4 * i);
        if (fread(t.b.data(), 1, n, f) != n) break;
        g_real.push_back(t);
    }
    fclose(f);
}

static unsigned long long g_queries, g_hits, g_keys, g_most;
static void both(const Box& b, uint32_t have, uint32_t cap, const char* what, uint32_t flags = 0x80000000u)
{
    put_box(b); put_list(have, cap, flags);
    const ppu_context x = query(0), y = query(1);
    const uint32_t n = same_result(x, y, what) - have;
    g_queries++; g_hits += n != 0; g_keys += n; if (n > g_most) g_most = n;
}
/* A larger box finds at least the keys of the smaller one: what a memory of empty places would rest on. */
static unsigned long long g_pairs_of_boxes;
static void larger(const Box& b)
{
    Box big = b;
    for (int i = 0; i < 3; i++) { if (b.v[i] != b.v[i] || b.v[4 + i] != b.v[4 + i]) return; const float d = (float)rnd(256) / 8.f * 65536.f / g_scale; big.v[i] -= d; big.v[4 + i] += d; }
    std::vector<uint32_t> k[2];
    for (int j = 0; j < 2; j++) {
        put_box(j ? big : b); put_list(0, 1024); query(0);
        for (uint32_t i = 0, n = vm_read32(LIST + 4); i < n; i++) k[j].push_back(vm_read32(vm_read32(LIST) + 4 * i));
        std::sort(k[j].begin(), k[j].end());
    }
    CHECK(std::includes(k[1].begin(), k[1].end(), k[0].begin(), k[0].end()), "a larger box has fewer keys (%zu, %zu)", k[0].size(), k[1].size());
    g_pairs_of_boxes++;
    memcpy(g_mem[0] + KEYS, g_mem[1] + KEYS, g_top[0] - KEYS);     /* this was the lifted side only */
}

static void test_same(int trees, int boxes)
{
    for (int t = 0; t < trees; t++) {
        made_up_tree(rnd(20) ? 1 + rnd(60) : 1 + rnd(600));
        const float size = (float)(1 << rnd(9));
        for (int i = 0; i < boxes; i++) {
            const uint32_t cap = rnd(4) ? 1024 : (uint32_t)rnd(12), have = rnd(3) ? 0 : (uint32_t)rnd((int)(cap < 40 ? cap : 40) + 1);
            both(a_box(size), have, cap, "made-up tree");
        }
        if (!(t & 255)) same_memory("made-up tree");
        if (!(t & 15)) larger(a_box(size));
    }
    for (size_t t = 0; t < g_real.size(); t++) {
        put_tree(g_real[t].b, g_real[t].info);
        for (int i = 0; i < 300; i++) both(a_box((float)(1 << rnd(i % 50 ? 6 : 9))), 0, i & 7 ? 1024 : 0, "a map's tree");
        same_memory("a map's tree");
        for (int i = 0; i < 4; i++) larger(a_box(8.f));
    }
    printf("%llu queries, %.1f %% with a hit, %.1f keys each, %llu at most; %d times the list grew; %llu pairs of a box and a larger one\n",
           g_queries, 100. * (double)g_hits / (double)g_queries, (double)g_keys / (double)g_queries, g_most, g_grown, g_pairs_of_boxes);
    CHECK(g_hits > g_queries / 10 && g_hits < g_queries, "the boxes test too little");
}

/* `depth` splits one in the other on the left side, all of them touched on both sides */
static Bytes comb(int depth) { Bytes b; for (int i = 0; i < depth; i++) b = b + Bytes{ 0x23, 255, 0, 0, 0, (uint8_t)((7 * (depth - 1 - i) + 1 + i) >> 8), (uint8_t)(7 * (depth - 1 - i) + 1 + i) }; for (int i = 0; i <= depth; i++) b.push_back((uint8_t)(0x30 + i % 32)); return b; }
static const float kPlain[4] = { 0, 0, 0, 65536.f };
static const Box kAll = { { 1, 1, 1, 0, 254, 254, 254, 0 } }, kSome = { { 10, 10, 10, 0, 12, 12, 12, 0 } };

static void test_edges()
{
    put_tree({ 0x00 }, kPlain); both(kAll, 0, 16, "an empty tree");
    for (int d : { 1, 2, 100, 254, 255 }) { put_tree(comb(d), kPlain); for (uint32_t cap : { 0u, 1u, 7u, 1024u }) both(kAll, 0, cap, "a deep tree"); }
    CHECK(g_most == 256 && !g_left.load(), "the deepest tree gave %llu keys, %llu left", g_most, g_left.load());
    /* more than 16 bits of scale: the shift then leaves nothing but the sign */
    for (int n = 1; n < 24; n++) for (int bits = 1; bits <= 4; bits++) for (int k = 0; k < 30; k++) {
        Bytes t;
        for (int i = 0; i < n; i++) t = t + (k & 4 ? Bytes{ (uint8_t)bits, byte(), byte(), byte() } : Bytes{ (uint8_t)bits, 0, 0, 0 });
        t = t + Bytes{ (uint8_t)(0x10 + rnd(3)), (uint8_t)rnd(k & 1 ? 4 : 255), (uint8_t)rnd(k & 2 ? 4 : 255), 1, 0x31, 0x32 };
        put_tree(t, kPlain);
        Box b; for (int a = 0; a < 3; a++) { b.v[a] = k % 5 ? (float)rnd(250) / 200.f / (float)(1 << rnd(16)) : -.001f; b.v[4 + a] = b.v[a] + (float)rnd(200) / (float)(1 << rnd(20)); }
        both(b, 0, 4, "many scales");
    }
    CHECK(!g_left.load(), "a tree with 23 scales is left");
    /* large numbers in the commands, as the maps have them: jumps over 32 and 64 KB, chunks over 255; the rest of the tree is ends. Once
     * more with the number of the chunk in the key */
    for (uint32_t p : { 0u, 5u }) {
        Bytes t(0x60400, 0);
        auto at = [&t](size_t a, const Bytes& b) { std::copy(b.begin(), b.end(), t.begin() + (ptrdiff_t)a); return a + b.size(); };
        if (p) at(0, { 0x0D, 1, 2, 3, 4 });
        const size_t a = at(p, { 0x23, 160, 80, 0x90, 0, 0, 0 });      /* right behind it, left 0x9000 further */
        const size_t b = at(at(a, { 0x07, 1, 0x23, 0x45 }) + 0x12345, { 0x06, 0xC0, 0x01 });
        at(b + 0xC001, { 0x51, 0xFE, 0xDC });
        const size_t l = at(a + 0x9000, { 0x24, 160, 80, 0, 0, 0xFF, 0xF0 });
        at(l, { 0x0C, 3, 1 });
        at(l + 0xFFF0, { 0x53, 0x89, 0xAB, 0xCD, 0xEF });
        at(0x301 << 9, { 0x10, 160, 80, 5, 0x0A, 0xFF, 0xFF, 0x50, 0xFF, 0x52, 0xFE, 0xDC, 0xBA });
        put_tree(t, kPlain);
        for (int i = 0; i < 1000; i++) both(a_box(128.f), 0, 16, "large numbers");
    }
    CHECK(!g_left.load(), "a tree with large numbers is left");
    /* long lists, and the two upper bits next to the capacity */
    put_tree(comb(9), kPlain);
    for (uint32_t flags : { 0u, 0x40000000u, 0x80000000u, 0xC0000000u }) for (uint32_t cap : { 3u, 5000u }) for (uint32_t room : { 0u, 4u, 40u }) both(kAll, cap, cap + room, "a long list", flags);
    /* every command alone, with every place of a box around its two limits */
    for (int op = 0; op < 0x6C; op++) {
        if (op == 8 || op == 14 || op == 15 || (op >= 0x1D && op < 0x20) || (op >= 0x2C && op < 0x30) || (op >= 0x54 && op < 0x60) || op == 0x0C || op == 0x63 || op == 0x67 || op == 0x6B) continue;
        for (int k = 0; k < 60; k++) {
            const int b1 = 4 + rnd(60), b2 = 4 + rnd(60);
            Bytes t = { (uint8_t)op, (uint8_t)b1, (uint8_t)b2 };
            if (op == 5) t = { 5, 1, 0, 0x31 };
            else if (op == 6) t = { 6, 0, 1, 0, 0x31 };
            else if (op == 7) t = { 7, 0, 0, 1, 0, 0x31 };
            else if (op >= 0x10 && op < 0x1D) t = t + Bytes{ 1, 0x31, 0x32 };
            else if (op >= 0x20 && op < 0x23) t = { (uint8_t)op, (uint8_t)b1, 1, 0x31, 0x32 };
            else if (op >= 0x23 && op < 0x26) t = t + Bytes{ 0, 1, 0, 0, 0x32, 0x31 };
            else if (op >= 0x26 && op < 0x29) t = t + Bytes{ 0x31 };
            else if (op >= 0x29 && op < 0x2C) t = { (uint8_t)op, (uint8_t)b1, 0, 0, (uint8_t)b2, 0, 0, 0x31 };
            else if (op >= 1 && op < 5) t = { (uint8_t)op, 1, 2, 3, 0x10, (uint8_t)b1, (uint8_t)b2, 1, 0x31, 0x32 };
            else if (op == 9 || (op >= 0x60 && op < 0x63)) t = { (uint8_t)op, byte(), 0x31 };
            else if (op == 0x0A || (op >= 0x64 && op < 0x67)) t = { (uint8_t)op, byte(), byte(), 0x31 };
            else if (op == 0x0B || op == 0x0D || (op >= 0x68 && op < 0x6B)) t = { (uint8_t)op, byte(), byte(), byte(), byte(), 0x31 };
            else t = t + Bytes{ byte(), byte() };
            put_tree(t, kPlain);
            for (int i = 0; i < 64; i++) {
                Box b;
                for (int a = 0; a < 3; a++) { const int to = rnd(2) ? b1 : b2; b.v[a] = (float)(to + rnd(5) - 2) + (rnd(2) ? 0.f : (float)(rnd(3) - 1) / 65536.f); b.v[4 + a] = b.v[a] + (float)rnd(4) + (rnd(2) ? 0.f : 1.f / 65536.f); }
                both(b, 0, 4, "one command");
            }
        }
    }
    /* 29 to 2B with all three bytes of their limits, boxes one step beside them */
    for (int k = 0; k < 3000; k++) {
        const uint32_t low = (uint32_t)rnd(0xF00000) + 16, up = low + (uint32_t)rnd(0x1000);
        const int a = rnd(3);
        put_tree({ (uint8_t)(0x29 + a), (uint8_t)(low >> 16), (uint8_t)(low >> 8), (uint8_t)low, (uint8_t)(up >> 16), (uint8_t)(up >> 8), (uint8_t)up, 0x31 }, kPlain);
        for (int side_ = 0; side_ < 2; side_++) for (int d = -3; d < 4; d++) {
            Box b = kSome;
            b.v[a + 4] = (float)((int)(side_ ? up : low) + d) / 65536.f + (side_ ? 1.f : 0.f); b.v[a] = b.v[a + 4] - 1.f;
            both(b, 0, 4, "a limit of 3 bytes");
        }
    }
    /* through the wrapper func_0103D810, which makes the list and the query object on its own stack */
    for (int t = 0; t < 400; t++) {
        made_up_tree(1 + rnd(60));
        for (int s = 0; s < 2; s++) {
            side(s);
            vm_write32(SHAPE + 0x14, TREE); vm_write32(SHAPE + 0x18, g_size);
            memcpy(vm_base + SHAPE + 0x20, vm_base + CODE + 0x10, 16);
            const float k = 65536.f; uint32_t v; memcpy(&v, &k, 4); vm_write32(TOC - 0x20000 - 0x4A00, v);
        }
        for (int i = 0; i < 20; i++) {
            put_box(a_box(64.f));
            const uint32_t room = (uint32_t)rnd(3) * 100;
            ppu_context c[2];
            for (int s = 0; s < 2; s++) {
                side(s); g_top[s] = KEYS + 0x2000;
                memset(vm_base + KEYS, 0x77, 0x1000);
                c[s] = fresh_ctx();
                c[s].gpr[2] = TOC - 0x20000; c[s].gpr[3] = SHAPE; c[s].gpr[4] = BOX; c[s].gpr[5] = KEYS; c[s].gpr[6] = room;
                func_0103D810(&c[s]); drain(&c[s]);
            }
            same_abi(c[0], c[1], "the wrapper");
            CHECK(c[0].gpr[3] == c[1].gpr[3], "the wrapper: %u keys, native %u", (uint32_t)c[0].gpr[3], (uint32_t)c[1].gpr[3]);
            CHECK(!memcmp(g_mem[0] + KEYS, g_mem[1] + KEYS, g_top[0] - KEYS), "the wrapper: other keys");
        }
    }
    same_memory("edges");
    /* a list in memory that an SPU has reserved: every store has to take the careful way */
    static uint8_t bits[0x08000000u >> 10];
    const uint32_t line = KEYS >> 7; bits[line >> 3] |= (uint8_t)(1 << (line & 7));
    g_spu_coh_bits = bits; g_marked = KEYS;
#ifdef LIFT_OPT
    ppu_pgcls[KEYS >> 12] |= 2;
#endif
    put_tree(comb(60), kPlain); g_slow_stores = 0;
    both(kAll, 0, 1024, "a reserved line");
    CHECK(g_slow_stores >= 2 * 32, "%u stores the careful way", g_slow_stores);
    g_spu_coh_bits = nullptr; g_marked = 0;
#ifdef LIFT_OPT
    ppu_pgcls[KEYS >> 12] = 0;
#endif
}

/* What the native code does not do: it must say no before it has written anything, and the lifted code then gives the result. */
static void test_left()
{
    auto refuses = [](const char* what) {
        put_box(kAll); put_list(3, 16);
        for (int s = 0; s < 2; s++) memset(g_mem[s] + OBJ, 0x33, 0x50);
        side(1);
        ppu_context c = fresh_ctx(); c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST;
        const ppu_context before = c;
        CHECK(!ds_mopp_query(&c, func_01286120, func_0117F548), "%s: not refused", what);
        CHECK(!memcmp(&c, &before, sizeof c), "%s: registers changed", what);
        same_memory(what);
    };
    for (int op = 0; op < 256; op++) {
        const bool known = op < 8 || (op >= 9 && op <= 0x0D) || (op >= 0x10 && op < 0x1D) || (op >= 0x20 && op < 0x2C) || (op >= 0x30 && op < 0x54) || (op >= 0x60 && op < 0x6C);
        if (known && op != 0x63 && op != 0x67 && op != 0x6B) continue;
        /* two keys before it: they must not stay on the list */
        put_tree({ 0x10, 255, 0, 1, 0x31, 0x10, 255, 0, 1, 0x32, (uint8_t)op, 1, 2, 3, 4, 0x33 }, kPlain);
        refuses("a command it does not know");
        if (op == 0x63 || op == 0x67 || op == 0x6B) both(kAll, 3, 16, "the fourth property");
    }
    for (Bytes t : { Bytes{ 0x05, 9, 0, 0 }, Bytes{ 0x06, 1, 0, 0 }, Bytes{ 0x07, 0, 1, 0, 0 }, Bytes{ 0x0C, 0, 1 }, Bytes{ 0x23, 255, 0, 0, 0, 1, 0, 0x31 }, Bytes{} }) { put_tree(t, kPlain); refuses("a jump out of the tree"); }
    for (int d : { 256, 300 }) { put_tree(comb(d), kPlain); refuses("a tree that is too deep"); both(kAll, 0, 1024, "a tree that is too deep"); }
    { Bytes t; for (int i = 0; i < 30; i++) t = t + Bytes{ 1, 0, 0, 0 }; t.push_back(0x31); put_tree(t, kPlain); refuses("too many scales"); both(kAll, 0, 16, "too many scales"); }
    put_tree(comb(3), kPlain);
    side(0); vm_write8(FLAG, 0); side(1); vm_write8(FLAG, 0);
    refuses("Havok is not set up");
    both(kAll, 0, 16, "Havok is not set up");                      /* the lifted code sets it up */
    CHECK(g_mem[0][FLAG] == 4 && g_mem[1][FLAG] == 4, "the flag");
    vm_inline_st_ok = 1; vm_inline_ok = 0;
    side(1); { ppu_context c = fresh_ctx(); (void)c; CHECK(!readable(TREE, 4), "a memory diagnostic"); }
    vm_inline_ok = 1;
    both(kAll, 0, 16, "afterwards");
    printf("%llu queries, %llu left to the lifted code\n", g_queries, g_left.load());
}

/* The compare mode has to find a fault made on purpose: the program's own code sees another tree than the native code, whichever of the
 * two comes first. */
static int g_fault;
static void faulty(ppu_context* c)                                 /* in the place of the lifted function */
{
    static uint8_t keep;
    const uint32_t at = TREE + (g_fault == 1 ? 1 : 4);
    const bool tree = g_fault == 1 || g_fault == 2;
    if (tree) { keep = vm_base[at]; vm_base[at] = g_fault == 1 ? 10 : 0x3F; }        /* a limit moved to where the box ends; another key */
    func_01286120(c); drain(c);
    if (tree) vm_base[at] = keep;
    if (g_fault == 3) vm_write32(OBJ + 0x14, vm_read32(OBJ + 0x14) ^ 1);
}
static void test_compare()
{
    put_tree({ 0x10, 12, 0, 1, 0x31, 0x32 }, kPlain);                 /* left when lo < 12, right when hi > 0 */
    const Box b = { { 11, 11, 11, 0, 14, 14, 14, 0 } };
    for (g_fault = 0; g_fault < 4; g_fault++)
        for (int i = 0; i < 3; i++) {
            put_box(b); put_list((uint32_t)i % 3, 2);
            const unsigned long long before = g_differ.load();
            side(1);
            ppu_context c = fresh_ctx(); c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST;
            CHECK(ds_mopp_query(&c, faulty, func_0117F548) == 1, "the compare mode does the job");
            CHECK((g_differ.load() != before) == (g_fault != 0), "fault %d, turn %d: %s", g_fault, i, g_fault ? "not found" : "found where none is");
        }
    const unsigned long long faults = g_differ.load();
    for (int t = 0; t < 300; t++) { made_up_tree(1 + rnd(60)); for (int i = 0; i < 100; i++) both(a_box((float)(1 << rnd(9))), 0, (uint32_t)rnd(20), "compare mode"); }
    CHECK(g_differ.load() == faults, "differences where none are");
    std::this_thread::sleep_for(std::chrono::milliseconds(5100));
    both(kAll, 0, 16, "compare mode");
    printf("%llu queries, faults found: %llu\n", g_queries, faults);
}

/* ------------------------------------------------------------------------------------------------ time */
static void row(const char* name, const std::vector<Box>& boxes, int rounds)
{
    if (boxes.empty()) return;
    double best[2] = { 1e30, 1e30 }; unsigned long long keys = 0;
    for (int r = 0; r < rounds; r++) for (int s = 0; s < 2; s++) {
        double ns = 0; keys = 0;
        for (const Box& b : boxes) {
            put_box(b); side(s); vm_write32(LIST + 4, 0);
            ppu_context c = fresh_ctx(); c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST;
            const auto t0 = std::chrono::steady_clock::now();
            if (s) func_0FFF0021(&c); else func_01286120(&c);
            drain(&c);
            ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
            keys += vm_read32(LIST + 4);
        }
        best[s] = std::min(best[s], ns / (double)boxes.size());
    }
    printf("%-34s %6zu boxes, %5.1f keys each: lifted %7.0f ns, native %6.0f ns, %.1f times\n", name, boxes.size(), (double)keys / (double)boxes.size(), best[0], best[1], best[0] / best[1]);
}
static void test_time()
{
    put_list(0, 4096);
    std::vector<Box> hit, none;
    for (int t = 0; t < 40; t++) {                                  /* one tree, so the last one's boxes are used */
        made_up_tree(400); hit.clear(); none.clear();
        for (int i = 0; i < 2000; i++) { const Box b = a_box(4.f); put_box(b); side(0); vm_write32(LIST + 4, 0); query(0); (vm_read32(LIST + 4) ? hit : none).push_back(b); }
        if (hit.size() > 300 && none.size() > 300) break;
    }
    row("made-up tree, with a hit", hit, 5); row("made-up tree, no hit", none, 5);
    if (g_real.empty()) return;
    /* the player's maps: boxes of 0.2 to 0.8 m at places in the mesh's own box; 60 of the larger trees after another, so a cold cache */
    std::vector<double> all[2][2]; double sum[2][2] = {}; unsigned long long n[2] = {}, keys = 0;
    for (size_t t = 0; t < g_real.size(); t++) {
        if (g_real[t].b.size() < 20000) continue;
        put_tree(g_real[t].b, g_real[t].info); put_list(0, 4096);
        for (int i = 0; i < 400; i++) {
            Box b;
            for (int a = 0; a < 3; a++) { b.v[a] = world(a, (float)rnd(65536) / 256.f); b.v[4 + a] = b.v[a] + .2f + (float)rnd(600) / 1000.f; }
            put_box(b);
            double ns[2]; uint32_t k = 0;
            for (int j = 0; j < 2; j++) {
                const int s = j ^ (i & 1);
                side(s); vm_write32(LIST + 4, 0);
                ppu_context c = fresh_ctx(); c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST;
                const auto t0 = std::chrono::steady_clock::now();
                if (s) func_0FFF0021(&c); else func_01286120(&c);
                drain(&c);
                ns[s] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
                k = vm_read32(LIST + 4);
            }
            const int h = k != 0; n[h]++; keys += k; for (int s = 0; s < 2; s++) sum[h][s] += ns[s];
        }
    }
    for (int h = 1; h >= 0; h--) if (n[h]) printf("maps, small boxes, %-15s %6llu boxes, %5.1f keys each: lifted %7.0f ns, native %6.0f ns, %.1f times\n", h ? "with a hit" : "no hit",
        n[h], h ? (double)keys / (double)n[h] : 0., sum[h][0] / (double)n[h], sum[h][1] / (double)n[h], sum[h][0] / sum[h][1]);
}

int main(int argc, char** argv)
{
    const int what = argc > 1 ? atoi(argv[1]) : 1;
    if (argc > 3) g_seed += (uint64_t)atoi(argv[3]) * 0x1234567890ABCDull;
    for (int s = 0; s < 2; s++) g_mem[s] = (uint8_t*)calloc(MEM + 4096, 1);
    read_trees(argc > 2 ? argv[2] : nullptr);
    start();
    if (what == 1) { test_edges(); test_same(4000, 100); }
    else if (what == 2) test_compare();
    else if (what == 3) test_left();
    else if (what == 4) test_time();
    else { put_tree(comb(9), kPlain); side(1); put_box(kAll); ppu_context c = fresh_ctx(); c.gpr[3] = OBJ; c.gpr[4] = CODE; c.gpr[5] = BOX; c.gpr[6] = LIST; CHECK(!ds_mopp_query(&c, func_01286120, func_0117F548), "switched off"); }
    if (g_bad) fprintf(stderr, "%d checks failed\n", g_bad);
    else printf("ok\n");
    return g_bad != 0;
}
