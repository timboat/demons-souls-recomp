/* Demon's Souls: breakable objects (docs/NOTES.md fix 363). Three things, all off unless asked for:
 *
 *  - DES_PERF=1 (a recording): "# <us> debris <pieces> <level>" in the perf log whenever the number of loose debris
 *    pieces the physics is moving, or the game's own reduction level, changes. A recording made by a player then
 *    says when things were broken, and how much of it was still moving in a slow frame.
 *  - DES_DEBRIS_LOD=<n>: use the game's own debris reduction earlier. The game counts the moving pieces every step
 *    (func_0024E0B0) and takes level = pieces / 200. When the level changes it calls func_00247448 for every broken
 *    object: at level L only one piece in 2^L keeps collision layer 14, the others go to layer 15; from level 5 on
 *    it also takes pieces away. This makes it one level per <n> pieces, never more than level 4, so no piece goes
 *    away before the game itself would remove it. Pieces can sink into each other sooner than on the PS3.
 *  - DES_BREAK_AT=<sec>:<radius>[:<max>][,...] (test, up to 64): <sec> seconds after the first game step, break the
 *    <max> (default 64) nearest breakable objects within <radius> of the player, all in one step, through
 *    func_00248AC8 -- the function the game calls when a co-op partner has broken an object. <max> 0 only lists them.
 *    DES_BREAK_HP=<n> (default 1): only objects with at most that many hit points, so no gate or lift falls.
 *
 * Object manager = *(*(*(TOC[-0x788C]) - 0x7E64)): +0x188 number of objects, +0x18C their pointers, +0x26C pieces
 * moving in the last step, +0x270 level, +0x274 list of broken objects still updated (+0x10 next, +0x14 object).
 * Object: +0x2E hit points (s16), +0x30 flags (bit 50 broken; a hit counts only with bit 53 set and bit 52 clear,
 * 0x0024B174), +0x34 its level (s8), +0x60 a 3x4 matrix (the position is the last column), +0x94 the physics of its
 * pieces.
 * All of it runs on the game thread at the top of a step (br_step), where the mod menu creates characters too. US disc
 * only: the addresses are the US ones, and any other TOC turns this off. With DES_PERF=1 this runs in every recorded
 * session, so it reads only through the one TOC whose entries are known to lead to the object manager. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <vector>
#include <algorithm>
#include "ppu_recomp.h"

extern "C" {
extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
unsigned long long ps3_qpc_us(void);
void ps3_indirect_call(ppu_context* ctx);
void ps3_perf_note(const char* fmt, ...);
}

namespace {

struct Event { unsigned long long at_us; float radius; int max; };

int g_state = -1;                 /* -1 not read yet, 0 off, 1 on */
bool g_perf = false;
int g_lod = 0, g_hp = 1;
std::vector<Event> g_events;
size_t g_next = 0;
int g_last_n = -1, g_last_level = -1;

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
    ctx->ctr = fn; ctx->lr = 0x0001B8D0;
    ps3_indirect_call(ctx);
    drain(ctx);
    *ctx = save;
}

uint32_t object_manager(ppu_context* ctx)
{
    const uint32_t t = ptr((uint32_t)ctx->gpr[2] - 0x788C), p = t ? ptr(t - 0x7E64) : 0;
    return p ? ptr(p) : 0;
}
/* the stage manager has no load running (as the mod menu's Teleport page asks) */
bool stage_idle(ppu_context* ctx)
{
    const uint32_t p0 = ptr((uint32_t)ctx->gpr[2] - 0x7B44), p1 = p0 ? ptr(p0 - 0x7FFC) : 0, m = p1 ? ptr(p1) : 0;
    return m && vm_read8(m + 4) == 0 && vm_read32(m + 8) == 0xFFFFFFFFu;
}
uint32_t local_player(ppu_context* ctx)
{
    const uint32_t t = ptr((uint32_t)ctx->gpr[2] - 0x788C), p = t ? ptr(t - 0x7FFC) : 0, cm = p ? ptr(p) : 0;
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
    ctx->ctr = vm_read32(d); ctx->gpr[2] = vm_read32(d + 4); ctx->lr = 0x0001B8D0;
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
        call2(ctx, 0x00248AC8, c[i].obj, 0);
        if (vm_read64(c[i].obj + 0x30) & (1ull << 50)) { done++; pieces += pieces_of(c[i].obj); }
    }
    if (want) {
        ps3_perf_note("broke %d pieces %d", done, pieces);
        fprintf(stderr, "[break] broke %d of %d, %d loose pieces\n", done, want, pieces);
    }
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
    std::stable_sort(g_events.begin(), g_events.end(), [](const Event& a, const Event& b) { return a.at_us < b.at_us; });
    if (!g_perf && !g_lod && g_events.empty()) return;
    const uint32_t r2 = (uint32_t)ctx->gpr[2];
    /* The US program has two more TOCs (0x019D3BAC, 0x019C448C), but the entries read here exist in this one only. The
     * step function (0x0001B8D0) runs with it. */
    if (r2 != 0x019B5040u) {
        if (g_lod || !g_events.empty())
            fprintf(stderr, "[break] DES_DEBRIS_LOD / DES_BREAK_AT ignored: not the US disc's step function (TOC 0x%08X)\n", r2);
        return;
    }
    if (g_lod) fprintf(stderr, "[break] debris reduction: one level per %d pieces, at most 4 (DES_DEBRIS_LOD; the game: 200)\n", g_lod);
    if (!g_events.empty()) fprintf(stderr, "[break] %d event(s) (DES_BREAK_AT)\n", (int)g_events.size());
    g_state = 1;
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
                    call2(ctx, 0x00247448, o, want);
            }
    }
    if (g_next < g_events.size() && ps3_qpc_us() >= g_events[g_next].at_us && run_event(ctx, mgr, g_events[g_next])) g_next++;
}

}   // namespace

/* from br_step (ds_boss_rush.cpp): the top of every game step, on the game thread */
extern "C" void ds_break_step_here(void)
{
    if (__builtin_expect(g_state == 0, 1)) return;
    ppu_context* ctx = g_active_ctx;
    if (!ctx) return;
    if (g_state < 0) { init(ctx); if (g_state == 0) return; }
    step(ctx);
}
