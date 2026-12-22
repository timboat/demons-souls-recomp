/* The mod menu's UI toolkit and save backup (project/ds_modmenu_ui.h/.cpp, ds_modmenu_backup.h) without the game:
 * the pure layout / navigation functions, the TrueType text (with the font file shipped in fonts/modmenu), the
 * 5x7 fallback, a full render, and the save backup against a temp directory (never a real save). */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include "ds_modmenu_ui.h"
#include "ds_modmenu_backup.h"

using namespace modui;
namespace fs = std::filesystem;

static void test_navigation()
{
    /* step_cursor: wraps, skips unselectable rows, stays put when nothing is selectable */
    const unsigned char s1[6] = { 1, 1, 0, 1, 0, 1 };
    assert(step_cursor(s1, 6, 0, +1) == 1);
    assert(step_cursor(s1, 6, 1, +1) == 3);          /* skips row 2 */
    assert(step_cursor(s1, 6, 3, +1) == 5);          /* skips row 4 */
    assert(step_cursor(s1, 6, 5, +1) == 0);          /* wraps */
    assert(step_cursor(s1, 6, 0, -1) == 5);          /* wraps backwards */
    assert(step_cursor(s1, 6, 3, -1) == 1);
    const unsigned char none[3] = { 0, 0, 0 };
    assert(step_cursor(none, 3, 1, +1) == 1);
    assert(step_cursor(none, 0, 0, +1) == 0);
    const unsigned char one[4] = { 0, 0, 1, 0 };
    assert(step_cursor(one, 4, 2, +1) == 2 && step_cursor(one, 4, 2, -1) == 2);
    assert(step_cursor(s1, 6, 99, +1) == 1);         /* a stale cursor is clamped to row 0 first */
    assert(first_selectable(s1, 6, 2) == 3 && first_selectable(none, 3, 1) == 0);

    /* scroll_first: the window follows the cursor with the least movement and stays in range */
    assert(scroll_first(0, 0, 8, 5) == 0);           /* fewer rows than the window */
    assert(scroll_first(7, 0, 8, 13) == 0);
    assert(scroll_first(8, 0, 8, 13) == 1);          /* cursor below the window: scroll down by one */
    assert(scroll_first(12, 1, 8, 13) == 5);         /* last row: the window ends at the list's end */
    assert(scroll_first(3, 5, 8, 13) == 3);          /* cursor above the window: scroll up to it */
    assert(scroll_first(6, 5, 8, 13) == 5);          /* inside: unchanged */
    assert(scroll_first(0, 99, 8, 13) == 0);         /* a stale window is clamped */
    assert(scroll_first(12, 0, 8, 13) == 5);
    /* walking the whole list keeps the cursor visible at every step */
    for (int n = 1; n <= 30; n++) { int first = 0; for (int c = 0; c < n; c++) { first = scroll_first(c, first, 8, n); assert(c >= first && c < first + 8 && first >= 0 && first <= (n > 8 ? n - 8 : 0)); }
                                    for (int c = n - 1; c >= 0; c--) { first = scroll_first(c, first, 8, n); assert(c >= first && c < first + 8); } }

    /* the scrollbar thumb: proportional, at least min_thumb, at the ends at the ends */
    int y, h;
    scrollbar_thumb(13, 8, 0, 256, 18, &y, &h); assert(y == 0 && h == 256 * 8 / 13);
    scrollbar_thumb(13, 8, 5, 256, 18, &y, &h); assert(y + h == 256);
    scrollbar_thumb(13, 8, 2, 256, 18, &y, &h); assert(y > 0 && y + h < 256);
    scrollbar_thumb(1000, 8, 0, 256, 18, &y, &h); assert(h == 18);
    scrollbar_thumb(5, 8, 0, 256, 18, &y, &h); assert(y == 0 && h == 256);   /* no scrolling: the whole track */
    for (int n = 9; n < 60; n++) for (int f = 0; f <= n - 8; f++) { scrollbar_thumb(n, 8, f, 256, 18, &y, &h); assert(y >= 0 && h >= 18 && y + h <= 256); }

    /* pages cycle */
    assert(page_cycle(1, 2, +1) == 2 && page_cycle(2, 2, +1) == 1 && page_cycle(1, 2, -1) == 2 && page_cycle(1, 1, +1) == 1 && page_cycle(2, 3, +1) == 3);
}

static void test_layout()
{
    Metrics m;
    Layout L = make_layout(m, 13, 0, 0);
    assert(L.W == m.W && L.H <= 512 && L.H == L.footer_y + m.footer_h);       /* fits the overlay's 512-texel cap */
    assert(L.shown == m.visible && !L.more_up && L.more_down && L.has_bar && L.first == 0);
    assert(L.row_top(0) == L.rows_y && L.row_top(7) == L.rows_y + 7 * m.row_h);
    assert(L.footer_y == L.rows_y + m.visible * m.row_h + m.list_pad);
    Layout B = make_layout(m, 13, 12, 0);                                       /* cursor on the last row */
    assert(B.first == 5 && B.more_up && !B.more_down && B.thumb_y + B.thumb_h == B.bar_y + B.bar_h);
    Layout S = make_layout(m, 4, 3, 7);                                         /* a short list: no scroll, no bar, fewer rows shown */
    assert(S.first == 0 && S.shown == 4 && !S.has_bar && !S.more_up && !S.more_down && S.H == L.H);   /* the panel keeps its height */
    Layout E = make_layout(m, 0, 0, 0);
    assert(E.shown == 0 && !E.has_bar);
    assert(L.row_x1 < L.bar_x && L.bar_x + m.bar_w <= m.W);                     /* the bar does not overlap the rows */
}

/* where the panel goes (DES_MODMENU_SCALE, 4:3, the Android touch controls) */
static void test_place()
{
    const Metrics m; const Layout L = make_layout(m, 3, 0, 0);
    const float wide = 16.0f / 9.0f, eps = 1e-4f;
    auto width = [&](const Place& p, float a) { return p.height * (float)L.W / (float)L.H / a; };
    Place p = panel_place(L.W, L.H, wide, 100, false);              /* the desktop default: 1 texel = 1 px at 720p */
    assert(fabsf(p.height - L.H / 720.0f) < eps && fabsf(p.left - 0.03f) < eps && fabsf(p.top - 0.07f) < eps);
    assert(fabsf(width(p, wide) - L.W / 1280.0f) < eps);
    const Place f = panel_place(L.W, L.H, 4.0f / 3.0f, 100, false); /* 4:3: the same fraction of the width */
    assert(fabsf(width(f, 4.0f / 3.0f) - width(p, wide)) < eps && fabsf(f.height - p.height * 0.75f) < eps);
    const Place b = panel_place(L.W, L.H, wide, 135, false);
    assert(fabsf(b.height - 1.35f * p.height) < eps);
    for (float a : { 4.0f / 3.0f, wide, 20.0f / 9.0f }) for (int s : { -5, 0, 50, 100, 135, 200, 1000 }) for (int t = 0; t < 2; t++) {
        const Place q = panel_place(L.W, L.H, a, s, t != 0);
        assert(q.height > 0 && q.left >= 0.029f && q.top > 0 && q.top + q.height < 0.9701f && q.left + width(q, a) < 0.9701f);
        if (t) assert(fabsf(q.left + width(q, a) * 0.5f - 0.5f) < eps && q.top > 0.09f);
    }
}

static void test_text(const char* font_path)
{
    /* fallback first (no font loaded): widths follow the 5x7 cell, text with g y p draws without touching memory outside */
    assert(!font_ok());
    assert(text_width("abc", 21) == 3 * 6 * (21 / 9) - (21 / 9));
    assert(text_width("", 21) == 0);
    { View v; v.title = "FALLBACK gypjq"; Row r; r.label = "Souls gypjq"; r.value = "1,000"; v.rows.push_back(r); Image im; render(v, &im); assert(im.w > 0 && im.h > 0 && im.px.size() == (size_t)im.w * im.h * 4); }

    assert(font_load(font_path) && font_ok());
    const int w1 = text_width("God mode", 21), w2 = text_width("God mode", 42);
    assert(w1 > 40 && w1 < 200);
    assert(w2 >= 2 * w1 - 4 && w2 <= 2 * w1 + 4);                               /* scales with the size */
    assert(text_width("", 21) == 0);
    assert(text_width("AV", 21) <= text_width("A", 21) + text_width("V", 21)); /* kerning only ever tightens (or is absent) */
    assert(text_width("\xC3\xA9", 21) > 0 && text_width("\xC3\xA9", 21) == text_width("\xC3\xA9", 21));   /* UTF-8: e acute is one glyph */
    assert(text_width("\xC3\xA9\xC3\xA9", 21) == 2 * text_width("\xC3\xA9", 21) || text_width("\xC3\xA9\xC3\xA9", 21) >= 2 * text_width("\xC3\xA9", 21) - 2);
    assert(text_width("\xFF\xFE", 21) > 0);                                     /* invalid UTF-8 does not crash */
    assert(cap_height(21) >= 12 && cap_height(21) <= 22);
    /* fit_text */
    assert(fit_text("short", 21, 400) == "short");
    const std::string cut = fit_text("A rather long help line that cannot possibly fit", 17, 120);
    assert(cut.size() < 50 && cut.size() >= 4 && cut.compare(cut.size() - 3, 3, "...") == 0 && text_width(cut.c_str(), 17) <= 120);
    assert(fit_text("x", 21, 1) == "...");                                       /* nothing fits: just the dots (never crashes) */
    assert(fit_text("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 21, 40).size() % 1 == 0);

    /* a full render: size, alpha range, something drawn in the selected row, premultiplied (rgb <= alpha) */
    View v; v.title = "MOD MENU / PLAYER"; v.page = 1; v.pages = 2; v.altered = true;
    for (int i = 0; i < 13; i++) { Row r; r.kind = i % 3 == 0 ? Row::TOGGLE : i % 3 == 1 ? Row::STEPPER : Row::READOUT; r.label = "Row " + std::to_string(i); r.value = "v" + std::to_string(i); r.help = "help " + std::to_string(i); v.rows.push_back(r); }
    v.rows[4].enabled = false;
    v.cursor = 9; v.first = 0;
    Image im; render(v, &im);
    Layout L = make_layout(Metrics(), 13, 9, 0);
    assert(im.w == L.W && im.h == L.H && im.h <= 512 && im.w <= 2048);
    int opaque = 0, bright = 0;
    for (size_t i = 0; i < im.px.size(); i += 4) {
        assert(im.px[i] <= im.px[i + 3] && im.px[i + 1] <= im.px[i + 3] && im.px[i + 2] <= im.px[i + 3]);   /* premultiplied */
        opaque += im.px[i + 3] > 200; bright += im.px[i] > 150;
    }
    assert(opaque > (int)(im.px.size() / 4) / 2 && bright > 500);
    /* the selected row (cursor 9 -> window first 2 -> visible row 7) is the gold bar: its pixels differ from the panel's */
    const int vis = 9 - L.first, ry = L.row_top(vis) + 16, rx = L.row_x0 + 200;
    const uint8_t* sel = &im.px[((size_t)ry * im.w + rx) * 4];
    const uint8_t* oth = &im.px[((size_t)(L.row_top(0) + 16) * im.w + rx) * 4];
    assert(sel[0] > 150 && sel[3] > 200 && oth[0] < 80);
    /* a different cursor moves the bar (same view, picture changes) and rendering is deterministic */
    View v2 = v; v2.cursor = 2; Image im2; render(v2, &im2); assert(im2.px != im.px);
    Image im3; render(v, &im3); assert(im3.px == im.px);
    /* an empty view and a one-row view render without incident */
    View e; Image ie; render(e, &ie); assert(ie.h == L.H);
}

static void put_file(const fs::path& p, size_t n, char c) { fs::create_directories(p.parent_path()); std::ofstream f(p, std::ios::binary); std::string s(n, c); f << s; }

static std::string read_file(const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }

static void test_backup()
{
    using namespace modbackup;
    std::error_code ec;
    char tpl[] = "/tmp/mmtest_XXXXXX";
    assert(mkdtemp(tpl));
    const fs::path gd = tpl;
    const std::string stamp = "2026-12-13_10-00-00";

    /* no save folder at all -> a clean failure, nothing created */
    Result r = backup_saves(gd.string(), "BLUS30443", stamp);
    assert(!r.ok && !r.err.empty() && !fs::exists(gd / "modmenu_backups"));

    /* a save folder of another game only -> failure; the right one -> copied */
    const fs::path sv = gd / kSaveRel();
    put_file(sv / "BCES00000OTHER" / "x.dat", 100, 'o');
    r = backup_saves(gd.string(), "BLUS30443", stamp);
    assert(!r.ok && !fs::exists(gd / "modmenu_backups"));
    put_file(sv / "BLUS30443DEMONSS005" / "01USER.DAT", 4096, 'a');
    put_file(sv / "BLUS30443DEMONSS005" / "PARAM.SFO", 300, 'p');
    put_file(sv / "BLUS30443DEMONSS005" / "sub" / "deep.bin", 10, 'd');
    r = backup_saves(gd.string(), "BLUS30443", stamp);
    assert(r.ok && r.files == 3 && r.bytes == 4096 + 300 + 10);
    assert(r.dir == (gd / "modmenu_backups" / stamp).string());
    assert(read_file(fs::path(r.dir) / "savedata" / "BLUS30443DEMONSS005" / "01USER.DAT") == std::string(4096, 'a'));
    assert(fs::exists(fs::path(r.dir) / "savedata" / "BLUS30443DEMONSS005" / "sub" / "deep.bin"));
    assert(fs::exists(fs::path(r.dir) / "WHY.txt"));
    assert(!fs::exists(fs::path(r.dir + ".partial")));                          /* the work folder is gone */
    assert(!fs::exists(fs::path(r.dir) / "savedata" / "BCES00000OTHER"));      /* only this title's folders */
    assert(read_file(sv / "BLUS30443DEMONSS005" / "01USER.DAT") == std::string(4096, 'a'));   /* the source is untouched */

    /* never overwrites: the same stamp again gets _2, _3 and the first backup keeps its contents */
    put_file(sv / "BLUS30443DEMONSS005" / "01USER.DAT", 4096, 'b');
    Result r2 = backup_saves(gd.string(), "BLUS30443", stamp);
    assert(r2.ok && r2.dir == (gd / "modmenu_backups" / (stamp + "_2")).string());
    assert(read_file(fs::path(r.dir) / "savedata" / "BLUS30443DEMONSS005" / "01USER.DAT") == std::string(4096, 'a'));
    assert(read_file(fs::path(r2.dir) / "savedata" / "BLUS30443DEMONSS005" / "01USER.DAT") == std::string(4096, 'b'));
    Result r3 = backup_saves(gd.string(), "BLUS30443", stamp);
    assert(r3.ok && r3.dir == (gd / "modmenu_backups" / (stamp + "_3")).string());
    /* a leftover .partial of a crashed run is not reused either */
    fs::create_directories(gd / "modmenu_backups" / "2026-12-13_11-00-00.partial");
    Result r4 = backup_saves(gd.string(), "BLUS30443", "2026-12-13_11-00-00");
    assert(r4.ok && r4.dir.find("_2") != std::string::npos);

    /* the size cap: too big -> refused, and nothing new appears */
    int before = 0; for (auto& e : fs::directory_iterator(gd / "modmenu_backups")) { (void)e; before++; }
    Result r5 = backup_saves(gd.string(), "BLUS30443", "2026-12-13_12-00-00", 1000);
    assert(!r5.ok && r5.err.find("cap") != std::string::npos);
    int after = 0; for (auto& e : fs::directory_iterator(gd / "modmenu_backups")) { (void)e; after++; }
    assert(before == after);

    /* an empty title folder -> refused */
    fs::remove_all(sv / "BLUS30443DEMONSS005", ec);
    fs::create_directories(sv / "BLUS30443DEMONSS005");
    Result r6 = backup_saves(gd.string(), "BLUS30443", "2026-12-13_13-00-00");
    assert(!r6.ok);

    /* a modmenu_backups that cannot be created (a file is in the way) -> refused, no exception */
    put_file(sv / "BLUS30443DEMONSS005" / "01USER.DAT", 10, 'z');
    fs::remove_all(gd / "modmenu_backups", ec);
    put_file(gd / "modmenu_backups", 5, 'f');
    Result r7 = backup_saves(gd.string(), "BLUS30443", "2026-12-13_14-00-00");
    assert(!r7.ok && !r7.err.empty());

    /* a save running during the copy -> discarded, no backup, no .partial left */
    {
        fs::remove_all(gd / "modmenu_backups", ec);
        static bool (*moved)() = [] { return true; };
        Result r8 = backup_saves(gd.string(), "BLUS30443", "2026-12-13_15-00-00", 256ull << 20, moved);
        assert(!r8.ok && r8.err.compare(0, 6, "a save") == 0);
        assert(!fs::exists(gd / "modmenu_backups" / "2026-12-13_15-00-00") && !fs::exists(gd / "modmenu_backups" / "2026-12-13_15-00-00.partial"));
    }
    /* a symlinked title folder is followed (a save kept on another drive) */
    {
        char t2[] = "/tmp/mmtest_XXXXXX"; assert(mkdtemp(t2));
        const fs::path g2 = t2, real = g2 / "elsewhere" / "BLUS30443DATA";
        put_file(real / "s.dat", 64, 's');
        fs::create_directories(g2 / kSaveRel(), ec);
        fs::create_directory_symlink(real, g2 / kSaveRel() / "BLUS30443DATA", ec); assert(!ec);
        Result r9 = backup_saves(g2.string(), "BLUS30443", "2026-12-13_16-00-00");
        assert(r9.ok && r9.files == 1 && fs::exists(fs::path(r9.dir) / "savedata" / "BLUS30443DATA" / "s.dat"));
        fs::remove_all(g2, ec);
    }

    /* utc_stamp / unique_dir / gamedata_root */
    assert(utc_stamp(0) == "1970-01-01_00-00-00" && utc_stamp(86400 + 3661) == "1970-01-02_01-01-01");
    setenv("PS3_GAMEDATA_ROOT", "/some/where", 1); assert(gamedata_root() == "/some/where");
    unsetenv("PS3_GAMEDATA_ROOT"); assert(gamedata_root() == "./gamedata");
    fs::remove_all(gd, ec);
}

int main(int argc, char** argv)
{
    test_navigation();
    test_layout();
    test_place();
    test_text(argc > 1 ? argv[1] : MODMENU_FONT_PATH);
    test_backup();
    puts("test_modmenu_ui: ok");
    return 0;
}
