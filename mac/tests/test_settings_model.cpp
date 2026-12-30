/* The Settings menu's rows, values, rates, file and rules (project/ds_settings_model.h), pure. The rates and the picture steps
 * are compared with the text of PLAY.bat and mac/launcher/src-tauri/src/launcher_ini.rs in this folder's tree. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <map>
#include <set>
#include "ds_settings_model.h"
using namespace dsset;

using M = std::map<std::string, std::string>;
static Env env_of(const M& m) { return [&m](const char* k) -> const char* { const auto i = m.find(k); return i == m.end() ? nullptr : i->second.c_str(); }; }
static Host host(Platform p, int refresh = 60, bool vrr = false) { Host h; h.pl = p; h.refresh = refresh; h.vrr = vrr; return h; }
static std::string get(const Vars& v, const char* k) { for (size_t i = v.size(); i--;) if (v[i].first == k) return v[i].second; return "?"; }
static std::string tree_file(const char* rel)
{
    std::string p = __FILE__;
    const size_t cut = p.find_last_of("/\\");
    p = (cut == std::string::npos ? std::string(".") : p.substr(0, cut)) + "/../../" + rel;
    std::string s;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", p.c_str()); assert(f); }
    for (int c; (c = fgetc(f)) != EOF;) if (c != '\r') s += (char)c;
    fclose(f);
    return s;
}
static void put(M& m, const Vars& v) { for (const auto& p : v) if (p.second.empty()) m.erase(p.first); else m[p.first] = p.second; }

static void rows()
{
    for (const Platform p : { PL_WIN, PL_LINUX, PL_MAC, PL_ANDROID }) {
        const Host h = host(p, 100);
        int seen = 0;
        for (int pg = 0; pg < page_count(p); pg++) for (const RowId id : page_rows(p, pg)) {
            const Row& r = row_of(id, p);
            seen++;
            assert(r.id == id && *r.var && *r.label && *r.help && *r.group && row_by_var(r.var, p) == id);
            for (int i = 0; i < r.n; i++) if (r.choices[i].pl & p) assert(canon(id, h, r.choices[i].raw) == r.choices[i].raw);   /* raw values are canon */
            const std::string d = default_raw(id, h);
            const std::vector<Item> c = choices(id, h, d == DS_RAW_AUTO ? "60" : d);
            assert(c.size() >= 2);
            for (const Item& x : c) assert(canon(id, h, x.raw) == x.raw && !x.label.empty() && !x.brief.empty());
        }
        assert(seen == (p == PL_ANDROID ? 6 : p == PL_WIN ? 19 : p == PL_LINUX ? 18 : 17));
    }
    for (int i = 0; i < ROW_COUNT; i++) assert(tab::rows[i].id == i);
    /* always at the next start: these two only. Resolution and HDR change while the game runs (NOTES 512) */
    for (const Platform p : { PL_WIN, PL_LINUX, PL_MAC, PL_ANDROID }) for (int i = 0; i < ROW_COUNT; i++) {
        const Row& r = row_of((RowId)i, p);
        assert(((r.next & r.pl & p) != 0) == ((i == ROW_FULLSCREEN && p == PL_MAC) || (i == ROW_RATE && p == PL_ANDROID)));
        assert(r.trial == (i == ROW_RESOLUTION || i == ROW_HDR));
    }
    assert(page_rows(PL_WIN, PAGE_DISPLAY).size() == 4 && page_rows(PL_WIN, PAGE_PICTURE).size() == 9 && page_rows(PL_WIN, PAGE_GAME).size() == 6);
    assert(page_rows(PL_WIN, PAGE_DISPLAY, true).back() == ROW_CLOSE_GAME);
    assert(page_rows(PL_ANDROID, 0).front() == ROW_RESOLUTION && page_rows(PL_ANDROID, 1).empty());
    assert(!strcmp(var_of(ROW_FULLSCREEN, PL_MAC), "PS3_WINDOW_MODE"));
}

static void values()
{
    const Host w = host(PL_WIN), l = host(PL_LINUX), m = host(PL_MAC), a = host(PL_ANDROID);
    assert(same(ROW_RESOLUTION, w, "1080p", "1.5") && same(ROW_RESOLUTION, w, "2/3", "480p") && same(ROW_RESOLUTION, w, "", "1x"));
    assert(canon(ROW_RESOLUTION, w, "0.50") == "0.5" && canon(ROW_RESOLUTION, w, "9") == "4" && canon(ROW_RESOLUTION, m, "0.5").empty());
    assert(canon(ROW_SHAPE, w, "") == "letterbox" && canon(ROW_SHAPE, l, "") == "stretch" && canon(ROW_SHAPE, w, "Fill") == "crop");
    assert(canon(ROW_RATE, w, "") == "auto" && canon(ROW_RATE, l, "") == "60" && canon(ROW_RATE, a, "") == "30" && canon(ROW_RATE, w, "nonsense") == "auto");
    assert(canon(ROW_SHARPEN, w, "0.5") == "0.50" && canon(ROW_SHARPEN, w, "off").empty() && canon(ROW_SHARPEN, w, "0").empty() && canon(ROW_SHARPEN, w, "0.33") == "0.33");
    assert(canon(ROW_SHARPEN, a, "0.30") == "0.3" && canon(ROW_CONTRAST, w, "1").empty() && canon(ROW_VIBRANCE, w, "-0.5") == "-0.50");
    assert(canon(ROW_ANISO, w, "1").empty() && canon(ROW_ANISO, w, "64") == "16" && canon(ROW_SOUND, w, "0") == "1" && canon(ROW_SOUND, w, "").empty());
    assert(canon(ROW_HDR, w, "1") == "200" && canon(ROW_HDR, w, "0").empty() && canon(ROW_MOUSE, w, "").compare("1") == 0 && canon(ROW_MOUSE, w, "0.50") == "0.5");
    /* a value the row does not list comes in at its place */
    std::vector<Item> c = choices(ROW_RESOLUTION, w, canon(ROW_RESOLUTION, w, "1.75"));
    int i = choice_index(c, "1.75");
    assert(c[(size_t)i - 1].raw == "1.5" && c[(size_t)i + 1].raw == "2" && c[(size_t)i].label == "1.75x  (2240 x 1260)" && c[(size_t)i].brief == "1.75x");
    c = choices(ROW_RATE, w, "72"); i = choice_index(c, "72");
    assert(c[(size_t)i].label == "72 (from the launcher)" && c[(size_t)i + 1].raw == "unlimited" && choice_index(c, "50") == 0);
    assert(choice_index(choices(ROW_RATE, host(PL_WIN, 100), "60"), "50") == 1);
    c = choices(ROW_CONTRAST, w, "0.95"); assert(c[1].raw == "0.95" && c[2].raw.empty());
    c = choices(ROW_GRADE, w, DS_RAW_OWN_LUT); assert(c.back().label == "Own file");
    assert(gauge_of(0, 9) == 0.0f && gauge_of(8, 9) == 1.0f);
}

static void rates()
{
    /* PLAY.bat :auto_fps */
    assert(auto_rate(60, false) == 60 && auto_rate(59, false) == 60 && auto_rate(120, false) == 60 && auto_rate(144, false) == 72 && auto_rate(143, false) == 72);
    assert(auto_rate(165, false) == 55 && auto_rate(100, false) == 50 && auto_rate(99, false) == 50 && auto_rate(75, false) == 75 && auto_rate(144, true) == 60);
    Rate r = rate_of("30", host(PL_WIN));
    assert(!r.sixty && r.vblank_hz == 60 && r.clock_pct == 100 && r.interval == 1 && r.pace == 0.85);
    r = rate_of("60", host(PL_WIN));      assert(r.sixty && r.vblank_hz == 120 && r.clock_pct == 200 && r.max_fps == 60 && r.interval == 1);
    r = rate_of("60", host(PL_WIN, 144, true)); assert(r.interval == 0);
    r = rate_of("50", host(PL_WIN, 100)); assert(r.vblank_hz == 100 && r.clock_pct == 167 && r.interval == 2 && r.pace == 0);
    r = rate_of("72", host(PL_WIN, 143)); assert(r.vblank_hz == 144 && r.clock_pct == 200 && r.max_fps == 72 && r.interval == 2);
    r = rate_of("unlimited", host(PL_WIN)); assert(r.vblank_hz == 480 && r.max_fps == 240 && r.interval == 0);
    r = rate_of("60", host(PL_LINUX));    assert(r.sixty && r.interval == -1 && r.pace < 0);
    const Vars v = rate_vars("30", host(PL_WIN));
    assert(get(v, "DES_60FPS").empty() && get(v, "PS3_VBLANK_HZ").empty() && get(v, "PS3_CLOCK_SCALE").empty() && get(v, "DES_FPS") == "30" && get(v, "LD_PRESENT_PACE") == "0.85");
    assert(rate_vars("40", host(PL_ANDROID)).size() == 1);
    /* what the variables of a rate say is that rate again */
    for (const char* t : { "30", "50", "60", "72", "unlimited" }) {
        M m; put(m, rate_vars(t, host(PL_WIN, 144)));
        const Rate a = rate_of(t, host(PL_WIN, 144)), b = rate_from_env(host(PL_WIN, 144), env_of(m));
        assert(a.sixty == b.sixty && a.vblank_hz == b.vblank_hz && a.clock_pct == b.clock_pct && a.max_fps == b.max_fps && a.interval == b.interval && a.pace == b.pace);
    }
}

/* PLAY.bat from "if DES_FPS is empty" to the VRR lines, for DES_FPS = asked ("" = auto) on a screen. Its blocks of set lines
 * are read from the file; :auto_fps and :custom_fps are written out here a second time, and their formulas looked up. */
static M play_bat(const std::string& bat, std::string fps, int refresh, bool vrr)
{
    M m = { { "LD_PRESENT_PACE", "0.85" } };
    if (fps.empty()) {
        int n = 60;
        if (!vrr && refresh % 60 && (refresh + 1) % 60) {
            if (refresh >= 95 && refresh <= 105) n = 50;
            else {
                int best = 0;
                for (int pass = 0; pass < 2 && !best; pass++) for (int k = 1; k <= 5; k++) {
                    const int r = refresh + pass;
                    if (r % k == 0 && r / k >= 45 && r / k <= 75 && r / k > best) best = r / k;
                }
                if (best) n = best;
            }
        }
        fps = std::to_string(n);
    }
    m["DES_FPS"] = fps;
    const std::string head = "if \"%DES_FPS%\"==\"" + fps + "\" (\n";
    const size_t at = bat.find(head);
    if (at != std::string::npos) {
        const std::string b = bat.substr(at + head.size(), bat.find("\n)", at) - at - head.size() + 1);
        for (size_t i = 0; (i = b.find("set \"", i)) != std::string::npos;) {
            const size_t eq = b.find('=', i), q = b.find('"', eq);
            m[b.substr(i + 5, eq - i - 5)] = b.substr(eq + 1, q - eq - 1);
            i = q;
        }
    } else if (fps != "30") {
        const int n = atoi(fps.c_str());
        assert(n >= 31 && n <= 240);
        int clock = (n * 100 + 15) / 30; if (clock > 200) clock = 200;
        int iv = 0;
        if ((refresh + 1) / n >= 1 && (refresh + 1) % n == 0) iv = (refresh + 1) / n;
        if (refresh / n >= 1 && refresh % n == 0) iv = refresh / n;
        m["DES_60FPS"] = "1"; m["PS3_VBLANK_HZ"] = std::to_string(n * 2); m["PS3_CLOCK_SCALE"] = std::to_string(clock);
        if (n > 60) m["DES_MAX_FPS"] = fps;
        m["LD_PRESENT_PACE"] = "0"; m["LD_PRESENT_INTERVAL"] = std::to_string(iv);
    }
    if (vrr && fps == "60") m["LD_PRESENT_INTERVAL"] = "0";
    return m;
}
static void play_bat_rates()
{
    const std::string bat = tree_file("PLAY.bat");
    for (const char* t : { "if \"%DES_FPS%\"==\"60\" (", "if \"%DES_FPS%\"==\"50\" (", "if \"%DES_FPS%\"==\"unlimited\" (", "PS3_VBLANK_HZ=N*2\"",
                           "PS3_CLOCK_SCALE=(N*100+15)/30\"", "GTR 200 set \"PS3_CLOCK_SCALE=200\"", "if %N% GTR 60 set \"DES_MAX_FPS=%N%\"",
                           "if \"%DES_FPS%\"==\"60\" set \"LD_PRESENT_INTERVAL=0\"", "GEQ 95 if %DES_REFRESH% LEQ 105 (set \"DES_FPS=50\"",
                           "if %AT_N% LSS 45", "if %AT_N% GTR 75", "for %%K in (1 2 3 4 5)", "K=DES_REFRESH/N, RMD=DES_REFRESH %% N, K2=(DES_REFRESH+1)/N" })
        if (bat.find(t) == std::string::npos) { fprintf(stderr, "PLAY.bat changed: \"%s\" is gone\n", t); assert(0); }
    const auto check = [&](const std::string& asked, int refresh, bool vrr) {
        const Host h = host(PL_WIN, refresh, vrr);
        const M want = play_bat(bat, asked, refresh, vrr);
        const std::string raw = asked.empty() ? DS_RAW_AUTO : asked;
        M got; put(got, rate_vars(raw, h));
        const Rate a = rate_from_env(h, env_of(want)), b = rate_from_env(h, env_of(got)), c = rate_of(raw, h);
        if (got["DES_FPS"] != want.at("DES_FPS")) { fprintf(stderr, "rate %s at %d Hz\n", raw.c_str(), refresh); assert(0); }
        for (const Rate& x : { b, c }) if (a.sixty != x.sixty || a.vblank_hz != x.vblank_hz || a.clock_pct != x.clock_pct || a.max_fps != x.max_fps || a.interval != x.interval || a.pace != x.pace) {
            fprintf(stderr, "rate %s at %d Hz, VRR %d: the numbers differ from PLAY.bat\n", raw.c_str(), refresh, vrr); assert(0); }
    };
    for (int refresh = 30; refresh <= 500; refresh++) for (int vrr = 0; vrr < 2; vrr++) {
        for (const char* t : { "", "30", "50", "60", "unlimited" }) check(t, refresh, vrr != 0);
        if (refresh % 5 == 0 || refresh % 12 == 11) for (int n = 31; n <= 240; n++) check(std::to_string(n), refresh, vrr != 0);
    }
}

/* The steps of the launcher (launcher_ini.rs PICS and RES) are the rows' values, neither more nor less, and its defaults theirs. */
static std::vector<std::string> rust_values(const std::string& s)      /* None, Some("x"), ... */
{
    std::vector<std::string> v;
    for (size_t i = 0; i < s.size(); i++) {
        if (s.compare(i, 4, "None") == 0) { v.push_back(""); i += 3; }
        else if (s.compare(i, 6, "Some(\"") == 0) { const size_t q = s.find('"', i + 6); v.push_back(s.substr(i + 6, q - i - 6)); i = q; }
    }
    return v;
}
static void launcher_steps()
{
    const std::string rs = tree_file("mac/launcher/src-tauri/src/launcher_ini.rs");
    const Host w = host(PL_WIN);
    const auto compare = [&](RowId id, const std::vector<std::string>& theirs) {
        std::set<std::string> a, b;
        for (const std::string& t : theirs) { a.insert(canon(id, w, t)); }
        const Row& r = row_of(id, PL_WIN);
        for (int i = 0; i < r.n; i++) if (r.choices[i].pl & PL_WIN) b.insert(r.choices[i].raw);
        if (a != b || a.size() != theirs.size()) { fprintf(stderr, "%s: the launcher has other steps\n", r.var); assert(0); }
    };
    size_t at = rs.find("pub const PICS"); assert(at != std::string::npos);
    const size_t end = rs.find("\n];", at);
    int seen = 0;
    while ((at = rs.find("\n    (\"", at)) != std::string::npos && at < end) {
        const size_t v0 = rs.find("\", \"", at) + 4, v1 = rs.find('"', v0), l0 = rs.find("&[", v1), l1 = rs.find(']', l0);
        const RowId id = row_by_var(rs.substr(v0, v1 - v0), PL_WIN);
        const std::vector<std::string> vals = rust_values(rs.substr(l0, l1 - l0));
        at = l1;
        if (id == ROW_NONE) continue;                  /* window size, upscaling, screen shape: only in the launcher */
        seen++;
        compare(id, vals);
        assert(canon(id, w, vals[(size_t)atoi(rs.c_str() + l1 + 2)]) == default_raw(id, w));
    }
    assert(seen == 10);
    at = rs.find("\nconst RES:"); assert(at != std::string::npos);
    std::vector<std::string> res = rust_values(rs.substr(at, rs.find("\n];", at) - at));
    assert(res.size() == 8);
    compare(ROW_RESOLUTION, res);
}

static void file()
{
    const File f = parse_file("\xEF\xBB\xBF# c\r\npid=77\r\nPS3_AA=fxaa;\r\nDES_RES_SCALE=2;;new;1.5\r\nFUTURE=a;b;c;d\r\nbroken\r\nNOWAS=1\r\nBAD KEY=1;2\r\nPS3_AA=smaa;\r\n");
    assert(f.pid == 77 && f.lines.size() == 3 && f.lines[0].value == "smaa" && f.lines[0].was.empty() && f.lines[1].mark == MARK_NEW && f.lines[1].prev == "1.5");
    const std::string t = write_file(f);
    assert(write_file(parse_file(t)) == t && t.find("\r") == std::string::npos && t.find("DES_RES_SCALE=2;;new;1.5\n") != std::string::npos);
    assert(parse_file("").lines.empty() && parse_file("pid=-5").pid == 0);
}

static void start()
{
    const Host w = host(PL_WIN);
    M m = { { "PS3_AA", "fxaa" } };
    File f = parse_file("PS3_AA=smaa;fxaa\nPS3_SHARPEN=0.50;0.25\nDES_EASY=1;0\nODD=1;2\n");
    StartResult r = start_rule(f, w, env_of(m), false);
    assert(r.applied.size() == 2 && get(r.vars, "PS3_AA") == "smaa" && get(r.vars, "DES_EASY") == "1");
    assert(r.save && f.lines.size() == 3 && !find_line(f, "PS3_SHARPEN") && find_line(f, "ODD"));      /* the launcher's was changed: it wins */
    /* rate: "auto" stays auto though the resolved number moved with the screen */
    m = { { "DES_FPS_ASKED", "auto" }, { "DES_FPS", "72" } };
    f = parse_file("DES_FPS=30;auto\n");
    r = start_rule(f, w, env_of(m), false);
    assert(!r.save && get(r.vars, "DES_FPS") == "30" && get(r.vars, "DES_60FPS").empty());
    m["DES_FPS_ASKED"] = "60"; r = start_rule(f, w, env_of(m), false); assert(r.vars.empty() && f.lines.empty());
    /* set by hand: untouched */
    m = { { "LD_RES_SCALE", "3" } }; f = parse_file("DES_RES_SCALE=2;\n"); r = start_rule(f, w, env_of(m), false);
    assert(r.vars.empty() && !r.save && f.lines.size() == 1 && running_raw(ROW_RESOLUTION, w, env_of(m)) == "3");
    /* the player's own LUT file */
    m = { { "PS3_LUT", "my.cube" } }; assert(launcher_raw(ROW_GRADE, w, env_of(m)) == "file");
    f = parse_file("PS3_LUT_PRESET=warm;file\n"); r = start_rule(f, w, env_of(m), false);
    assert(get(r.vars, "PS3_LUT_PRESET") == "warm" && get(r.vars, "PS3_LUT").empty());
    m = {}; assert(get(vars_of(ROW_FULLSCREEN, host(PL_LINUX), "1"), "PS3RECOMP_VK_FULLSCREEN") == "1");
}

/* The launcher's choice "Auto" on two screens: the menu's change holds, also after a change of screen, and so does going back. */
static void start_auto()
{
    for (const int hz : { 100, 144 }) {
        const Host h = host(PL_WIN, hz);
        const std::string own = hz == 100 ? "50" : "72";
        M m = { { "DES_FPS_ASKED", "auto" } };
        put(m, rate_vars("auto", h));
        assert(m["DES_FPS"] == own && launcher_raw(ROW_RATE, h, env_of(m)) == "auto" && running_raw(ROW_RATE, h, env_of(m)) == own);
        File f;
        assert(player_change(f, h, ROW_RATE, "30", "auto", own, own) && write_file(f).find("DES_FPS=30;auto\n") != std::string::npos);
        for (const int next : { hz, 60, 144 }) {      /* the same launcher, perhaps another screen */
            const Host n = host(PL_WIN, next);
            M e = { { "DES_FPS_ASKED", "auto" } }; put(e, rate_vars("auto", n));
            const StartResult r = start_rule(f, n, env_of(e), false);
            assert(!r.save && r.applied.size() == 1); put(e, r.vars);
            assert(running_raw(ROW_RATE, n, env_of(e)) == "30" && !rate_from_env(n, env_of(e)).sixty && e["LD_PRESENT_INTERVAL"] == "1");
        }
        /* started at 30: the launcher's own rate stays in the list, and choosing it takes the line away */
        const std::vector<Item> c = choices(ROW_RATE, h, std::vector<std::string>{ "30", own });
        assert(c[(size_t)choice_index(c, own)].raw == own);
        assert(player_change(f, h, ROW_RATE, own, "auto", own, "30") && f.lines.empty());
        /* a launcher at 60: Reset asks for auto, which the next start works out */
        assert(player_change(f, h, ROW_RATE, "auto", "60", "60", "60"));
        M e = { { "DES_FPS_ASKED", "60" } }; put(e, rate_vars("60", h));
        const StartResult r = start_rule(f, h, env_of(e), false); put(e, r.vars);
        assert(e["DES_FPS"] == own && rate_from_env(h, env_of(e)).vblank_hz == atoi(own.c_str()) * 2);
    }
}

/* One process, the same file twice: the second pass sees the first one's values and takes them for the launcher's. That is why
 * ds_settings_boot counts once (Android calls it before des.ini, boot_main.cpp on the desktop). With the launcher's own
 * environment the rule can run as often as it likes. */
static void twice()
{
    const Host a = host(PL_ANDROID);
    const M launcher = { { "PS3_AA", "fxaa" } };
    const char* text = "PS3_AA=smaa;fxaa\n";
    M m = launcher;
    File f = parse_file(text);
    put(m, start_rule(f, a, env_of(m), false).vars);
    assert(m["PS3_AA"] == "smaa" && f.lines.size() == 1);
    File g = f;
    const StartResult r = start_rule(g, a, env_of(m), false);
    assert(r.vars.empty() && g.lines.empty());
    for (int i = 0; i < 3; i++) { const StartResult s = start_rule(f, a, env_of(launcher), false); assert(!s.save && get(s.vars, "PS3_AA") == "smaa"); }
}

/* What every launcher does with the file (model header, section 5), on its own settings. */
static bool launcher_reads(File& f, M& own, const Host& h, bool pid_runs)
{
    if (pid_runs) return false;
    File left; left.pid = f.pid;
    for (const Line& l : f.lines) {
        const RowId id = row_by_var(l.var, h.pl);
        if (id == ROW_NONE || l.mark != MARK_NONE || l.was == DS_RAW_OWN_LUT) { left.lines.push_back(l); continue; }
        if (l.direct || canon(id, h, own[l.var]) == l.was) own[l.var] = l.value;
    }
    f = left;
    return true;
}
static void launcher_during_game()
{
    const Host w = host(PL_WIN);
    M own = { { "PS3_AA", "fxaa" } };                                  /* the launcher's settings */
    File disk;
    /* the game starts, the player picks SMAA, the launcher is opened meanwhile, the player turns it off again */
    const std::string was = launcher_raw(ROW_AA, w, env_of(own));
    player_change(disk, w, ROW_AA, "smaa", was, was, was); disk.pid = 77;
    disk = parse_file(write_file(disk));
    assert(!launcher_reads(disk, own, w, disk.pid == 77) && own["PS3_AA"] == "fxaa" && disk.lines.size() == 1);
    player_change(disk, w, ROW_AA, "", was, was, "smaa");
    player_change(disk, w, ROW_RESOLUTION, "2", "", "", ""); disk.pid = 0;
    assert(launcher_reads(disk, own, w, false) && own["PS3_AA"].empty());
    assert(disk.lines.size() == 1 && disk.lines[0].mark == MARK_NEW && !own.count("DES_RES_SCALE"));      /* a trial stays the game's */
    const StartResult r = start_rule(disk, w, env_of(own), false);
    assert(get(r.vars, "DES_RES_SCALE") == "2" && r.applied.size() == 1);
    assert(!launcher_reads(disk, own, w, true) && trial_ok(disk, w, ROW_RESOLUTION));
    assert(launcher_reads(disk, own, w, false) && own["DES_RES_SCALE"] == "2" && disk.lines.empty());
    /* changed in the launcher after the game: the launcher wins */
    player_change(disk, w, ROW_SHARPEN, "0.50", "", "", ""); own["PS3_SHARPEN"] = "0.25";
    assert(launcher_reads(disk, own, w, false) && own["PS3_SHARPEN"] == "0.25" && disk.lines.empty());
    /* chosen in a game started by hand: the launcher's own setting says nothing about that */
    disk = parse_file("PS3_SHARPEN=0.50;;direct\n");
    assert(launcher_reads(disk, own, w, false) && own["PS3_SHARPEN"] == "0.50" && disk.lines.empty());
    /* taken over: the next start's own value, no line and no trial */
    assert(launcher_raw(ROW_RESOLUTION, w, env_of(own)) == "2" && start_rule(disk, w, env_of(own), false).vars.empty());
}

static void change()
{
    const Host w = host(PL_WIN);
    File f;
    assert(player_change(f, w, ROW_AA, "smaa", "", "", "") && f.lines.size() == 1 && f.lines[0].mark == MARK_NONE);
    assert(!player_change(f, w, ROW_AA, "smaa", "", "", ""));
    assert(player_change(f, w, ROW_AA, "", "", "", "") && f.lines.empty());
    /* rate: back to what "auto" gives removes the line too */
    assert(player_change(f, w, ROW_RATE, "30", "auto", "60", "60") && f.lines[0].was == "auto" && player_change(f, w, ROW_RATE, "60", "auto", "60", "60") && f.lines.empty());
}

static void trials()
{
    const Host w = host(PL_WIN);
    const M m;
    /* 1x -> 2x, the start dies, the next one is back at 1x and says so */
    File f; player_change(f, w, ROW_RESOLUTION, "2", "", "", "");
    assert(f.lines[0].mark == MARK_NEW);
    File g = f;
    StartResult r = start_rule(f, w, env_of(m), false);
    assert(r.save && f.lines[0].mark == MARK_STARTED && get(r.vars, "DES_RES_SCALE") == "2" && !r.ask_hdr);
    f = parse_file(write_file(f)); r = start_rule(f, w, env_of(m), false);
    assert(r.failed.size() == 1 && r.failed[0].tried == "2" && r.failed[0].back.empty() && f.lines.empty() && r.vars.empty());
    /* the same with a good start, and with a second game running */
    r = start_rule(g, w, env_of(m), false); File two = g;
    r = start_rule(two, w, env_of(m), true); assert(r.failed.empty() && get(r.vars, "DES_RES_SCALE") == "2");
    assert(trial_ok(g, w, ROW_RESOLUTION) && g.lines[0].mark == MARK_NONE && !trial_ok(g, w, ROW_RESOLUTION));
    r = start_rule(g, w, env_of(m), false); assert(!r.save && get(r.vars, "DES_RES_SCALE") == "2");
    /* a third value on top goes back to the second, not to the launcher's */
    player_change(g, w, ROW_RESOLUTION, "4", "", "", "2"); assert(g.lines[0].prev == "2" && g.lines[0].was.empty());
    start_rule(g, w, env_of(m), false); r = start_rule(g, w, env_of(m), false);
    assert(r.failed[0].back == "2" && get(r.vars, "DES_RES_SCALE") == "2" && g.lines[0].value == "2" && g.lines[0].mark == MARK_NONE);
    /* HDR */
    File h; player_change(h, w, ROW_HDR, "200", "", "", ""); r = start_rule(h, w, env_of(m), false);
    assert(r.ask_hdr && normal_close(h, w, TRIED_GOOD, TRIED_NOT) && h.lines[0].mark == MARK_NEW);      /* closed before it was on the screen: asked again */
    r = start_rule(h, w, env_of(m), false); File k = h;
    assert(r.ask_hdr && trial_back(h, w, ROW_HDR) && h.lines.empty());
    assert(trial_ok(k, w, ROW_HDR) && !start_rule(k, w, env_of(m), false).ask_hdr);
    player_change(k, w, ROW_HDR, "", "200", "200", "200"); assert(k.lines[0].mark == MARK_NONE);   /* off needs no trial */
    /* the starts that end well in the meantime are no failures: an exit before the title keeps the mark, a normal close clears it */
    File n; player_change(n, w, ROW_RESOLUTION, "3", "", "", ""); start_rule(n, w, env_of(m), false);
    File died = n; assert(normal_close(n, w, TRIED_GOOD, TRIED_NOT) && n.lines[0].mark == MARK_NONE && !normal_close(n, w, TRIED_GOOD, TRIED_NOT));
    r = start_rule(died, w, env_of(m), false); assert(r.failed.size() == 1 && !r.ask_hdr && start_rule(died, w, env_of(m), false).failed.empty());
    assert(easy_help(25).find("25%") != std::string::npos);
    assert(next_note(true, "1x") == "at the next start, now 1x" && next_note(false, "1x") == "at the next start");
}

/* Trials while the game runs: the mark is "started" on disk before the renderer gets the value. */
static void live_trials()
{
    const Host w = host(PL_WIN);
    const M m;
    /* 1x -> 2x, the game dies in the change (or in the first seconds after it): the next start is back at 1x */
    File f; player_change(f, w, ROW_RESOLUTION, "2", "", "", "");
    assert(!trial_ok(f, w, ROW_RESOLUTION) && !trial_later(f, w, ROW_RESOLUTION));                /* not begun */
    assert(trial_begin(f, w, ROW_RESOLUTION) && !trial_begin(f, w, ROW_RESOLUTION) && write_file(f).find("DES_RES_SCALE=2;;started;\n") != std::string::npos);
    File dead = parse_file(write_file(f));
    StartResult r = start_rule(dead, w, env_of(m), false);
    assert(r.failed.size() == 1 && r.failed[0].id == ROW_RESOLUTION && r.failed[0].tried == "2" && r.failed[0].back.empty() && r.vars.empty() && dead.lines.empty());
    const Question q = trial_failed(ROW_RESOLUTION, "2x", "1x");
    assert(q.lines.size() == 3 && q.lines[0] == "Last time the game closed by itself" && q.lines[1] == "with the resolution at 2x." && q.lines[2] == "It is back at 1x." && q.no.empty());
    assert(trial_failed(ROW_HDR, "ON", "OFF").lines[1] == "with HDR output ON.");
    /* it holds: an ordinary line from then on */
    assert(trial_ok(f, w, ROW_RESOLUTION) && !trial_begin(f, w, ROW_RESOLUTION) && f.lines[0].mark == MARK_NONE);
    /* on to 3x and, before that has proved itself, 4x: both go back to 2x */
    player_change(f, w, ROW_RESOLUTION, "3", "", "", "2"); trial_begin(f, w, ROW_RESOLUTION);
    player_change(f, w, ROW_RESOLUTION, "4", "", "", "2"); assert(f.lines[0].mark == MARK_NEW && f.lines[0].prev == "2" && trial_begin(f, w, ROW_RESOLUTION));
    /* back to the good one: no trial */
    player_change(f, w, ROW_RESOLUTION, "2", "", "", "2"); assert(f.lines[0].mark == MARK_NONE && !trial_begin(f, w, ROW_RESOLUTION));
    player_change(f, w, ROW_RESOLUTION, "", "", "", "2"); assert(f.lines.empty() && !trial_begin(f, w, ROW_RESOLUTION));      /* the launcher's own */
    /* closed right after the choice: used means good, not used yet means a trial for the next start, gone wrong means back */
    File a; player_change(a, w, ROW_RESOLUTION, "1.5", "", "", ""); trial_begin(a, w, ROW_RESOLUTION);
    File b = a, c = a;
    assert(normal_close(a, w, TRIED_GOOD, TRIED_NOT) && a.lines[0].mark == MARK_NONE && normal_close(b, w, TRIED_NOT, TRIED_NOT) && b.lines[0].mark == MARK_NEW);
    assert(normal_close(c, w, TRIED_BAD, TRIED_NOT) && c.lines.empty());
    File e; player_change(e, w, ROW_RESOLUTION, "3", "", "", "2"); trial_begin(e, w, ROW_RESOLUTION);
    assert(normal_close(e, w, TRIED_BAD, TRIED_NOT) && e.lines[0].value == "2" && e.lines[0].mark == MARK_NONE && e.lines[0].prev.empty());
    File n; player_change(n, w, ROW_RESOLUTION, "1.5", "", "", ""); assert(!normal_close(n, w, TRIED_BAD, TRIED_BAD) && n.lines[0].mark == MARK_NEW);

    /* HDR: turning it on is a trial, another brightness and off are not */
    File h; player_change(h, w, ROW_HDR, "200", "", "", ""); assert(h.lines[0].mark == MARK_NEW && h.lines[0].prev.empty());
    assert(trial_begin(h, w, ROW_HDR)); File d = h, l = h, s = h;
    assert(normal_close(s, w, TRIED_NOT, TRIED_BAD) && s.lines.empty());      /* closed with the question on the screen: off again */
    player_change(h, w, ROW_HDR, "300", "", "", ""); assert(h.lines[0].mark == MARK_NEW);             /* not kept yet: still one */
    assert(trial_begin(h, w, ROW_HDR) && trial_ok(h, w, ROW_HDR));
    player_change(h, w, ROW_HDR, "120", "", "", "300"); assert(h.lines[0].value == "120" && h.lines[0].mark == MARK_NONE);
    player_change(h, w, ROW_HDR, "", "", "", "120"); assert(h.lines.empty());
    r = start_rule(d, w, env_of(m), false); assert(r.failed.size() == 1 && r.failed[0].back.empty() && !r.ask_hdr && r.vars.empty());
    /* the screen was not in HDR: the next start tries it and asks */
    assert(trial_later(l, w, ROW_HDR) && l.lines[0].mark == MARK_NEW && start_rule(l, w, env_of(m), false).ask_hdr);
    /* turned off in the menu, on in the launcher: on again is the launcher's value, no line */
    File o = parse_file("DES_HDR=;200\n"); assert(player_change(o, w, ROW_HDR, "200", "200", "200", "") && o.lines.empty() && !trial_begin(o, w, ROW_HDR));
    assert(player_change(o, w, ROW_HDR, "", "200", "200", "") && write_file(o).find("DES_HDR=;200\n") != std::string::npos);
    /* a line this run does not use is left alone */
    File i = parse_file("DES_RES_SCALE=2;;new;;direct\n"); Host by_launcher = w; by_launcher.launcher = true;
    const M other = { { "DES_RES_SCALE", "3" } };
    start_rule(i, by_launcher, env_of(other), false); assert(i.lines.size() == 1 && i.lines[0].idle && !trial_begin(i, w, ROW_RESOLUTION));
}

/* The start script's own "auto" (linux/play.sh, Proton: a Deck's 30, and the screen's rate): the game shows, resets to and
 * paces that rate. */
static void proton()
{
    const auto run = [](const char* refresh, const char* own) {
        return M{ { "DES_FPS_ASKED", "auto" }, { "DES_REFRESH", refresh }, { "DES_FPS_AUTO", own }, { "DES_FPS", own } }; };
    M m = run("60", "30");
    Host h = host_from_env(env_of(m), PL_WIN);
    assert(h.auto_fps == 30 && running_raw(ROW_RATE, h, env_of(m)) == "30" && !rate_of(DS_RAW_AUTO, h).sixty && get(rate_vars("auto", h), "DES_FPS") == "30");
    File f;                                                                /* 60 on a Deck can be kept */
    assert(player_change(f, h, ROW_RATE, "60", "auto", "30", "30") && f.lines.size() == 1);
    const StartResult r = start_rule(f, h, env_of(m), false);
    assert(get(r.vars, "DES_FPS") == "60" && get(r.vars, "DES_60FPS") == "1");
    m = run("144", "72"); h = host_from_env(env_of(m), PL_WIN);
    assert(running_raw(ROW_RATE, h, env_of(m)) == "72" && rate_of("72", h).interval == 2);
    m = run("100", "50"); h = host_from_env(env_of(m), PL_WIN);
    assert(choices(ROW_RATE, h, "50")[1].raw == "50" && auto_rate(h) == 50);
    m = run("60", "7"); assert(host_from_env(env_of(m), PL_WIN).auto_fps == 0 && auto_rate(host_from_env(env_of(m), PL_WIN)) == 60);
}

/* Boss rush and co-op lock the play rows: their lines wait for the next normal game. */
static void locked_modes()
{
    const Host w = host(PL_WIN);
    const char* text = "DES_GOD=1;0\nDES_EASY=1;0\nDES_MANA_REGEN=1;0\nDES_OMNIROLL=0;1\nPS3_AA=smaa;\n";
    for (const M& m : { M{ { "DES_BOSS_RUSH", "1" } }, M{ { "DES_COOP", "host" } }, M{ { "DES_COOP", "Join" } }, M{ { "DES_BOSS_RUSH", "1" }, { "DES_GOD", "1" } } }) {
        File f = parse_file(text);
        const std::string before = write_file(f);
        const StartResult r = start_rule(f, w, env_of(m), false);
        assert(!r.save && r.applied.size() == 1 && r.vars.size() == 1 && r.vars[0].first == "PS3_AA" && write_file(f) == before);
    }
    for (const M& m : { M{ { "DES_BOSS_RUSH", "0" } }, M{ { "DES_COOP", "" } } }) {
        File f = parse_file("DES_GOD=1;0\n");
        assert(get(start_rule(f, w, env_of(m), false).vars, "DES_GOD") == "1");
    }
}

/* Held, a direction walks to the end of a list, but turns a switch over only once. */
static void steps()
{
    for (const int dir : { -1, 1 }) for (const int i : { 0, 1 }) assert(step_index(2, i, dir, false) == 1 - i && step_index(2, i, dir, true) == -1);
    assert(step_index(2, 1, 0, false) == 0 && step_index(1, 0, 1, false) == -1 && step_index(0, 0, 0, false) == -1);
    assert(step_index(4, 1, 1, true) == 2 && step_index(4, 3, 1, true) == -1 && step_index(4, 0, -1, false) == -1 && step_index(4, 3, 0, false) == 0);
}

/* 100% against another speed in input.toml (2.0 here, no variable). */
static void mouse()
{
    const Host l = host(PL_LINUX);
    const M none, one = { { "PS3_MOUSE_SENS", "1.00" } };
    File f;
    assert(player_change(f, l, ROW_MOUSE, "1", "1", "2", "2") && write_file(f).find("PS3_MOUSE_SENS=1;1\n") != std::string::npos);
    for (int i = 0; i < 2; i++) { const StartResult r = start_rule(f, l, env_of(none), false); assert(!r.save && get(r.vars, "PS3_MOUSE_SENS") == "1" && f.lines.size() == 1); }
    File g = f;
    assert(player_change(g, l, ROW_MOUSE, "2", "1", "2", "1") && g.lines.empty());                    /* input.toml's again: no line */
    assert(player_change(g, l, ROW_MOUSE, "1.5", "1", "2", "2") && player_change(g, l, ROW_MOUSE, "1", "1", "2", "1.5") && g.lines[0].value == "1");
    assert(start_rule(f, l, env_of(one), false).vars.empty() && f.lines.empty());                    /* the launcher sets it: not needed */
    File h;                                                                                           /* no speed in input.toml: as every row */
    assert(player_change(h, l, ROW_MOUSE, "2", "1", "1", "1") && player_change(h, l, ROW_MOUSE, "1", "1", "1", "2") && h.lines.empty());
}

/* Which kind of start a "was" comes from: a launcher (DES_LAUNCHER=1), or a play script by hand ("direct"). */
static void kinds()
{
    M m;
    Host hand = host_from_env(env_of(m), PL_WIN), la = hand;
    assert(!hand.launcher && host_from_env(env_of(m), PL_ANDROID).launcher);
    m["DES_LAUNCHER"] = "1"; la = host_from_env(env_of(m), PL_WIN); assert(la.launcher);
    const M plain, fxaa = { { "PS3_AA", "fxaa" } }, warm = { { "PS3_AA", "smaa" } };
    File f;
    player_change(f, hand, ROW_AA, "smaa", "", "", ""); player_change(f, hand, ROW_RESOLUTION, "2", "", "", "1.5");
    const std::string t = write_file(f);
    assert(t.find("PS3_AA=smaa;;direct\n") != std::string::npos && t.find("DES_RES_SCALE=2;;new;1.5;direct\n") != std::string::npos);
    assert(write_file(parse_file(t)) == t && parse_file(t).lines[1].prev == "1.5" && parse_file(t).lines[1].direct);
    /* a launcher that says something else: not used, not lost; by hand again: used */
    f = parse_file("PS3_AA=smaa;;direct\n");
    StartResult r = start_rule(f, la, env_of(fxaa), false);
    assert(!r.save && r.vars.empty() && f.lines.size() == 1);
    assert(player_change(f, la, ROW_AA, "", "fxaa", "fxaa", "fxaa") && write_file(f).find("PS3_AA=;fxaa\n") != std::string::npos);   /* chosen in that run: its own was */
    f = parse_file("PS3_AA=smaa;;direct\n");
    assert(get(start_rule(f, hand, env_of(plain), false).vars, "PS3_AA") == "smaa");
    assert(get(start_rule(f, la, env_of(plain), false).vars, "PS3_AA") == "smaa");                    /* the launcher says the same: used */
    r = start_rule(f, hand, env_of(fxaa), false); assert(r.save && f.lines.empty());                  /* changed by hand since: it wins */
    /* the other way round */
    f = parse_file("PS3_AA=;fxaa\nPS3_GRAIN=0.25;0.10\n");
    r = start_rule(f, hand, env_of(plain), false); assert(!r.save && r.vars.empty() && f.lines.size() == 2);
    r = start_rule(f, la, env_of(warm), false); assert(r.save && f.lines.empty());
    /* a trial that this start does not use is neither passed nor failed by it */
    f = parse_file("DES_RES_SCALE=2;;started;;direct\nDES_HDR=200;;started;;direct\n");
    r = start_rule(f, la, env_of(M{ { "DES_RES_SCALE", "3" }, { "DES_HDR", "300" } }), false);
    assert(r.failed.empty() && !r.ask_hdr && !trial_ok(f, la, ROW_RESOLUTION) && !trial_back(f, la, ROW_HDR) && !normal_close(f, la, TRIED_GOOD, TRIED_NOT) && f.lines[0].mark == MARK_STARTED);
}

/* settings_start_cases.txt, the table the launchers are tested with too. Every start twice: the second one, with the file the
 * first one left, does the same (a trial's second start is another story: trials()). */
static void cases()
{
    const std::string t = tree_file("mac/tests/settings_start_cases.txt");
    const auto trim = [](std::string s) { while (!s.empty() && s.back() == ' ') s.pop_back(); return s.substr(std::min(s.size(), s.find_first_not_of(' '))); };
    const auto off = [](const std::string& s) { return s == "off" ? std::string() : s; };
    const auto line_of = [](const File& f) { const std::string s = write_file(f); const size_t a = s.find("PS3_AA="); return a == std::string::npos ? std::string("gone") : s.substr(a + 7, s.find('\n', a) - a - 7); };
    int n = 0;
    for (size_t at = 0; at < t.size();) {
        const size_t end = std::min(t.size(), t.find('\n', at));
        const std::string row = t.substr(at, end - at);
        at = end + 1;
        if (row.empty() || row[0] == '#') continue;
        std::vector<std::string> c;
        for (size_t a = 0;;) { const size_t b = row.find('|', a); c.push_back(trim(row.substr(a, b == std::string::npos ? b : b - a))); if (b == std::string::npos) break; a = b + 1; }
        assert(c.size() == 10);
        n++;
        for (const Platform p : { PL_WIN, PL_LINUX, PL_MAC, PL_ANDROID }) {
            const auto start = [&](const std::string& line, bool launcher, const std::string& own, std::string* left) {
                M m; if (!own.empty()) m["PS3_AA"] = own;
                if (launcher) m["DES_LAUNCHER"] = "1";
                File f = parse_file(line == "gone" ? "" : "PS3_AA=" + line + "\n");
                put(m, start_rule(f, host_from_env(env_of(m), p), env_of(m), false).vars);
                *left = line_of(f);
                return m["PS3_AA"];
            };
            for (const bool launcher : { true, false }) {
                if (!launcher && p == PL_ANDROID) continue;                /* no start by hand there */
                const std::string own = off(launcher ? c[1] : c[2]), uses = off(launcher ? c[3] : c[5]), want = launcher ? c[4] : c[6];
                std::string left, again;
                const bool ok = start(c[0], launcher, own, &left) == uses && left == (want == "=" ? c[0] : want);
                if (!ok) fprintf(stderr, "case \"%s\", %s: left \"%s\"\n", c[0].c_str(), launcher ? "launcher" : "by hand", left.c_str());
                assert(ok);
                if (left.find(";started") == std::string::npos) assert(start(left, launcher, own, &again) == uses && again == left);
            }
            M own; if (c[1] != "off") own["PS3_AA"] = c[1];
            File f = parse_file("PS3_AA=" + c[0] + "\n");
            const Host h = host(p);
            for (int k = 0; k < 2; k++) {
                launcher_reads(f, own, h, false);
                assert(own["PS3_AA"] == off(c[7]) && line_of(f) == (c[8] == "=" ? c[0] : c[8]));
            }
            std::string left;
            assert(start(line_of(f), true, own["PS3_AA"], &left) == off(c[9]));
        }
    }
    assert(n >= 20);
}

int main()
{
    cases(); proton(); locked_modes(); steps(); mouse(); kinds();
    rows(); values(); rates(); play_bat_rates(); launcher_steps(); file(); start(); start_auto(); twice(); launcher_during_game(); change(); trials(); live_trials();
    printf("settings model ok\n");
    return 0;
}
