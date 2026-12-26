/* Demon's Souls: the work of Havok's PPU thread with many loose pieces, written natively (docs/NOTES.md fix 376). Off by default
 * until measured. Each part is called from one line in a lifted function (in every disc's patch, NOTES fix 486): a hook returns 1
 * when it has done the job and 0 when the lifted code has to do it. The hooks get what they need as arguments; the names below are
 * those of the US program.
 *
 *  DES_PHYS_NATIVE=<n>  both below at once: 0 the lifted code (default), 1 the native code, 2 compare: the program's own code does the
 *                       work, the native code works out the same on the side, and every difference is counted, with both times
 *  DES_PHYS_SWEEP=<n>   func_0123DB40 (hkp3AxisSweep, vtable slot 12): bodies that moved get their new places in the broadphase's three
 *                       sorted lists; every end point passed on the way may begin or end an overlap
 *  DES_PHYS_SORT=<n>    the two quicksorts of func_011DE908: the pairs of bodies that begin and end to touch, by the bodies' numbers
 *
 *  DES_PHYS_SCRATCH=<KB> 128 to 1024, or 1 for 256: scratch memory of the first of them (fix 459; without it the game's own 128). See ds_phys_scratch.
 *  DES_PHYS_QUIET=<n>   time of impact: for n pairs or less no other PPU thread is woken (fix 459; 0, the default: always). See ds_phys_quiet.
 *  DES_PHYS_SPIN=<us>   a thread of Havok's step looks for its wake that long before it sleeps (fix 459; 0, the default: sleeps at once). See ds_phys_spin.
 *  DES_PHYS_DIRECT=<n>  time of impact: the first thread does the pairs of a round of n PPU tasks or less itself, without the job queue
 *                       (fix 460; 0, the default: never; 1000: always; 1 is not "on", it means only rounds of one task). See ds_phys_direct.
 *  DES_PHYS_PAIRS_LOG=1 how many pairs these rounds have and how long they take, every 5 s
 *  DES_PHYS_AHEAD=<n>   pairs, contact blocks and bodies are asked for before their turn (fix 477): 0 never (default), 1 yes, 2 only where the
 *                       program itself does it. See ds_phys_ahead_pair.
 *
 * With 1 the game's memory afterwards is the same byte for byte, the order of the pairs too (what a function leaves on its own stack
 * is not looked at: nobody may read that). Lists still grow through the program's own functions, at the same moments. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include <vector>
#include "ppu_recomp.h"
#include "ds_disc.h"
#if defined(PHYS_TEST_PLAIN)                                      /* PHYS_TEST_*: only the unit test sets them, to run every form */
#elif (defined(__SSE2__) || defined(_M_X64)) && !defined(PHYS_TEST_NEON)
#include <emmintrin.h>
#define PHY_SSE2 1
#elif defined(__ARM_NEON) || defined(PHYS_TEST_NEON)
#include <arm_neon.h>
#define PHY_NEON 1
#endif

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_indirect_call(ppu_context* ctx);
}
typedef void (*Lifted)(ppu_context* ctx);
#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#endif

namespace {

/* ------------------------------------------------------------------------------------------------ switches, compare counts */

enum { SWEEP, SORT, NSWITCH };
const char* const kEnv[NSWITCH] = { "DES_PHYS_SWEEP", "DES_PHYS_SORT" };
const char* const kWhat[NSWITCH] = { "broadphase update", "sort of the new and lost pairs" };

struct Switches {
    int mode[NSWITCH];
    Switches()
    {
        const char* e = getenv("DES_PHYS_NATIVE");
        const int all = e ? atoi(e) : 0;
        for (int i = 0; i < NSWITCH; i++) {
            e = getenv(kEnv[i]);
            mode[i] = e && *e ? atoi(e) : all;
            if (mode[i] < 0 || mode[i] > 2) mode[i] = 0;
            if (mode[i]) fprintf(stderr, "[phys] %s: %s\n", kWhat[i], mode[i] == 1 ? "native" : "compare, the program's own code does the work");
        }
    }
};
const Switches& sw() { static const Switches s; return s; }

struct Count { std::atomic<unsigned long long> calls{0}, items{0}, bad{0}, lifted{0}, last_us{0}, left_us{0}, us_native{0}, us_lifted{0}; };
Count g_count[NSWITCH];

/* one compared call; a line every 10 s */
void compared(int what, unsigned long long items, bool same, unsigned long long us_native, unsigned long long us_lifted)
{
    Count& c = g_count[what];
    const unsigned long long n = ++c.calls;
    c.items += items; c.us_native += us_native; c.us_lifted += us_lifted;
    if (!same) c.bad++;
    const unsigned long long now = ps3_qpc_us();
    unsigned long long last = c.last_us;
    if ((n == 1 || now - last >= 10000000ull) && c.last_us.compare_exchange_strong(last, now))
        fprintf(stderr, "[phys] compare %s: %llu calls, %llu items, %llu calls differ, %llu left to the lifted code; native %.1f ms, lifted %.1f ms\n", kWhat[what],
                n, c.items.load(), c.bad.load(), c.lifted.load(), (double)c.us_native.load() / 1000., (double)c.us_lifted.load() / 1000.);
}
/* A call the native code leaves alone: the first one is reported, then a line every 10 s with how many. A time run is worth nothing when
 * most calls are left, and that can last: a line an SPU has reserved once stays marked for good (spu_coh_bitmap.h). */
int leave(int what, const char* why)
{
    Count& c = g_count[what];
    const unsigned long long n = ++c.lifted, now = ps3_qpc_us();
    unsigned long long last = c.left_us;
    if ((n == 1 || now - last >= 10000000ull) && c.left_us.compare_exchange_strong(last, now))
        fprintf(stderr, "[phys] %s: %llu calls left to the lifted code, %llu not (this one: %s)\n", kWhat[what], n, c.calls.load(), why);
    return 0;
}
bool say(int what) { return g_count[what].bad < 10; }     /* the first ten differences in words */

/* ------------------------------------------------------------------------------------------------ guest memory and calls */

/* May [ea, ea+n) be read and written with plain host accesses? As in ds_break_native.cpp: inside the mapping, no memory diagnostic
 * armed, and no line in it that an SPU holds a reservation on. From the globals: the ppu_recomp.h of tools/lift_opt.py has no spans. */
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
        while (line < end) {
            if (!(line & 63) && line + 64 <= end) {
                uint64_t w; memcpy(&w, b + (line >> 3), 8);
                if (!w) { line += 64; continue; }
            }
            if (b[line >> 3] >> (line & 7) & 1) return false;
            line++;
        }
    }
    return true;
}

/* A guest call on a frame below the caller's. Every register is as before afterwards. */
void guest(ppu_context* ctx, uint32_t fn, uint32_t toc, uint64_t r3, uint64_t r4, uint64_t r5 = 0, uint64_t r6 = 0)
{
    const ppu_context save = *ctx;
    ctx->gpr[1] = (save.gpr[1] - 0x200) & ~0xFull;
    vm_write64(ctx->gpr[1], save.gpr[1]);
    ctx->gpr[2] = toc; ctx->gpr[3] = r3; ctx->gpr[4] = r4; ctx->gpr[5] = r5; ctx->gpr[6] = r6;
    ctx->ctr = fn;
    ps3_indirect_call(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
    *ctx = save;
}

inline uint32_t raw32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline void st_raw32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
inline uint32_t be32(const uint8_t* p) { return __builtin_bswap32(raw32(p)); }
inline uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
inline void put16(uint8_t* p, uint32_t v) { const uint16_t b = __builtin_bswap16((uint16_t)v); memcpy(p, &b, 2); }

/* a list's {address, size, capacity} */
struct List { uint32_t ea, data; int size, cap; };
List list_at(uint32_t ea)
{
    return { ea, vm_read32(ea), (int32_t)vm_read32(ea + 4), (int32_t)(vm_read32(ea + 8) & 0x3FFFFFFFu) };
}
/* One more element with the program's own function, which belongs to another module: 0117F548, through which the lifted code goes,
 * sets its r2 from ours like this (fix 373). The size in memory has to be right by then. */
void grow(ppu_context* ctx, List& l, int elem)
{
    guest(ctx, DS.list_grow, (uint32_t)ctx->gpr[2] - 0x20000u + 0x1494u, l.ea, (uint64_t)elem);
    l = list_at(l.ea);
}

/* ------------------------------------------------------------------------------------------------ the broadphase update */

/* hkp3AxisSweep, read from func_0123DB40 (the fields as in ds_break_native.cpp, fix 373):
 *   +0xA0 nodes, +0xAC / +0xB8 / +0xC4 the end points of the x, y and z axis, +0xD8 the markers.
 *   node, 16 bytes: u16 y min, z min, y max, z max, x min, x max = where its end points stand on the axes; then the body's handle.
 *   end point, 4 bytes: u16 position (even: a min, odd: a max), u16 node. The first and last of an axis are the world's own.
 *   marker, 16 bytes: at +4 a list of u16 = the nodes that overlap it on x. A handle with bit 0 set is a marker's.
 * Arguments: r3 the broadphase, r4 the bodies (pointers to node numbers), r5 their boxes as whole numbers, r6 how many, r7 the list
 * of new pairs, r8 the list of lost pairs.
 *
 * Body after body, axis after axis, the program walks the min down, the max up, the max down and the min up to their new places,
 * one end point at a time. The one passed moves by a place, and its node is told. A min that passes a max begins an overlap on this
 * axis (or ends one, on the way back); when the two other axes overlap too, that is a new (or lost) pair. */
template <int A> struct Axis;                        /* where a node keeps this axis' min; the max is `gap` further */
template <> struct Axis<0> { enum { MIN = 8, GAP = 2, SKIP = 4 }; };       /* SKIP: this axis' min and max among the six numbers */
template <> struct Axis<1> { enum { MIN = 0, GAP = 4, SKIP = 0 }; };
template <> struct Axis<2> { enum { MIN = 2, GAP = 4, SKIP = 1 }; };

/* Does another node overlap ours on the two other axes? "Its min - our max" and "our min - its max" must both be negative or the
 * places equal; places are below 32768 (checked before), so the sign of 16 bits is enough. All at once: add a constant to its six
 * numbers and look at the signs: its mins + ~(our max) are negative when they are not above our max, its maxes - (our min) are not
 * negative when they are not below our min. */
struct Overlap {
#if PHY_SSE2
    __m128i add; int care, want;
    void set(const uint16_t k[8], unsigned lanes)
    {
        add = _mm_loadu_si128((const __m128i*)k);
        care = want = 0;
        for (int i = 0; i < 6; i++) if (lanes >> i & 1) { care |= 2 << 2 * i; if (0x13 >> i & 1) want |= 2 << 2 * i; }
    }
    unsigned operator()(const uint8_t* node) const
    {
        __m128i v = _mm_loadu_si128((const __m128i*)node);
        v = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
        return (_mm_movemask_epi8(_mm_add_epi16(v, add)) & care) == want;
    }
#elif PHY_NEON
    uint16x8_t add, care, want;
    void set(const uint16_t k[8], unsigned lanes)
    {
        uint16_t c[8] = {}, w[8] = {};
        for (int i = 0; i < 6; i++) if (lanes >> i & 1) { c[i] = 0x8000; if (0x13 >> i & 1) w[i] = 0x8000; }
        add = vld1q_u16(k); care = vld1q_u16(c); want = vld1q_u16(w);
    }
    unsigned operator()(const uint8_t* node) const
    {
        const uint16x8_t v = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(node)));
        const uint64x2_t bad = vreinterpretq_u64_u16(vandq_u16(veorq_u16(vaddq_u16(v, add), want), care));
        return (vgetq_lane_u64(bad, 0) | vgetq_lane_u64(bad, 1)) == 0;
    }
#else
    uint16_t add[8]; unsigned lanes;
    void set(const uint16_t k[8], unsigned l) { memcpy(add, k, sizeof add); lanes = l; }
    unsigned operator()(const uint8_t* node) const
    {
        unsigned bad = 0;
        for (int i = 0; i < 6; i++) bad |= ((be16(node + 2 * i) + add[i]) >> 15 & 1u ^ (0x13u >> i & 1u)) & lanes >> i;
        return !(bad & 1);
    }
#endif
};

/* One axis of one body. Every load and store of the program that can be seen afterwards, in an order that gives the same result also
 * when a body passes itself (a box the wrong way round). out(begins, other node) hears of every overlap that begins or ends. */
template <int A, class Out> inline void move_axis(uint8_t* nodes, uint8_t* axis, uint32_t id, uint32_t lo, uint32_t hi, Out&& out)
{
    typedef Axis<A> X;
    uint8_t* const me = nodes + ((size_t)id << 4);
    uint8_t *const my_min = me + X::MIN, *const my_max = me + X::MIN + X::GAP;
    const auto field = [](uint8_t* node, uint32_t odd) { return node + X::MIN + (size_t)odd * X::GAP; };
    Overlap over;
    {
        uint16_t k[8] = {};
        k[0] = ~be16(me + 4); k[1] = ~be16(me + 6); k[4] = ~be16(me + 10);
        k[2] = 0u - be16(me); k[3] = 0u - be16(me + 2); k[5] = 0u - be16(me + 8);
        over.set(k, 0x3Fu & ~(A ? 5u << X::SKIP : 3u << X::SKIP));
    }
    uint8_t* s;                                      /* the place that is free: ours */
    uint32_t raw, p;                                 /* the end point next to it, as it stands in memory and as a number */

    uint32_t at = be16(my_min);                      /* the min down: a max passed is a new overlap */
    s = axis + 4 * (size_t)at;
    if ((p = __builtin_bswap32(raw = raw32(s - 4))) >> 16 > lo) {
        do {
            uint8_t* const his = nodes + ((size_t)(p & 0xFFFFu) << 4);
            const uint32_t odd = p >> 16 & 1;
            const unsigned hit = over(his) & odd;
            st_raw32(s, raw);
            put16(field(his, odd), at);
            at--; s -= 4;
            if (__builtin_expect(hit, 0)) out(true, his);
        } while ((p = __builtin_bswap32(raw = raw32(s - 4))) >> 16 > lo);
        put16(s + 2, id);
    }
    put16(my_min, at);
    put16(s, lo);

    uint32_t steps = 0;                              /* the max up: a min passed is a new overlap */
    s = axis + 4 * (size_t)be16(my_max);
    while ((p = __builtin_bswap32(raw = raw32(s + 4))) >> 16 < hi) {
        uint8_t* const his = nodes + ((size_t)(p & 0xFFFFu) << 4);
        const uint32_t odd = p >> 16 & 1;
        const unsigned hit = over(his) & ~odd;
        st_raw32(s, raw);
        uint8_t* const f = field(his, odd);
        put16(f, be16(f) - 1);
        steps++; s += 4;
        if (__builtin_expect(hit, 0)) out(true, his);
    }
    if (steps) put16(s + 2, id);
    put16(my_max, be16(my_max) + steps);

    steps = 0;                                       /* the max down: a min passed is a lost one */
    s = axis + 4 * (size_t)be16(my_max);
    while ((p = __builtin_bswap32(raw = raw32(s - 4))) >> 16 > hi) {
        uint8_t* const his = nodes + ((size_t)(p & 0xFFFFu) << 4);
        const uint32_t odd = p >> 16 & 1;
        const unsigned hit = over(his) & ~odd;
        st_raw32(s, raw);
        uint8_t* const f = field(his, odd);
        put16(f, be16(f) + 1);
        steps++; s -= 4;
        if (__builtin_expect(hit, 0)) out(false, his);
    }
    if (steps) put16(s + 2, id);
    put16(my_max, be16(my_max) - steps);
    put16(s, hi);

    steps = 0;                                       /* the min up: a max passed is a lost one */
    s = axis + 4 * (size_t)be16(my_min);
    while ((p = __builtin_bswap32(raw = raw32(s + 4))) >> 16 < lo) {
        uint8_t* const his = nodes + ((size_t)(p & 0xFFFFu) << 4);
        const uint32_t odd = p >> 16 & 1;
        const unsigned hit = over(his) & odd;
        st_raw32(s, raw);
        uint8_t* const f = field(his, odd);
        put16(f, be16(f) - 1);
        steps++; s += 4;
        if (__builtin_expect(hit, 0)) out(false, his);
    }
    if (steps) put16(s + 2, id);
    put16(my_min, be16(my_min) + steps);
    put16(s, lo);
}

struct Body { uint32_t id; uint16_t lo[3], hi[3]; };
struct Event { uint32_t a, b; bool begins, marker; };                /* pair {a, b}; marker: node b in or out of the list of handle a */

struct Pair { uint64_t key; uint32_t a, b; };
struct Work {
    std::vector<Body> bodies;
    std::vector<Pair> pairs;
    std::vector<Event> events;                                      /* compare mode, from here on */
    std::vector<uint8_t> nodes, axis[3];
    int inside_sweep = 0;
};
Work& work() { static thread_local Work* w; if (!w) w = new Work; return *w; }     /* one a thread, never freed */

/* What a call will do, worked out before anything is written. */
struct Update {
    uint32_t self, gained, lost, markers;
    int n;
    List nodes, axis[3];
};

/* null, or what this code does not expect; the lifted code does it then */
const char* prepare(ppu_context* ctx, Work& w, Update& u)
{
    u.self = (uint32_t)ctx->gpr[3]; u.gained = (uint32_t)ctx->gpr[7]; u.lost = (uint32_t)ctx->gpr[8];
    u.n = (int32_t)ctx->gpr[6];
    const uint32_t bodies = (uint32_t)ctx->gpr[4], boxes = (uint32_t)ctx->gpr[5];
    if (u.n > 65536 || u.gained == u.lost) return "the arguments";
    u.nodes = list_at(u.self + 0xA0);
    u.markers = vm_read32(u.self + 0xD8);
    if (u.nodes.size < 1 || u.nodes.size > 16384) return "the number of bodies";
    if (!plain(u.nodes.data, 16ull * (unsigned)u.nodes.size)) return "memory in use elsewhere";
    uint32_t first = 0, last = 0xFFFF;
    for (int a = 0; a < 3; a++) {
        List& l = u.axis[a] = list_at(u.self + 0xAC + 12 * (uint32_t)a);
        if (l.size < 2 || l.size > 32768) return "the number of end points";
        if (!plain(l.data, 4ull * (unsigned)l.size)) return "memory in use elsewhere";
        const uint32_t f = be32(vm_base + l.data) >> 16, e = be32(vm_base + l.data + 4 * (size_t)(l.size - 1)) >> 16;
        if (f > first) first = f;
        if (e < last) last = e;
    }
    w.bodies.resize((size_t)u.n);
    for (int i = 0; i < u.n; i++) {
        Body& b = w.bodies[(size_t)i];
        b.id = vm_read32(vm_read32(bodies + 4 * (uint32_t)i));
        if (b.id >= (uint32_t)u.nodes.size) return "a body that is not in the broadphase";
        for (int a = 0; a < 3; a++) {
            const uint32_t box = boxes + 32 * (uint32_t)i + 4 * (uint32_t)a;
            const uint32_t lo = vm_read32(box) >> 15 & 0xFFFEu;
            uint32_t hi = vm_read32(box + 16) >> 15;
            if (hi != 0xFFFF) hi = (hi + 1) | 1;
            /* the marks at both ends stop every walk */
            if (lo < first || lo > last || hi < first || hi > last) return "a box outside the world";
            b.lo[a] = (uint16_t)lo; b.hi[a] = (uint16_t)hi;
        }
        const uint8_t* me = vm_base + u.nodes.data + 16 * (size_t)b.id;
        for (int k = 0; k < 6; k++) {                               /* y z y z x x */
            const uint32_t at = be16(me + 2 * k), size = (uint32_t)u.axis[k > 3 ? 0 : 1 + (k & 1)].size;
            if (!at || at >= size - 1) return "a body without a place on an axis";
        }
    }
    return nullptr;
}

/* pair(begins, my handle, his handle), marker(begins, his handle, my node) */
template <class P, class M> void update(const Work& w, uint8_t* nodes, uint8_t* const axis[3], P&& pair, M&& marker)
{
    for (const Body& b : w.bodies) {
        const uint32_t id = b.id;
        const uint8_t* const mine = nodes + 16 * (size_t)id + 12;
        const auto on_x = [&](bool begins, const uint8_t* his) {     /* only here the program asks for markers: they reach over all of y and z */
            const uint32_t h = be32(his + 12);
            if (h & 1) marker(begins, h, id); else pair(begins, be32(mine), h);
        };
        const auto other = [&](bool begins, const uint8_t* his) { pair(begins, be32(mine), be32(his + 12)); };
        move_axis<0>(nodes, axis[0], id, b.lo[0], b.hi[0], on_x);
        move_axis<1>(nodes, axis[1], id, b.lo[1], b.hi[1], other);
        move_axis<2>(nodes, axis[2], id, b.lo[2], b.hi[2], other);
    }
}

inline uint32_t marker_list(uint32_t markers, uint32_t handle) { return (handle & ~1u) + markers + 4; }

void sweep_native(ppu_context* ctx, const Work& w, const Update& u)
{
    uint8_t* const axis[3] = { vm_base + u.axis[0].data, vm_base + u.axis[1].data, vm_base + u.axis[2].data };
    List gained = list_at(u.gained), lost = list_at(u.lost);
    const auto push = [&](List& l, int elem) {                       /* makes room as the program does, then counts */
        if (l.size == l.cap) grow(ctx, l, elem);
        vm_write32(l.ea + 4, (uint32_t)(l.size + 1));
        return l.data + (uint32_t)l.size++ * (uint32_t)elem;
    };
    update(w, vm_base + u.nodes.data, axis,
        [&](bool begins, uint32_t a, uint32_t b) {
            const uint32_t p = push(begins ? gained : lost, 8);
            vm_write32(p, a); vm_write32(p + 4, b);
        },
        [&](bool begins, uint32_t handle, uint32_t id) {
            List l = list_at(marker_list(u.markers, handle));
            if (begins) { vm_write16(push(l, 2), (uint16_t)id); return; }
            int k = 0;                                               /* the last one into its place; not found: the program writes in front */
            while (k < l.size && vm_read16(l.data + 2 * (uint32_t)k) != (id & 0xFFFFu)) k++;
            if (k >= l.size) k = -1;
            vm_write32(l.ea + 4, (uint32_t)(l.size - 1));
            vm_write16(l.data + 2 * (uint32_t)k, vm_read16(l.data + 2 * (uint32_t)(l.size - 1)));
        });
}

void sweep_compare(ppu_context* ctx, Work& w, const Update& u, Lifted self)
{
    const size_t nb = 16 * (size_t)u.nodes.size;
    w.nodes.assign(vm_base + u.nodes.data, vm_base + u.nodes.data + nb);
    uint8_t* axis[3];
    for (int a = 0; a < 3; a++) {
        w.axis[a].assign(vm_base + u.axis[a].data, vm_base + u.axis[a].data + 4 * (size_t)u.axis[a].size);
        axis[a] = w.axis[a].data();
    }
    w.events.clear();
    const unsigned long long t0 = ps3_qpc_us();
    update(w, w.nodes.data(), axis,
        [&](bool begins, uint32_t a, uint32_t b) { w.events.push_back({ a, b, begins, false }); },
        [&](bool begins, uint32_t h, uint32_t id) { w.events.push_back({ h, id, begins, true }); });
    const unsigned long long t1 = ps3_qpc_us();

    /* the marker lists the events touch, worked out before the program changes them */
    const char* bad = nullptr;
    struct Marked { uint32_t handle; std::vector<uint16_t> v; };
    std::vector<Marked> marked;
    for (const Event& e : w.events) {
        if (!e.marker) continue;
        Marked* m = nullptr;
        for (Marked& k : marked) if (k.handle == e.a) m = &k;
        if (!m) {
            const List l = list_at(marker_list(u.markers, e.a));
            marked.push_back({ e.a, {} });
            m = &marked.back();
            for (int i = 0; i < l.size; i++) m->v.push_back(vm_read16(l.data + 2 * (uint32_t)i));
        }
        if (e.begins) { m->v.push_back((uint16_t)e.b); continue; }
        size_t k = 0;
        while (k < m->v.size() && m->v[k] != (uint16_t)e.b) k++;
        if (k == m->v.size()) { bad = "a marker's lost body, which was never on its list,"; continue; }
        m->v[k] = m->v.back(); m->v.pop_back();
    }
    int at[2] = { (int32_t)vm_read32(u.lost + 4), (int32_t)vm_read32(u.gained + 4) };

    const unsigned long long t2 = ps3_qpc_us();
    w.inside_sweep++;
    self(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
    w.inside_sweep--;
    const unsigned long long t3 = ps3_qpc_us();

    if (memcmp(vm_base + u.nodes.data, w.nodes.data(), nb)) bad = "nodes";
    for (int a = 0; a < 3; a++) if (memcmp(vm_base + u.axis[a].data, w.axis[a].data(), w.axis[a].size())) bad = "end points";
    const uint32_t data[2] = { vm_read32(u.lost), vm_read32(u.gained) };
    const int size[2] = { (int32_t)vm_read32(u.lost + 4), (int32_t)vm_read32(u.gained + 4) };
    for (const Event& e : w.events) {
        if (e.marker) continue;
        const int i = at[e.begins]++;
        const uint32_t p = data[e.begins] + 8 * (uint32_t)i;
        if (i >= size[e.begins] || vm_read32(p) != e.a || vm_read32(p + 4) != e.b) { bad = e.begins ? "new pairs" : "lost pairs"; break; }
    }
    if (!bad && (at[0] != size[0] || at[1] != size[1])) bad = "numbers of pairs";
    for (const Marked& m : marked) {
        const List l = list_at(marker_list(u.markers, m.handle));
        bool same = l.size == (int)m.v.size();
        for (int i = 0; same && i < l.size; i++) same = vm_read16(l.data + 2 * (uint32_t)i) == m.v[(size_t)i];
        if (!same) bad = "marker lists";
    }
    if (bad && say(SWEEP))
        fprintf(stderr, "[phys] compare %s: %s differ (%d bodies of %d, %d events)\n", kWhat[SWEEP], bad, u.n, u.nodes.size, (int)w.events.size());
    compared(SWEEP, (unsigned)u.n, !bad, t1 - t0, t3 - t2);
}

/* ------------------------------------------------------------------------------------------------ the sort of the pairs */

/* func_011DC480: a pair comes before another one when its first body's number (body + 0xC0, signed) is lower, then the second's.
 * Both numbers as one key. */
uint64_t pair_key(uint32_t a, uint32_t b)
{
    const auto number = [](uint32_t handle) {
        const uint32_t c = handle + (uint32_t)(int32_t)(int8_t)vm_read8(handle + 5);
        const uint32_t body = vm_read8(c + 0x18) == 1 ? c + (uint32_t)(int32_t)(int8_t)vm_read8(c + 0x10) : 0;
        return vm_read32(body + 0xC0) ^ 0x80000000u;
    };
    return (uint64_t)number(a) << 32 | number(b);
}

/* The program's own quicksort, step for step (in func_011DE908 five levels of it are written out in line, func_011DDB58 is the
 * rest), so that equal pairs end up where it leaves them. The program copies the middle one before it moves anything. */
void sort_pairs(Pair* v, int lo, int hi)
{
    for (;;) {
        const uint64_t mid = v[(lo + hi) >> 1].key;
        int i = lo, j = hi;
        do {
            while (v[i].key < mid) i++;
            while (mid < v[j].key) j--;
            if (j < i) break;
            if (j != i) { const Pair t = v[i]; v[i] = v[j]; v[j] = t; }
            j--; i++;
        } while (j >= i);
        if (lo < j) sort_pairs(v, lo, j);
        if (i >= hi) return;
        lo = i;
    }
}

}   // namespace

/* ================================================================================================ the hooks */

/* In func_01328E80, where a Havok thread gets its scratch memory (a stack of blocks): `size` = what the program asks for, 128 KB, and
 * `thread` = its number. The first thread also does the time of impact step, and for every single event there
 * hkpDefaultToiResourceMgr takes a block of 128 KB and 16 bytes from that same stack. It never fits. So each event gets its block, and
 * then every small one after it (16 KB for a pair with a map's mesh), from the game's heap, under two locks. With 256 KB it fits. The
 * size is kept in front of the block, and the free call reads it there. */
extern "C" uint32_t ds_phys_scratch(uint32_t size, uint32_t thread)
{
    static const uint32_t kb = [] {
        const char* e = getenv("DES_PHYS_SCRATCH");
        const int v = e ? atoi(e) : 0;
        return v == 1 ? 256u : v >= 128 && v <= 1024 ? (uint32_t)v : 0u;
    }();
    if (thread || size != 0x20000u || kb * 1024u <= size) return size;
    static std::atomic<int> told{0};
    if (!told++) fprintf(stderr, "[phys] scratch memory of Havok's first thread: %u KB (the game: %u)\n", kb, size / 1024u);
    return kb * 1024u;
}

/* ------------------------------------------------------------------------------------------------ the rounds of time of impact */

/* After the step proper, func_012931F8 goes through the times of impact one event at a time. Each event calls func_011DD538 with the
 * few pairs to work out again: they go into the job queue, one task a pair (type 0xF; what an SPU can do into queue 4, the rest into
 * queue 0), the first Havok thread works off queue 0 together with whoever was woken, and waits until all are done. The results are
 * put together in the order of the tasks. One pair in queue 0 still wakes another PPU thread, and the first thread may then sleep
 * until that one is done.
 *
 * With DES_PHYS_QUIET=<n> no other PPU thread is woken for n tasks or less in queue 0, and in a larger round not for the last n. The
 * first thread then does them itself, the way it already does when no other thread is quick enough. The tasks, their own result
 * buffers and the order in which they are put together stay. Nobody waits for a wake that is left out: queue 0 is in the list of
 * every PPU thread, the first one takes from it until it is empty before it can sleep, and if it sleeps the wakes are as before.
 * The wake of an SPU thread for queue 4 is never left out: in its steps the game sets policy 2 (func_001D1E30, func_011DDB00), and
 * then the PPU threads look into queues 0 and 1 only. Without that wake the first thread sleeps for ever. */
namespace {

struct Round {
    int tasks, own;                                                  /* of the round this thread is in, 0 = none; own = those in queue 0 */
    unsigned long long start, said, us[7], longest, spu;
    unsigned rounds[7];
    bool direct;                                                     /* fix 460: this round's PPU tasks were done without the queue */
    unsigned direct_rounds; unsigned long long direct_us;
};
Round& round_of() { static thread_local Round r; return r; }

int pairs_quiet() { static const int n = [] { const char* e = getenv("DES_PHYS_QUIET"); const int v = e ? atoi(e) : 0; return v < 0 ? 0 : v; }(); return n; }
bool pairs_log() { static const bool on = [] { const char* e = getenv("DES_PHYS_PAIRS_LOG"); return e && atoi(e); }(); return on; }

}   // namespace

/* In func_011DD538, when its two lists are made: the pairs in each and how many go into a task. */
extern "C" void ds_phys_round(uint32_t spu, uint32_t ppu, int per)
{
    if (__builtin_expect(!pairs_quiet() && !pairs_log(), 1)) return;
    Round& r = round_of();
    const uint32_t p = per > 0 ? (uint32_t)per : 1u;
    r.own = (int)((ppu + p - 1u) / p);
    r.tasks = (int)((spu + p - 1u) / p) + r.own;
    if (pairs_log()) r.start = ps3_qpc_us();
}

/* There, when the first thread comes back from the queue: every task is done. */
extern "C" void ds_phys_round_end(void)
{
    if (__builtin_expect(!pairs_quiet() && !pairs_log(), 1)) return;
    Round& r = round_of();
    const int tasks = r.tasks, own = r.own;
    const bool direct = r.direct;
    r.tasks = r.own = 0; r.direct = false;
    if (!pairs_log() || tasks <= 0) return;
    const unsigned long long now = ps3_qpc_us(), us = now - r.start;
    const int k = own <= 3 ? own : own <= 6 ? 4 : own <= 12 ? 5 : 6;
    r.rounds[k]++; r.us[k] += us; r.spu += (unsigned long long)(tasks - own);
    if (direct) { r.direct_rounds++; r.direct_us += us; }
    if (us > r.longest) r.longest = us;
    if (!r.said) r.said = now;
    if (now - r.said < 5000000ull) return;
    r.said = now;
    unsigned long long all = 0; unsigned n = 0;
    for (int i = 0; i < 7; i++) { all += r.us[i]; n += r.rounds[i]; }
    const auto mean = [&r](int i) { return r.rounds[i] ? (double)r.us[i] / r.rounds[i] : 0.0; };
    fprintf(stderr, "[phys] pairs: DES_PHYS_QUIET=%d, %u rounds in %.1f ms, longest %.2f ms, %llu tasks for the SPUs; PPU tasks a round: how many rounds, us each: "
            "0: %u, %.0f; 1: %u, %.0f; 2: %u, %.0f; 3: %u, %.0f; to 6: %u, %.0f; to 12: %u, %.0f; more: %u, %.0f; without the queue: %u, %.0f\n",
            pairs_quiet(), n, (double)all / 1e3, (double)r.longest / 1e3, r.spu, r.rounds[0], mean(0), r.rounds[1], mean(1), r.rounds[2], mean(2),
            r.rounds[3], mean(3), r.rounds[4], mean(4), r.rounds[5], mean(5), r.rounds[6], mean(6),
            r.direct_rounds, r.direct_rounds ? (double)r.direct_us / r.direct_rounds : 0.0);
    memset(r.us, 0, sizeof r.us); memset(r.rounds, 0, sizeof r.rounds); r.longest = r.spu = r.direct_us = 0; r.direct_rounds = 0;
}

/* With DES_PHYS_DIRECT=<n> the first thread does the PPU tasks of a round itself when there are n or less: no entry in queue 0, no lock,
 * no wake, no sleep for them. What an SPU can do is in queue 4 by then, as always, so the SPUs work meanwhile.
 *
 * The tasks are the ones the queue would have handed out: func_0121D0A0 (type 0xF) cuts the front `per` pairs off, counts the task's
 * number (u16 + 0x10, the place of its result) up and fills in + 4. The program's own func_011E3DE8 does each one, on a thread context
 * made as func_011DD1D8 makes it and on the same place of the stack. Its last call would report the task to the queue as finished and ask
 * for the next one (func_010D0EB8). The queue never gave it out, and its count of tasks in work (control + 0) must not go down for it:
 * ds_phys_direct_task leaves that call out. A finished task of type 0xF makes no new one (func_0121D698 answers 1 at once).
 *
 * Afterwards func_011DD1D8 waits for the SPUs, or is left out when they had nothing (ds_phys_direct_alone). The other PPU threads sleep in
 * the queue as they do between two rounds; the end of the step wakes them. func_011E7EC0 puts the results together as before, in the order
 * of the tasks. The list of new times of impact (func_0128FD68, under the lock at sim + 0x340) gets its entries in the order in which the
 * tasks end: with several threads that was open before too. */
namespace {

struct Direct { uint32_t job; bool done; };                          /* the task's copy while func_011E3DE8 has it; this round went this way */
Direct& direct_of() { static thread_local Direct d; return d; }

int pairs_direct()
{
    static const int n = [] {
        const char* e = getenv("DES_PHYS_DIRECT");
        const int v = e ? atoi(e) : 0;
        if (v > 0) fprintf(stderr, "[phys] time of impact: up to %d PPU tasks of a round without the job queue\n", v);
        return v < 0 ? 0 : v;
    }();
    return n;
}

void run(ppu_context* ctx, Lifted fn, uint32_t lr)
{
    ctx->lr = lr;
    fn(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
}

}   // namespace

/* In func_011DD538, where the job with the PPU's pairs is about to go into queue 0. `sim` = hkpMultiThreadedSimulation (+ 0xC the world,
 * + 0x180 the job queue), `job` = 128 bytes on that function's stack, `context` = func_0121CEC8, `handler` = func_011E3DE8, `get` and
 * `put` = the thread memory's slow way for a block of size 0xD. 1: all tasks are done, their results are in the places at job + 0xC. */
extern "C" int ds_phys_direct(ppu_context* ctx, uint32_t sim, uint32_t job, Lifted context, Lifted handler, Lifted get, Lifted put)
{
    const int most = pairs_direct();
    if (__builtin_expect(!most, 1)) return 0;
    Direct& d = direct_of();
    uint32_t left = vm_read16(job + 0x14), index = vm_read16(job + 0x10);
    const uint32_t per = vm_read16(job + 0x16);
    if (d.job || !left || !per || (left + per - 1u) / per > (uint32_t)most) return 0;

    const uint64_t sp = ctx->gpr[1], toc = ctx->gpr[2], r0 = ctx->gpr[0], r4 = ctx->gpr[4];
    const uint32_t tls = (uint32_t)ctx->gpr[13] - 28100u;            /* the word with this thread's memory */
    vm_write64(sp - 0x130, sp);                                      /* func_011DD1D8's frame, with the task at + 0x70 as there */
    ctx->gpr[1] = sp - 0x130;
    const uint32_t task = (uint32_t)ctx->gpr[1] + 0x70u;

    uint32_t memory = vm_read32(tls), block = vm_read32(memory + 0x90);
    if (block) {
        vm_write32(memory + 0x94, vm_read32(memory + 0x94) - 1u);
        vm_write32(memory + 0x90, vm_read32(block));
    } else {
        ctx->gpr[3] = memory; ctx->gpr[4] = 0xD;
        run(ctx, get, DS.direct_get_lr);
        ctx->gpr[2] = toc;
        block = (uint32_t)ctx->gpr[3];
        if (!block) { ctx->gpr[1] = sp; ctx->gpr[0] = r0; ctx->gpr[4] = r4; return 0; }      /* the lifted code goes on with these */
    }
    ctx->gpr[3] = block; ctx->gpr[4] = vm_read32(sim + 0xC); ctx->gpr[5] = sim; ctx->gpr[6] = 2;
    run(ctx, context, DS.direct_context_lr);

    const uint32_t queue = sim + 0x180u;
    for (;; index++, left -= per) {
        for (uint32_t i = 0; i < 128; i += 8) vm_write64(task + i, vm_read64(job + i));
        const uint32_t worlds = vm_read32(vm_read32(queue + 0x64) + 0x28);
        vm_write32(task + 4, vm_read32(worlds + 4u * vm_read16(task + 2)));
        vm_write16(task + 0x10, (uint16_t)index);
        vm_write16(task + 0x14, (uint16_t)(left > per ? per : left));
        ctx->gpr[3] = block; ctx->gpr[4] = queue; ctx->gpr[5] = task;
        d.job = task;
        run(ctx, handler, DS.direct_handler_lr);
        d.job = 0;
        ctx->gpr[1] = sp - 0x130; ctx->gpr[2] = toc;
        if (left <= per) break;
    }

    memory = vm_read32(tls);
    const uint32_t kept = vm_read32(memory + 0x94);
    if ((int32_t)kept < (int32_t)vm_read32(memory + 0x24)) {
        vm_write32(memory + 0x94, kept + 1u);
        vm_write32(block, vm_read32(memory + 0x90));
        vm_write32(memory + 0x90, block);
    } else {
        ctx->gpr[3] = memory; ctx->gpr[4] = 0xD; ctx->gpr[5] = block;
        run(ctx, put, DS.direct_put_lr);
    }
    ctx->gpr[1] = sp; ctx->gpr[2] = toc;
    d.done = true;
    if (pairs_log()) round_of().direct = true;
    return 1;
}

/* In func_011E3DE8, at its end, where it would report `job` to the queue as finished: 1 = it is one of the above and was never in it. */
extern "C" int ds_phys_direct_task(uint32_t job)
{
    if (__builtin_expect(!pairs_direct(), 1)) return 0;
    Direct& d = direct_of();
    if (!d.job || d.job != job) return 0;
    d.job = 0;
    return 1;
}

/* In func_011DD538, before the first thread goes to the queue until all is done: 1 = there is nothing to wait for. `spu` = the pairs for
 * the SPUs in this round, `control` = the queue's control block (see ds_phys_quiet): nothing in work, nothing in a queue. Only this
 * thread adds work during the time of impact step, so without SPU pairs that cannot change; if something is left from before, the first
 * thread goes to the queue as ever. */
extern "C" int ds_phys_direct_alone(uint32_t spu, uint32_t control)
{
    if (__builtin_expect(!pairs_direct(), 1)) return 0;
    Direct& d = direct_of();
    const bool done = d.done;
    d.done = false;
    return done && !spu && !vm_read32(control) && !vm_read32(control + 0x24) && !vm_read32(control + 0x38) && !vm_read32(control + 0x60) && !vm_read32(control + 0x74);
}

/* Under the queue's lock, where the program is about to wake a PPU thread for queue 0 or 1: 1 = leave it asleep. `control` = the control block: + 4
 * and + 8 the sleeping PPU and SPU threads, + 0xC the first thread, byte + 0x10 set as long as the first thread has work to give out,
 * + 0x14 the queues of 20 bytes {data, room, first, end, count} with entries of 128 bytes. `adding` = func_010CF7A8 (addJob): only
 * the thread in the round adds there. Else the thread has just taken a task (func_010D3A78, func_010D0EB8) and there is more. */
extern "C" int ds_phys_quiet(uint32_t control, int adding)
{
    const int most = pairs_quiet();
    if (__builtin_expect(!most, 1)) return 0;
    if (!vm_read8(control + 0x10) || vm_read32(control + 0xC)) return 0;
    if (adding) { const int own = round_of().own; return own > 0 && own <= most; }
    if (vm_read32(control + 0x38)) return 0;                                   /* queue 1 */
    uint32_t left = 0;
    const uint32_t q = control + 0x14;                                         /* queue 0 */
    const uint32_t data = vm_read32(q), room = vm_read32(q + 4), first = vm_read32(q + 8), count = vm_read32(q + 0x10);
    if (!count || count > 4 || count > room || first >= room) return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t e = data + (first + i) % room * 0x80u, pairs = vm_read16(e + 0x14), per = vm_read16(e + 0x16);
        if (vm_read16(e) != 0xF) return 0;
        left += per && pairs > per ? (pairs + per - 1u) / per : 1u;
    }
    return left <= (uint32_t)most;
}

/* At the top of func_010D43E8, the wait of the job queue's semaphores. The word at M32[sem + 4]: the low half = wakes nobody has taken,
 * the high half = threads that sleep. The program counts itself asleep at once and goes into the kernel; whoever wakes it then has to
 * go there too, and the sleeper needs a core again. Between the small rounds of time of impact that is most of the time.
 * With DES_PHYS_SPIN=<us> the thread first looks at the low half for that long. It takes nothing and changes nothing: the program's
 * own loop below does that, whether a wake came or not. A wake that comes meanwhile is only counted, without the kernel.
 * Only for the calls from the job queue's three functions (`lr`); the others wait for whole frames. */
extern "C" void ds_phys_spin(uint32_t sem, uint32_t lr)
{
    static const uint32_t most = [] { const char* e = getenv("DES_PHYS_SPIN"); const int v = e ? atoi(e) : 0; return v < 0 ? 0u : v > 2000 ? 2000u : (uint32_t)v; }();
    if (__builtin_expect(!most, 1)) return;
    if (lr < DS.jobs_first || lr >= DS.jobs_end) return;
    static std::atomic<unsigned> came{0}, slept{0};
    static std::atomic<unsigned long long> said{0};
    const uint32_t word = vm_read32(sem + 4);
    if (vm_read32(word) & 0xFFFFu) return;
    const unsigned long long t0 = ps3_qpc_us();
    unsigned long long now = t0;
    bool got = false;
#if defined(__aarch64__) && defined(__linux__)
    static const bool wfe = (getauxval(AT_HWCAP) & (1ul << 2)) != 0;             /* the kernel's timer ends a WFE after 100 us at the latest */
    const volatile void* const host = vm_base + word;
#endif
    while (!got && now - t0 < most) {
#if defined(__aarch64__) && defined(__linux__)
        uint32_t v;
        if (wfe) {                                                                /* as SPU_WFE, fix 444: a store to the line ends it */
            __asm__ volatile("ldaxr %w0, [%1]" : "=r"(v) : "r"(host) : "memory");
            if (!(__builtin_bswap32(v) & 0xFFFFu)) __asm__ volatile("wfe" ::: "memory");
            else __asm__ volatile("clrex" ::: "memory");
        } else __asm__ volatile("isb" ::: "memory");
#elif defined(PHY_SSE2)
        for (int k = 0; k < 16; k++) _mm_pause();
#endif
        got = (vm_read32(word) & 0xFFFFu) != 0;
        now = ps3_qpc_us();
    }
    (got ? came : slept).fetch_add(1, std::memory_order_relaxed);
    if (!pairs_log()) return;
    unsigned long long s = said.load(std::memory_order_relaxed);
    if (now - s < 5000000ull || !said.compare_exchange_strong(s, now) || !s) return;
    const unsigned a = came.exchange(0), b = slept.exchange(0);
    fprintf(stderr, "[phys] DES_PHYS_SPIN=%u: %u waits ended by a wake in time, %u went to sleep\n", most, a, b);
}

extern "C" int ds_phys_sweep(ppu_context* ctx, Lifted self)
{
    const int mode = sw().mode[SWEEP];
    if (__builtin_expect(!mode, 1)) return 0;
    Work& w = work();
    if (w.inside_sweep) return 0;
    if ((int32_t)ctx->gpr[6] <= 0) return 0;                         /* nothing to do, the lifted code sees it at once */
    Update u;
    if (const char* why = prepare(ctx, w, u)) return leave(SWEEP, why);
    if (mode == 2) sweep_compare(ctx, w, u, self); else { g_count[SWEEP].calls++; sweep_native(ctx, w, u); }
    return 1;
}

/* In func_011DE908, in front of each of its two sorts: `n` pairs of two handles at `data`, `cmp` = the program's comparison (what the
 * lifted code hands to func_011DDB58). 1: the list is in order. */
extern "C" int ds_phys_sort(ppu_context* ctx, uint32_t data, int n, uint32_t cmp)
{
    const int mode = sw().mode[SORT];
    if (__builtin_expect(!mode, 1) || n < 2) return 0;
    if (n > 1 << 20) return leave(SORT, "the number of pairs");
    std::vector<Pair>& v = work().pairs;
    const unsigned long long t0 = mode == 2 ? ps3_qpc_us() : 0;
    v.resize((size_t)n);
    for (int i = 0; i < n; i++) {
        Pair& p = v[(size_t)i];
        p.a = vm_read32(data + 8 * (uint32_t)i); p.b = vm_read32(data + 8 * (uint32_t)i + 4);
        p.key = pair_key(p.a, p.b);
    }
    sort_pairs(v.data(), 0, n - 1);
    if (mode == 1) {
        g_count[SORT].calls++;
        for (int i = 0; i < n; i++) { vm_write32(data + 8 * (uint32_t)i, v[(size_t)i].a); vm_write32(data + 8 * (uint32_t)i + 4, v[(size_t)i].b); }
        return 1;
    }
    const unsigned long long t1 = ps3_qpc_us();
    guest(ctx, DS.pair_sort, (uint32_t)ctx->gpr[2], data, 0, (uint64_t)(n - 1), cmp);
    const unsigned long long t2 = ps3_qpc_us();
    int differ = 0;
    for (int i = 0; i < n; i++) differ += vm_read32(data + 8 * (uint32_t)i) != v[(size_t)i].a || vm_read32(data + 8 * (uint32_t)i + 4) != v[(size_t)i].b;
    if (differ && say(SORT)) fprintf(stderr, "[phys] compare %s: %d of %d stand elsewhere\n", kWhat[SORT], differ, n);
    compared(SORT, (unsigned)n, !differ, t1 - t0, t2 - t1);
    return 1;
}

/* ------------------------------------------------------------------------------------------------ reading ahead */

/* Fix 474. With many loose pieces a good part of this thread's time is the first touch of memory that is in no cache near it: which
 * pair, which body and which contact block comes next is a list of pointers, and no hardware follows that. Havok's own PS3 code asks
 * for the pair after the next (dcbt), and the lifter drops those as hints. Three things here:
 *   - the program's own hints, at the program's own places (ds_phys_hint);
 *   - the same loop one step further: a pair's contact blocks hang on two pointers, and by the time a pair is two away the first of
 *     them is there (ds_phys_ahead_pair). In the explosion of 26 barrels these two loads alone were 5 % of the thread's samples;
 *   - the bodies of an island before they are moved, and what the broadphase box reads of them afterwards (ds_phys_ahead_bodies).
 * Nothing is calculated and nothing written, so there is nothing to compare: the game's memory cannot differ. What is read here on
 * the way (pointers of a pair that this thread alone works on, and that the program itself reads a moment later) goes through
 * ahead_ok, so a wrong value cannot fault either. The hooks are plain calls: the shape of the lifted functions stays, and with it
 * their recorded Android profile. */
namespace {

int ahead_mode()
{
    static const int m = [] {
        const char* e = getenv("DES_PHYS_AHEAD");
        const int v = e ? atoi(e) : 0;
        if (v != 1 && v != 2) return 0;
        fprintf(stderr, "[phys] reading ahead: %s\n", v == 1 ? "pairs, contact blocks and bodies" : "the program's own hints only");
        return v;
    }();
    return m;
}

/* a guest range that a plain host load may read: not the null pages, below the thread stacks (their guard pages are closed), no read
 * diagnostic armed */
inline bool ahead_ok(uint32_t ea, uint32_t n) { return ea >= 0x10000u && ea < 0xD0000000u - n && (ppu_vm_size == 0 || ea < ppu_vm_size - n); }
inline uint32_t ahead_be32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }

/* every line of [ea, ea + n), in the host's 64 bytes */
inline void ahead(uint32_t ea, uint32_t n)
{
    if (!ahead_ok(ea, n)) return;
    for (uint32_t a = ea & ~63u; a < ea + n; a += 64) __builtin_prefetch(vm_base + a);
}
/* what dcbt fetches on the PS3: the 128 bytes around ea */
inline void ahead_dcbt(uint32_t ea) { ahead(ea & ~127u, 128); }

/* The agent of a pair whose contacts live in a list of blocks of 512 bytes: the convex shape against a mesh or a list. The entry's
 * byte 0 says how it is laid out (func_0122EFE8), byte 1 which agent it is. Gives the address of the list {data, size, capacity}, or 0. */
uint32_t block_list(uint32_t entry, uint32_t dispatcher)
{
    const uint8_t kind = vm_base[entry], agent = vm_base[entry + 1];
    if (kind != 4 && kind != 2) return 0;
    const uint32_t slot = dispatcher + 0x16D0u + 64u * agent + 0xCu;
    if (!ahead_ok(slot, 4)) return 0;
    const uint32_t process = ahead_be32(slot);                       /* a function descriptor */
    if (!ahead_ok(process, 4) || ahead_be32(process) != DS.box_agent) return 0;
    return entry + (kind == 4 ? 0x30u : 0x20u);
}

/* a pair that is three away: the program's five hints, and the list of its blocks */
void ahead_far(uint32_t entry, uint32_t dispatcher)
{
    if (!ahead_ok(entry, 0x80)) return;
    ahead_dcbt(ahead_be32(entry + 0x8));                             /* the contact manager */
    for (uint32_t k = 0x10; k <= 0x14; k += 4) {                     /* the two collidables */
        const uint32_t c = ahead_be32(entry + k);
        ahead_dcbt(c); ahead_dcbt(c + 0xC0);
    }
    if (const uint32_t list = block_list(entry, dispatcher)) ahead(ahead_be32(list), 8);
}

/* a pair that is two away, or the next: ahead_far has been there, so these loads find their lines */
void ahead_near(uint32_t entry, uint32_t dispatcher)
{
    if (!ahead_ok(entry, 0x80)) return;
    for (uint32_t k = 0x10; k <= 0x14; k += 4) {
        const uint32_t c = ahead_be32(entry + k);
        if (!ahead_ok(c, 12)) continue;
        ahead(ahead_be32(c), 0x20);                                  /* the shape */
        ahead(ahead_be32(c + 8), 0xB0);                              /* where the body is and where it goes */
    }
    const uint32_t list = block_list(entry, dispatcher);
    if (!list) return;
    const uint32_t data = ahead_be32(list), n = ahead_be32(list + 4);
    for (uint32_t i = 0; i < n && i < 2; i++) {
        if (!ahead_ok(data + 4 * i, 4)) return;
        ahead(ahead_be32(data + 4 * i), 0x200);
    }
}

}   // namespace

/* The program's own dcbt: up to four of them, 0 = none. */
extern "C" void ds_phys_hint(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    if (!ahead_mode()) return;
    if (a) ahead_dcbt(a);
    if (b) ahead_dcbt(b);
    if (c) ahead_dcbt(c);
    if (d) ahead_dcbt(d);
}

/* In func_011E3DE8, the loop over the pairs of a task. `input` holds the dispatcher at + 0. At the end of each round: `far` = the pair
 * after the next two, `near` = the second next; 0 = there is none. With `first` once in front of the loop: `near` is the second pair and
 * `far` the third. */
extern "C" void ds_phys_ahead_pair(uint32_t near_, uint32_t far_, uint32_t input, int first)
{
    const int m = ahead_mode();
    if (!m || (first && m != 1) || !vm_inline_ok || !ahead_ok(input, 4)) return;
    const uint32_t dispatcher = ahead_be32(input);
    if (first && near_) ahead_far(near_, dispatcher);
    if (far_) {
        if (m == 1) ahead_far(far_, dispatcher);
        else if (ahead_ok(far_, 0x80)) {                             /* as the program has it */
            ahead_dcbt(ahead_be32(far_ + 0x8));
            for (uint32_t k = 0x10; k <= 0x14; k += 4) { const uint32_t c = ahead_be32(far_ + k); ahead_dcbt(c + 0xC0); ahead_dcbt(c); }
        }
    }
    if (near_ && m == 1) ahead_near(near_, dispatcher);
}

/* In func_01216780, the loop that moves the bodies of an island: `list` = the place of the next body in the list, `frame` = the function's
 * stack frame, which holds the body's number (+ 0xC0), where its motion lies in it (+ 0xC4) and how many there are (+ 0x198). Asks for
 * the body three away; in front of the first one for the first three too. The first lines of a body are for func_011AFAB8, which works
 * out the boxes of the same list next. (The frame is handed over, and not its values: a load in the lifted function would change its
 * shape, and its recorded profile would no longer count.) */
extern "C" void ds_phys_ahead_bodies(uint32_t list, uint32_t frame)
{
    if (ahead_mode() != 1 || !vm_inline_ok) return;
    enum { AWAY = 3 };
    const uint32_t i = vm_read32(frame + 0xC0), offset = vm_read32(frame + 0xC4);
    const int32_t left = (int32_t)(vm_read32(frame + 0x198) - i);
    for (int32_t k = i ? AWAY : 0; k <= AWAY && k < left; k++) {
        const uint32_t at = list + 4u * (uint32_t)k;
        if (!ahead_ok(at, 4)) return;
        const uint32_t body = ahead_be32(at);
        ahead(body + 0x10, 0x48);
        ahead(body + offset, 0xF0);
    }
}
