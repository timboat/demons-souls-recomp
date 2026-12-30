/* The Settings menu's look without the game (project/ds_settings_ui.h): placement, every page's texts in their boxes, the hit
 * test, damaged files. No game art is needed: with art missing the plain look is drawn.
 *
 *   test_settings_ui                             the test
 *   test_settings_ui --pics <out> [<game> [<background.ppm>]]
 *        writes every page as PPM into <out>, with the art of <game> (the folder with PS3_GAME) or the plain look, and
 *        prints the drawing times. The pictures then hold the game's own art: not for the repository. */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <thread>
#include "ds_settings_art.h"
#include "ds_settings_model.h"
#include "ds_settings_ui.h"
#ifndef MODMENU_FONT_PATH
#define MODMENU_FONT_PATH "fonts/modmenu/Oswald-Variable.ttf"
#endif

static bool near_(float a, float b) { return fabsf(a - b) < 0.01f; }

static void placement(int dw, int dh, float u0, float v0, float u1, float v1)
{
    const setui::Place p = setui::place_menu(dw, dh, u0, v0, u1, v1);
    assert(p.height > 0 && p.height <= 1.0001f && p.bottom <= v1 + 0.0001f && p.bottom - p.height >= v0 - 0.0001f);
    float x, y;
    /* the picture's visible middle is the menu's middle; the menu's top edge is y = 0 */
    setui::picture_to_menu(dw, dh, u0, v0, u1, v1, (u0 + u1) * 640.0f, (v0 + v1) * 360.0f, &x, &y);
    assert(near_(x, 640) && near_(y, 360));
    setui::picture_to_menu(dw, dh, u0, v0, u1, v1, p.cx * 1280.0f, (p.bottom - p.height) * 720.0f, &x, &y);
    assert(near_(x, 640) && fabsf(y) < 0.1f);
}

/* ---- pages ------------------------------------------------------------------------------------------------------- */
static setui::View page(dsset::Platform pl, int p, int device, bool close_row)
{
    setui::View v;
    dsset::Host h; h.pl = pl;
    const int n = dsset::page_count(pl);
    if (n > 1) for (int i = 0; i < n; i++) v.tabs.push_back(dsset::page_title(i));
    v.tab = p;
    v.device = device;
    if (device == setui::DEV_KBM) { v.keys.back = "ESC"; v.keys.reset = "BACK"; v.keys.tab_prev = "PGUP"; v.keys.tab_next = "PGDN"; }
    v.right = DS_TXT_NO_PAUSE;
    for (dsset::RowId id : dsset::page_rows(pl, p, close_row)) {
        const dsset::Row& r = dsset::row_of(id, pl);
        setui::RowView w;
        w.label = r.label; w.group = r.group;
        if (id != dsset::ROW_CLOSE_GAME) {
            const dsset::Choice* c = nullptr;
            for (int i = 0; i < r.n && !c; i++) if (r.choices[i].pl & pl) c = &r.choices[i];
            w.value = c->label;
            if (r.next & pl) w.note = dsset::next_note(false, "");
            if (r.gauge) w.gauge = 0.55f;
        }
        v.rows.push_back(w);
    }
    v.help = dsset::row_of(dsset::page_rows(pl, p, close_row)[0], pl).help;
    return v;
}
static void set(setui::View& v, const char* label, const char* value, const char* note = "")
{
    for (setui::RowView& r : v.rows) if (r.label == label) { r.value = value; r.note = note; return; }
    assert(!"row");
}
static void select(setui::View& v, const char* label, const char* help)
{
    for (size_t i = 0; i < v.rows.size(); i++) if (v.rows[i].label == label) v.cursor = (int)i;
    v.help = help;
}
/* the approved pictures v2_display, v2_picture, v2_game, v2_question; Resolution and HDR had a note then */
static setui::View approved(int n)
{
    setui::View v = page(dsset::PL_WIN, n > 2 ? 2 : n, setui::DEV_PAD_PS, false);
    if (n == 0) {
        set(v, "Full Screen", "ON"); set(v, "Resolution", "2x  (2560 x 1440)"); set(v, "Frame Rate", "60");
        select(v, "Resolution", "How sharp the world is drawn. Higher needs a faster graphics card.");
    } else if (n == 1) {
        set(v, "Anti-aliasing", "SMAA"); set(v, "Sharpening", "Medium"); set(v, "Texture Filtering", "16x"); set(v, "Colour Grade", "Film");
        set(v, "Vibrance", "More"); set(v, "Contrast", "OFF"); set(v, "Vignette", "Light"); set(v, "HDR Output", "OFF");
    } else {
        set(v, "Mouse Speed", "150%"); set(v, "Roll Any Direction", "ON");
        select(v, "Mouse Speed", "How far the camera turns with the mouse.");
        if (n == 3) { const dsset::Question q = dsset::god_question(); v.question.on = true; v.question.lines = q.lines; v.question.yes = q.yes; v.question.no = q.no; }
    }
    return v;
}

static modui::Image g_im;
static int g_misfits;
static void check(const setui::View& v, int smaller = 0)
{
    setui::g_text_smaller = setui::g_text_cut = 0;
    const bool drawn = setui::draw(v, 1.0f, g_im);
    assert(drawn);
    if (setui::g_text_cut || setui::g_text_smaller > smaller) {
        fprintf(stderr, "device %d: a text does not fit: %d cut, %d smaller; help \"%s\"", v.device, setui::g_text_cut, setui::g_text_smaller, v.help.c_str());
        for (const auto& r : v.rows) fprintf(stderr, " | %s = %s (%s)", r.label.c_str(), r.value.c_str(), r.note.c_str());
        fprintf(stderr, "\n"); g_misfits++;
    }
}

/* Every label, value, note, help line, reason, question and hint, on every platform and with every device. */
static void texts()
{
    using namespace dsset;
    for (Platform pl : { PL_WIN, PL_LINUX, PL_MAC, PL_ANDROID }) for (int p = 0; p < page_count(pl); p++) for (int dev = 0; dev < 4; dev++) for (int close = 0; close < 2; close++) {
        setui::View v = page(pl, p, dev, close != 0);
        const std::vector<RowId> ids = page_rows(pl, p, close != 0);
        for (size_t i = 0; i < ids.size(); i++) {
            const Row& r = row_of(ids[i], pl);
            v.cursor = (int)i; v.help = r.help;
            check(v);
            if (dev || close) continue;                     /* the boxes are the same for every device */
            /* these three have the note as well when the renderer cannot change them now */
            const bool next = (r.next & pl) || r.id == ROW_RESOLUTION || r.id == ROW_HDR || r.id == ROW_ANISO;
            const setui::RowView was = v.rows[i];
            for (int c = 0; c < r.n; c++) if (r.choices[c].pl & pl) {
                v.rows[i].value = r.choices[c].label;
                /* only the longest note, "now ON (brighter)", may be written smaller */
                if (next) v.rows[i].note = next_note(true, r.choices[c].brief ? r.choices[c].brief : r.choices[c].label);
                check(v, v.rows[i].note.size() > 30 ? 1 : 0);
            }
            v.rows[i] = was;
        }
        for (const char* t : { DS_TXT_COOP, DS_TXT_BOSSRUSH, DS_TXT_MODMENU, DS_TXT_OUTSIDE, DS_TXT_SCREEN, DS_TXT_NO_GPU, DS_TXT_GPU_FAIL, DS_TXT_NO_SAVE, DS_TXT_HDR_OFF, DS_TXT_HDR_WAITS }) { v.help = t; check(v); }
        for (const Question& q : { god_question(), hdr_question(15), trial_failed(ROW_HDR, "ON (brighter)", "OFF"), trial_failed(ROW_RESOLUTION, "1.25x", "1.25x"), hdr_back_message() }) {
            v.question.on = true; v.question.lines = q.lines; v.question.yes = q.yes; v.question.no = q.no; v.question.yes_selected = q.default_yes;
            check(v);
        }
    }
    assert(!g_misfits);
}

/* ---- hit test ---------------------------------------------------------------------------------------------------- */
static bool hits(const setui::View& v, float x, float y, setui::HitKind k, int i = -1)
{
    const setui::Hit h = setui::hit_test(v, x, y);
    if (h.kind == k && h.index == i) return true;
    fprintf(stderr, "at %.0f, %.0f: kind %d index %d, expected %d %d\n", x, y, h.kind, h.index, k, i);
    return false;
}
/* Looks for a kind on a line; -1 = nowhere. */
static float find(const setui::View& v, float y, setui::HitKind k, int i = -1)
{
    for (float x = 0; x < 1280; x += 2) { const setui::Hit h = setui::hit_test(v, x, y); if (h.kind == k && h.index == i) return x; }
    return -1;
}
static void hit()
{
    setui::View v = approved(0);
    assert(hits(v, 400, 169, setui::HIT_ROW, 0) && hits(v, 600, 206, setui::HIT_PREV, 1) && hits(v, 930, 206, setui::HIT_NEXT, 1));
    assert(hits(v, 575, 243, setui::HIT_PREV, 2) && hits(v, 800, 293, setui::HIT_NEXT, 3));
    assert(hits(v, 100, 206, setui::HIT_NONE) && hits(v, 1100, 206, setui::HIT_NONE) && hits(v, 700, 500, setui::HIT_NONE) && hits(v, -50, -50, setui::HIT_NONE));
    for (int y = 154; y < 254; y++) assert(setui::hit_test(v, 400, (float)y).kind == setui::HIT_ROW);     /* no gap between rows */
    v.rows[1].enabled = false;                                 /* grey: never a change */
    assert(hits(v, 600, 206, setui::HIT_ROW, 1) && hits(v, 930, 206, setui::HIT_ROW, 1));
    for (int i = 0; i < 3; i++) assert(find(v, 80, setui::HIT_TAB, i) > 500);
    assert(find(v, 80, setui::HIT_TAB, 0) < find(v, 80, setui::HIT_TAB, 1) && find(v, 80, setui::HIT_TAB, 1) < find(v, 80, setui::HIT_TAB, 2));
    for (int d = 0; d < 3; d++) { v.device = d; assert(find(v, 662, setui::HIT_RESET) > 98 && find(v, 662, setui::HIT_CLOSE) > find(v, 662, setui::HIT_RESET)); }
    v.device = setui::DEV_TOUCH;
    assert(find(v, 662, setui::HIT_CLOSE) < 0);

    v = page(dsset::PL_WIN, 0, setui::DEV_KBM, true);          /* "Close the game" has no value */
    const int last = (int)v.rows.size() - 1;
    assert(hits(v, 400, 343, setui::HIT_ROW, last) && hits(v, 700, 343, setui::HIT_NONE));

    v = approved(3);
    assert(hits(v, 500, 420, setui::HIT_YES) && hits(v, 700, 420, setui::HIT_NO));
    assert(hits(v, 640, 300, setui::HIT_NONE) && hits(v, 400, 169, setui::HIT_NONE) && find(v, 662, setui::HIT_CLOSE) < 0);
    v.question.no.clear();
    assert(hits(v, 640, 420, setui::HIT_YES) && hits(v, 500, 420, setui::HIT_NONE));

    v = page(dsset::PL_ANDROID, 0, setui::DEV_TOUCH, true);    /* one page: higher rows, all above the button line */
    assert(find(v, 80, setui::HIT_TAB, 0) < 0);
    const int n = (int)v.rows.size();
    int seen = 0;
    for (int y = 0; y < 645; y++) { const setui::Hit h = setui::hit_test(v, 400, (float)y); if (h.kind == setui::HIT_ROW && h.index == seen) seen++; }
    assert(n == 6 && seen == n && setui::hit_test(v, 400, 645).kind == setui::HIT_NONE);
}

static void pictures()
{
    setui::View v = approved(1);
    for (float s : { 1.0f, 1.5f, 0.5f }) {
        const bool ok = setui::draw(v, s, g_im);
        assert(ok && g_im.w == (int)(1280 * s) && g_im.h == (int)(720 * s) && g_im.px.size() == (size_t)g_im.w * g_im.h * 4);
        const uint8_t* low = &g_im.px[((size_t)(g_im.h - 2) * g_im.w + 5) * 4];
        assert(low[0] == 0 && low[3] == 100);                  /* the backdrop alone under the button line */
    }
    /* behind a group's heading it is darker, with a soft edge, and only as high as the group (one row at 154) */
    setui::View g = approved(1); g.rows.resize(1); g.rows[0].group = "";
    const bool bare = setui::draw(g, 1.0f, g_im); const modui::Image was = g_im;
    g.rows[0].group = "A"; const bool strip = setui::draw(g, 1.0f, g_im);
    const auto al = [](const modui::Image& im, int x, int y) { return (int)im.px[((size_t)y * 1280 + (size_t)x) * 4 + 3]; };
    assert(bare && strip && al(was, 150, 178) == 100 && al(g_im, 150, 178) == 191 && al(g_im, 72, 178) < 110 && al(g_im, 69, 178) == 100);
    assert(al(g_im, 150, 149) < 191 && al(g_im, 150, 147) == 100 && al(g_im, 150, 194) == 100 && al(g_im, 700, 178) == al(was, 700, 178));
    v.question.on = true; v.question.lines = { "One" }; v.question.yes = "OK";
    v.rows.clear(); v.tab = 7; v.cursor = 9; v.help = "\xE2\x80\xA6 \xC3"; v.tabs[0] = "\xFF";     /* odd views do not crash */
    assert(setui::draw(v, 1.0f, g_im));
    setui::hit_test(v, 640, 360);
    setui::Place at;
    assert(setui::draw_hint(setui::DEV_KBM, "F2", false, 1.0f, g_im, &at) && at.height > 0.04f && at.cx > 0.7f && at.cx + (float)g_im.w / 2560 < 0.94f);
    assert(setui::draw_hint(setui::DEV_PAD_XBOX, "", true, 1.5f, g_im, &at) && at.cx > 0.5f);
    assert(!setui::draw_hint(setui::DEV_TOUCH, "", false, 1.0f, g_im, &at));
}

/* ---- pictures for people ------------------------------------------------------------------------------------------ */
static std::vector<uint8_t> g_back;      /* 1280 x 720 RGB */
static void save(const std::string& dir, const char* name, float s)
{
    std::vector<uint8_t> o((size_t)g_im.w * g_im.h * 3);
    for (int y = 0; y < g_im.h; y++) for (int x = 0; x < g_im.w; x++) {
        const uint8_t* p = &g_im.px[((size_t)y * g_im.w + x) * 4];
        const int bx = (int)((float)x / s) % 1280, by = (int)((float)y / s) % 720;
        for (int c = 0; c < 3; c++) {
            const int b = g_back.empty() ? 90 : g_back[((size_t)by * 1280 + bx) * 3 + c], v = p[c] + b * (255 - p[3]) / 255;
            o[((size_t)y * g_im.w + x) * 3 + c] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
    FILE* f = fopen((dir + "/" + name + (s > 1 ? "_1080" : "") + ".ppm").c_str(), "wb");
    assert(f);
    fprintf(f, "P6\n%d %d\n255\n", g_im.w, g_im.h);
    fwrite(o.data(), 1, o.size(), f);
    fclose(f);
}
static double ms_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
static int pics(const std::string& out, const std::string& game, const char* back)
{
    auto t = std::chrono::steady_clock::now();
    const int st = setui::art_load_now(game, MODMENU_FONT_PATH);
    printf("files read in %.1f ms, art_state %d\n", ms_since(t), st);
    if (back) if (FILE* f = fopen(back, "rb")) {
        int w = 0, h = 0;
        if (fscanf(f, "P6 %d %d 255", &w, &h) == 2 && w == 1280 && h == 720) { (void)fgetc(f); g_back.resize(1280 * 720 * 3); if (fread(g_back.data(), 1, g_back.size(), f) != g_back.size()) g_back.clear(); }
        fclose(f);
    }
    std::vector<std::pair<std::string, setui::View>> v;
    static const char* const N[] = { "display", "picture", "game", "question" };
    for (int i = 0; i < 4; i++) v.push_back({ N[i], approved(i) });
    for (int i = 0; i < 4; i++) { setui::View w = approved(i); w.device = setui::DEV_PAD_XBOX; v.push_back({ std::string(N[i]) + "_xbox", w }); }
    for (int i = 0; i < 4; i++) { setui::View w = approved(i); w.device = setui::DEV_KBM; w.keys = { "ESC", "R", "Q", "E" }; v.push_back({ std::string(N[i]) + "_keys", w }); }
    { setui::View w = approved(0); w.device = setui::DEV_KBM; w.keys = { "ESC", "BACK", "PGUP", "PGDN" }; w.backdrop = 220; v.push_back({ "display_longkeys", w }); }
    { setui::View w = page(dsset::PL_MAC, 0, setui::DEV_PAD_PS, true); w.right = ""; w.cursor = (int)w.rows.size() - 1; w.help = dsset::tab::close_game.help; set(w, "Full Screen", "ON", "at the next start, now OFF"); v.push_back({ "title_close", w }); }
    { setui::View w = approved(2); w.help = DS_TXT_COOP; w.cursor = 3; for (size_t i = 2; i < w.rows.size(); i++) w.rows[i].enabled = false; v.push_back({ "game_grey", w }); }
    { setui::View w = approved(1); set(w, "HDR Output", "OFF"); w.question.on = true; const dsset::Question q = dsset::trial_failed(dsset::ROW_HDR, "ON (brighter)", "OFF"); w.question.lines = q.lines; w.question.yes = q.yes; v.push_back({ "message", w }); }
    { setui::View w = approved(1); set(w, "HDR Output", "ON"); w.question.on = true; const dsset::Question q = dsset::hdr_question(17); w.question.lines = q.lines; w.question.yes = q.yes; w.question.no = q.no; v.push_back({ "hdr_question", w }); }
    { setui::View w = page(dsset::PL_ANDROID, 0, setui::DEV_TOUCH, false); w.cursor = 1; v.push_back({ "android_touch", w }); }
    { setui::View w = page(dsset::PL_ANDROID, 0, setui::DEV_PAD_XBOX, true); w.cursor = 5; v.push_back({ "android_pad", w }); }
    for (float s : { 1.0f, 1.5f }) for (auto& p : v) {
        t = std::chrono::steady_clock::now();
        bool ok = setui::draw(p.second, s, g_im);
        const double first = ms_since(t);
        assert(ok);
        save(out, p.first.c_str(), s);
        double best = 1e9, sum = 0;
        for (int i = 0; i < 20; i++) { t = std::chrono::steady_clock::now(); setui::draw(p.second, s, g_im); const double d = ms_since(t); sum += d; if (d < best) best = d; }
        printf("%-18s x%.1f  first %6.2f ms, then %5.2f (best %5.2f)\n", p.first.c_str(), s, first, sum / 20, best);
    }
    setui::Place at;
    const struct { const char* n; int dev; const char* key; bool hold; } H[] = { { "hint_ps", 1, "", false }, { "hint_ps_hold", 1, "", true }, { "hint_xbox", 2, "", false }, { "hint_key", 0, "F2", false } };
    for (const auto& h : H) { const std::vector<uint8_t> b = g_back; g_back.clear(); if (setui::draw_hint(h.dev, h.key, h.hold, 1.5f, g_im, &at)) { save(out, h.n, 1.5f); printf("%s: %d x %d at cx %.3f bottom %.3f height %.4f\n", h.n, g_im.w, g_im.h, at.cx, at.bottom, at.height); } g_back = b; }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 2 && !strcmp(argv[1], "--pics")) return pics(argv[2], argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : nullptr);
    placement(1280, 720, 0, 0, 1, 1);
    placement(1920, 1080, 0, 0, 1, 1);
    placement(1440, 1080, 0.125f, 0, 0.875f, 1);     /* crop in a 4:3 window */
    placement(2560, 1080, 0, 0.125f, 1, 0.875f);     /* crop in a 21:9 window */
    placement(2560, 1080, 0, 0, 1, 1);               /* stretch */
    const setui::Place p = setui::place_menu(1920, 1080, 0, 0, 1, 1);
    assert(near_(p.cx, 0.5f) && near_(p.bottom, 1) && near_(p.height, 1));
    assert(setui::draw_scale(1920, 1080, false) == 1.5f && setui::draw_scale(1920, 1080, true) == 1.0f && setui::draw_scale(1280, 720, false) == 1.0f);

    /* nothing read yet: the dark backdrop alone, no hint */
    assert(setui::art_state() == 0 && setui::draw(approved(0), 1.0f, g_im) && g_im.px[0] == 0 && g_im.px[3] == 100);
    assert(!setui::draw_hint(setui::DEV_KBM, "F2", false, 1.0f, g_im, nullptr));
    /* no font at all: the menu must not open */
    setui::art_start("no such folder", "");
    for (int i = 0; i < 500 && !setui::art_state(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    int st = setui::art_state();
    assert(st == -1);
    if (st == -1 && setui::art()->fonts.empty()) assert(!setui::draw(approved(0), 1.0f, g_im));
    /* the plain look */
    st = setui::art_load_now("no such folder", MODMENU_FONT_PATH);
    assert(st == -1 && !setui::art()->fonts.empty());
    texts(); hit(); pictures();
    /* DES_TEST_GAME: the folder with PS3_GAME, for the same with the game's own font */
    if (const char* g = getenv("DES_TEST_GAME")) {
        st = setui::art_load_now(g, MODMENU_FONT_PATH);
        assert(st == 1);
        for (const setui::Pic& q : setui::art()->pic) assert(q.ok());
        assert(setui::art()->fonts.size() >= 2);
        texts(); hit(); pictures();
        printf("settings ui ok with the game's art\n");
    }
    printf("settings ui ok\n");
    return 0;
}
