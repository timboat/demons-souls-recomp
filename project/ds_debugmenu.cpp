/* The game's own debug menus (docs/NOTES.md fix 508). Everything here is off by default and knows the US disc 1.00 only.
 *
 * CREDIT: the menus were brought back by gibbed, in DemonsSoulsDebug (https://github.com/gibbed/DemonsSoulsDebug,
 * Copyright (c) 2020 Rick (rick 'at' gibbed 'dot' us), zlib licence: docs/third_party/DemonsSoulsDebug-LICENSE.txt).
 * How the menu is put together, what is missing in retail, the create and render routines, the larger memory zone and the
 * title menu are gibbed's work. This file is an ALTERED version of it: rebuilt in C++ for this port, with changes.
 *
 *   DES_DEBUG_MENU=1   the runtime debug menu. Retail keeps the whole menu tree and lost only its root and the routine that
 *                      draws it. gibbed wrote both (debug_menu.S: my_create_debug_menu, my_render_debug_menu);
 *                      they are rebuilt here. Needs the mod menu, whose Player page opens it.
 *   DES_DEBUG_TITLE=1  the title debug menu (Map Select and others) in place of the title screen.
 *   g_ds_save_block    while a developer map is loaded the game's profile save functions write nothing.
 *
 * Menu object (0x14 bytes, pointer at 0x01AD6190): +4 root, +8 keys, +C draw, +10 mode. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "ppu_recomp.h"
#include "ds_debugmenu.h"

extern "C" {
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
void ps3_indirect_call(ppu_context* ctx);
extern volatile int g_ps3_modmenu_open;          /* cellPad.c */
int ps3_settings_open(unsigned* serial);         /* cellPad.c */
int coop_mode(void);
extern volatile int g_des_title_shown;
extern volatile unsigned g_ps3_pad_inject;       /* cellPad.c */
extern volatile int g_ps3_present_black;         /* rsx_live_draw.c */
int g_ds_dbgmenu = 0;
int g_ds_save_block = 0;
}

namespace {
const uint32_t kToc = 0x019B5040u, kMenuPtr = 0x01AD6190u, kStep = 0x018C8DB4u;
const uint32_t kLabels = 0x01857100u, kHeap = 0x01AD62C8u, kGameMan = 0x01B3C81Cu;
int g_req = 0;

bool env_on(const char* n) { const char* e = getenv(n); return e && *e && *e != '0'; }
bool other_mode() { return coop_mode() != 0 || env_on("DES_BOSS_RUSH"); }

bool wanted()
{
    static int on = -1;
    if (on < 0) {
        on = env_on("DES_DEBUG_MENU") ? 1 : 0;
        if (on && other_mode()) { on = 0; fprintf(stderr, "[dbgmenu] DES_DEBUG_MENU ignored: co-op or boss rush is on\n"); }
        if (on && !env_on("DES_MODMENU")) { on = 0; fprintf(stderr, "[dbgmenu] DES_DEBUG_MENU ignored: it is opened from the mod menu (DES_MODMENU=1)\n"); }
    }
    return on == 1;
}

/* A frame below the live one; every register comes back at the end. */
struct Frame {
    ppu_context* c; ppu_context save;
    explicit Frame(ppu_context* ctx) : c(ctx), save(*ctx) { c->gpr[1] = (save.gpr[1] - 0x400) & ~0xFull; }
    ~Frame() { *c = save; }
    Frame(const Frame&) = delete; Frame& operator=(const Frame&) = delete;
    uint32_t go(uint32_t entry, uint32_t toc, uint64_t a3, uint64_t a4, uint64_t a5)
    {
        c->gpr[2] = toc; c->gpr[3] = a3; c->gpr[4] = a4; c->gpr[5] = a5;
        c->ctr = entry; c->lr = 0x0001B8D0;
        ps3_indirect_call(c);
        while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(c); }
        return (uint32_t)c->gpr[3];
    }
    uint32_t call(uint32_t entry, uint64_t a3 = 0, uint64_t a4 = 0) { return go(entry, kToc, a3, a4, 0); }
    void vcall(uint32_t obj, uint32_t slot, uint32_t arg)            /* obj->vt[slot](obj, arg, 1) */
    {
        const uint32_t d = vm_read32(vm_read32(obj) + slot);
        go(vm_read32(d), vm_read32(d + 4), obj, arg, 1);
    }
};

/* A new string (UTF-16) on the game's heap; the map list frees its strings itself. */
uint32_t guest_text(ppu_context* ctx, const char* s)
{
    const size_t n = strlen(s);
    uint32_t p;
    { Frame f(ctx); p = f.call(0x00A941F8u, 2 * (n + 1), vm_read32(kHeap)); }
    if (p) for (size_t i = 0; i <= n; i++) vm_write16(p + 2 * (uint32_t)i, (uint16_t)(unsigned char)s[i]);
    return p;
}
void guest_free(ppu_context* ctx, uint32_t p) { if (p) { Frame f(ctx); f.call(0x00A940E8u, p); } }
}   // namespace

/* ---- the runtime menu ---- */
/* In 64 KB units: 2 MB in retail, 8 MB in gibbed's patch, 12 here. Measured on this port in every world: 6.7 MB used at most (area 2). */
extern "C" uint32_t ds_dbgmenu_zone(uint32_t hi) { return wanted() ? 0xC0u : hi; }

extern "C" void ds_dbgmenu_create(ppu_context* ctx)
{
    if (!wanted()) return;
    if ((uint32_t)ctx->gpr[2] != kToc) { fprintf(stderr, "[dbgmenu] ignored: not the US disc\n"); return; }
    const uint32_t menu = (uint32_t)ctx->gpr[3];
    if (!menu) { fprintf(stderr, "[dbgmenu] the menu object was not allocated\n"); return; }
    const uint32_t name = vm_read32(vm_read32(kToc - 0x6B74u) - 0x7F6Cu);      /* L"ROOT" */
    uint32_t root;
    { Frame f(ctx); root = f.call(0x00406F08u, name); }
    if (!root) { fprintf(stderr, "[dbgmenu] the root was not allocated\n"); return; }
    vm_write32(menu + 0x4, root);
    g_ds_dbgmenu = 1;
    fprintf(stderr, "[dbgmenu] on (DES_DEBUG_MENU; restored by gibbed, DemonsSoulsDebug): menu 0x%08X root 0x%08X\n", menu, root);
}

extern "C" void ds_dbgmenu_render(ppu_context* ctx)
{
    const uint32_t menu = vm_read32(kMenuPtr);
    if (!menu) return;
    const uint32_t root = vm_read32(menu + 0x4), keys = vm_read32(menu + 0x8), draw = vm_read32(menu + 0xC);
    if (!root || !keys || !draw) return;                       /* keys and draw are made at the title */
    uint32_t mode = vm_read32(menu + 0x10);
    /* A request from the mod menu waits until neither of our menus is open: they hide the pad from the game. */
    const bool ours = g_ps3_modmenu_open || ps3_settings_open(nullptr);
    const bool req = !ours && __atomic_exchange_n(&g_req, 0, __ATOMIC_ACQ_REL) != 0;
    if (!mode && !req) return;

    static bool sel_was = false;
    Frame f(ctx);
    f.call(0x00400190u, keys);                                 /* read the menu's keys */
    /* Key bit 0x10000 = SELECT: steps on only while the menu is visible, so SELECT stays free otherwise. */
    const bool sel = (vm_read32(keys + 0xC) & 0x00010000u) != 0, edge = sel && !sel_was && mode;
    sel_was = sel;
    if (req || edge) {
        const bool was = mode == 1;
        mode = (mode + 1) % 3;
        vm_write32(menu + 0x10, mode);
        const bool now = mode == 1;
        vm_write8(draw + 0x60, now ? 1 : 0);
        if (was != now) {
            static const int kind[3] = { 0, 1, 3 };
            /* One counter per button group, blocked while above 0: 0x1C67A8 adds one, 0x1C6760 takes it away. */
            for (int k : kind) f.call(now ? 0x001C67A8u : 0x001C6760u, 0, (uint64_t)k);
        }
        fprintf(stderr, "[dbgmenu] mode %u\n", mode);
    }
    if (mode == 1) {
        vm_write32(keys + 0x4, 0xFFFFFFFFu);
        f.vcall(root, 0x8, keys);                              /* moving through the tree */
    }
    f.call(0x00400F30u, draw);
    { const uint32_t w = vm_read32(kStep); float s; memcpy(&s, &w, 4); f.c->fpr[1] = s; }
    f.call(0x004008A0u, draw);                                 /* the blink timer */
    if (!mode) return;
    f.call(0x00401C60u, draw);                                 /* the box */
    vm_write32(draw + 0x4, 0xFFFFFFFFu);
    f.vcall(root, 0xC, draw);                                  /* the text */
}

extern "C" int ds_dbgmenu_mode(void)
{
    if (!g_ds_dbgmenu) return -1;
    const uint32_t menu = vm_read32(kMenuPtr);
    if (!menu || !vm_read32(menu + 0x8) || !vm_read32(menu + 0xC)) return -1;
    return (int)vm_read32(menu + 0x10);
}
extern "C" void ds_dbgmenu_request(void) { __atomic_store_n(&g_req, 1, __ATOMIC_RELEASE); }

/* ---- maps ---- */
/* The game drops the last two bytes of a map's number in the areas 1 to 7 and always starts area 3 in block 1. The two
 * leftover maps of area 3 are loaded by their full number, but only when a menu that can ask for them is on. */
extern "C" int ds_dev_map_full_id(uint32_t id)
{
    static int on = -1;
    if (on < 0) on = env_on("DES_MODMENU") || env_on("DES_DEBUG_TITLE");
    return on && (id == 0x03000000u || id == 0x03010063u);
}

/* Two of them start where the player falls for ever. m99_99_98_02 has no start point, and the game's default is the very edge of
 * its floor (z -20): 10 m further in. m03_00_00_00's start has a floor in h0000b0.hkx only, and the game loads l0000b0.hkx:
 * the place of its enemy c1000_04 instead, where that one has a floor (y 82.93). */
extern "C" void ds_dev_map_start(uint32_t id, uint32_t pos)
{
    static const struct { uint32_t id; float from[3], to[3]; } K[] = {
        { 0x63636202u, { 0.0f, 0.0f, -20.0f }, { 0.0f, 0.0f, -10.0f } },
        { 0x03000000u, { -218.13f, 58.44f, 61.42f }, { 45.53f, 83.8f, -128.67f } } };
    for (const auto& k : K) {
        if (id != k.id) continue;
        float v[3]; bool same = true;
        for (int i = 0; i < 3; i++) { const uint32_t w = vm_read32(pos + 4 * i); memcpy(&v[i], &w, 4); }
        for (int i = 0; i < 3; i++) if (id == 0x03000000u || i == 2) same = same && v[i] > k.from[i] - 0.1f && v[i] < k.from[i] + 0.1f;
        if (!same) continue;
        for (int i = 0; i < 3; i++) if (k.to[i] != k.from[i]) { uint32_t w; memcpy(&w, &k.to[i], 4); vm_write32(pos + 4 * i, w); }
    }
}

/* ---- the title menu ---- */
extern "C" int ds_debug_title(void)
{
    static int on = -1;
    if (on < 0) {
        on = env_on("DES_DEBUG_TITLE") ? 1 : 0;
        if (on && other_mode()) { on = 0; fprintf(stderr, "[dbgmenu] DES_DEBUG_TITLE ignored: co-op or boss rush is on\n"); }
        if (on && !(vm_read32(kLabels) == 0x016C7C00u && vm_read32(kLabels + 8) == 0x016C7C30u)) { on = 0; fprintf(stderr, "[dbgmenu] DES_DEBUG_TITLE ignored: not the US disc\n"); }
    }
    return on;
}

extern "C" void ds_debug_title_begin(ppu_context* ctx)
{
    static const struct { int i; const char* s; } L[] = {
        { 0, "Model Viewer" }, { 2, "Map Select" }, { 5, "SFX Test (nothing behind it)" }, { 6, "Network Test" },
        { 8, "Face Test" }, { 9, "Title List" }, { 10, "Title (debug server)" }, { 11, "Normal Title Screen" } };
    static bool done = false;
    if (!done) { done = true; for (const auto& l : L) { const uint32_t p = guest_text(ctx, l.s); if (p) vm_write32(kLabels + 4 * (uint32_t)l.i, p); } }
    g_des_title_shown = 1; g_ps3_pad_inject = 0; g_ps3_present_black = 0;      /* DES_SKIP_INTRO is over: no presses, no black window */
    fprintf(stderr, "[dbgmenu] the title debug menu (DES_DEBUG_TITLE; restored by gibbed, DemonsSoulsDebug)\n");
}

/* Map Select reads MAP/mapviewlist.loadlistlist (94 lines; the game counts the empty end as one more; blank ones are empty rows). The four maps that list leaves out get
 * free rows, the test maps English names, and the two that cannot load are emptied. */
extern "C" void ds_map_list_rows(ppu_context* ctx)
{
    const uint32_t list = vm_read32((uint32_t)ctx->gpr[3] + 0x28);
    if (!list) return;
    const uint32_t count = vm_read32(list + 0x24), paths = vm_read32(list + 0x28), notes = vm_read32(list + 0x2C);
    if ((count != 94 && count != 95) || !paths || !notes || vm_read32(paths + 4)) return;      /* another list, or done already */
    static const struct { uint32_t row; const char* path; const char* note; } ADD[] = {
        { 1, "map:/MapStudio/m99_99_10_00.msb", "Early tutorial: entrance" },
        { 2, "map:/MapStudio/m99_99_11_00.msb", "Early tutorial: fort" },
        { 3, "map:/MapStudio/m99_99_12_00.msb", "Early tutorial: lava" },
        { 4, "map:/MapStudio/m03_00_00_00.msb", "Shrine of Storms, unused part" } };
    static const struct { uint32_t row; const char* note; } EN[] = {
        { 80, "Climbing test" }, { 81, "Event test" }, { 82, "Character line-up" }, { 83, "Physics test" }, { 84, "Grass test" },
        { 85, "Sakurai's test map" }, { 86, "AI test" }, { 89, "AI test 4" }, { 90, "Character motion test" },
        { 91, "Yokoyama's test map" }, { 92, "Osaka's test map" }, { 93, "Programmers' test map" } };
    for (const auto& a : ADD) {
        if (vm_read32(paths + 4 * a.row)) continue;
        const uint32_t p = guest_text(ctx, a.path), n = guest_text(ctx, a.note);
        if (!p) { guest_free(ctx, n); continue; }
        guest_free(ctx, vm_read32(notes + 4 * a.row));
        vm_write32(notes + 4 * a.row, n); vm_write32(paths + 4 * a.row, p);
    }
    for (const auto& e : EN) {
        const uint32_t n = guest_text(ctx, e.note);
        if (!n) continue;
        guest_free(ctx, vm_read32(notes + 4 * e.row)); vm_write32(notes + 4 * e.row, n);
    }
    for (uint32_t row = 87; row <= 88; row++) {          /* m99_99_98_05: only its layout is on the disc; _06: its list names _08's files */
        guest_free(ctx, vm_read32(paths + 4 * row)); vm_write32(paths + 4 * row, 0);
        guest_free(ctx, vm_read32(notes + 4 * row)); vm_write32(notes + 4 * row, 0);
    }
}

/* No profile belongs to a Map Select stage: with slot -1 the game's save functions refuse by themselves. */
extern "C" void ds_map_select_start(void)
{
    if (!ds_debug_title()) return;
    const uint32_t gm = vm_read32(kGameMan);
    if (gm) vm_write32(gm + 0xA60, 0xFFFFFFFFu);
    g_ds_save_block = 0;
}
