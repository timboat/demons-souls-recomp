/* Demon's Souls: Havok's query of a mesh, written natively (docs/NOTES.md fix 462). Which triangles of a map mesh does a box touch: the
 * mesh keeps a tree of byte commands (Havok's MOPP), and func_01286120 with func_01285458 walks through it, one guest byte at a time.
 *
 *  DES_PHYS_MOPP=<n>  0 the lifted code (default), 1 the native code, 2 compare: the program's own code does the work, the native code
 *                     works out the same on the side; every 5 s a line with the differences, the queries without a hit and both times
 *
 * The hook (patches/lifted-code.patch, US disc only) is one line in func_01286120 and gets what it needs as arguments, so this file
 * builds for the other discs too, where nothing calls it. It returns 1 when it has done the job and 0 when the lifted code has to do
 * it. The walk itself only reads: the keys are collected first and then put on the program's list. So whatever the native code does
 * not know (a command without a meaning, a jump out of the tree) can go to the lifted code at any moment, from the start.
 *
 * With 1 the list has the same keys in the same order, grown by the program's own function at the same moments, and the query object
 * the same numbers. What the lifted code leaves on its own stack is not written: nobody may read that. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <atomic>
#include <chrono>
#include <vector>
#include "ppu_recomp.h"

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
}
typedef void (*Lifted)(ppu_context* ctx);

namespace {

inline uint32_t le16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
inline uint32_t le32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
inline uint32_t be32(const uint8_t* p) { return __builtin_bswap32(le32(p)); }
inline float bef(const uint8_t* p) { const uint32_t v = be32(p); float f; memcpy(&f, &v, 4); return f; }

/* ------------------------------------------------------------------------------------------------ the walk */

/* The state of the interpreter. Coordinates of the box in the units of the current part of the tree: its upper ends + 1 and its lower
 * ends, in 1/65536 of the numbers of the query object, moved by `off` and finer by `shift` bits after every command 01 to 04. */
struct Coords { int32_t hi[3], lo[3]; uint32_t off[3], shift; };
/* the other half of a split, for later. `c` stays valid: a deeper part only writes Coords behind the ones it came from */
struct Later { const uint8_t* pc; const Coords* c; uint32_t prim, chunk; };
enum { LATER = 256, SCALES = 24 };                    /* more of either: left to the lifted code */

struct Query {
    const uint8_t* tree; uint32_t size;
    int32_t hi[3], lo[3];                             /* +0x10 and +0x20 of the query object */
    uint32_t mask;                                    /* +0x40: does the key hold the number of the chunk? */
};
struct Keys {
    uint32_t *p, n, cap;
    uint32_t some[512];
    std::vector<uint32_t> many;
    Keys() : p(some), n(0), cap(512) {}
    void more() { std::vector<uint32_t> v(2 * (size_t)cap); memcpy(v.data(), p, 4 * (size_t)n); many.swap(v); p = many.data(); cap *= 2; }
};

/* The commands, read from func_01285458 (func_01286120 is the same with its first state in line). b1, b2 .. = the bytes behind it.
 *   00            end of this part
 *   01-04         the next 1 to 4 bits: new origin b1 b2 b3
 *   05, 06, 07    jump by 1, 2 or 3 bytes          0D  skip 5       0C  jump to chunk b1b2 (512 bytes each)
 *   09, 0A, 0B    b1 or b1b2 is added to the key, or b1b2b3b4 becomes it
 *   10-12         split on x, y or z: left (behind the command) when lo < b1, right (b3 further) when hi > b2
 *   13-1C         the same on the diagonals: y+z, y-z, x+z, x-z, x+y, x-y, x+y+z, x+y-z, x-y+z, x-y-z
 *   20-22         split in one place: right (b2 further) when hi > b1; left, except when only the right is touched
 *   23-25         as 10-12 with two jumps of 2 bytes
 *   26-28         goes on only when the box touches b1 .. b2 on x, y or z       29-2B  the same with 3 bytes and the query's own numbers
 *   30-4F, 50-53  a triangle: its key is the number in the command, or 1 to 4 bytes behind it
 *   60-6B         a property of 1, 2 or 4 bytes, which nobody reads; the fourth one of each lands in the first state on the lifted
 *                 code's stack, so that is left to it, like every other command
 * After a split the left part is done first, with everything below it. */
enum Result { DONE, LEAVE };

Result walk(const Query& q, Keys& keys)
{
    static const void* const tab[256] = {
#define X8(l) &&l, &&l, &&l, &&l, &&l, &&l, &&l, &&l
#define X4(l) &&l, &&l, &&l, &&l
        &&end, X4(scale), &&skip1, &&skip2, &&skip3, &&leave, &&add1, &&add2, &&set4, &&chunk_, &&skip5, &&leave, &&leave,         /* 00 */
        &&split_x, &&split_y, &&split_z, &&yz_p, &&yz_m, &&xz_p, &&xz_m, &&xy_p, &&xy_m, &&xyz_pp, &&xyz_pm, &&xyz_mp, &&xyz_mm, &&leave, &&leave, &&leave,
        &&one_x, &&one_y, &&one_z, &&far_x, &&far_y, &&far_z, &&cut_x, &&cut_y, &&cut_z, &&fine_x, &&fine_y, &&fine_z, X4(leave),  /* 20 */
        X8(key0), X8(key0), X8(key0), X8(key0),                                                                                 /* 30, 40 */
        &&key1, &&key2, &&key3, &&key4, X4(leave), X8(leave),                                                                   /* 50 */
        &&prop1, &&prop1, &&prop1, &&leave, &&prop2, &&prop2, &&prop2, &&leave, &&prop4, &&prop4, &&prop4, &&leave, X4(leave),     /* 60 */
        X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave),                         /* 70 .. */
        X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave), X8(leave),
#undef X8
#undef X4
    };
    static_assert(sizeof tab == 256 * sizeof(void*), "");
    Coords coords[SCALES];
    Later later[LATER];
    const Coords* c = coords;
    Later* todo = later;
    const uint8_t *pc = q.tree, *const stop = q.tree + q.size;
    uint32_t prim = 0, chunk = 0, key;
    for (int i = 0; i < 3; i++) { coords[0].hi[i] = (q.hi[i] >> 16) + 1; coords[0].lo[i] = q.lo[i] >> 16; coords[0].off[i] = 0; }
    coords[0].shift = 0;

#define GO(to) do { pc = (to); goto *tab[*pc]; } while (0)
/* The right part is written down in any case and counts only when both are touched: which of them it is can hardly be foreseen. */
#define SPLIT(right, left, to_left, to_right) do { \
        const bool r_ = (right), l_ = (left); \
        const uint8_t *const pl_ = (to_left), *const pr_ = (to_right); \
        if (!(r_ | l_)) goto end; \
        todo->pc = pr_; todo->c = c; todo->prim = prim; todo->chunk = chunk; \
        todo += r_ & l_; \
        if (__builtin_expect(todo == later + LATER, 0)) goto leave; \
        GO(l_ ? pl_ : pr_); } while (0)
/* b1 = left's upper end, b2 = right's lower end, b3 = the way to the right part */
#define SPLIT4(upper, lower, factor, minus) do { \
        const uint32_t w = le32(pc), up = (upper), low = (lower); \
        SPLIT((int32_t)up > (int32_t)((w >> 16 & 255) * (factor)) - (minus), (int32_t)low < (int32_t)((w >> 8 & 255) * (factor)) - (minus), \
              pc + 4, pc + 4 + (w >> 24)); } while (0)
#define H(a) ((uint32_t)c->hi[a])
#define L(a) ((uint32_t)c->lo[a])

    if (!q.size) goto leave;
    GO(pc);

split_x: SPLIT4(H(0), L(0), 1, 0);
split_y: SPLIT4(H(1), L(1), 1, 0);
split_z: SPLIT4(H(2), L(2), 1, 0);
yz_p: SPLIT4(H(1) + H(2), L(1) + L(2), 2, 0);
yz_m: SPLIT4(H(1) - L(2), L(1) - H(2), 2, 255);
xz_p: SPLIT4(H(0) + H(2), L(0) + L(2), 2, 0);
xz_m: SPLIT4(H(0) - L(2), L(0) - H(2), 2, 255);
xy_p: SPLIT4(H(0) + H(1), L(0) + L(1), 2, 0);
xy_m: SPLIT4(H(0) - L(1), L(0) - H(1), 2, 255);
xyz_pp: SPLIT4(H(0) + H(1) + H(2), L(0) + L(1) + L(2), 3, 0);
xyz_pm: SPLIT4(H(0) + H(1) - L(2), L(0) + L(1) - H(2), 3, 255);
xyz_mp: SPLIT4(H(0) - L(1) + H(2), L(0) - H(1) + L(2), 3, 255);
xyz_mm: SPLIT4(H(0) - L(1) - L(2), L(0) - H(1) - H(2), 3, 510);

#define ONE(a) do { \
        const uint32_t w = le16(pc + 1); \
        const int32_t b1 = (int32_t)(w & 255); \
        const bool right = c->hi[a] > b1; \
        SPLIT(right, !right | (c->lo[a] <= b1), pc + 3, pc + 3 + (w >> 8)); } while (0)
one_x: ONE(0);
one_y: ONE(1);
one_z: ONE(2);

#define FAR(a) do { \
        const uint32_t w = le16(pc + 1), j = be32(pc + 3); \
        const uint8_t *const l = pc + 7 + (j >> 16), *const r = pc + 7 + (j & 0xFFFF); \
        if (__builtin_expect((l >= stop) | (r >= stop), 0)) goto leave; \
        __builtin_prefetch(r); \
        SPLIT(c->hi[a] > (int32_t)(w >> 8), c->lo[a] < (int32_t)(w & 255), l, r); } while (0)
far_x: FAR(0);
far_y: FAR(1);
far_z: FAR(2);

#define CUT(a) do { \
        const uint32_t w = le16(pc + 1); \
        if ((c->hi[a] < (int32_t)(w & 255)) | (c->lo[a] >= (int32_t)(w >> 8))) goto end; \
        GO(pc + 3); } while (0)
cut_x: CUT(0);
cut_y: CUT(1);
cut_z: CUT(2);

#define FINE(a) do { \
        const int32_t low = (int32_t)(be32(pc) & 0xFFFFFF), up = (int32_t)(be32(pc + 3) & 0xFFFFFF); \
        if ((q.hi[a] < low) | (up < q.lo[a])) goto end; \
        GO(pc + 7); } while (0)
fine_x: FINE(0);
fine_y: FINE(1);
fine_z: FINE(2);

scale: {
        Coords* const n = const_cast<Coords*>(c) + 1;
        if (n == coords + SCALES) goto leave;
        const uint32_t w = le32(pc), bits = w & 255;
        n->shift = c->shift + bits;
        uint32_t s = (16 - n->shift) & 63;            /* as srawd does it: 32 and more leave the sign only */
        if (s > 31) s = 31;
        for (int i = 0; i < 3; i++) {
            const uint32_t o = ((w >> (8 + 8 * i) & 255) + c->off[i]) << bits;
            n->off[i] = o;
            n->hi[i] = (int32_t)((uint32_t)(q.hi[i] >> s) - o + 1);
            n->lo[i] = (int32_t)((uint32_t)(q.lo[i] >> s) - o);
        }
        c = n;
        GO(pc + 4);
    }

#define JUMP(to) do { const uint8_t* const t = (to); if (__builtin_expect(t >= stop, 0)) goto leave; GO(t); } while (0)
skip1: JUMP(pc + 2 + pc[1]);
skip2: JUMP(pc + 3 + be16(pc + 1));
skip3: JUMP(pc + 4 + (be32(pc) & 0xFFFFFF));
skip5: GO(pc + 5);
chunk_:
    chunk = be16(pc + 1);
    if (__builtin_expect(chunk << 9 >= q.size, 0)) goto leave;
    GO(q.tree + (chunk << 9));

add1: prim += pc[1]; GO(pc + 2);
add2: prim += be16(pc + 1); GO(pc + 3);
set4: prim = be32(pc + 1); GO(pc + 5);
prop1: GO(pc + 2);
prop2: GO(pc + 3);
prop4: GO(pc + 5);

key1: key = pc[1]; goto put;
key2: key = be16(pc + 1); goto put;
key3: key = be32(pc) & 0xFFFFFF; goto put;
key4: key = be32(pc + 1); goto put;
key0: key = *pc - 0x30u;
put:
    if (__builtin_expect(keys.n == keys.cap, 0)) keys.more();
    keys.p[keys.n++] = (prim + key) | (chunk << 8 & q.mask);
end:
    if (todo == later) return DONE;
    --todo;
    c = todo->c; prim = todo->prim; chunk = todo->chunk;
    GO(todo->pc);
leave:
    return LEAVE;
#undef GO
#undef SPLIT
#undef SPLIT4
#undef H
#undef L
#undef ONE
#undef FAR
#undef CUT
#undef FINE
#undef JUMP
}

/* ------------------------------------------------------------------------------------------------ guest memory */

uint32_t top() { return ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u ? ppu_vm_size : 0xE0000000u; }
bool readable(uint32_t ea, uint64_t n) { return ea >= 0x10000u && ea + n <= top() && vm_inline_ok; }
/* May [ea, ea+n) be written with plain host accesses? As in ds_phys_native.cpp: no memory diagnostic armed and no line in it that an
 * SPU holds a reservation on. For short pieces. */
bool writable(uint32_t ea, uint32_t n)
{
    if (!readable(ea, n) || !vm_inline_st_ok || (g_barrier_sync_watch | g_null_sweep_hi)) return false;
    if (const unsigned char* b = g_spu_coh_bits)
        for (uint32_t line = ea >> 7, end = (ea + n - 1) >> 7; line <= end; line++) if (b[line >> 3] >> (line & 7) & 1) return false;
    return true;
}
void put(uint32_t ea, const uint32_t* v, uint32_t n)
{
    if (!n) return;
    if (writable(ea, 4 * n)) {
        uint8_t* p = vm_base + ea;
        for (uint32_t i = 0; i < n; i++) { const uint32_t b = __builtin_bswap32(v[i]); memcpy(p + 4 * (size_t)i, &b, 4); }
    } else
        for (uint32_t i = 0; i < n; i++) vm_write32(ea + 4 * i, v[i]);
}

/* fctiwz of the program's float, then its -1 or +1 */
int32_t whole(float v, uint32_t add)
{
    const int32_t i = v != v || v <= -2147483648.0f ? INT32_MIN : v >= 2147483648.0f ? INT32_MAX : (int32_t)v;
    return (int32_t)((uint32_t)i + add);
}

/* r3 the query object, r4 the mesh's code (+0x10 its origin and scale, +0x20 the tree, +0x24 how long), r5 the box (min, max), r6 the
 * list of keys. null, or what this code does not expect */
const char* prepare(const ppu_context* ctx, Query& q)
{
    const uint32_t code = (uint32_t)ctx->gpr[4], box = (uint32_t)ctx->gpr[5];
    if (!vm_read8(vm_read32((uint32_t)ctx->gpr[2] + 0x650))) return "Havok is not set up";
    if (!readable(code, 0x28) || !readable(box, 0x20)) return "an address it does not know";
    const uint8_t *const m = vm_base + code, *const b = vm_base + box;
    const uint32_t tree = be32(m + 0x20);
    q.size = be32(m + 0x24);
    if (!q.size || q.size > 0x08000000u || !readable(tree, q.size)) return "a tree without a length";
    q.tree = vm_base + tree;
    __builtin_prefetch(q.tree);
    const float scale = bef(m + 0x1C);
    for (int i = 0; i < 3; i++) {
        const float o = bef(m + 0x10 + 4 * i);
        q.lo[i] = whole((bef(b + 4 * i) - o) * scale, ~0u);       /* one rounding to a float each, as fsubs and fmuls */
        q.hi[i] = whole((bef(b + 0x10 + 4 * i) - o) * scale, 1);
    }
    q.mask = q.tree[0] == 0x0D ? ~0u : 0;
    const int32_t n = (int32_t)vm_read32((uint32_t)ctx->gpr[6] + 4), cap = (int32_t)(vm_read32((uint32_t)ctx->gpr[6] + 8) & 0x3FFFFFFFu);
    if (n < 0 || n > cap) return "a list that is too full";
    return nullptr;
}

/* one more place on the list with the program's own function, on a frame below the caller's */
void grow_list(ppu_context* ctx, Lifted grow, uint32_t list)
{
    const ppu_context save = *ctx;
    ctx->gpr[1] = save.gpr[1] - 0x350;
    vm_write64(ctx->gpr[1], save.gpr[1]);
    ctx->gpr[3] = list; ctx->gpr[4] = 4;
    grow(ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
    *ctx = save;
}

void write_object(const ppu_context* ctx, const Query& q)
{
    const uint32_t obj = (uint32_t)ctx->gpr[3];
    vm_write32(obj, (uint32_t)ctx->gpr[6]);
    vm_write32(obj + 0x30, (uint32_t)ctx->gpr[4]);
    vm_write32(obj + 0x40, q.mask);
    put(obj + 0x10, (const uint32_t*)q.hi, 3);
    put(obj + 0x20, (const uint32_t*)q.lo, 3);
}
void write_keys(ppu_context* ctx, const Keys& keys, Lifted grow)
{
    if (!keys.n) return;
    const uint32_t list = (uint32_t)ctx->gpr[6];
    uint32_t n = vm_read32(list + 4);
    for (uint32_t i = 0; i < keys.n;) {
        uint32_t cap = vm_read32(list + 8) & 0x3FFFFFFFu;
        if (n == cap) { grow_list(ctx, grow, list); cap = vm_read32(list + 8) & 0x3FFFFFFFu; }
        uint32_t k = cap > n ? cap - n : 1;
        if (k > keys.n - i) k = keys.n - i;
        put(vm_read32(list) + 4 * n, keys.p + i, k);
        i += k; n += k;
        vm_write32(list + 4, n);
    }
}

/* ------------------------------------------------------------------------------------------------ switch, compare mode */

int mode()
{
    static const int m = [] {
        const char* e = getenv("DES_PHYS_MOPP");
        const int v = e ? atoi(e) : 0;
        if (v != 1 && v != 2) return 0;
        fprintf(stderr, "[phys] mesh query: %s\n", v == 1 ? "native" : "compare, the program's own code does the work");
        return v;
    }();
    return m;
}

unsigned long long now_ns() { return (unsigned long long)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
/* what an interval of nothing takes: with queries this short the clock itself counts */
double clock_ns()
{
    static const double ns = [] { const unsigned long long t = now_ns(); for (int i = 0; i < 1000; i++) now_ns(); return (double)(now_ns() - t) / 1001.; }();
    return ns;
}
bool every(std::atomic<unsigned long long>& last, unsigned long long now, unsigned long long ns)
{
    unsigned long long l = last;
    return (!l || now - l >= ns) && last.compare_exchange_strong(l, now);
}

/* A query the native code leaves alone: the first one is reported, then a line every 10 s with how many. */
std::atomic<unsigned long long> g_left{0}, g_left_at{0};
int leave(const char* why)
{
    const unsigned long long n = ++g_left;
    if (every(g_left_at, now_ns(), 10000000000ull)) fprintf(stderr, "[phys] mesh query: %llu left to the lifted code (this one: %s)\n", n, why);
    return 0;
}

/* since the last line; [0] all, [1] those without a hit */
struct Count { std::atomic<unsigned long long> n[2]{}, native[2]{}, lifted[2]{}, keys{0}; };
Count g_count;
std::atomic<unsigned long long> g_differ{0}, g_said{0};

/* `before` = the time of prepare(), which is a part of the native query. Only write_keys() is not in the native time: here the lifted code
 * makes the list. The lifted code finds the box in the cache, because prepare() has read it. */
void compare(ppu_context* ctx, const Query& q, Lifted self, unsigned long long before)
{
    static std::atomic<unsigned> turn{0};
    const bool first = turn++ & 1;                                  /* whoever comes second finds the tree in the cache: in turn */
    const ppu_context at = *ctx;
    const uint32_t obj = (uint32_t)ctx->gpr[3], list = (uint32_t)ctx->gpr[6], code = (uint32_t)ctx->gpr[4], n0 = vm_read32(list + 4);
    Keys keys;
    Result r = LEAVE;
    unsigned long long ns[2] = { before, 0 };
    for (int i = 0; i < 2; i++) {
        const unsigned long long t = now_ns();
        if ((i == 0) == first) r = walk(q, keys);
        else {
            self(ctx);
            while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
        }
        ns[(i == 0) == first ? 0 : 1] += now_ns() - t;
    }
    if (r == LEAVE) { leave("a command or a jump it does not know"); return; }
    const uint32_t n = vm_read32(list + 4) - n0, data = vm_read32(list);
    const char* bad = n != keys.n ? "the number of keys" : nullptr;
    for (uint32_t i = 0; !bad && i < n; i++) if (vm_read32(data + 4 * (n0 + i)) != keys.p[i]) bad = "a key";
    for (int i = 0; !bad && i < 3; i++)
        if (vm_read32(obj + 0x10 + 4 * i) != (uint32_t)q.hi[i] || vm_read32(obj + 0x20 + 4 * i) != (uint32_t)q.lo[i]) bad = "the box";
    if (!bad && (vm_read32(obj) != list || vm_read32(obj + 0x30) != code || vm_read32(obj + 0x40) != q.mask)) bad = "the query object";
    if (bad) {
        g_differ++;
        if (++g_said <= 10) fprintf(stderr, "[phys] compare mesh query: %s differs (%u keys, native %u; tree %08X)\n", bad, n, keys.n, (uint32_t)(q.tree - vm_base));
    } else {                                                        /* the same numbers once more, for the time only */
        const unsigned long long t = now_ns();
        write_object(&at, q);
        ns[0] += now_ns() - t;
    }
    for (int k = 0; k <= !n; k++) { g_count.n[k]++; g_count.native[k] += ns[0]; g_count.lifted[k] += ns[1]; }
    g_count.keys += n;
    static std::atomic<unsigned long long> last{0};
    if (!every(last, now_ns(), 5000000000ull)) return;
    unsigned long long c[7]; int j = 0;
    for (auto* a : { g_count.n, g_count.native, g_count.lifted }) for (int k = 0; k < 2; k++) c[j++] = a[k].exchange(0);
    c[6] = g_count.keys.exchange(0);
    double ms[4];                                                   /* all, no hit; native, lifted: without the clock's own time, 3 and 1 intervals */
    for (int k = 0; k < 4; k++) { ms[k] = ((double)c[2 + k] - (double)c[k & 1] * (k < 2 ? 3. : 1.) * clock_ns()) / 1e6; if (ms[k] < 0.) ms[k] = 0.; }
    fprintf(stderr, "[phys] compare mesh query: %llu queries, %.1f keys each, native %.2f ms (without writing the keys), lifted %.2f ms; no hit %llu (%.1f %%), "
            "native %.2f ms, lifted %.2f ms; in all %llu differ, %llu left to the lifted code\n", c[0], c[0] ? (double)c[6] / (double)c[0] : 0., ms[0], ms[2],
            c[1], c[0] ? 100. * (double)c[1] / (double)c[0] : 0., ms[1], ms[3], g_differ.load(), g_left.load());
}

int run(ppu_context* ctx, Lifted self, Lifted grow, int m)
{
    static thread_local int inside;                                 /* the compare mode's own call of the lifted code */
    if (m == 2 && inside) return 0;
    Query q;
    const unsigned long long t = m == 2 ? now_ns() : 0;
    if (const char* why = prepare(ctx, q)) return leave(why);
    if (m == 2) { const unsigned long long before = now_ns() - t; inside = 1; compare(ctx, q, self, before); inside = 0; return 1; }
    Keys keys;
    if (walk(q, keys) == LEAVE) return leave("a command or a jump it does not know");
    write_object(ctx, q);
    write_keys(ctx, keys, grow);
    return 1;
}

}  /* namespace */

/* func_01286120. self = that function, grow = func_0117F548, which makes a list of a class longer */
extern "C" int ds_mopp_query(ppu_context* ctx, Lifted self, Lifted grow)
{
    const int m = mode();
    return __builtin_expect(!m, 1) ? 0 : run(ctx, self, grow, m);
}
