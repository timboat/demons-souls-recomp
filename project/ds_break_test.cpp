/* Demon's Souls: breakable objects (docs/NOTES.md fix 363). Six things, all off unless asked for:
 *
 *  - DES_PERF=1 (a recording): "# <us> debris <pieces> <level>" in the perf log whenever the number of loose debris
 *    pieces the physics is moving, or the game's own reduction level, changes. A recording made by a player then
 *    says when things were broken, and how much of it was still moving in a slow frame.
 *  - DES_PERF=1, too: "# <us> queue <objects> <pieces> <new> <at rest> <out> <level>" when a physics step finds ten or more
 *    pieces to put in, leave out or take out: the objects whose physics changed, all their pieces, those that go into the
 *    world now, those that stay out (they have their recorded rest pose), those taken out, and the game's level (fix 373).
 *  - DES_DEBRIS_LOD=<n>: use the game's own debris reduction earlier. The game counts the moving pieces every step
 *    (func_0024E0B0) and takes level = pieces / 200. When the level changes it calls func_00247448 for every broken
 *    object: at level L only one piece in 2^L keeps collision layer 14, the others go to layer 15; from level 5 on
 *    it also takes pieces away. This makes it one level per <n> pieces, never more than level 4, so no piece goes
 *    away before the game itself would remove it. Pieces can sink into each other sooner than on the PS3.
 *  - DES_BREAK_AT=<sec>:<radius>[:<max>][,...] (test, up to 64): <sec> seconds after the first game step, break the
 *    <max> (default 64) nearest breakable objects within <radius> of the player, all in one step, through
 *    func_00248AC8 -- the function the game calls when a co-op partner has broken an object. <max> 0 only lists them.
 *    DES_BREAK_HP=<n> (default 1): only objects with at most that many hit points, so no gate or lift falls.
 *  - DES_BOOM_AT=<sec>:<first>[-<last>][:<behaviour>[:<owner>]][,...] (test, up to 64; fix 366): an explosion at every
 *    object with entity id <first>..<last>, all in one step, through func_00446260 = the script function
 *    CastPointSpell(owner, object, behaviour, 0, 0, 0). <behaviour> is a BehaviorParam row (default 10190, a small
 *    powder barrel), <owner> the character that owns it (default 400, the test level's). Its fire sets off a powder
 *    barrel's own event, so one id is enough to start a chain.
 *  - DES_BREAK_TRACE=<file> (test, with DES_PERF=1; fix 389): where every new piece is, at the start of each physics step for 5
 *    seconds after it was queued: 9 words a piece and step, its number, microseconds, flags (1 in the world, 2 its object
 *    is queued, 4 first record), position, speed. tools/break_trace.py compares two of them.
 *
 * And always there: ds_test_level_sfx_area, ds_test_level_bundle and ds_test_level_poses, for the lifted code (fixes 366, 373,
 * docs/TEST_LEVEL.md).
 *
 * Object manager = *(*(*(TOC[-0x788C]) - 0x7E64)) in the US program (kObjects): +0x188 number of objects, +0x18C their pointers, +0x26C pieces
 * moving in the last step, +0x270 level, +0x274 list of broken objects still updated (+0x10 next, +0x14 object).
 * Object: +0x2E hit points (s16), +0x30 flags (bit 50 broken; a hit counts only with bit 53 set and bit 52 clear,
 * 0x0024B174), +0x34 its level (s8), +0x60 a 3x4 matrix (the position is the last column), +0x94 the physics of its
 * pieces.
 * All of it runs on the game thread at the top of a step (br_step), where the mod menu creates characters too. The
 * addresses are those of the disc (ds_disc.h), and any other TOC turns this off. With DES_PERF=1 this runs in every recorded
 * session, so it reads only through the one TOC whose entries are known to lead to the object manager. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <vector>
#include <algorithm>
#include "ppu_recomp.h"
#include "ds_disc.h"

extern "C" {
extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_indirect_call(ppu_context* ctx);
void ps3_perf_note(const char* fmt, ...);
}

namespace {

struct Event { unsigned long long at_us; float radius; int max; };
struct Boom { unsigned long long at_us; int first, last, behaviour, owner; };

int g_state = -1;                 /* -1 not read yet, 0 off, 1 on */
bool g_perf = false;
int g_lod = 0, g_hp = 1;
std::vector<Event> g_events;
size_t g_next = 0;
std::vector<Boom> g_booms;
size_t g_next_boom = 0;
int g_last_n = -1, g_last_level = -1;
FILE* g_trace = nullptr;           /* DES_BREAK_TRACE */

bool plausible(uint32_t p) { return p >= 0x00010000u && p < 0xC0000000u && !(p & 3); }
float rdf(uint32_t ea) { const uint32_t w = vm_read32(ea); float f; memcpy(&f, &w, 4); return f; }
uint32_t ptr(uint32_t ea) { const uint32_t p = vm_read32(ea); return plausible(p) ? p : 0; }

void drain(ppu_context* ctx)
{
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
}
/* func(r3, r4) by guest address, on a frame below the caller's; every register is put back */
void call2(ppu_context* ctx, uint32_t fn, uint32_t r3, int r4)
{
    ppu_context save = *ctx;
    ctx->gpr[1] = (save.gpr[1] - 0x400) & ~0xFull;
    ctx->gpr[3] = r3; ctx->gpr[4] = (uint64_t)(int64_t)r4;
    ctx->ctr = fn; ctx->lr = DS.step_lr;
    ps3_indirect_call(ctx);
    drain(ctx);
    *ctx = save;
}

/* Where the program keeps the pointers to its object manager and its characters: bytes below the table at TOC[-0x788C]. Asia and Japan
 * 1.00 have them elsewhere; the fields behind them, and those of an object, are the same in all six programs (NOTES fix 486). */
constexpr bool kFirst = DS_DISC == DS_ASIA || DS_DISC == DS_JAPAN;
constexpr uint32_t kObjects = kFirst ? 0x7E30 : 0x7E64, kChars = kFirst ? 0x7FF8 : 0x7FFC;

uint32_t object_manager(ppu_context* ctx)
{
    const uint32_t t = ptr((uint32_t)ctx->gpr[2] + ds_r2<-0x788C>()), p = t ? ptr(t - kObjects) : 0;
    return p ? ptr(p) : 0;
}
/* the stage manager has no load running (as the mod menu's Teleport page asks) */
bool stage_idle(ppu_context* ctx)
{
    const uint32_t p0 = ptr((uint32_t)ctx->gpr[2] + ds_r2<-0x7B44>()), p1 = p0 ? ptr(p0 - 0x7FFC) : 0, m = p1 ? ptr(p1) : 0;
    return m && vm_read8(m + 4) == 0 && vm_read32(m + 8) == 0xFFFFFFFFu;
}
uint32_t local_player(ppu_context* ctx)
{
    const uint32_t t = ptr((uint32_t)ctx->gpr[2] + ds_r2<-0x788C>()), p = t ? ptr(t - kChars) : 0, cm = p ? ptr(p) : 0;
    return cm ? ptr(cm + 0x1BC) : 0;
}
bool player_pos(ppu_context* ctx, uint32_t chr, float xyz[3])     /* its virtual GetPos, as des_chr_where does */
{
    const uint32_t vt = ptr(chr), d = vt ? ptr(vt + 0x70) : 0;
    if (!d) return false;
    ppu_context save = *ctx;
    ctx->gpr[1] = (save.gpr[1] - 0x400) & ~0xFull;
    const uint32_t out = (uint32_t)ctx->gpr[1] + 0x200;            /* between the callee's frames and ours */
    for (int i = 0; i < 4; i++) vm_write32(out + 4 * i, 0);
    ctx->gpr[3] = out; ctx->gpr[4] = chr;
    ctx->ctr = vm_read32(d); ctx->gpr[2] = vm_read32(d + 4); ctx->lr = DS.step_lr;
    ps3_indirect_call(ctx);
    drain(ctx);
    for (int i = 0; i < 3; i++) xyz[i] = rdf(out + 4 * i);
    *ctx = save;
    return xyz[0] != 0.0f || xyz[1] != 0.0f || xyz[2] != 0.0f;
}
int pieces_of(uint32_t obj)                                        /* func_001DE0C8 */
{
    const uint32_t ph = ptr(obj + 0x94), b = ph ? ptr(ph + 0x14) : 0;
    return b ? (int32_t)vm_read32(b + 0xC) : 0;
}

struct Cand { float d2; uint32_t obj; int index; float p[3]; };

/* false = not possible right now (loading, no player): the event waits */
bool run_event(ppu_context* ctx, uint32_t mgr, const Event& ev)
{
    float me[3];
    const uint32_t chr = local_player(ctx);
    if (!chr || !stage_idle(ctx) || !player_pos(ctx, chr, me)) return false;
    const uint32_t n = vm_read32(mgr + 0x188), arr = ptr(mgr + 0x18C);
    if (!arr || !n || n > 8192) return false;
    std::vector<Cand> c;
    int whole = 0, broken = 0, strong = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t o = ptr(arr + 4 * i);
        if (!o) continue;
        Cand k; k.obj = o; k.index = (int)i; k.d2 = 0.0f;
        for (int a = 0; a < 3; a++) { k.p[a] = rdf(o + 0x60 + 16 * a + 12); const float d = k.p[a] - me[a]; k.d2 += d * d; }
        if (!(k.d2 <= ev.radius * ev.radius)) continue;
        const uint64_t fl = vm_read64(o + 0x30);
        const int hp = (int16_t)vm_read16(o + 0x2E);
        if (fl & (1ull << 50)) { broken++; continue; }
        if (hp <= 0 || (fl & (1ull << 52)) || !(fl & (1ull << 53))) { whole++; continue; }   /* a hit does nothing either */
        if (hp > g_hp) { strong++; continue; }
        c.push_back(k);
    }
    std::sort(c.begin(), c.end(), [](const Cand& a, const Cand& b) { return a.d2 != b.d2 ? a.d2 < b.d2 : a.index < b.index; });
    const int want = std::min<int>(ev.max, (int)c.size());
    fprintf(stderr, "[break] at %.2f %.2f %.2f, radius %.1f: %d breakable (%d already broken, %d stronger than %d HP, "
            "%d unbreakable), breaking %d\n", me[0], me[1], me[2], ev.radius, (int)c.size(), broken, strong, g_hp, whole, want);
    if (!ev.max)
        for (size_t i = 0; i < c.size() && i < 80; i++)
            fprintf(stderr, "[break]   object %d at %.2f %.2f %.2f, %.1f away\n", c[i].index, c[i].p[0], c[i].p[1], c[i].p[2], sqrtf(c[i].d2));
    ps3_perf_note("break %d of %d radius %.1f", want, (int)c.size(), ev.radius);   /* before the work: it lands in this frame */
    int done = 0, pieces = 0;
    for (int i = 0; i < want; i++) {
        call2(ctx, DS.obj_break, c[i].obj, 0);
        if (vm_read64(c[i].obj + 0x30) & (1ull << 50)) { done++; pieces += pieces_of(c[i].obj); }
    }
    if (want) {
        ps3_perf_note("broke %d pieces %d", done, pieces);
        fprintf(stderr, "[break] broke %d of %d, %d loose pieces\n", done, want, pieces);
    }
    return true;
}

/* false = not possible right now (loading, no player): the event waits */
bool run_boom(ppu_context* ctx, const Boom& b)
{
    if (!local_player(ctx) || !stage_idle(ctx)) return false;
    ps3_perf_note("boom %d-%d behaviour %d", b.first, b.last, b.behaviour);        /* before the work: it lands in this frame */
    int done = 0;
    for (int id = b.first; id <= b.last; id++) {
        ppu_context save = *ctx;
        ctx->gpr[1] = (save.gpr[1] - 0x400) & ~0xFull;
        ctx->gpr[3] = 0; ctx->gpr[4] = (uint32_t)b.owner; ctx->gpr[5] = (uint32_t)id; ctx->gpr[6] = (uint32_t)b.behaviour;
        ctx->gpr[7] = ctx->gpr[8] = ctx->gpr[9] = 0;
        ctx->ctr = DS.obj_boom; ctx->lr = DS.step_lr;
        ps3_indirect_call(ctx);
        drain(ctx);
        if ((uint32_t)ctx->gpr[3] == 1) done++;                    /* 0 = no such owner or object */
        *ctx = save;
    }
    fprintf(stderr, "[break] explosion %d at objects %d-%d (owner %d): %d of %d\n", b.behaviour, b.first, b.last, b.owner, done, b.last - b.first + 1);
    return true;
}

void init(ppu_context* ctx)
{
    g_state = 0;
    const char* e = getenv("DES_PERF");
    g_perf = e && *e == '1';
    if ((e = getenv("DES_DEBRIS_LOD")) && atoi(e) > 0) g_lod = atoi(e);
    if ((e = getenv("DES_BREAK_HP")) && atoi(e) > 0) g_hp = atoi(e);
    const unsigned long long t0 = ps3_qpc_us();
    for (e = getenv("DES_BREAK_AT"); e && *e && g_events.size() < 64; ) {
        double sec; float r; int mx = 64;
        if (sscanf(e, "%lf:%f:%d", &sec, &r, &mx) < 2 || sec < 0 || !(r > 0) || mx < 0) {
            fprintf(stderr, "[break] DES_BREAK_AT: cannot read \"%s\"\n", e);
            break;
        }
        g_events.push_back({ t0 + (unsigned long long)(sec * 1e6), r, mx });
        e += strcspn(e, ",;"); if (*e) e++;
    }
    for (e = getenv("DES_BOOM_AT"); e && *e && g_booms.size() < 64; ) {
        double sec; int len = 0; Boom b = { 0, 0, 0, 10190, 400 };
        const bool ok = sscanf(e, "%lf:%d%n", &sec, &b.first, &len) == 2 && sec >= 0 && b.first > 0;
        const char* q = e + len;
        b.last = b.first;
        if (ok && *q == '-') { b.last = atoi(q + 1); q += 1 + strspn(q + 1, "0123456789"); }
        if (!ok || b.last < b.first || b.last - b.first >= 1000 || (*q == ':' && sscanf(q, ":%d:%d", &b.behaviour, &b.owner) < 1)) {
            fprintf(stderr, "[break] DES_BOOM_AT: cannot read \"%s\"\n", e);
            break;
        }
        b.at_us = t0 + (unsigned long long)(sec * 1e6);
        g_booms.push_back(b);
        e += strcspn(e, ",;"); if (*e) e++;
    }
    std::stable_sort(g_booms.begin(), g_booms.end(), [](const Boom& a, const Boom& b) { return a.at_us < b.at_us; });
    std::stable_sort(g_events.begin(), g_events.end(), [](const Event& a, const Event& b) { return a.at_us < b.at_us; });
    if (!g_perf && !g_lod && g_events.empty() && g_booms.empty()) return;
    const uint32_t r2 = (uint32_t)ctx->gpr[2];
    /* The program has two more TOCs (US 0x019D3BAC, 0x019C448C), but the entries read here exist in this one only. The
     * step function (0x0001B8D0) runs with it. */
    if (r2 != DS.toc) {
        if (g_lod || !g_events.empty() || !g_booms.empty())
            fprintf(stderr, "[break] DES_DEBRIS_LOD / DES_BREAK_AT / DES_BOOM_AT ignored: not the game's step function (TOC 0x%08X)\n", r2);
        return;
    }
    if (g_perf && (e = getenv("DES_BREAK_TRACE")) && *e && (g_trace = fopen(e, "wb"))) setvbuf(g_trace, nullptr, _IOFBF, 1 << 20);
    if (g_lod) fprintf(stderr, "[break] debris reduction: one level per %d pieces, at most 4 (DES_DEBRIS_LOD; the game: 200)\n", g_lod);
    if (!g_events.empty()) fprintf(stderr, "[break] %d event(s) (DES_BREAK_AT)\n", (int)g_events.size());
    if (!g_booms.empty()) fprintf(stderr, "[break] %d explosion event(s) (DES_BOOM_AT)\n", (int)g_booms.size());
    g_state = 1;
}

/* The queue holds more than broken objects: every entry is called through its class (func_001E80F8: word 2 of its table). Only the class
 * at 0x01859D90 (US; DS.pieces is its function) has the fields below; read in another one, they are any number (fix 432: a crash in Latria while recording). */
bool is_pieces(uint32_t o)
{
    const uint32_t table = ptr(o), entry = table ? ptr(table + 8) : 0;
    return entry && vm_read32(entry) == DS.pieces;
}

/* The queue at the start of a physics step (func_001E80F8, r3): +0xC / +0x10 its entries, each an object's pieces:
 * +4 flags (0x8000 queued, 0x4000 the bodies changed), +0x14 their system (+8 list of bodies), +0x18 8 bytes for each body (word 1,
 * 0xC000: 0x8000 = wanted in the world); a body in the world has something at +8. Class01859D90_vf02_001DFD58 decides the same way. */
void count_queue(ppu_context* ctx)
{
    const uint32_t q = (uint32_t)ctx->gpr[3], begin = vm_read32(q + 0xC), end = vm_read32(q + 0x10);
    if (!plausible(begin) || end <= begin || end - begin > 0x40000u) return;
    int objects = 0, all = 0, in = 0, rest = 0, out = 0;
    for (uint32_t p = begin; p != end; p += 4) {
        const uint32_t o = ptr(p), sys = o && is_pieces(o) ? ptr(o + 0x14) : 0;
        if (!sys || (vm_read32(o + 4) & 0xC000u) != 0xC000u) continue;
        const uint32_t bodies = vm_read32(sys + 8), state = vm_read32(o + 0x18);
        const int n = (int32_t)vm_read32(sys + 0xC);
        if (n < 0 || n > 4096 || !plausible(bodies) || !plausible(state)) continue;
        objects++;
        for (int i = 0; i < n; i++, all++) {
            const uint32_t body = ptr(bodies + 4 * (uint32_t)i);
            const bool there = body && vm_read32(body + 8) != 0;
            const bool want = (vm_read32(state + 8 * (uint32_t)i + 4) & 0xC000u) == 0x8000u;
            in += want && !there; rest += !want && !there; out += there && !want;
        }
    }
    if (in + rest + out < 10) return;
    const uint32_t mgr = object_manager(ctx);
    ps3_perf_note("queue %d %d %d %d %d %d", objects, all, in, rest, out, mgr ? (int32_t)vm_read32(mgr + 0x270) : -1);
}

/* DES_BREAK_TRACE. A body is Havok's hkpRigidBody: +8 its world, +0x110 its position, +0x1A0 its speed. */
struct Piece { uint32_t object, body; unsigned long long from; bool told, over; };
std::vector<Piece> g_pieces;
std::vector<uint32_t> g_traced;                                   /* objects, sorted */
unsigned long long g_trace_until = 0, g_trace_last = 0;

void trace(ppu_context* ctx)
{
    const unsigned long long now = ps3_qpc_us();
    if (now - g_trace_last < 1000) return;                       /* DES_BREAK_SPREAD comes here twice in one step */
    g_trace_last = now;
    const uint32_t q = (uint32_t)ctx->gpr[3], begin = vm_read32(q + 0xC), end = vm_read32(q + 0x10);
    if (plausible(begin) && end > begin && end - begin <= 0x40000u)
        for (uint32_t p = begin; p != end; p += 4) {
            const uint32_t o = ptr(p), sys = o && is_pieces(o) ? ptr(o + 0x14) : 0;
            if (!sys || (vm_read32(o + 4) & 0xC000u) != 0xC000u) continue;
            const auto at = std::lower_bound(g_traced.begin(), g_traced.end(), o);
            if (at != g_traced.end() && *at == o) continue;
            const uint32_t bodies = vm_read32(sys + 8), state = vm_read32(o + 0x18);
            const int n = (int32_t)vm_read32(sys + 0xC);
            if (n < 0 || n > 4096 || !plausible(bodies) || !plausible(state)) continue;
            int add = 0;
            for (int i = 0; i < n; i++)
                if ((vm_read32(state + 8 * (uint32_t)i + 4) & 0xC000u) == 0x8000u && !vm_read32(vm_read32(bodies + 4 * (uint32_t)i) + 8)) {
                    g_pieces.push_back({ o, vm_read32(bodies + 4 * (uint32_t)i), now, false, false }); add++;
                }
            if (!add) continue;
            g_traced.insert(at, o);
            g_trace_until = now + 5000000;
        }
    if (now > g_trace_until) return;
    for (uint32_t i = 0; i < g_pieces.size(); i++) {
        Piece& p = g_pieces[i];
        if (p.over) continue;
        /* five seconds each; one that is not in the world after a second belongs to a map that has just been loaded */
        if (now - p.from > 5000000 || (now - p.from > 1000000 && !vm_read32(p.body + 8))) { p.over = true; continue; }
        uint32_t r[9] = { i, (uint32_t)now, (vm_read32(p.body + 8) ? 1u : 0u) | (vm_read32(p.object + 4) & 0x8000u ? 2u : 0u) | (p.told ? 0u : 4u) };
        for (uint32_t k = 0; k < 3; k++) { r[3 + k] = vm_read32(p.body + 0x110 + 4 * k); r[6 + k] = vm_read32(p.body + 0x1A0 + 4 * k); }
        p.told = true;
        fwrite(r, sizeof r, 1, g_trace);
    }
}

void step(ppu_context* ctx)
{
    const uint32_t mgr = object_manager(ctx);
    if (!mgr) return;
    const int n = (int32_t)vm_read32(mgr + 0x26C), level = (int32_t)vm_read32(mgr + 0x270);
    if (g_perf && (n != g_last_n || level != g_last_level) && n >= 0 && n < 100000) {
        if (n || g_last_n > 0) ps3_perf_note("debris %d %d", n, level);
        g_last_n = n; g_last_level = level;
    }
    if (g_lod && n >= g_lod && n < 100000 && stage_idle(ctx)) {
        const int want = std::min(n / g_lod, 4);
        int guard = 0;
        if (want > level)
            for (uint32_t it = ptr(mgr + 0x274); it && guard < 4096; it = ptr(it + 0x10), guard++) {
                const uint32_t o = ptr(it + 0x14);
                /* the function's own tests, first, so a step with nothing to do makes no call */
                if (o && ptr(o + 0x94) && (vm_read64(o + 0x30) & (1ull << 50)) && (int8_t)vm_read8(o + 0x34) < want)
                    call2(ctx, DS.obj_lod, o, want);
            }
    }
    if (g_next < g_events.size() && ps3_qpc_us() >= g_events[g_next].at_us && run_event(ctx, mgr, g_events[g_next])) g_next++;
    if (g_next_boom < g_booms.size() && ps3_qpc_us() >= g_booms[g_next_boom].at_us && run_boom(ctx, g_booms[g_next_boom])) g_next_boom++;
}

}   // namespace

/* From two lifted functions (patches/lifted-code.patch), r3 = area. func_00515728 loads an area's visual effects,
 * SFX/ds_sfxbnd_mNN.ffxbnd: the game knows no such bundle for the developers' test area 99, and the disc has none. func_003DDF38
 * loads its sounds, SOUND/ds_se_mNN and ds_bgm_mNN: those of area 99 hold two names, and not s000096108, the bang of both
 * powder barrels. So an explosion there would be invisible and silent: our test level (docs/TEST_LEVEL.md) borrows
 * Boletaria's. No level a player can reach in the normal game is in area 99. */
extern "C" uint64_t ds_test_level_sfx_area(uint64_t area) { return (uint32_t)area == 99 ? 2 : area; }

/* From func_0034E338, which loads script:/mNN.luabnd for every area but 99. The game finds a map's event script only among the
 * files such a bundle brought in (func_00493E48 looks the name up and does nothing when it is not there), so a map of area 99
 * had no script at all. Our test level brings SCRIPT/m99.luabnd.dcx.sdat. Without that file it stays as it was: the AI scripts
 * are then read one by one, and a request for a missing bundle would stop that. */
extern "C" const char* ppu_vfs_root;
static int game_has(const char* rel)
{
    if (!ppu_vfs_root) return 0;
    char f[1024];
    snprintf(f, sizeof f, "%s/PS3_GAME/USRDIR/%s", ppu_vfs_root, rel);
    FILE* h = fopen(f, "rb");
    if (h) fclose(h);
    return h != NULL;
}
extern "C" int ds_test_level_bundle(void) { return game_has("SCRIPT/m99.luabnd.dcx.sdat"); }

/* Also from func_0034E338 (fix 373): it loads breakobj:/<map>.breakobj, the recorded rest places of the pieces of broken objects,
 * for the maps of every area up to 98. Our test level brings one of its own; without it area 99 stays as it was. */
extern "C" int ds_test_level_poses(void)
{
    return game_has("MAP/BREAKOBJ/m99_70_00_00.breakobj") || game_has("MAP/BREAKOBJ/m99_60_00_00.breakobj");
}

/* from ds_brk_queue (ds_break_native.cpp), at the top of func_001E80F8. Its module's TOC is the one checked in init. */
extern "C" void ds_break_count_queue(ppu_context* ctx) 
{
    if (!g_perf || g_state != 1) return;
    count_queue(ctx);
    if (g_trace) trace(ctx);
}

/* from br_step (ds_boss_rush.cpp): the top of every game step, on the game thread */
extern "C" void ds_break_step_here(void)
{
    if (__builtin_expect(g_state == 0, 1)) return;
    ppu_context* ctx = g_active_ctx;
    if (!ctx) return;
    if (g_state < 0) { init(ctx); if (g_state == 0) return; }
    step(ctx);
}
