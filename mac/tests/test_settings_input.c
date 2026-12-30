/* The Settings menu's input logic without the game (libs/input/settings_input.h and the pure part cellPad.c uses). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "modmenu_input.h"
#include "rsx_options.h"
#include "settings_input.h"

static int g_closed;
static void closed(void) { g_closed++; }

/* the renderer mailbox: a value arrives once, whole; the window's closing hook runs once */
static void mailbox(void)
{
    rsx_opts o, t;
    uint32_t gen = 0;
    rsx_picture p = { 1920, 1080, 0.0f, 0.0f, 1.0f, 1.0f }, q;
    memset(&o, 0, sizeof o); memset(&t, 0, sizeof t);
    o.set = RSX_OPT_SHARPEN | RSX_OPT_ASPECT; o.sharpen = 0.5f; o.aspect = 2;
    assert(!rsx_opts_take(&t, &gen) && t.set == 0);
    rsx_opts_publish(&o);
    assert(rsx_opts_take(&t, &gen) && t.set == o.set && t.sharpen == 0.5f && t.aspect == 2 && rsx_opts_taken_gen() == gen);
    assert(!rsx_opts_take(&t, &gen));
    /* resolution and HDR travel with the rest; "new" is what differs from the last wish, not from what is in use */
    int asked = 12;
    o.set |= RSX_OPT_RES | RSX_OPT_HDR; o.res = 24; o.hdr = RSX_HDR_FORCE;
    rsx_opts_publish(&o);
    assert(rsx_opts_take(&t, &gen) && t.res == 24 && t.hdr == RSX_HDR_FORCE && (t.set & RSX_OPT_RES) && t.sharpen == 0.5f);
    assert(rsx_opts_new_wish(&asked, t.res) && asked == 24 && !rsx_opts_new_wish(&asked, 24) && rsx_opts_new_wish(&asked, 12));
    assert(!rsx_opts_res_now() && !rsx_opts_hdr_now());
    rsx_opts_now_set(24, 200); assert(rsx_opts_res_now() == 24 && rsx_opts_hdr_now() == 200);
    /* a look at the display: one more take with the same values, answered once */
    assert(!rsx_opts_display_asked());
    rsx_opts_ask_display(); rsx_opts_ask_display();
    assert(rsx_opts_take(&t, &gen) && t.res == 24 && rsx_opts_display_asked() && !rsx_opts_display_asked() && !rsx_opts_take(&t, &gen));
    rsx_opts_caps_set(RSX_CAP_READY | RSX_CAP_ANISO); assert(!rsx_opts_aniso_live());
    rsx_opts_caps_set(rsx_opts_caps() | RSX_CAP_ANISO_LIVE); assert(rsx_opts_aniso_live());
    rsx_opts_failed(RSX_OPT_AA); rsx_opts_failed(RSX_OPT_LUT);
    assert(rsx_opts_failed_take() == (RSX_OPT_AA | RSX_OPT_LUT) && rsx_opts_failed_take() == 0);
    assert(!rsx_picture_get(&q)); rsx_picture_set(&p); assert(rsx_picture_get(&q) && q.w == 1920 && q.v1 == 1.0f);
    g_ps3_host_closing_hook = closed; ps3_host_closing(); ps3_host_closing(); assert(g_closed == 1);
}

/* ---- the pad: settings_in_step of modmenu_input.h ---- */
static settings_in S;
static settings_in_pad P;
static settings_in_out O;
static void reset(void)
{
    memset(&S, 0, sizeof S); memset(&P, 0, sizeof P);
    P.pad_opener = P.may_open = P.fresh = 1; P.lx = P.ly = P.rx = P.ry = 128; P.now_ms = 5000;
}
/* one fresh report, dt ms later; the buttons the game gets */
static unsigned rep(unsigned b, unsigned dt) { P.now_ms += dt; P.buttons = b; settings_in_step(&S, &P, &O); return O.buttons; }
static unsigned hold(unsigned b, unsigned ms) { unsigned g = 0; for (; ms >= 16; ms -= 16) g |= rep(b, 16); return g; }
/* the packet of length 0 that ends the game's reading */
static unsigned drain(void)
{ P.fresh = 0; settings_in_step(&S, &P, &O); P.fresh = 1; assert(!O.events); return O.buttons; }
static void key(int down) { P.opener = down; rep(P.buttons, 16); }
#define SEL MM_BTN_SELECT

static void opener(void)
{
    /* nothing pressed, other buttons and sticks: the game gets what there is */
    reset();
    P.lx = 255; P.ry = 0;
    assert(rep(MM_BTN_CROSS | MM_BTN_L3, 16) == (MM_BTN_CROSS | MM_BTN_L3) && !O.rest_l && !O.rest_r && !O.events);

    /* a short SELECT: hidden while it is held, then replayed for exactly 3 fresh reports, whatever is read in between */
    reset();
    assert(hold(SEL, 200) == 0 && !S.open);
    P.buttons = SEL; assert(drain() == 0);
    int shown = 0;
    for (int i = 0; i < 12; i++) {
        const unsigned g = rep(0, 16);
        assert(g == (i < SI_REPLAY_REPORTS ? SEL : 0u));
        shown += g == SEL;
        for (int k = 0; k < 5; k++) assert(drain() == g);      /* length 0: the same picture, nothing used up */
    }
    assert(shown == SI_REPLAY_REPORTS && !S.open && S.serial == 0);
    /* packets without a length alone never open, replay or count */
    reset();
    rep(SEL, 16); P.now_ms += 5000;
    for (int i = 0; i < 50; i++) assert(drain() == 0 && !S.open);
    assert(rep(SEL, 16) == 0 && !S.open);                      /* 5 s, but only 2 reports: a stall, not a hold */
    assert(rep(0, 16) == SEL && !S.open);
    /* two short presses in a row are two presses */
    reset();
    int edges = 0; unsigned was = 0;
    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < 5; i++) { const unsigned g = rep(SEL, 16); edges += g && !was; was = g; }
        for (int i = 0; i < 6; i++) { const unsigned g = rep(0, 16); edges += g && !was; was = g; }
    }
    assert(edges == 2);

    /* held: opens at 500 ms, the game never sees it, held on it does nothing more */
    reset();
    assert(hold(SEL, 480) == 0 && !S.open);
    assert(hold(SEL, 80) == 0 && S.open && S.serial == 1);
    assert(hold(SEL, 3000) == 0 && S.open && !O.events);
    assert(rep(0, 16) == 0 && S.open);
    /* pressed again: closes at once, and nothing of that press reaches the game */
    assert(rep(SEL, 16) == 0 && !S.open);
    assert(hold(SEL, 3000) == 0 && !S.open);
    assert(hold(0, 200) == 0 && !S.open && S.serial == 1);

    /* a second button ends the wait: both go to the game, also when it is let go again */
    reset();
    assert(hold(SEL, 100) == 0);
    assert(rep(SEL | MM_BTN_R1, 16) == (SEL | MM_BTN_R1));
    assert(hold(SEL, 2000) == SEL && !S.open);
    assert(hold(0, 200) == 0);
    /* one held from before as well */
    reset();
    rep(MM_BTN_L1, 16);
    assert(hold(MM_BTN_L1 | SEL, 2000) == (MM_BTN_L1 | SEL) && !S.open);

    /* a game menu: short is enough, on the release */
    reset(); P.one_press = 1;
    assert(hold(SEL, 100) == 0 && !S.open);
    assert(rep(0, 16) == 0 && S.open && !O.events);
    /* not allowed there (intro, mod menu): SELECT is the game's, and does not open when that ends under it */
    reset(); P.may_open = 0;
    assert(rep(SEL, 16) == SEL);
    P.may_open = 1; assert(hold(SEL, 2000) == SEL && !S.open);
    /* DES_SETTINGS_PAD=0 */
    reset(); P.pad_opener = 0;
    assert(hold(SEL, 2000) == SEL && !S.open);

    /* F2: at once, on the press; again: closed; held it does not flicker */
    reset();
    key(1); assert(S.open); hold(0, 2000); assert(S.open);
    key(0); assert(S.open); key(1); assert(!S.open); hold(0, 2000); assert(!S.open);
    key(0); P.may_open = 0; key(1); assert(!S.open); P.may_open = 1; hold(0, 100); assert(!S.open);
}

/* SELECT + L3 still opens the mod menu, whose step gets this one's output */
static unsigned both(modmenu_in* mm, unsigned b, unsigned dt)
{
    P.may_open = !mm->open;
    return modmenu_in_step(mm, rep(b, dt), 0, P.now_ms, NULL);
}
static void chord(void)
{
    for (int first = 0; first < 3; first++) {
        modmenu_in mm; modmenu_in_init(&mm); reset();
        unsigned g = 0;
        if (first == 1) for (int i = 0; i < 6; i++) g |= both(&mm, SEL, 16);
        if (first == 2) for (int i = 0; i < 6; i++) both(&mm, MM_BTN_L3, 16);
        for (int i = 0; i < 20; i++) g |= both(&mm, SEL | MM_BTN_L3, 16);
        assert(mm.open && !S.open && !g);
        /* SELECT held on alone, and F2, do not open this one over it */
        for (int i = 0; i < 60; i++) both(&mm, SEL, 16);
        P.opener = 1; both(&mm, 0, 16); P.opener = 0; both(&mm, 0, 16);
        assert(mm.open && !S.open);
        assert(both(&mm, MM_BTN_CIRCLE, 16) == 0 && !mm.open);
    }
    /* the other way round: the chord cannot open the mod menu while this one is open */
    modmenu_in mm; modmenu_in_init(&mm); reset();
    P.opener = 1; both(&mm, 0, 16); P.opener = 0; both(&mm, 0, 16); assert(S.open);
    for (int i = 0; i < 40; i++) { assert(both(&mm, MM_BTN_L3, 16) == 0); assert(!mm.open && S.open); }
}

static void menu(void)
{
    /* what is held at the opening is dead for the menu, what is held at the closing for the game */
    reset();
    P.lx = 255; rep(MM_BTN_CROSS, 16);
    key(1); assert(S.open && O.buttons == 0 && O.rest_l && O.rest_r);
    P.opener = 0; hold(MM_BTN_CROSS, 1000); assert(!O.events);
    P.lx = 128; rep(0, 16);
    rep(MM_BTN_CROSS, 16); assert(O.events == SI_EV(PS3_SET_OK) && O.buttons == 0);
    P.lx = 20; P.ry = 250; rep(MM_BTN_CROSS, 16); assert(O.events == SI_EV(PS3_SET_LEFT));
    settings_in_flip(&S, 0);                                   /* the menu closes itself */
    assert(drain() == 0 && O.rest_l && O.rest_r);              /* also for a packet without a length */
    for (int i = 0; i < 50; i++) assert(rep(MM_BTN_CROSS, 16) == 0 && O.rest_l && O.rest_r);
    P.lx = 140; assert(rep(MM_BTN_CROSS, 16) == 0 && !O.rest_l && O.rest_r);
    P.lx = 20; P.ry = 128; assert(rep(0, 16) == 0 && !O.rest_l && !O.rest_r);
    assert(rep(MM_BTN_CROSS, 16) == MM_BTN_CROSS);

    /* each button once, both shoulder pairs change the tab, START and Square nothing */
    static const struct { unsigned b; int e; } m[] = { { MM_BTN_CROSS, PS3_SET_OK }, { MM_BTN_CIRCLE, PS3_SET_BACK },
        { MM_BTN_TRIANGLE, PS3_SET_RESET }, { MM_BTN_L1, PS3_SET_TAB_PREV }, { 0x100, PS3_SET_TAB_PREV },
        { MM_BTN_R1, PS3_SET_TAB_NEXT }, { 0x200, PS3_SET_TAB_NEXT }, { MM_BTN_UP, PS3_SET_UP }, { MM_BTN_DOWN, PS3_SET_DOWN },
        { MM_BTN_LEFT, PS3_SET_LEFT }, { MM_BTN_RIGHT, PS3_SET_RIGHT }, { 0x8, 0 }, { MM_BTN_SQUARE, 0 }, { 0x4, 0 } };
    reset(); key(1); P.opener = 0;
    for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++) {
        rep(m[i].b, 16); assert(O.events == (m[i].e ? SI_EV(m[i].e) : 0u) && S.open);
        rep(m[i].b, 16); assert(!O.events);
        assert(rep(0, 16) == 0 && !O.events);
    }
    /* Circle closes nothing here: the menu decides */
    /* the menu's own keys: Enter = OK, Esc = back; the game never sees them, nor the button Esc hides after the closing */
    P.menu_keys = MM_BTN_CROSS; rep(0, 16); assert(O.events == SI_EV(PS3_SET_OK)); P.menu_keys = 0; rep(0, 16);
    P.menu_keys = MM_BTN_CIRCLE; rep(0x8 /* START: the same key's binding */, 16); assert(O.events == SI_EV(PS3_SET_BACK));
    settings_in_flip(&S, 0);
    assert(hold(0x8, 500) == 0); P.menu_keys = 0; rep(0, 16); assert(rep(0x8, 16) == 0x8);
    /* the same keys held across an opening are no press, by F2 or from outside; the next press is one. Closed, the game's
     * buttons do not know them */
    static const struct { unsigned b; int e; } mk[] = { { MM_BTN_CROSS, PS3_SET_OK }, { MM_BTN_CIRCLE, PS3_SET_BACK }, { MM_BTN_L1, PS3_SET_TAB_PREV }, { MM_BTN_R1, PS3_SET_TAB_NEXT } };
    for (int how = 0; how < 2; how++) for (unsigned i = 0; i < 4; i++) {
        reset(); P.menu_keys = mk[i].b;
        for (int k = 0; k < 20; k++) assert(rep(0x8, 16) == 0x8 && !O.events);
        if (how) { settings_in_flip(&S, 1); rep(0x8, 16); } else { P.opener = 1; rep(0x8, 16); P.opener = 0; }
        assert(S.open);
        for (int k = 0; k < 60; k++) { rep(0x8, 16); assert(!O.events); }
        P.menu_keys = 0; rep(0, 16); P.menu_keys = mk[i].b; rep(0x8, 16); assert(O.events == SI_EV(mk[i].e));
    }

    /* the stick is a D-pad: half way, the longer axis, repeats like it, no flicker on the diagonal */
    reset(); key(1); P.opener = 0; rep(0, 16);
    P.ly = 128 + 50; hold(0, 1000); assert(!O.events);
    P.ly = 255; rep(0, 16); assert(O.events == SI_EV(PS3_SET_DOWN));
    int n = 0;
    for (int i = 0; i < 100; i++) { rep(0, 10); assert(!(O.events & ~SI_EV(PS3_SET_DOWN))); n += O.events != 0; }
    assert(n >= 7 && n <= 10);                                 /* (1000 - 380) / 70 */
    P.lx = 255; rep(0, 1); P.lx = 250; P.ly = 240; rep(0, 1); assert(S.stick == MM_BTN_DOWN);
    P.ly = 128; rep(0, 16); assert(O.events == SI_EV(PS3_SET_RIGHT));
    P.lx = 128; rep(0, 16); assert(!O.events && !S.stick);
    /* only the press itself is no repeat (a switch of two values turns over once) */
    n = 0;
    for (int i = 0; i < 60; i++) { rep(MM_BTN_RIGHT, 16); if (O.events) { assert(O.repeats == (n ? O.events : 0u)); n++; } }
    assert(n > 5); rep(0, 16); rep(MM_BTN_RIGHT, 16); assert(O.events == SI_EV(PS3_SET_RIGHT) && !O.repeats); rep(0, 16);
    /* D-pad and stick together are one press */
    P.ly = 0; rep(MM_BTN_UP, 16); assert(O.events == SI_EV(PS3_SET_UP)); P.ly = 128; rep(0, 16);
    rep(MM_BTN_UP, 16); rep(MM_BTN_UP, 5000); assert(O.events == SI_EV(PS3_SET_UP)); rep(MM_BTN_UP, 1); assert(!O.events);

    /* the clock wraps */
    reset(); P.now_ms = 0xFFFFFF80u; hold(SEL, 600); assert(S.open);
}

int main(void)
{
    mailbox();
    opener();
    chord();
    menu();
    /* the look's Device values are these numbers (project/ds_settings_ui.h) */
    assert(PS3_SET_DEV_KBM == 0 && PS3_SET_DEV_PAD_PS == 1 && PS3_SET_DEV_PAD_XBOX == 2 && PS3_SET_DEV_TOUCH == 3);
    printf("settings input ok\n");
    return 0;
}
