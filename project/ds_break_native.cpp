/* Demon's Souls: the costly parts of breaking many objects at once, written natively (docs/NOTES.md fix 373). All off by
 * default until measured. Each is called from one line at the top of a lifted function (in every disc's patch, NOTES fix 486):
 * a hook returns 1 when it has done the whole job of that function and 0 when the lifted code has to do it. It gets that function
 * as `self`, whatever its name is on that disc. The names below are those of the US program.
 *
 *  DES_BREAK_NATIVE=<n>     all three below at once: 0 the lifted code (default), 1 the native code, 2 compare: the lifted code
 *                           does the work, the native code works out the same on the side, and every difference is counted
 *  DES_BREAK_BATCHADD=<n>   func_01242970: a batch of at most 64 new bodies goes into the broadphase (Havok's 3-axis sweep and
 *                           prune, hkp3AxisSweep). It sorts the new end points in on three axes and walks the x axis for new pairs.
 *  DES_BREAK_PAIRS=<n>      func_015C1CD0: which of the new pairs may collide, by the game's own filter (Class01858CF0),
 *                           alone or in a list with Havok's filter for bodies that a constraint joins (as in every map)
 *  DES_BREAK_CLONE=<n>      func_001E19F8: collision layer, friction and damping steps of the pieces of a fresh clone
 *  DES_BREAK_SPREAD=<n>     func_001E80F8, the queue that puts pieces into the physics at the start of a step: <n> pieces for every
 *                           1/60 s of the step go in (400: 200 a step at 120 fps), whole objects in their order, the rest in the
 *                           next steps; up to half as many again go in at once. NOT the same result: held pieces stand still for
 *                           that long. With 400, 1,000 pieces are all in after 2.5/60 s, which is one frame of the game at 30 fps.
 *
 * With 1 the memory of the game afterwards is the same byte for byte, except that lists which must grow may land at other addresses: the
 * lifted broadphase borrows memory for its own lists when more than 256 bodies are open, the native one does not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include <vector>
#include "ppu_recomp.h"
#include "ds_disc.h"
#include "ppu_vmx.h"
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define BRK_SSE2 1
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#define BRK_NEON 1
#endif

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_indirect_call(ppu_context* ctx);
void ds_break_count_queue(ppu_context* ctx);          /* ds_break_test.cpp: the DES_PERF line */
}
typedef void (*Lifted)(ppu_context* ctx);

namespace {

/* ------------------------------------------------------------------------------------------------ switches, compare counts */

enum { BATCHADD, PAIRS, CLONE, NSWITCH };
const char* const kEnv[NSWITCH] = { "DES_BREAK_BATCHADD", "DES_BREAK_PAIRS", "DES_BREAK_CLONE" };
const char* const kWhat[NSWITCH] = { "broadphase batch add", "pair filter", "clone set-up" };

struct Switches {
    int mode[NSWITCH];
    int spread;
    Switches()
    {
        const char* e = getenv("DES_BREAK_NATIVE");
        const int all = e ? atoi(e) : 0;
        for (int i = 0; i < NSWITCH; i++) {
            e = getenv(kEnv[i]);
            mode[i] = e && *e ? atoi(e) : all;
            if (mode[i] < 0 || mode[i] > 2) mode[i] = 0;
            if (mode[i]) fprintf(stderr, "[break] %s: %s\n", kWhat[i], mode[i] == 1 ? "native" : "compare, the lifted code does the work");
        }
        e = getenv("DES_BREAK_SPREAD");
        spread = e && atoi(e) > 0 ? atoi(e) : 0;
        if (spread) fprintf(stderr, "[break] about %d new pieces for every 1/60 s of a step (DES_BREAK_SPREAD)\n", spread);
    }
};
const Switches& sw() { static const Switches s; return s; }

struct Count { std::atomic<unsigned long long> calls{0}, items{0}, bad{0}, lifted{0}, last_us{0}; };
Count g_count[NSWITCH];

/* one compared call; a line every 10 s */
void compared(int what, unsigned long long items, bool same)
{
    Count& c = g_count[what];
    const unsigned long long n = ++c.calls;
    c.items += items;
    if (!same) c.bad++;
    const unsigned long long now = ps3_qpc_us();
    unsigned long long last = c.last_us;
    if ((n == 1 || now - last >= 10000000ull) && c.last_us.compare_exchange_strong(last, now))
        fprintf(stderr, "[break] compare %s: %llu calls, %llu items, %llu calls differ, %llu left to the lifted code\n", kWhat[what],
                n, c.items.load(), c.bad.load(), c.lifted.load());
}
/* a call the native code leaves alone; the first one is reported */
int leave(int what)
{
    if (!g_count[what].lifted++) fprintf(stderr, "[break] %s: a case the native code does not know, left to the lifted code\n", kWhat[what]);
    return 0;
}
bool say(int what) { return g_count[what].bad < 10; }     /* the first ten differences in words */

/* ------------------------------------------------------------------------------------------------ guest memory and calls */

float f32(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
uint32_t bits(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

/* May [ea, ea+n) be read and written with plain host accesses? The same questions vm_write32 asks for one word: inside the
 * mapping, no memory diagnostic armed, and no line in it that an SPU holds a reservation on. From the globals, not from
 * ppu_mm: tools/lift_opt.py writes another ppu_recomp.h (Windows, Mac and Android build with it) whose ppu_mm has no spans. */
bool plain(uint32_t ea, uint64_t n)
{
    if (!n) return true;
    const uint32_t top = ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u ? ppu_vm_size : 0xE0000000u;
    if (ea < 0x10000u || ea + n > top || !vm_inline_ok || !vm_inline_st_ok) return false;
    if (g_barrier_sync_watch | g_null_sweep_hi) return false;
    const uint32_t poll = ppu_hle_inject_base + 0x2008u;           /* the gcm ref-poll word */
    if (poll >= ea && poll < ea + n) return false;
    if (const unsigned char* b = g_spu_coh_bits) {
        uint32_t line = ea >> 7;
        const uint32_t end = (uint32_t)((ea + n - 1) >> 7) + 1;
        for (; line < end; line++) {
            if (!(line & 7) && line + 8 <= end && !b[line >> 3]) { line += 7; continue; }
            if (b[line >> 3] >> (line & 7) & 1) return false;
        }
    }
    return true;
}

/* A guest call on a frame below the caller's. Every register is as before afterwards; returns r3. */
uint64_t guest(ppu_context* ctx, uint32_t fn, uint32_t toc, uint64_t r3, uint64_t r4, uint64_t r5 = 0, uint64_t r6 = 0)
{
    const ppu_context save = *ctx;
    ctx->gpr[1] = (save.gpr[1] - 0x200) & ~0xFull;
    vm_write64(ctx->gpr[1], save.gpr[1]);
    ctx->gpr[2] = toc; ctx->gpr[3] = r3; ctx->gpr[4] = r4; ctx->gpr[5] = r5; ctx->gpr[6] = r6;
    ctx->ctr = fn;
    ps3_indirect_call(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
    const uint64_t r = ctx->gpr[3];
    *ctx = save;
    return r;
}

/* The lifted function under a hook, called by the hook itself: `inside` makes the hook step aside. */
void lifted(ppu_context* ctx, Lifted fn, int& inside)
{
    inside++;
    fn(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
    inside--;
}

/* ------------------------------------------------------------------------------------------------ the broadphase batch add */

/* hkp3AxisSweep, read from func_01242970:
 *   +0x40, +0x50 offsets added to a box's min and max, +0x60 scale; +0xA0 nodes, +0xAC / +0xB8 / +0xC4 the end points of the
 *   x, y and z axis, +0xD0 number of markers, +0xD8 the markers. A list is {address, size, capacity | flags}.
 *   node, 16 bytes: six u16 = where its end points stand on the axes, then the body's handle. The order of the six comes from
 *   a table of the program (r2 + 0x50): byte offset = table[axis * 2 + (1 for a max)].
 *   end point, 4 bytes: u16 position (even: a min, odd: a max), u16 node. The first and last of an axis are the world's own.
 *   marker, 16 bytes: u16 node, then a list of u16 = the nodes that overlap it. A handle with bit 0 set is a marker's, the
 *   rest of the handle its offset in +0xD8. */
struct Event { uint32_t a, b; bool marker; };       /* marker: node b joins the list of node a; else the pair {a's handle, b's} */

inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
inline void put32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
inline void put16(uint8_t* p, uint16_t v) { v = __builtin_bswap16(v); memcpy(p, &v, 2); }
inline uint16_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }

/* The program's own quicksort (func_01238160 and its copy in func_01242970): equal positions end up in the order it leaves them in,
 * which decides the order of the pairs later. Host words, position << 16 | node; only the position counts. */
void sort_points(uint32_t* a, int lo, int hi)
{
    for (;;) {
        const uint32_t p = a[(lo + hi) >> 1] >> 16;
        int i = lo, j = hi;
        do {
            while (a[i] >> 16 < p) i++;
            while (a[j] >> 16 > p) j--;
            if (i <= j) {
                if (i != j) { const uint32_t t = a[i]; a[i] = a[j]; a[j] = t; }
                i++; j--;
            }
        } while (j >= i);
        if (lo < j) sort_points(a, lo, j);
        if (i >= hi) return;
        lo = i;
    }
}

/* The sorted new points into one axis, from the back, in place. A new point goes before old ones at the same position; the first
 * and last old one keep their ends. Returns where the first new point stands. */
int merge_points(uint8_t* axis, int old_n, const uint32_t* neu, int m, uint8_t* nodes, const uint32_t field[2])
{
    int k = old_n + m - 1, i = old_n - 1, j = m - 1;
    const auto put = [&](uint32_t w) {
        put32(axis + 4 * (size_t)k, w);
        put16(nodes + ((w & 0xFFFFu) << 4) + field[w >> 16 & 1], (uint16_t)k);
        k--;
    };
    put(be32(axis + 4 * (size_t)i)); i--;
    while (j >= 0) {
        if (i >= 1) {
            const uint32_t w = be32(axis + 4 * (size_t)i);
            if (w >> 16 >= neu[j] >> 16) { put(w); i--; continue; }
        }
        put(neu[j--]);
    }
    return k + 1;
}

/* The bodies whose x range is open during the walk; removing one moves the last into its place, as the program does it. */
struct Open {
    int n = 0;
    std::vector<uint32_t> lo, hi, node;             /* the node's six numbers as two words, and which one it is */
    void room(size_t c) { if (node.size() < c) { lo.resize(c); hi.resize(c); node.resize(c); } }
};

struct Work {
    Open neu, old;
    std::vector<uint32_t> at;                       /* node -> its place in the list it is open in */
    std::vector<Event> events;
    std::vector<uint32_t> points[3], handles;
    std::vector<uint8_t> nodes, axis[3];            /* compare mode */
    int inside_add = 0, inside_clone = 0, inside_queue = 0;
};
Work& work() { static thread_local Work* w; if (!w) w = new Work; return *w; }     /* one a thread, never freed */

/* every open body that overlaps node a (words lo, hi) on y and z, in the list's order */
template <class F> inline void overlaps(const Open& o, uint32_t lo, uint32_t hi, F&& hit)
{
    const int n = o.n;
    const uint32_t *L = o.lo.data(), *H = o.hi.data();
    int i = 0;
#if BRK_SSE2
    const __m128i vlo = _mm_set1_epi32((int)lo), vhi = _mm_set1_epi32((int)hi), mask = _mm_set1_epi32((int)0x80008000u), zero = _mm_setzero_si128();
    for (; i + 4 <= n; i += 4) {
        const __m128i r = _mm_or_si128(_mm_sub_epi32(_mm_loadu_si128((const __m128i*)(H + i)), vlo),
                                       _mm_sub_epi32(vhi, _mm_loadu_si128((const __m128i*)(L + i))));
        int m = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(r, mask), zero)));
        for (; m; m &= m - 1) hit(i + __builtin_ctz((unsigned)m));
    }
#elif BRK_NEON
    const uint32x4_t vlo = vdupq_n_u32(lo), vhi = vdupq_n_u32(hi), mask = vdupq_n_u32(0x80008000u);
    for (; i + 4 <= n; i += 4) {
        const uint32x4_t r = vorrq_u32(vsubq_u32(vld1q_u32(H + i), vlo), vsubq_u32(vhi, vld1q_u32(L + i)));
        const uint32x4_t z = vceqq_u32(vandq_u32(r, mask), vdupq_n_u32(0));
        uint64_t m = vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(z)), 0);
        while (m) { const int k = __builtin_ctzll(m) >> 4; hit(i + k); m &= ~(0xFFFFull << (16 * k)); }
    }
#endif
    for (; i < n; i++)
        if (!(((H[i] - lo) | (hi - L[i])) & 0x80008000u)) hit(i);
}

/* Along the x axis from the second point to the last but one. Events in the program's order. false: a max without its min (an old
 * body whose box is the wrong way round, a NaN for one). The program then takes a wrong body off its list and may write in front of
 * it; here that max is passed over, so the body stays open to the end: some pairs too many, none lost. */
bool sweep(Work& w, const uint8_t* nodes, const uint8_t* x, int size, int first_new, int old_nodes, int new_left)
{
    if (w.at.size() < 65536) w.at.resize(65536);    /* a point names its node with 16 bits */
    w.neu.n = w.old.n = 0;
    w.neu.room((size_t)size + 4); w.old.room((size_t)size + 4);
    w.events.clear();
    uint32_t* at = w.at.data();
    bool whole = true;
    for (int i = 1; i < size - 1; i++) {
        const uint32_t p = be32(x + 4 * (size_t)i), id = p & 0xFFFFu;
        const bool is_new = (int)id >= old_nodes;
        Open& o = is_new ? w.neu : w.old;
        if (p >> 16 & 1) {
            const uint32_t k = at[id];
            if (k >= (uint32_t)o.n || o.node[k] != id) { whole = false; continue; }
            const int last = --o.n;
            o.lo[k] = o.lo[last]; o.hi[k] = o.hi[last]; o.node[k] = o.node[last];
            at[o.node[k]] = k;
            if (is_new && !--new_left) break;       /* no new body from here on: nothing can be found any more */
            continue;
        }
        const uint8_t* me = nodes + ((size_t)id << 4);
        const uint32_t lo = be32(me), hi = be32(me + 4);
        if (i >= first_new) {
            const uint32_t mine = be32(me + 12);
            const auto test = [&](const Open& l) {
                overlaps(l, lo, hi, [&](int k) {
                    const uint32_t other = l.node[k], his = be32(nodes + ((size_t)other << 4) + 12);
                    if (mine & 1) w.events.push_back({ id, other, true });
                    else if (his & 1) w.events.push_back({ other, id, true });
                    else w.events.push_back({ other, id, false });
                });
            };
            test(w.neu);
            if (is_new) test(w.old);
        }
        o.lo[o.n] = lo; o.hi[o.n] = hi; o.node[o.n] = id;
        at[id] = (uint32_t)o.n++;
    }
    return whole;
}

/* a list's {address, size, capacity} */
struct List { uint32_t ea, data; int size, cap; };
List list_at(uint32_t ea)
{
    return { ea, vm_read32(ea), (int32_t)vm_read32(ea + 4), (int32_t)(vm_read32(ea + 8) & 0x3FFFFFFFu) };
}
/* The two list functions belong to another module of the program: 0117F548 and 01180A68, which the lifted code goes through, set
 * its r2 from ours like this. */
uint32_t list_toc(const ppu_context* ctx) { return (uint32_t)ctx->gpr[2] - 0x20000u + 0x1494u; }
/* room for `need` elements with the program's own function and its own rule: at least twice what it was */
void reserve(ppu_context* ctx, List& l, int need, int elem)
{
    if (need <= l.cap) return;
    const int want = need < 2 * l.cap ? 2 * l.cap : need;
    guest(ctx, DS.list_reserve, list_toc(ctx), l.ea, (uint64_t)(int64_t)want, (uint64_t)elem);
    l = list_at(l.ea);
}
/* one more element at the end, growing with the program's own function; returns its address */
uint32_t push(ppu_context* ctx, uint32_t ea, int elem)
{
    List l = list_at(ea);
    if (l.size == l.cap) { guest(ctx, DS.list_grow, list_toc(ctx), ea, (uint64_t)elem); l = list_at(ea); }
    vm_write32(ea + 4, (uint32_t)l.size + 1);
    return l.data + (uint32_t)l.size * (uint32_t)elem;
}

/* What a call will do, worked out before anything is written. */
struct Batch {
    uint32_t self, bodies, boxes, pairs;
    int n;
    List nodes, axis[3];
    uint32_t field[6], markers;
    int nmarkers;
};

/* false: something this code does not expect; the lifted code does it */
bool prepare(ppu_context* ctx, Work& w, Batch& b)
{
    b.self = (uint32_t)ctx->gpr[3];
    b.pairs = (uint32_t)ctx->gpr[6];
    const uint32_t lb = (uint32_t)ctx->gpr[4], lx = (uint32_t)ctx->gpr[5], r2 = (uint32_t)ctx->gpr[2];
    b.bodies = vm_read32(lb); b.n = (int32_t)vm_read32(lb + 4); b.boxes = vm_read32(lx);
    if ((int32_t)vm_read32(lx + 4) <= 0 || b.n <= 0 || b.n > 4096) return false;
    b.nodes = list_at(b.self + 0xA0);
    if (b.nodes.size < 1 || b.nodes.size + b.n > 32767) return false;
    const uint32_t table = vm_read32(r2 + 0x50);
    for (int i = 0; i < 6; i++) if ((b.field[i] = vm_read32(table + 4 * (uint32_t)i)) > 10 || b.field[i] & 1) return false;
    b.nmarkers = (int32_t)vm_read32(b.self + 0xD0); b.markers = vm_read32(b.self + 0xD8);

    alignas(16) uint8_t add_lo[16], add_hi[16], scale[16], top[16], bottom[16], bias[16], zero[16] = {}, lo[16], hi[16];
    const auto ld = [](uint8_t* d, uint32_t ea) { vm_raw_ld16(d, ea & ~15u); };
    ld(add_lo, b.self + 0x40); ld(add_hi, b.self + 0x50); ld(scale, b.self + 0x60);
    ld(top, vm_read32(r2 + 0x94)); ld(bottom, vm_read32(r2 + 0x9C)); ld(bias, vm_read32(r2 + 0x98));
    w.handles.resize((size_t)b.n);
    for (auto& p : w.points) p.resize(2 * (size_t)b.n);
    for (int i = 0; i < b.n; i++) {
        w.handles[(size_t)i] = vm_read32(b.bodies + 4 * (uint32_t)i);
        ld(lo, b.boxes + 32 * (uint32_t)i); ld(hi, b.boxes + 32 * (uint32_t)i + 16);
        for (uint8_t* v : { lo, hi }) {
            vmx_vaddfp(v, v, v == lo ? add_lo : add_hi, ctx->vscr);
            vmx_vmaddfp(v, v, zero, scale, ctx->vscr);
            vmx_vminfp(v, v, top, ctx->vscr);
            vmx_vmaxfp(v, v, bottom, ctx->vscr);
            vmx_vaddfp(v, v, bias, ctx->vscr);
        }
        const uint32_t id = (uint32_t)(b.nodes.size + i);
        for (int a = 0; a < 3; a++) {
            w.points[a][2 * (size_t)i] = (be32(lo + 4 * a) >> 7 & 0xFFFEu) << 16 | id;
            w.points[a][2 * (size_t)i + 1] = ((be32(hi + 4 * a) >> 7 & 0xFFFFu) | 1u) << 16 | id;
        }
        if (w.points[0][2 * (size_t)i] > w.points[0][2 * (size_t)i + 1]) return false;     /* the wrong way round: see sweep() */
    }
    for (int a = 0; a < 3; a++) {
        b.axis[a] = list_at(b.self + 0xAC + 12 * (uint32_t)a);
        if (b.axis[a].size < 2) return false;
        sort_points(w.points[a].data(), 0, 2 * b.n - 1);
        if (vm_read32(b.axis[a].data + 4 * (uint32_t)(b.axis[a].size - 1)) >> 16 < w.points[a][0] >> 16) return false;   /* no end mark */
    }
    return true;
}

/* nodes and axes with room for the new ones -> the new state and the events */
bool insert(Work& w, const Batch& b, uint8_t* nodes, uint8_t* const axis[3])
{
    int first = 0;
    for (int i = 0; i < b.n; i++) put32(nodes + 16 * (size_t)(b.nodes.size + i) + 12, w.handles[(size_t)i]);
    for (int a = 0; a < 3; a++) {
        const int at = merge_points(axis[a], b.axis[a].size, w.points[a].data(), 2 * b.n, nodes, b.field + 2 * a);
        if (!a) first = at;
    }
    for (int i = 0; i < b.nmarkers; i++) {                       /* markers reach over everything: their ends move with the size */
        uint8_t* m = nodes + ((size_t)vm_read16(b.markers + 16 * (uint32_t)i) << 4);
        put16(m + 4, (uint16_t)(be16(m + 4) + 2 * b.n));
        put16(m + 6, (uint16_t)(be16(m + 6) + 2 * b.n));
    }
    return sweep(w, nodes, axis[0], b.axis[0].size + 2 * b.n, first, b.nodes.size, b.n);
}

bool batch_plain(const Batch& b)
{
    if (!plain(b.nodes.data, 16ull * (unsigned)(b.nodes.size + b.n))) return false;
    for (const List& l : b.axis) if (!plain(l.data, 4ull * (unsigned)(l.size + 2 * b.n))) return false;
    return true;
}

bool batch_compare(ppu_context* ctx, Work& w, Batch& b, Lifted self)
{
    w.nodes.resize(16 * (size_t)(b.nodes.size + b.n));
    memcpy(w.nodes.data(), vm_base + b.nodes.data, 16 * (size_t)b.nodes.size);
    memset(w.nodes.data() + 16 * (size_t)b.nodes.size, 0, 16 * (size_t)b.n);
    uint8_t* axis[3];
    for (int a = 0; a < 3; a++) {
        w.axis[a].resize(4 * (size_t)(b.axis[a].size + 2 * b.n));
        memcpy(axis[a] = w.axis[a].data(), vm_base + b.axis[a].data, 4 * (size_t)b.axis[a].size);
    }
    const bool ok = insert(w, b, w.nodes.data(), axis);
    /* sizes before: the lifted code adds to them */
    const int pairs0 = (int32_t)vm_read32(b.pairs + 4);
    std::vector<std::pair<uint32_t, int>> lists;                 /* marker list -> its size before */
    const uint32_t mbase = vm_read32(b.self + 0xD8);
    const auto marker_list = [&](uint32_t node) { return (be32(w.nodes.data() + 16 * (size_t)node + 12) & ~1u) + mbase + 4; };
    for (const Event& e : w.events) {
        if (!e.marker) continue;
        const uint32_t l = marker_list(e.a);
        bool known = false;
        for (auto& k : lists) known |= k.first == l;
        if (!known) lists.push_back({ l, (int32_t)vm_read32(l + 4) });
    }
    lifted(ctx, self, w.inside_add);

    const char* bad = ok ? nullptr : "a body that closes without having opened";
    const uint8_t* gn = vm_base + vm_read32(b.self + 0xA0);
    if ((int32_t)vm_read32(b.self + 0xA4) != b.nodes.size + b.n || memcmp(gn, w.nodes.data(), w.nodes.size())) bad = "nodes";
    for (int a = 0; a < 3; a++) {
        const uint32_t l = b.self + 0xAC + 12 * (uint32_t)a;
        if ((int32_t)vm_read32(l + 4) != b.axis[a].size + 2 * b.n || memcmp(vm_base + vm_read32(l), w.axis[a].data(), w.axis[a].size())) bad = "end points";
    }
    int np = pairs0;
    const uint32_t pd = vm_read32(b.pairs);
    std::vector<int> pos;
    for (auto& k : lists) pos.push_back(k.second);
    for (const Event& e : w.events) {
        if (!e.marker) {
            const uint32_t p = pd + 8 * (uint32_t)np++;
            if (np > (int32_t)vm_read32(b.pairs + 4) || vm_read32(p) != be32(gn + 16 * (size_t)e.a + 12) || vm_read32(p + 4) != be32(gn + 16 * (size_t)e.b + 12)) { bad = "pairs"; break; }
        } else {
            const uint32_t l = marker_list(e.a);
            size_t k = 0;
            while (lists[k].first != l) k++;
            const int q = pos[k]++;
            if (q >= (int32_t)vm_read32(l + 4) || vm_read16(vm_read32(l) + 2 * (uint32_t)q) != e.b) { bad = "marker lists"; break; }
        }
    }
    if (!bad && np != (int32_t)vm_read32(b.pairs + 4)) bad = "number of pairs";
    for (size_t k = 0; !bad && k < lists.size(); k++) if (pos[k] != (int32_t)vm_read32(lists[k].first + 4)) bad = "marker lists";
    for (int i = 0; !bad && i < b.n; i++) if (vm_read32(w.handles[(size_t)i]) != (uint32_t)(b.nodes.size + i)) bad = "the bodies' node numbers";
    if (bad && say(BATCHADD))
        fprintf(stderr, "[break] compare broadphase batch add: %s differ (%d new in %d, %d events)\n", bad, b.n, b.nodes.size, (int)w.events.size());
    compared(BATCHADD, (unsigned)b.n, !bad);
    return true;
}

/* ------------------------------------------------------------------------------------------------ the pair filter */

/* Class01858CF0's filter, func_001CAD78 (reached through func_001CAD70, which takes 8 off the address). The layer matrix, then
 * the two system bits, then, for two bodies of one owner, bits 24-31 of the two filter words. */
bool may_collide(uint32_t f, uint32_t a, uint32_t b)
{
    const uint32_t fa = vm_read32(a + 0x1C), fb = vm_read32(b + 0x1C);
    if (!(vm_read64(f + 0x30 + ((fa & 63) << 3)) >> (fb & 63) & 1)) return false;
    const uint32_t ga = fa >> 6 & 3, gb = fb >> 6 & 3;
    if (ga && gb && ga == gb) return false;
    const auto owner = [](uint32_t c) -> uint32_t {
        const int8_t kind = (int8_t)vm_read8(c + 0x18);
        const uint32_t body = kind == 1 || kind == 2 ? c + (uint32_t)(int32_t)(int8_t)vm_read8(c + 0x10) : 0;
        const uint32_t ud = body ? vm_read32(body + 0xC) : 0;
        return ud ? vm_read32(ud) : 0;                           /* func_001DCE40 */
    };
    /* the lifted code asks for both bodies first; a missing one settles it either way */
    const uint32_t oa = owner(a), ob = oa ? owner(b) : 0;
    if (!oa || !ob || vm_read32(oa + 8) != vm_read32(ob + 8)) return true;
    return !(fa >> 24) || !(fb >> 24) || fa >> 24 != fb >> 24;
}
const uint32_t kFilterVtable = DS.filter_table + 0x34, kFilterSlot = DS.filter_ask;

/* Havok's hkpConstrainedSystemFilter, func_0131A590: two bodies joined by a constraint (other than a contact) do not collide. It walks
 * the constraints of the body that has fewer. 1 = may collide; -1 = a constraint joins the two, its kind is a virtual call away. */
const uint32_t kJoinVtable = DS.join_table, kJoinSlot = DS.join_ask;
int joined(uint32_t a, uint32_t b)
{
    const auto entity = [](uint32_t c) { return vm_read8(c + 0x18) == 1 ? c + (uint32_t)(int32_t)(int8_t)vm_read8(c + 0x10) : 0u; };
    const auto count = [](uint32_t e) { return (int32_t)(vm_read32(e + 0xA4) + vm_read16(e + 0x9C)); };   /* func_011A6D00 */
    const uint32_t ea = entity(a), eb = entity(b);
    if (!ea || !eb) return 1;
    const int na = count(ea), nb = count(eb), n = na > nb ? nb : na;
    const uint32_t mine = na > nb ? eb : ea, other = na > nb ? ea : eb;
    const int own = vm_read16(mine + 0x9C);
    for (int i = 0; i < n; i++) {                                 /* func_011A6C50: its own ones, 0x30 bytes each, then the others */
        const uint32_t k = i < own ? vm_read32(vm_read32(mine + 0x98) + 0x30 * (uint32_t)i) : vm_read32(vm_read32(mine + 0xA0) + 4 * (uint32_t)(i - own));
        if (k && (vm_read32(k + 0x14) == other || vm_read32(k + 0x18) == other)) return -1;
    }
    return 1;
}

/* The filter of a world: the game's own, or a list (hkpCollisionFilterList, func_0102F480) of it and the one above. The list asks from
 * the last to the first until one says no; none of them changes anything. */
const uint32_t kListVtable = DS.list_table + 0x30, kListSlot = DS.list_ask;
struct Filters { int n; uint32_t f[4]; bool join[4]; };
uint32_t slot_of(uint32_t vtable, uint32_t at) { return vm_read32(vm_read32(vtable + at)); }
bool known(uint32_t filter, Filters& r)
{
    r.n = 0;
    const uint32_t cls = filter ? vm_read32(filter) : 0;
    if (cls == kFilterVtable) { r.f[r.n] = filter - 8; r.join[r.n++] = false; return slot_of(cls, 8) == kFilterSlot; }
    if (cls != kListVtable || slot_of(cls, 8) != kListSlot) return false;
    const uint32_t list = vm_read32(filter - 8 + 0x30);
    const int n = (int32_t)vm_read32(filter - 8 + 0x34);
    if (n < 1 || n > 4) return false;
    for (int i = n - 1; i >= 0; i--) {
        const uint32_t f = vm_read32(list + 4 * (uint32_t)i), c = f ? vm_read32(f) : 0;
        const bool game = c == kFilterVtable - 0x34 && slot_of(c, 0x10) == kFilterSlot + 8;
        if (!game && !(c == kJoinVtable && slot_of(c, 0x10) == kJoinSlot && !vm_read32(f + 0x34))) return false;
        r.f[r.n] = f; r.join[r.n++] = !game;
    }
    return true;
}
/* 1 yes, 0 no, -1 ask the program */
int allowed(const Filters& r, uint32_t a, uint32_t b)
{
    for (int i = 0; i < r.n; i++) {
        const int yes = r.join[i] ? joined(a, b) : (int)may_collide(r.f[i], a, b);
        if (yes != 1) return yes;
    }
    return 1;
}

std::atomic<unsigned long long> g_asked{0};                       /* pairs that the program was asked about */

uint32_t collidable(uint32_t handle) { return handle + (uint32_t)(int32_t)(int8_t)vm_read8(handle + 5); }

/* the program's own answer, on its own frame */
bool ask_filter(ppu_context* ctx, uint32_t filter, uint32_t a, uint32_t b)
{
    const uint32_t opd = vm_read32(vm_read32(filter) + 8);
    const uint32_t out = (uint32_t)((ctx->gpr[1] - 0x100) & ~0xFull);      /* above guest()'s frame */
    guest(ctx, vm_read32(opd), vm_read32(opd + 4), out, filter, a, b);
    return vm_read8(out) != 0;
}

/* ------------------------------------------------------------------------------------------------ the clone's set-up */

/* Havok keeps a time as the index of the first step not below it, in a table of 256 numbers. The program's search, exactly: it
 * never looks at the last entry it settles on, so it is not quite std::lower_bound. */
uint8_t time_step(uint32_t table, int32_t key)
{
    int lo = 0, hi = 256;
    for (int i = 0; i < 7; i++) {
        const int mid = (lo + hi) / 2;
        if ((int32_t)vm_read32(table + 4 * (uint32_t)mid) < key) lo = mid; else hi = mid;
    }
    const int mid = (lo + hi) / 2;
    return (uint8_t)((int32_t)vm_read32(table + 4 * (uint32_t)mid) < key ? mid + 1 : mid);
}

struct Setup { uint32_t w58, w184, w188; uint8_t b18C, b18D; };

/* The constants of the clone's set-up, bytes below the module's table: the time steps, 0.5, 4, 0.1, 0.2. The programs of Asia and Japan
 * 1.00 (func_001EBEB8, func_001EB878) also read the four keys from there; they are the four numbers below in both (NOTES fix 486). */
struct CloneAt { uint32_t steps, half, four, tenth, fifth; };
constexpr CloneAt kClone = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN ? CloneAt{ 0x7F2C, 0x7FA8, 0x7F20, 0x7F10, 0x7FA0 }
                                                                     : CloneAt{ 0x7F34, 0x7FC0, 0x7F30, 0x7F28, 0x7FB8 };

/* calls put(address, size, value) for every write of func_001E19F8; false when the system has phantoms or, with the flag, constraints */
template <class P> bool clone_setup(ppu_context* ctx, P&& put)
{
    const uint32_t self = (uint32_t)ctx->gpr[3], fixed = (uint32_t)ctx->gpr[4], loose = (uint32_t)ctx->gpr[5];
    const bool flag = (ctx->gpr[6] & 0xFF) != 0;
    const uint32_t sys = vm_read32(self + 0x14), tmpl = vm_read32(self + 0x10), t = vm_read32((uint32_t)ctx->gpr[2] + ds_r2<-0x7BA4>());
    if ((int32_t)vm_read32(sys + 0x30) > 0 || (flag && (int32_t)vm_read32(sys + 0x18) > 0)) return false;
    const int n = (int32_t)vm_read32(sys + 0xC);
    if (n <= 0) return true;
    const uint32_t table = vm_read32(t - kClone.steps);
    Setup s = {};
    if (flag) {
        s.w184 = s.w188 = vm_read32(t - kClone.half);                                        /* 0.5 */
        s.b18D = time_step(table, 0x3FA0D97C); s.b18C = time_step(table, 0x40400000);
    } else {
        s.w188 = vm_read32(t - kClone.tenth); s.w184 = vm_read32(t - kClone.fifth);          /* 0.1, 0.2 */
        s.b18D = time_step(table, 0x41490FDB); s.b18C = time_step(table, 0x41F00000);
    }
    const float four = f32(vm_read32(t - kClone.four));
    const uint32_t bodies = vm_read32(sys + 8), first = vm_read32(tmpl + 8);
    for (int i = 0; i < n; i++) {
        const uint32_t b = vm_read32(bodies + 4 * (uint32_t)i), from = vm_read32(first + 4 * (uint32_t)i);
        if (b + 0x10 == 0) continue;
        const bool held = (uint32_t)(vm_read8(b + 0xD8) - 6) <= 1;                           /* fixed or keyframed */
        put(b + 0x2C, 4, held ? fixed : loose);
        if (held) continue;
        if (!flag) put(b + 0x58, 4, bits((float)((double)f32(vm_read32(from + 0x58)) * (double)four)));
        put(b + 0x188, 4, s.w188); put(b + 0x18D, 1, s.b18D);
        put(b + 0x184, 4, s.w184); put(b + 0x18C, 1, s.b18C);
    }
    return true;
}

/* ------------------------------------------------------------------------------------------------ the queue */

struct Waiting { int add, remove, other; };
Waiting waiting(uint32_t inst)
{
    Waiting r = { 0, 0, 0 };
    const uint32_t flags = vm_read32(inst + 4), sys = vm_read32(inst + 0x14);
    if (!(flags & 0x8000u)) return r;
    r.other = (flags & 0x3800u) != 0;
    if (!(flags & 0x4000u) || !sys) return r;
    if (vm_read32(vm_read32(vm_read32(inst) + 8)) != DS.pieces) { r.other = 1; return r; }   /* another class: other fields (fix 432) */
    const int n = (int32_t)vm_read32(sys + 0xC);
    const uint32_t bodies = vm_read32(sys + 8), state = vm_read32(inst + 0x18);
    for (int i = 0; i < n && i < 4096; i++) {
        const bool in = vm_read32(vm_read32(bodies + 4 * (uint32_t)i) + 8) != 0;
        const bool want = (vm_read32(state + 8 * (uint32_t)i + 4) & 0xC000u) == 0x8000u;
        r.add += want && !in; r.remove += in && !want;
    }
    return r;
}

/* The budget of one step: the game's step in seconds is a float of the program (NOTES fix 28). */
int step_budget(int per60)
{
    const uint32_t w = vm_read32(DS.step);
    float s; memcpy(&s, &w, 4);
    if (!(s > 0.0f)) s = 1.0f / 60;
    const int n = (int)(per60 * 60.0f * (s < 1.0f / 240 ? 1.0f / 240 : s > 1.0f / 30 ? 1.0f / 30 : s) + 0.5f);
    return n < 50 ? 50 : n;
}

/* Keeps back what is over the budget; returns the instances that wait for the next step. */
std::vector<uint32_t> hold_back(uint32_t queue, int budget)
{
    std::vector<uint32_t> held;
    const uint32_t begin = vm_read32(queue + 0xC), end = vm_read32(queue + 0x10);
    if (!begin || end <= begin || (end - begin) / 4 > 65536) return held;
    std::vector<int> pieces;                                     /* of the entries that may wait, else 0 */
    int total = 0;
    for (uint32_t p = begin; p != end; p += 4) {
        const uint32_t inst = vm_read32(p);
        const Waiting w = inst ? waiting(inst) : Waiting{ 0, 0, 0 };
        const bool pure = w.add && !w.remove && !w.other;        /* only loose pieces to put in: nothing hangs on them yet */
        pieces.push_back(pure ? w.add : 0);
        total += w.add;
    }
    if (total <= budget + budget / 2) return held;
    int used = 0;
    uint32_t to = begin;
    for (uint32_t p = begin; p != end; p += 4) {
        const int n = pieces[(p - begin) / 4];
        const uint32_t inst = vm_read32(p);
        if (n && (used >= budget || !held.empty())) { held.push_back(inst); continue; }
        used += n;
        vm_write32(to, inst); to += 4;
    }
    vm_write32(queue + 0x10, to);
    return held;
}

}   // namespace

/* ================================================================================================ the hooks */

extern "C" int ds_brk_batch_add(ppu_context* ctx, Lifted self)
{
    const int mode = sw().mode[BATCHADD];
    if (__builtin_expect(!mode, 1)) return 0;
    Work& w = work();
    if (w.inside_add) return 0;
    Batch b;
    if (!prepare(ctx, w, b)) return leave(BATCHADD);
    if (mode == 2) return batch_compare(ctx, w, b, self);

    /* room first, as the program does it: every list before its size changes */
    reserve(ctx, b.nodes, b.nodes.size + b.n, 16);
    for (List& l : b.axis) reserve(ctx, l, l.size + 2 * b.n, 4);
    if (!batch_plain(b)) return leave(BATCHADD);     /* nothing has changed but the capacities */
    vm_write32(b.nodes.ea + 4, (uint32_t)(b.nodes.size + b.n));
    for (const List& l : b.axis) vm_write32(l.ea + 4, (uint32_t)(l.size + 2 * b.n));
    for (int i = 0; i < b.n; i++) vm_write32(w.handles[(size_t)i], (uint32_t)(b.nodes.size + i));
    uint8_t* const axis[3] = { vm_base + b.axis[0].data, vm_base + b.axis[1].data, vm_base + b.axis[2].data };
    uint8_t* nodes = vm_base + b.nodes.data;
    if (!insert(w, b, nodes, axis)) {
        static std::atomic<int> told{0};
        if (told++ < 10) fprintf(stderr, "[break] broadphase batch add: a body closes without having opened (%d in %d)\n", b.n, b.nodes.size);
    }
    const uint32_t mbase = vm_read32(b.self + 0xD8);
    for (const Event& e : w.events) {
        if (e.marker)
            vm_write16(push(ctx, (be32(nodes + 16 * (size_t)e.a + 12) & ~1u) + mbase + 4, 2), (uint16_t)e.b);
        else {
            const uint32_t p = push(ctx, b.pairs, 8);
            vm_write32(p, be32(nodes + 16 * (size_t)e.a + 12));
            vm_write32(p + 4, be32(nodes + 16 * (size_t)e.b + 12));
        }
    }
    return 1;
}

extern "C" int ds_brk_pairs(ppu_context* ctx)
{
    const int mode = sw().mode[PAIRS];
    if (__builtin_expect(!mode, 1)) return 0;
    const uint32_t table = (uint32_t)ctx->gpr[3], pairs = (uint32_t)ctx->gpr[4], filter = (uint32_t)ctx->gpr[6];
    const int n = (int32_t)ctx->gpr[5];
    if (n <= 0) return 1;
    Filters fs;
    if (!known(filter, fs)) {
        /* each class and caller once */
        static std::atomic<uint64_t> seen[16];
        const uint32_t cls = filter ? vm_read32(filter) : 0, lr = (uint32_t)ctx->lr;
        const uint64_t me = (uint64_t)cls << 32 | lr;
        for (std::atomic<uint64_t>& i : seen) {
            uint64_t v = i;
            if (v == me) break;
            if (v || !i.compare_exchange_strong(v, me)) continue;
            fprintf(stderr, "[break] pair filter: filter %08X, class table %08X, called from %08X, %d pairs\n", filter, cls, lr, n);
            break;
        }
        return leave(PAIRS);
    }
    int differ = 0;
    /* The frame of the lifted function, for the listener: a listener may add and remove pairs of its own further down. */
    const uint64_t r1 = ctx->gpr[1], r2 = ctx->gpr[2], lr = ctx->lr;
    ctx->gpr[1] = r1 - 0xC0;
    vm_write64(ctx->gpr[1], r1);
    for (int i = 0; i < n; i++) {
        const uint32_t p = pairs + 8 * (uint32_t)i, ha = vm_read32(p), hb = vm_read32(p + 4);
        const uint32_t ca = collidable(ha), cb = collidable(hb);
        const int mine = allowed(fs, ca, cb);
        bool yes = mine > 0;
        if (mine < 0 || mode == 2) {
            const bool his = ask_filter(ctx, filter, ca, cb);
            if (mine < 0) {
                if (!g_asked++) fprintf(stderr, "[break] pair filter: two bodies joined by a constraint, the program is asked about such pairs\n");
            } else if (his != yes) {
                differ++;
                if (say(PAIRS))
                    fprintf(stderr, "[break] compare pair filter: %08X %08X (filter words %08X %08X): native %d, the program %d\n",
                            ca, cb, vm_read32(ca + 0x1C), vm_read32(cb + 0x1C), yes, his);
            }
            yes = his;
        }
        if (!yes) continue;
        const int slot = 8 * (int8_t)vm_read8(ha + 4) + (int8_t)vm_read8(hb + 4);
        const uint32_t listener = vm_read32(table + (uint32_t)(4 * slot)), opd = vm_read32(vm_read32(listener) + 8);
        ctx->gpr[3] = listener; ctx->gpr[4] = p; ctx->gpr[5] = ca; ctx->gpr[6] = cb;
        ctx->ctr = vm_read32(opd); ctx->gpr[2] = vm_read32(opd + 4); ctx->lr = DS.pair_lr;
        ps3_indirect_call(ctx);
        while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
        ctx->gpr[2] = r2;
    }
    ctx->gpr[1] = r1; ctx->lr = lr;
    if (mode == 2) compared(PAIRS, (unsigned)n, !differ);
    return 1;
}

extern "C" int ds_brk_clone_setup(ppu_context* ctx, Lifted self)
{
    const int mode = sw().mode[CLONE];
    if (__builtin_expect(!mode, 1)) return 0;
    Work& w = work();
    if (w.inside_clone) return 0;
    if (mode == 1) {
        if (clone_setup(ctx, [](uint32_t ea, int size, uint32_t v) { if (size == 4) vm_write32(ea, v); else vm_write8(ea, (uint8_t)v); })) return 1;
        return leave(CLONE);
    }
    struct Put { uint32_t ea; int size; uint32_t v; };
    std::vector<Put> puts;
    if (!clone_setup(ctx, [&](uint32_t ea, int size, uint32_t v) { puts.push_back({ ea, size, v }); })) return leave(CLONE);
    lifted(ctx, self, w.inside_clone);
    int differ = 0;
    for (const Put& p : puts) {
        const uint32_t is = p.size == 4 ? vm_read32(p.ea) : vm_read8(p.ea);
        if (is != p.v && differ++ < 3 && say(CLONE)) fprintf(stderr, "[break] compare clone set-up: %08X is %X, native %X\n", p.ea, is, p.v);
    }
    compared(CLONE, puts.size(), !differ);
    return 1;
}

extern "C" int ds_brk_queue(ppu_context* ctx, Lifted self)
{
    ds_break_count_queue(ctx);
    const int budget = sw().spread;
    if (__builtin_expect(!budget, 1)) return 0;
    Work& w = work();
    const uint32_t queue = (uint32_t)ctx->gpr[3], toc = (uint32_t)ctx->gpr[2];
    if (w.inside_queue || !vm_read32(queue + 4)) return 0;
    const std::vector<uint32_t> held = hold_back(queue, step_budget(budget));
    if (held.empty()) return 0;
    lifted(ctx, self, w.inside_queue);
    for (uint32_t inst : held) {                                 /* back into the emptied queue, before anything else gets in */
        vm_write32(inst + 4, vm_read32(inst + 4) & ~0x8000u);
        guest(ctx, DS.queue_add, toc, queue, inst);
    }
    return 1;
}
