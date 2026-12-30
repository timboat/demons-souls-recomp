/* Resolution and HDR Output of the Settings menu while the game runs (NOTES 512): project/ds_settings.cpp itself, with a renderer,
 * a pad, a screen and a clock made of a few numbers. The mailbox is the real one (libs/video/rsx_options.c), so is the file. */
#undef NDEBUG
#include <assert.h>
#include <deque>
#define DSSET_TEST_PLATFORM PL_WIN      /* from the first line on: ds_settings_boot asks for the platform too */
#include "../../project/ds_settings.cpp"

/* ---- the game around it ---------------------------------------------------------------------------------------- */
static U64 T = 1000000;                      /* us */
static bool m_open, m_title;
static uint32_t m_serial;
static std::deque<ps3_set_event> m_events;
DsModSettings g_dsmod;
extern "C" {
const char* ppu_vfs_root = ".";
volatile int g_ps3_present_black, g_ps3_modmenu_open;
unsigned long long ps3_qpc_us(void) { return T; }
void ps3_host_quit(const char*) {}
int  ps3_host_quitting(void) { return 0; }
int  coop_mode(void) { return 0; }
int  br_on(void) { return 0; }
int  des_screen_picture(int*, int*) { return 0; }
int  dsmod_on(void) { return 0; }
void ps3_clock_scale_set(int) {}
void ps3_vblank_hz_set(double) {}
void ps3_audio_mute_set(int) {}
void ds_rate_set(int, int) {}
void ds_play_set(int, int) {}
int  ds_play_get(int) { return -1; }
void ds_player_want(int) {}
int  ds_player_hp(void) { return -1; }
void ds_overlay_image(int, const void*, int, int, float, float, float) {}
int  ps3_settings_device(void) { return PS3_SET_DEV_PAD_PS; }
int  ps3_settings_input_next(ps3_set_event* e) { if (m_events.empty()) return 0; *e = m_events.front(); m_events.pop_front(); return 1; }
int  ps3_settings_open(uint32_t* s) { if (s) *s = m_serial; return m_open; }
void ps3_settings_request(int r) { const bool to = r == PS3_SET_REQ_OPEN || (r == PS3_SET_REQ_TOGGLE && !m_open); if (to && !m_open) m_serial++; m_open = to; m_events.clear(); }
void ps3_settings_allow(int) {}
void ps3_settings_block(unsigned b) { if (b) m_open = false; }
int  ps3_settings_opener(char*, int) { return 0; }
int  ps3_settings_key_text(int, char*, int) { return 0; }
unsigned ps3_settings_game_menus(void) { return 1; }
void  ps3_settings_mouse_speed_set(float) {}
float ps3_settings_mouse_speed_get(void) { return 1.0f; }
float ps3_settings_mouse_speed_file(void) { return 1.0f; }
void ps3_host_fullscreen_set(int) {}
int  ps3_host_fullscreen_get(void) { return 0; }
}
namespace setui {
bool draw(const View&, float, modui::Image& o) { o.w = o.h = 1; o.px.assign(4, 0); return true; }
bool draw_hint(int, const std::string&, bool, float, modui::Image&, Place*) { return false; }
Hit  hit_test(const View&, float, float) { return Hit(); }
void art_start(const std::string&, const std::string&) {}
int  art_state() { return 1; }
}

/* ---- a renderer that keeps the rules of rsx_options.h ----------------------------------------------------------- */
static struct Renderer {
    uint32_t gen = 0, caps = 0;
    int res = 12, hdr = 0, asked_res = 12, asked_hdr = 0;
    bool screen = false;                     /* the display is in HDR */
    bool fail_res = false, fail_hdr = false, dead = false, stopped = false;
    bool lost = false;                       /* the next resolution switch loses the device */
    int switches = 0, looks = 0;
    std::vector<int> wishes;
    Mark on_disk = MARK_NONE;                /* the row's mark in the file when the last wish came */
} R;
static File disk() { std::string t; return read_text(g.path, &t) ? parse_file(t) : File(); }
static const Line* disk_line(RowId id) { static File f; f = disk(); return find_line(f, var_of(id, pl())); }
static Mark disk_mark(RowId id) { const Line* l = disk_line(id); return l ? l->mark : MARK_NONE; }
static void look() { R.caps = R.screen ? R.caps | RSX_CAP_HDR_DISPLAY : R.caps & ~RSX_CAP_HDR_DISPLAY; rsx_opts_caps_set(R.caps); }
static void hdr_to(int v)
{
    if (v == R.hdr) return;
    if (R.fail_hdr) { rsx_opts_failed(RSX_OPT_HDR); return; }
    R.hdr = v; R.switches++;
}
static void present()
{
    rsx_opts o;
    if (R.dead || R.stopped || !rsx_opts_take(&o, &R.gen)) return;
    if ((o.set & RSX_OPT_RES) && rsx_opts_new_wish(&R.asked_res, o.res)) {
        R.wishes.push_back(o.res);
        R.on_disk = disk_mark(ROW_RESOLUTION);
        if (R.lost) { R.dead = true; return; }
        if (R.asked_res != R.res) { if (R.fail_res) rsx_opts_failed(RSX_OPT_RES); else { R.res = R.asked_res; R.switches++; } }
    }
    const int asked = rsx_opts_display_asked();
    if (asked) { R.looks++; look(); }
    if (o.set & RSX_OPT_HDR) {
        const bool wish = rsx_opts_new_wish(&R.asked_hdr, o.hdr);
        if (wish) R.on_disk = disk_mark(ROW_HDR);
        if (wish || asked) hdr_to(!R.asked_hdr ? 0 : R.asked_hdr == RSX_HDR_FORCE ? 200 : R.screen ? R.asked_hdr : 0);
    }
    rsx_opts_now_set(R.res, R.hdr);
}

/* ---- steps of 16 ms ---------------------------------------------------------------------------------------------- */
static void step()
{
    T += 16000;
    if (m_title) ds_settings_title_pulse();
    { Hold slow_disk(g_io); ds_settings_step(); present(); }      /* what this step saves is on the disk after its present */
    for (int i = 0; i < 5000 && g_saving.load(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}
static void run(int ms) { for (; ms > 0; ms -= 16) step(); }
static void press(int type, int repeat = 0) { m_events.push_back({ type, PS3_SET_DEV_PAD_PS, 0, 0, repeat }); }
static void open_menu() { ps3_settings_request(PS3_SET_REQ_OPEN); step(); assert(g.open); }
static void close_by_opener() { ps3_settings_request(PS3_SET_REQ_CLOSE); step(); assert(!g.open); }
static void select(RowId id)
{
    g.page = row_of(id, pl()).page;
    const std::vector<RowId> v = rows_now();
    for (size_t i = 0; i < v.size(); i++) if (v[i] == id) g.cursor[g.page] = (int)i;
}
static bool row_has_note(RowId id) { const setui::View v = make_view(); for (const auto& r : v.rows) if (r.label == row_of(id, pl()).label) return !r.note.empty(); assert(0); return false; }

static std::string g_dir;
static const char* env_first = "";           /* the launcher's own resolution */
/* A new run of the game with this file; hdr: what its renderer starts with. */
static void game(const char* file, uint32_t caps, bool screen, bool title = true)
{
    g = State(); g_booted = g_closed = g_saving = g_save_bad = g_title_seen = false; g_state = 0; g_title_us = 0;
    for (const char* k : { "DES_RES_SCALE", "DES_HDR" }) env_put(k, "");
    env_put("DES_RES_SCALE", env_first);
    m_open = false; m_events.clear(); m_title = title;
    const std::string p = g_dir + "test_settings_live.ini";
    remove(p.c_str());
    if (*file) { const bool ok = write_text(p, file); assert(ok); }
    ds_settings_boot(p.c_str());
    assert(g.on);
    g.host.pl = PL_WIN;
    R = Renderer(); R.caps = RSX_CAP_READY | RSX_CAP_POST | caps; R.screen = screen;
    R.gen = rsx_opts_taken_gen();
    { rsx_opts o = {}; rsx_opts_publish(&o); rsx_opts_take(&o, &R.gen); (void)rsx_opts_display_asked(); (void)rsx_opts_failed_take(); }      /* what the run before left */
    const char* e = env_get("DES_HDR");
    R.res = R.asked_res = res_twelfths(env_get("DES_RES_SCALE") ? env_get("DES_RES_SCALE") : "");
    R.asked_hdr = e ? atoi(e) : 0; R.hdr = screen ? R.asked_hdr : 0;
    look(); rsx_opts_now_set(R.res, R.hdr);
}
#define LIVE (RSX_CAP_RES_LIVE | RSX_CAP_HDR_LIVE)

static std::string text() { std::string t; (void)read_text(g.path, &t); return t; }

static void resolution()
{
    game("", LIVE, false);
    run(500); open_menu(); select(ROW_RESOLUTION);
    assert(!at_next_start(ROW_RESOLUTION) && !row_has_note(ROW_RESOLUTION) && !close_row(0) && grey(ROW_RESOLUTION).empty());
    /* held to the right, first repeat after 412 ms: 1x .. 4x on the label at once, one switch */
    press(PS3_SET_RIGHT); step(); assert(g.cur[ROW_RESOLUTION] == "1.25" && g.run[ROW_RESOLUTION].empty());
    run(400);
    for (int i = 0; i < 4; i++) { press(PS3_SET_RIGHT, 1); run(70); }
    assert(g.cur[ROW_RESOLUTION] == "4" && R.wishes.empty() && disk_mark(ROW_RESOLUTION) != MARK_STARTED);
    run(600);
    assert(R.wishes == std::vector<int>{ 48 } && R.res == 48 && R.on_disk == MARK_STARTED && g.run[ROW_RESOLUTION] == "4");      /* the mark was there first */
    const std::string died_here = text();
    run(4000); assert(disk_mark(ROW_RESOLUTION) == MARK_STARTED && R.wishes.size() == 1 && g.good[ROW_RESOLUTION].empty());
    run(2500); assert(disk_line(ROW_RESOLUTION) && disk_mark(ROW_RESOLUTION) == MARK_NONE && g.good[ROW_RESOLUTION] == "4");

    /* there and back: nothing goes out */
    press(PS3_SET_LEFT); step(); press(PS3_SET_RIGHT); step(); run(1000);
    assert(R.wishes.size() == 1 && g.cur[ROW_RESOLUTION] == "4" && disk_mark(ROW_RESOLUTION) == MARK_NONE);

    /* the renderer cannot: back to 4x at once, no trial; the same value can be tried again */
    R.fail_res = true; press(PS3_SET_LEFT); run(600);
    assert(R.res == 48 && g.cur[ROW_RESOLUTION] == "4" && g.run[ROW_RESOLUTION] == "4" && help_of(ROW_RESOLUTION) == DS_TXT_GPU_FAIL);
    run(1500); assert(disk_line(ROW_RESOLUTION)->value == "4" && disk_mark(ROW_RESOLUTION) == MARK_NONE && R.asked_res == 48);
    R.fail_res = false; press(PS3_SET_LEFT); run(600); assert(R.res == 36);
    /* before 3x has proved itself: 2x, then 3x and 2x again. The way back stays 4x */
    press(PS3_SET_LEFT); run(600); assert(R.res == 24 && disk_line(ROW_RESOLUTION)->prev == "4");
    press(PS3_SET_RIGHT); step(); press(PS3_SET_LEFT); run(1600);
    assert(R.res == 24 && R.asked_res == 24); run(6000);
    assert(g.good[ROW_RESOLUTION] == "2" && disk_mark(ROW_RESOLUTION) == MARK_NONE);
    /* it fails while the player has chosen again: that one still comes */
    R.fail_res = true; R.stopped = true; press(PS3_SET_RIGHT); run(600); press(PS3_SET_RIGHT); step();
    R.stopped = false; step(); R.fail_res = false; step();
    assert(g.cur[ROW_RESOLUTION] == "4" && g.run[ROW_RESOLUTION] == "2"); run(600); assert(R.res == 48);
    /* going back fails: the menu shows what is in use */
    R.fail_res = true; press(PS3_SET_LEFT); step(); press(PS3_SET_LEFT); run(600);
    assert(R.res == 48 && g.cur[ROW_RESOLUTION] == "4"); R.fail_res = false; run(6500);
    assert(g.good[ROW_RESOLUTION] == "4" && disk_mark(ROW_RESOLUTION) == MARK_NONE);

    /* a renderer that does not come to it (a film): one value waits for the one before it, 5 s at most */
    R.stopped = true; press(PS3_SET_LEFT); run(600); assert(g.run[ROW_RESOLUTION] == "3");
    press(PS3_SET_LEFT); run(2000); assert(g.run[ROW_RESOLUTION] == "3"); run(3500); assert(g.run[ROW_RESOLUTION] == "2");
    ds_settings_closed(); assert(disk_mark(ROW_RESOLUTION) == MARK_NEW);      /* never seen: the next start tries it */

    /* closing sends at once, and the trial goes on without the menu */
    game("", LIVE, false); run(500); open_menu(); select(ROW_RESOLUTION);
    press(PS3_SET_RIGHT); step(); press(PS3_SET_BACK); run(100); assert(!g.open && R.res == 15 && R.on_disk == MARK_STARTED);
    run(6500); assert(disk_mark(ROW_RESOLUTION) == MARK_NONE);
    ds_settings_closed(); assert(text().find("pid=0") != std::string::npos && disk_line(ROW_RESOLUTION)->value == "1.25");

    /* the game died in the change: 1x again, and it says why */
    game(died_here.c_str(), LIVE, false);
    assert(R.res == 12 && g.failed.size() == 1 && g.failed[0].tried == "4" && g.failed[0].back.empty());
    run(1500); assert(g.open && g.ask == ASK_FAILED && !disk_line(ROW_RESOLUTION)); run(600); press(PS3_SET_OK); run(50); assert(!g.open);

    /* the title of a start with a new value: it is good after 5 s, but not another one picked there meanwhile */
    game("DES_RES_SCALE=2;;new;\n", LIVE, false); assert(R.res == 24 && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    run(1000); open_menu(); select(ROW_RESOLUTION); press(PS3_SET_RIGHT); run(3600);
    assert(R.res == 36 && !g.title_done); run(700); assert(g.title_done && find_line(g.file, "DES_RES_SCALE")->mark == MARK_STARTED && disk_line(ROW_RESOLUTION)->prev == "2");
    run(2500); assert(disk_mark(ROW_RESOLUTION) == MARK_NONE);
    /* the start's own value: as ever */
    game("DES_RES_SCALE=2;;new;\n", LIVE, false); run(6500); assert(disk_line(ROW_RESOLUTION) && disk_mark(ROW_RESOLUTION) == MARK_NONE);
}

static void pick_2x() { run(500); open_menu(); select(ROW_RESOLUTION); for (int i = 0; i < 3; i++) press(PS3_SET_RIGHT); }
/* "In use" is not enough: the renderer has to go on, and a close says how far it got. */
static void life()
{
    /* it dies at the first pictures of the new size: never good, however long the game goes on. Closed: the old value */
    game("", LIVE, false); pick_2x(); run(600); assert(R.res == 24); R.dead = true;
    run(12000); assert(g.good[ROW_RESOLUTION].empty() && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    const std::string killed = text(); ds_settings_closed(); assert(!disk_line(ROW_RESOLUTION));
    game(killed.c_str(), LIVE, false); assert(R.res == 12 && g.failed.size() == 1);
    /* it stops for a while (loading): only later */
    game("", LIVE, false); pick_2x(); run(3000); R.stopped = true; run(6000); assert(g.good[ROW_RESOLUTION].empty());
    R.stopped = false; run(1500); assert(g.good[ROW_RESOLUTION] == "2" && disk_mark(ROW_RESOLUTION) == MARK_NONE);
    /* it dies in the switch: nothing is reported, and the close does not try it again */
    game("", LIVE, false); pick_2x(); R.lost = true; run(1000); assert(R.dead && R.res == 12 && rsx_opts_res_now() == 12 && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    ds_settings_closed(); assert(!disk_line(ROW_RESOLUTION));
    /* closed before it was sent: the next start tries it; soon after it was in use: good */
    game("", LIVE, false); pick_2x(); run(200); ds_settings_closed(); assert(R.res == 12 && disk_line(ROW_RESOLUTION)->value == "2" && disk_mark(ROW_RESOLUTION) == MARK_NEW);
    game("", LIVE, false); pick_2x(); run(1200); assert(disk_mark(ROW_RESOLUTION) == MARK_STARTED); ds_settings_closed(); assert(disk_line(ROW_RESOLUTION)->value == "2" && disk_mark(ROW_RESOLUTION) == MARK_NONE);

    /* a start with a new value. Closed before the first picture: tried again. It draws: good. It drew and died: the old value */
    const char* const tried = "DES_RES_SCALE=2;1.5;new;1.5\n";
    env_first = "1.5";
    game(tried, LIVE, false, false); assert(R.res == 24 && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    rsx_opts_caps_set(0); run(5000); ds_settings_closed(); assert(disk_mark(ROW_RESOLUTION) == MARK_NEW);
    game(tried, LIVE, false, false); run(3000); assert(!g.title_done); ds_settings_closed(); assert(disk_line(ROW_RESOLUTION)->value == "2" && disk_mark(ROW_RESOLUTION) == MARK_NONE);
    game(tried, LIVE, false); run(3000); R.dead = true; run(9000); assert(!g.title_done && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    ds_settings_closed(); assert(!disk_line(ROW_RESOLUTION));
    game(tried, LIVE, false); rsx_opts_caps_set(0); run(9000); assert(!g.title_done && disk_mark(ROW_RESOLUTION) == MARK_STARTED);      /* the title's steps go on behind a black window */
    env_first = "";

    /* there and back while it is on trial: the file never says "new" for long */
    game("", LIVE, false); pick_2x(); run(1000); assert(disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    press(PS3_SET_RIGHT); run(300); press(PS3_SET_LEFT); run(1700);
    assert(R.wishes.size() == 1 && disk_line(ROW_RESOLUTION)->value == "2" && disk_mark(ROW_RESOLUTION) == MARK_STARTED);
    run(3500); assert(disk_mark(ROW_RESOLUTION) == MARK_NONE);

    /* it fails after the menu was closed: said at the next opening, on that row */
    game("", LIVE, false); pick_2x(); R.fail_res = true; press(PS3_SET_BACK); run(9000);
    assert(!g.open && g.cur[ROW_RESOLUTION].empty() && !disk_line(ROW_RESOLUTION));
    open_menu(); assert(g.message == DS_TXT_GPU_FAIL && help_of(ROW_RESOLUTION) == DS_TXT_GPU_FAIL); run(5000); assert(help_of(ROW_RESOLUTION) == DS_TXT_GPU_FAIL);
    run(1500); assert(help_of(ROW_RESOLUTION) != DS_TXT_GPU_FAIL);

    /* a test sequence has the row */
    env_put("LD_RES_SEQ", "20:2"); env_put("DES_HDR_SEQ", "20:200"); game("", LIVE, true); env_put("LD_RES_SEQ", ""); env_put("DES_HDR_SEQ", "");
    pick_2x(); run(1000); assert(!g.opts.set && g.cur[ROW_RESOLUTION].empty() && grey(ROW_RESOLUTION) == DS_TXT_OUTSIDE && grey(ROW_HDR) == DS_TXT_OUTSIDE);
}

/* The renderer cannot change them now: the next start does, as before. */
static void no_caps()
{
    game("", 0, true); run(500); open_menu(); select(ROW_RESOLUTION);
    assert(at_next_start(ROW_RESOLUTION) && at_next_start(ROW_HDR) && row_has_note(ROW_RESOLUTION));
    press(PS3_SET_RIGHT); run(3000);
    assert(g.cur[ROW_RESOLUTION] == "1.25" && g.run[ROW_RESOLUTION].empty() && close_row(0) && !g.opts.set && !R.looks);
    assert(disk_mark(ROW_RESOLUTION) == MARK_NEW);
    game("DES_HDR=200;;new;\n", 0, true); run(1500); assert(g.ask == ASK_HDR); run(600);
    press(PS3_SET_BACK); step(); assert(g.ask == ASK_HDR_BACK && g.cur[ROW_HDR].empty() && g.run[ROW_HDR] == "200" && R.hdr == 200 && !g.opts.set);
    press(PS3_SET_OK); run(1200); assert(!g.open && !disk_line(ROW_HDR));
    /* the opener closes the question: no answer, the next start asks again, and nothing that happens later is HDR's fault */
    game("DES_HDR=200;;new;\n", 0, true); run(1500); assert(g.ask == ASK_HDR); close_by_opener(); run(1500);
    assert(!g.open && R.hdr == 200 && disk_line(ROW_HDR)->value == "200" && disk_mark(ROW_HDR) == MARK_NEW);
}

static void hdr()
{
    /* the screen is not in HDR: grey, and it says what to do. Windows' switch is seen within 2 s, on that page only */
    game("", LIVE, false); run(500); open_menu();
    run(3000); assert(R.looks == 1); select(ROW_HDR); run(700);
    assert(R.looks == 2 && grey(ROW_HDR) == DS_TXT_HDR_OFF); press(PS3_SET_RIGHT); run(600); assert(g.cur[ROW_HDR].empty() && !(g.opts.set & RSX_OPT_HDR));
    R.screen = true; run(2100); assert(grey(ROW_HDR).empty());

    /* on: asked as soon as it is there. No answer: off again */
    press(PS3_SET_RIGHT); run(420); assert(!R.hdr); run(100);
    assert(R.hdr == 200 && R.on_disk == MARK_STARTED && g.ask == ASK_HDR && g.open);
    press(PS3_SET_OK); step(); assert(g.ask == ASK_HDR);                      /* too early to be an answer */
    run(19000); assert(g.ask == ASK_HDR && R.hdr == 200); run(1200);
    assert(g.ask == ASK_NONE && !R.hdr && g.cur[ROW_HDR].empty() && g.open); run(1100); assert(!disk_line(ROW_HDR));
    /* kept */
    press(PS3_SET_RIGHT); run(1200); assert(g.ask == ASK_HDR);
    press(PS3_SET_LEFT); press(PS3_SET_OK); step(); assert(g.ask == ASK_NONE && g.open && g.good[ROW_HDR] == "200");
    run(1200); assert(disk_line(ROW_HDR)->value == "200" && disk_mark(ROW_HDR) == MARK_NONE && R.hdr == 200);
    /* brightness: at once, no question */
    press(PS3_SET_RIGHT); step(); assert(R.hdr == 300 && g.ask == ASK_NONE); run(1200); assert(disk_line(ROW_HDR)->value == "300" && disk_mark(ROW_HDR) == MARK_NONE && g.good[ROW_HDR] == "300");
    /* the screen leaves HDR and comes back while the menu is open */
    R.screen = false; run(2200); assert(!R.hdr && grey(ROW_HDR).empty() && help_of(ROW_HDR) == DS_TXT_HDR_WAITS && g.cur[ROW_HDR] == "300");
    R.screen = true; run(2200); assert(R.hdr == 300 && g.ask == ASK_NONE);
    /* off */
    press(PS3_SET_LEFT); press(PS3_SET_LEFT); run(1700); assert(!R.hdr && g.good[ROW_HDR].empty() && !disk_line(ROW_HDR));

    /* on and Back at once: the question comes, and its answer closes the menu */
    press(PS3_SET_RIGHT); press(PS3_SET_BACK); run(100); assert(g.open && g.ask == ASK_HDR && R.hdr == 200);
    run(600); press(PS3_SET_LEFT); press(PS3_SET_OK); run(50); assert(!g.open && R.hdr == 200 && g.good[ROW_HDR] == "200");
    open_menu(); select(ROW_HDR); press(PS3_SET_RESET); run(1700); assert(!R.hdr);
    /* on, Back, and off again before the question: the menu goes on as usual */
    press(PS3_SET_RIGHT); press(PS3_SET_BACK); step(); press(PS3_SET_LEFT); run(1700); assert(g.open && !R.hdr);
    press(PS3_SET_RIGHT); run(1200); press(PS3_SET_LEFT); press(PS3_SET_OK); run(50); assert(g.open && R.hdr == 200); press(PS3_SET_RESET); run(1700);
    /* the opener closes it whatever is on: nobody said "Keep" */
    press(PS3_SET_RIGHT); run(800); assert(g.ask == ASK_HDR && R.hdr == 200); close_by_opener(); run(50); assert(!R.hdr && g.cur[ROW_HDR].empty()); run(1200); assert(!disk_line(ROW_HDR));
    const int before = R.switches;
    open_menu(); select(ROW_HDR); press(PS3_SET_RIGHT); step(); close_by_opener(); run(1500); assert(R.switches == before && g.cur[ROW_HDR].empty() && !disk_line(ROW_HDR));

    /* the renderer cannot */
    open_menu(); select(ROW_HDR); R.fail_hdr = true; press(PS3_SET_RIGHT); run(600);
    assert(!R.hdr && g.cur[ROW_HDR].empty() && help_of(ROW_HDR) == DS_TXT_GPU_FAIL && !R.asked_hdr); R.fail_hdr = false; run(1200); assert(!disk_line(ROW_HDR));
    /* the screen has just left HDR: it does not come on, no question */
    R.screen = false; press(PS3_SET_RIGHT); run(3600); assert(g.ask == ASK_NONE && g.cur[ROW_HDR].empty() && help_of(ROW_HDR) == DS_TXT_HDR_OFF && !R.asked_hdr);

    /* the window is closed during the question (nothing to see, perhaps): off again, as without an answer */
    R.screen = true; run(2100); press(PS3_SET_RIGHT); run(800); assert(g.ask == ASK_HDR); ds_settings_closed();
    assert(!disk_line(ROW_HDR));
    game("", LIVE, true); run(500); open_menu(); select(ROW_HDR); press(PS3_SET_RIGHT); run(200); ds_settings_closed();
    assert(!R.hdr && disk_line(ROW_HDR)->value == "200" && disk_mark(ROW_HDR) == MARK_NEW);      /* not sent yet: the next start tries it */
    game(text().c_str(), LIVE, true); run(500); ds_settings_closed(); assert(!disk_line(ROW_HDR));      /* it was on, nobody said "Keep" */
    /* ... and asks */
    game("DES_HDR=200;;new;\n", LIVE, true); assert(R.hdr == 200 && disk_mark(ROW_HDR) == MARK_STARTED);
    run(1500); assert(g.ask == ASK_HDR); run(600); press(PS3_SET_BACK); run(50);
    assert(!R.hdr && !g.open && g.cur[ROW_HDR].empty()); run(1200); assert(!disk_line(ROW_HDR));      /* at once, no message */
    game("DES_HDR=200;;new;\n", LIVE, true); run(1500); assert(g.ask == ASK_HDR); close_by_opener(); run(1200);      /* closed by the opener: the same */
    assert(!R.hdr && !g.open && g.cur[ROW_HDR].empty() && !disk_line(ROW_HDR));
    /* the same on a screen that is not in HDR: no question about a picture that is not there. It comes when HDR does */
    game("DES_HDR=200;;new;\n", LIVE, false); run(2700); assert(!g.open && g.ask == ASK_NONE && disk_mark(ROW_HDR) == MARK_NEW);
    open_menu(); select(ROW_HDR); run(100); R.screen = true; run(2300); assert(R.hdr == 200 && g.ask == ASK_HDR && R.looks >= 2 && disk_mark(ROW_HDR) == MARK_STARTED);
    run(600); press(PS3_SET_LEFT); press(PS3_SET_OK); run(1200); assert(disk_mark(ROW_HDR) == MARK_NONE && disk_line(ROW_HDR)->value == "200" && R.hdr == 200);
    /* another brightness meanwhile: it stays on, is not sent and not asked about, and the menu closes. The question comes with HDR */
    game("DES_HDR=200;;new;\n", LIVE, false); run(1500); open_menu(); select(ROW_SHARPEN); press(PS3_SET_RIGHT); run(700); select(ROW_HDR); press(PS3_SET_RIGHT); run(5000);
    assert(g.opts.set == RSX_OPT_SHARPEN && g.good[ROW_HDR].empty() && g.cur[ROW_HDR] == "300" && help_of(ROW_HDR) == DS_TXT_HDR_WAITS && !(g.opts.set & RSX_OPT_HDR) && disk_line(ROW_HDR)->value == "300" && disk_mark(ROW_HDR) == MARK_NEW);
    press(PS3_SET_BACK); run(50); assert(!g.open && g.cur[ROW_HDR] == "300");
    open_menu(); run(700); R.screen = true; run(2300); assert(R.hdr == 300 && g.ask == ASK_HDR && disk_mark(ROW_HDR) == MARK_STARTED);
    press(PS3_SET_BACK); run(1700); assert(!R.hdr && !disk_line(ROW_HDR));
    /* turned on when the screen has just left HDR, then Back: no question can come, it closes */
    game("", LIVE, true); run(500); open_menu(); select(ROW_HDR); run(100); R.screen = false; press(PS3_SET_RIGHT); run(2300); assert(g.open && g.ask == ASK_NONE);
    press(PS3_SET_BACK); run(50); assert(!g.open && g.cur[ROW_HDR].empty());
    /* the launcher's own value, turned off here before: asked as well, and "Go back" writes the line again */
    env_put("DES_HDR", "");
    game("", LIVE, true); g.was[ROW_HDR] = g.launcher[ROW_HDR] = "200"; g.file = parse_file("DES_HDR=;200\n");
    run(500); open_menu(); select(ROW_HDR); press(PS3_SET_RIGHT); run(1200); assert(g.ask == ASK_HDR && !find_line(g.file, "DES_HDR"));
    press(PS3_SET_BACK); run(1200); assert(!R.hdr && disk_line(ROW_HDR)->value.empty() && disk_line(ROW_HDR)->was == "200");
}

/* Nothing touched: nothing is published, asked or written. */
static void untouched()
{
    game("", LIVE, true); run(2000); open_menu(); run(300); close_by_opener(); run(3000);
    assert(R.looks == 1 && !g.opts.set && !R.switches && R.wishes.empty() && text().empty());
}

int main(int argc, char** argv)
{
    if (argc > 1) g_dir = std::string(argv[1]) + "/";
    if (getenv("DES_SETTINGS_LOG")) fprintf(stderr, "log on\n");
    untouched(); resolution(); life(); no_caps(); hdr();
    g.on = false;                            /* the exit handler writes nothing */
    remove(g.path.c_str());
    printf("settings live ok\n");
    return 0;
}
