#!/usr/bin/env python3
"""The mouse in the game's menus, the game side (NOTES fixes 93, 338, 362): the pointing block that the lifted-code patches add
to ppu_recomp_086.cpp is taken out of each patch, compiled with a small fake game (memory, dialogs, item rectangles,
the few game functions it calls) and driven step by step. No game files, no window.
    python -B tools/tests/test_menu_pointing.py
Needs a C++ compiler (clang++, clang or g++ on PATH, $CXX, or deps/llvm); skipped without one."""
import glob, os, re, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# the releases with pointing (Asia / Japan 1.00: off, their dialogs were not mapped)
PATCHES = ('lifted-code.patch', 'lifted-code-eu.patch', 'lifted-code-asia104.patch', 'lifted-code-japan104.patch')

PRE = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#define PPU_THREAD_LOCAL thread_local
typedef struct { uint64_t gpr[32]; uint64_t lr, ctr; } ppu_context;
static std::map<uint32_t, uint8_t> M;
static uint8_t vm_read8(uint32_t a) { auto i = M.find(a); return i == M.end() ? 0 : i->second; }
static uint16_t vm_read16(uint32_t a) { return (uint16_t)(vm_read8(a) << 8 | vm_read8(a + 1)); }
static uint32_t vm_read32(uint32_t a) { return (uint32_t)vm_read16(a) << 16 | vm_read16(a + 2); }
static void vm_write8(uint32_t a, uint8_t v) { M[a] = v; }
static void vm_write16(uint32_t a, uint16_t v) { vm_write8(a, (uint8_t)(v >> 8)); vm_write8(a + 1, (uint8_t)v); }
static void vm_write32(uint32_t a, uint32_t v) { vm_write16(a, (uint16_t)(v >> 16)); vm_write16(a + 2, (uint16_t)v); }
'''

POST = r'''
/* ---- the fake game ---- */
extern "C" unsigned ps3_ld_frame_index(void) { return 0; }
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern "C" void ds_toc_check(void*) {}
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static int auth, hit; static unsigned seq, tabs; static float px, py;
extern "C" int ps3_host_pointer(float* x, float* y, unsigned* s) { if (!auth) return 0; *x = px; *y = py; *s = seq; return 1; }
extern "C" int ps3_host_pointer_pos(float* x, float* y) { *x = px; *y = py; return 1; }
extern "C" void ps3_host_point_hit(int s) { hit = s; }
extern "C" unsigned ps3_host_tab_clicks(void) { return tabs; }
static void point(float x, float y) { px = x; py = y; seq++; auth = 1; }

static int sounds, others, moved;
void F_SOUND(ppu_context*) { sounds++; }
void F_NAME(ppu_context* c) { c->gpr[3] = 0; }
void F_SNAP(ppu_context*) { others++; }
void F_UPOK(ppu_context*) { others++; }
void F_TITLE(ppu_context*) { others++; }
void F_TABSTEP(ppu_context*) { others++; }
void F_SYSUP(ppu_context* c)   /* the System menu's step up: r3 = dialog, r4 = wrap */
{
    const uint32_t d = (uint32_t)c->gpr[3]; int v = (int)vm_read32(d + 0xFC);
    if (vm_read8(d + 0xF5)) { vm_write32(d + 0xFC, 0); return; }
    if (vm_read8(d + 0xF7)) v = c->gpr[4] ? (v == 0 ? 2 : v == 2 ? 0 : v) : (v == 2 ? 0 : 0);
    else { v--; if (v < 0) v = c->gpr[4] ? 2 : 0; }
    vm_write32(d + 0xFC, (uint32_t)v); sounds++;
}
extern "C" void ps3_indirect_call(ppu_context*) { moved++; }   /* vf33 / vf35 of a list */

enum { DRAWER = 0x5000, RECT = 0x5100, NAMES = 0x6000, MGR = 0x8000, CHILD = 0x20000, LIST = 0x30000, BAR = 0x31000,
       DIM = 0x31800, SYS = 0x32000, TTL = 0x33000, SIDE = 0x34000, VT_LIST = 0x40000, VT_BAR = 0x41000 };
static void wf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }
static void draw(uint32_t dlg, const char* name, float l, float t, float r, float b)
{
    vm_write32(CHILD + 0x18, 0x40000000u); vm_write32(CHILD + 0x1C, CHILD + 0x40); vm_write32(CHILD + 0x40, NAMES);
    for (int i = 0; i <= (int)strlen(name); i++) vm_write16(NAMES + 2 * i, (uint8_t)name[i]);
    vm_write32(DRAWER, 0x01865C80u);
    for (int i = 0; i < 16; i++) wf(DRAWER + 0x30 + 4 * i, i % 5 == 0 ? 1.0f : 0.0f);
    wf(RECT, l); wf(RECT + 4, t); wf(RECT + 8, r); wf(RECT + 12, b);
    des_pt_rect(dlg, CHILD, DRAWER, RECT, 1);
}
static uint32_t gate(uint32_t dlg, uint32_t id)   /* func_00F55A18 as patched: no key is down */
{
    ppu_context c; memset(&c, 0, sizeof c); c.gpr[1] = 0xF0000; c.gpr[3] = dlg; c.gpr[4] = id;
    des_pt_apply_gate(&c);
    return des_pt_input(dlg, id, 0);
}
static void sys_draw(void)
{
    draw(SYS, "cursor0_0", 359, 271, 922, 311); draw(SYS, "cursor1_0", 359, 340, 922, 380);
    draw(SYS, "cursor2_0", 359, 407, 922, 447);
}
static void step_sys(int n) { while (n--) { gate(SYS, 0x78); gate(SYS, 0x79); sys_draw(); des_pt_step(0x40); } }
static uint32_t tabp(void) { return vm_read32(MGR + 0x14 + 0xC9 * 4); }
static int down(uint32_t dlg, uint32_t id) { return (int)des_pt_input(dlg, id, 1); }   /* the key is down */
static int tab_moves, tab_sounds, opened;
static void step_shop(int n, int listens)
{
    while (n--) {
        gate(LIST, 0x78);
        const uint32_t left = gate(LIST, 0x7B), right = gate(LIST, 0x7A), press = gate(LIST, 0x82) | gate(LIST, 0x83);
        CHECK(!press && !(left && right));
        if (down(LIST, 0x88)) opened++;          /* confirm is down in every step: how many of them the list sees */
        CHECK(!des_pt_sound(0x64) && down(LIST, 0x89) && down(BAR, 0x88));   /* only this list's confirm and sound 0 */
        if (listens && (left || right)) {   /* the game's step: skips empty tabs, no wrap */
            int t = (int)tabp();
            const int by = listens == 2 ? 3 : 1;   /* 2: a list that moves by three, past the clicked tab */
            for (int k = t + (right ? by : -by); k >= 0 && k < 7; k += right ? 1 : -1) if (!vm_read32(DIM + 4 * k)) { t = k; break; }
            vm_write32(MGR + 0x14 + 0xC9 * 4, (uint32_t)t); tab_moves++;
            if (!des_pt_sound(0)) tab_sounds++;   /* func_0072D970 as patched */
        }
        char nm[24];
        for (int k = 0; k < 7; k++) { snprintf(nm, sizeof nm, "tab_cursor0_%d", k); draw(BAR, nm, 2 + 101 * k, 2, 96 + 101 * k, 79); }
        for (int k = 0; k < 4; k++) {
            snprintf(nm, sizeof nm, "cursor%d_0", k); draw(LIST, nm, 15, 104 + 97 * k, 77, 198 + 97 * k);
            snprintf(nm, sizeof nm, "list_cursor%d_0", k); draw(LIST, nm, 90, 104 + 97 * k, 727, 198 + 97 * k);
        }
        des_pt_step(0x40);
    }
}
static int row(void) { return (int)vm_read32(LIST + 0x100); }

int main(void)
{
    vm_write32(ADDR_MGR, MGR);
    /* the title: PRESS START wants START wherever the arrow is; NEW GAME / LOAD GAME are items */
    vm_write32(TTL, VT_TITLE); vm_write32(TTL + 0xA0, 0x80000000u); vm_write8(TTL + 0xFE, 1);
    vm_write32(SIDE, VT_EZ); vm_write32(MGR + 0x14 + 0x14 * 4, 2);
    #define STEP_T(n) for (int i_ = 0; i_ < (n); i_++) { gate(TTL, 0x8C); gate(TTL, 0x78); \
        draw(SIDE, "cursor0_0", 518, 535, 762, 567); draw(SIDE, "cursor1_0", 518, 575, 762, 607); des_pt_step(8); }
    STEP_T(12); CHECK(hit == 3);
#ifdef POINT_OFF
    vm_write32(MGR + 0x14 + 0x14 * 4, 4); STEP_T(2); CHECK(hit == -1);
    return 0;
#endif
    vm_write32(MGR + 0x14 + 0x14 * 4, 4); point(10, 10); STEP_T(2); CHECK(hit == 0);
    point(600, 590); STEP_T(2); CHECK(vm_read32(TTL + 0xF8) == 1 && hit == 1);
    vm_write32(TTL + 0xA0, 0); STEP_T(2); CHECK(hit == -1);

    /* the System menu: every row from every row, again and again */
    vm_write32(SYS, VT_SYS); vm_write32(SYS + 0xA0, 0x80000000u);
    const float ry[3] = { 290, 360, 430 };
    step_sys(12);
    static const int walk[] = { 1, 2, 0, 2, 1, 0, 1, 0, 2, 0 };
    for (int w : walk) {
        const int s0 = sounds;
        point(600, ry[w]); step_sys(3);
        CHECK((int)vm_read32(SYS + 0xFC) == w && hit == 1 && sounds == s0 + 1);
    }
    /* keys move the selection off a resting arrow and it stays there; a click takes the arrow's row */
    auth = 0; vm_write32(SYS + 0xFC, 2); step_sys(5); CHECK(vm_read32(SYS + 0xFC) == 2 && hit == 2);
    seq++; auth = 1; step_sys(3); CHECK(vm_read32(SYS + 0xFC) == 0 && hit == 1);
    /* a move used while over the selected row is used up: the selection moving away later is left alone */
    point(610, ry[0]); step_sys(3); vm_write32(SYS + 0xFC, 1); step_sys(5); CHECK(vm_read32(SYS + 0xFC) == 1);
    vm_write32(SYS + 0xFC, 0);
    /* no save to load: Load Profile is no item, Quit Game still is */
    vm_write8(SYS + 0xF7, 1); point(600, ry[1]); step_sys(3); CHECK(vm_read32(SYS + 0xFC) == 0 && hit == 0);
    point(600, ry[2]); step_sys(3); CHECK(vm_read32(SYS + 0xFC) == 2 && hit == 1);
    point(600, ry[0]); step_sys(3); CHECK(vm_read32(SYS + 0xFC) == 0 && hit == 1);
    vm_write8(SYS + 0xF7, 0); vm_write8(SYS + 0xF5, 1);
    point(600, ry[2]); step_sys(3); CHECK(vm_read32(SYS + 0xFC) == 0 && hit == 0);

    /* a vendor list with category tabs */
    vm_write32(LIST, VT_LIST); vm_write32(LIST + 0xA0, 0x80000000u); vm_write32(VT_LIST + 0x88, VT_LIST + 0x100);
    vm_write32(VT_LIST + 0x100, VF_LISTBOX);
    vm_write32(VT_LIST + 0x84, VT_LIST + 0x108); vm_write32(VT_LIST + 0x8C, VT_LIST + 0x110);
    vm_write32(LIST + 0xF4, 4); vm_write32(LIST + 0x104, 9); vm_write32(LIST + 0x144, 0xC9); vm_write8(LIST + 0x149, 1);
    vm_write32(BAR, VT_BAR); vm_write32(BAR + 0xF8, 7); vm_write32(BAR + 0x104, DIM); vm_write32(BAR + 0x108, 0xC9);
    vm_write32(DIM + 4 * 2, 1); vm_write32(DIM + 4 * 3, 1);
    point(400, 150); step_shop(12, 1); CHECK(row() == 0 && hit == 1);
    /* the arrow between rows 0 and 1 (198 / 201): shaking there does not flip the highlight, going on does */
    for (int k = 0; k < 40; k++) { point(400, k & 1 ? 196.0f : 203.0f); step_shop(2, 1); CHECK(row() == 0 && hit == 1); }
    CHECK(moved == 0);
    point(400, 210); step_shop(2, 1); CHECK(row() == 1 && moved == 2);
    for (int k = 0; k < 40; k++) { point(400, k & 1 ? 196.0f : 203.0f); step_shop(2, 1); CHECK(row() == 1 && hit == 1); }
    CHECK(moved == 2);
    point(400, 190); step_shop(2, 1); CHECK(row() == 0);
    /* row 2 straight away, and the gap between two rows that are not selected is the nearer one */
    point(400, 394); step_shop(2, 1); CHECK(row() == 3);
    vm_write32(LIST + 0x100, 0); point(400, 393.0f); step_shop(2, 1); CHECK(row() == 2 || row() == 3);
    /* tabs: hovering only offers them, a click goes there past the empty ones, one step at a time */
    #define TAB(k) point(50 + 101 * (k), 40)
    TAB(4); step_shop(10, 1); CHECK(hit == 4 && tabp() == 0 && tab_moves == 0);
    tabs++; step_shop(12, 1); CHECK(tabp() == 4 && tab_moves == 2);
    TAB(6); step_shop(2, 1); tabs++; step_shop(12, 1); CHECK(tabp() == 6);
    TAB(0); step_shop(2, 1); tabs++; step_shop(20, 1); CHECK(tabp() == 0);
    TAB(2); step_shop(3, 1); CHECK(hit == 0); tabs++; step_shop(12, 1); CHECK(tabp() == 0);   /* empty */
    TAB(0); step_shop(2, 1); tabs++; tab_moves = 0; step_shop(12, 1); CHECK(tabp() == 0 && tab_moves == 0);
    /* a list that does not listen: given up, and nothing is left to fire later */
    TAB(5); step_shop(2, 1); tabs++; step_shop(30, 0); tab_moves = 0; step_shop(20, 1); CHECK(tabp() == 0 && tab_moves == 0);
    /* a list that goes past the clicked tab: no going back and forth */
    vm_write32(DIM + 4 * 2, 0); vm_write32(DIM + 4 * 3, 0);
    TAB(4); step_shop(2, 1); tabs++; tab_moves = 0; step_shop(60, 2); CHECK(tab_moves == 2 && tabp() == 6);
    /* a popup over the list before the tab is reached: the click is over, nothing moves when the list has the input again */
    TAB(0); step_shop(2, 1); tabs++; tab_moves = 0; step_shop(3, 1); CHECK(tab_moves == 2 && tabp() == 4);
    vm_write32(LIST + 0xA0, 0); step_shop(20, 0); vm_write32(LIST + 0xA0, 0x80000000u);
    step_shop(20, 1); CHECK(tab_moves == 2 && tabp() == 4);
    /* and the next click counts again */
    tabs++; step_shop(20, 1); CHECK(tabp() == 0);
    /* fix 362: a click on a far tab and straight on to row 2. On the way no row is an item, none is selected and confirm
     * is not down; when the tab is there the arrow selects its row and confirm works again. One sound for the click. */
    CHECK(tabp() == 0); vm_write32(LIST + 0x100, 0);
    TAB(6); step_shop(2, 1); CHECK(hit == 4);
    tabs++; tab_moves = tab_sounds = opened = 0;
    { const int m0 = moved; int n = 0;
      for (; tabp() != 6; n++) {
          step_shop(1, 1); if (!n) point(400, 340);
          CHECK(hit == (n ? 0 : 4) && !opened && row() == 0 && moved == m0 && n < 20);
      }
      CHECK(n == 11 && tab_moves == 6 && tab_sounds == 1);
      step_shop(2, 1); CHECK(hit == 0 && !opened && row() == 0);   /* the list settles */
      step_shop(1, 1); CHECK(hit == 2 && opened == 1 && row() == 2);
      step_shop(1, 1); CHECK(hit == 1 && opened == 2); }
    /* a second tab clicked on the way: straight there, and that click has its own sound */
    TAB(0); step_shop(2, 1); tabs++; tab_moves = tab_sounds = 0; step_shop(5, 1); CHECK(tabp() == 3);
    TAB(5); step_shop(1, 1); CHECK(hit == 4); tabs++; step_shop(12, 1);
    CHECK(tabp() == 5 && tab_sounds == 2 && hit == 4);
    /* the d-pad's own switches and moves are heard, before and after */
    CHECK(!des_pt_sound(0)); step_shop(1, 1); CHECK(!des_pt_sound(0));
    /* a click on the tab that is shown holds nothing back; nor does a list that does not switch, once given up */
    TAB(5); step_shop(4, 1); tabs++; opened = 0; step_shop(3, 1); CHECK(opened == 3);
    TAB(1); step_shop(2, 1); tabs++; step_shop(20, 0); opened = 0; step_shop(3, 0); CHECK(opened == 3 && tabp() == 5);
    /* a popup over the list on the way: when the list is back its rows and confirm work at once */
    tabs++; step_shop(2, 1); vm_write32(LIST + 0xA0, 0); step_shop(20, 0); vm_write32(LIST + 0xA0, 0x80000000u);
    point(400, 340); opened = 0; step_shop(2, 1); CHECK(opened == 2 && hit == 1);
    /* another dialog's tabs, or dimmed ones, are not this list's */
    TAB(0); step_shop(2, 1);
    vm_write32(BAR + 0x108, 0x6C); step_shop(3, 1); CHECK(hit == 0);
    vm_write32(BAR + 0x108, 0xC9); vm_write8(BAR + 0x100, 1); step_shop(3, 1); CHECK(hit == 0);
    return 0;
}
'''


def compiler():
    c = os.environ.get('CXX')
    if c:
        return [c]
    for n in ('clang++', 'g++', 'clang'):
        if shutil.which(n):
            return [n]
    for g in ('deps/llvm*/bin/clang++*', 'deps/llvm*/*/bin/clang++*'):
        for p in glob.glob(os.path.join(ROOT, g)):
            return [p]
    return None


def block(patch):
    """The block's lines (without the '+') and the release's addresses in it."""
    lines = open(os.path.join(ROOT, 'patches', patch), encoding='utf-8', errors='surrogateescape').read().split('\n')
    a = next(i for i, l in enumerate(lines) if l.startswith('+/* ---- Menu pointing, stage 0'))
    b = next(i for i in range(a, len(lines)) if not lines[i].startswith('+'))
    t = '\n'.join(l[1:] for l in lines[a:b]) + '\n'

    def one(rx):
        m = re.search(rx, t)
        assert m, (patch, rx)
        return m.group(1)
    d = {'F_SOUND': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* menu sound'),
         'F_NAME': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* EzMenuDialog'),
         'F_SNAP': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* scene, dialog name'),
         'F_UPOK': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* DsMenuDlgSoulStatusUp'),
         'F_TITLE': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* DsMenuDlgTitle'),
         'F_TABSTEP': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* DsMenuDlgStartTab'),
         'F_SYSUP': one(r'void (func_\w+)\(ppu_context\* ctx\);   /\* DsMenuDlgSystem'),
         'ADDR_MGR': one(r'const uint32_t mm = vm_read32\((0x\w+)\);'),
         'VT_TITLE': one(r'if \(vt == (0x\w+)u && mm'),
         'VT_EZ': one(r'des_pt_find_vt\((0x\w+)u'),
         'VT_SYS': one(r'\(vt == (0x\w+)u\) \{\n\s*/\* System menu'),
         'VF_LISTBOX': one(r'if \(vf34 == (0x\w+)u \|\|')}
    return t, d


def main():
    cxx = compiler()
    if not cxx:
        print('SKIPPED: no C++ compiler found')
        return 0
    tmp = tempfile.mkdtemp(prefix='menu_pointing_')
    try:
        for patch in PATCHES:
            t, d = block(patch)
            for off in (0, 1):
                src, exe = os.path.join(tmp, 't.cpp'), os.path.join(tmp, 't%d.exe' % off)
                with open(src, 'w', encoding='utf-8', errors='surrogateescape', newline='\n') as f:
                    f.write(''.join('#define %s %s\n' % kv for kv in d.items()) + PRE + t + POST)
                r = subprocess.run(cxx + ['-x', 'c++', '-std=c++17', '-w', '-D_CRT_SECURE_NO_WARNINGS', src, '-o', exe] +
                                   (['-DPOINT_OFF'] if off else []) + ([] if os.name == 'nt' else ['-lpthread', '-lstdc++']),
                                   capture_output=True, text=True, errors='replace')
                if r.returncode:
                    print(patch, 'does not compile:\n' + r.stderr[-4000:])
                    return 1
                env = dict(os.environ, DES_POINT='0' if off else '1', DES_POINT_LOG='0')
                r = subprocess.run([exe], capture_output=True, text=True, env=env)
                if r.returncode:
                    print(patch, 'DES_POINT=%d:' % (1 - off), r.stdout.strip() or 'exit %d' % r.returncode)
                    return 1
            print('ok', patch)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
