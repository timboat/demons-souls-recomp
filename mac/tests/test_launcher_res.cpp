// Tests for project/launcher/launcher_res.h: the Windows launcher's resolution table, the launcher.ini load/save
// rules (res_id / res_q / res_scale, old and new launchers), the picture options and the environment they make.
// The header has no Win32 in it, so this builds anywhere:
//   c++ -std=c++17 -Wall -Wextra -I project/launcher mac/tests/test_launcher_res.cpp -o test_launcher_res
#include "launcher_res.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
#define CHECK_EQ(a, b) do { long long x_ = (long long)(a), y_ = (long long)(b); if (x_ != y_) { \
    std::printf("FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, x_, y_); ++g_fail; } } while (0)

using namespace lres;

static bool same(const wchar_t* a, const wchar_t* b) { return (!a || !b) ? a == b : std::wcscmp(a, b) == 0; }
static int idx(const wchar_t* id) { return res_index_of_id(id); }

// "what the old launcher (fix 108) did": res_index over {4,5,6,8,12,16}, 0 if none
static int old_launcher_index(int q) {
    static const int Q[] = {4, 5, 6, 8, 12, 16};
    int b = 0;
    for (int i = 0; i < 6; i++) if (Q[i] <= q) b = i;
    return b;
}

static void table() {
    CHECK_EQ(RES_COUNT, 8);
    CHECK(same(RES[0].id, L"360p"));
    CHECK(same(RES[1].id, L"480p"));
    CHECK_EQ(RES_1X, 2);
    CHECK(same(RES[RES_1X].id, L"1x"));
    CHECK(RES[RES_1X].env == nullptr);   // 1x = DES_RES_SCALE unset
    // the new entries come first, then exactly the old six in the old order
    const wchar_t* ids[] = {L"360p", L"480p", L"1x", L"1.25x", L"1.5x", L"2x", L"3x", L"4x"};
    for (int i = 0; i < RES_COUNT; i++) CHECK(same(RES[i].id, ids[i]));
    // labels
    CHECK(same(RES[0].label, L"360p  640x360"));
    CHECK(same(RES[1].label, L"480p  854x480"));
    CHECK(same(RES[2].label, L"1x  1280x720"));
    CHECK(same(RES[7].label, L"4x  5120x2880"));
    // every env of the new entries is a NUMBER an old atof() reads as less than 1 (-> clamps to 1x), never "480p"
    for (int i = 0; i < RES_1X; i++) {
        CHECK(RES[i].env != nullptr);
        wchar_t* end = nullptr;
        double v = std::wcstod(RES[i].env, &end);
        CHECK(end && *end == 0);
        CHECK(v > 0.4 && v < 1.0);
        CHECK(std::wcsstr(RES[i].env, L"p") == nullptr);
    }
    CHECK(same(RES[0].env, L"0.5"));
    CHECK(same(RES[1].env, L"0.6667"));
    // the old entries' env strings are unchanged
    CHECK(same(RES[3].env, L"1.25")); CHECK(same(RES[4].env, L"1.5")); CHECK(same(RES[5].env, L"2"));
    CHECK(same(RES[6].env, L"3")); CHECK(same(RES[7].env, L"4"));
    // above 1x: env == quarters / 4, and res_scale = the whole part (what fix 108 wrote)
    for (int i = RES_1X; i < RES_COUNT; i++) {
        CHECK_EQ(RES[i].save_scale, RES[i].save_q / 4);
        if (RES[i].env) CHECK(std::wcstod(RES[i].env, nullptr) == RES[i].save_q / 4.0);
    }
    // sub-1x entries keep an older launcher on 1x: res_q=4, res_scale=1
    for (int i = 0; i < RES_1X; i++) { CHECK_EQ(res_save_q(i), 4); CHECK_EQ(res_save_scale(i), 1); }
    CHECK_EQ(res_clamp(-1), 0);
    CHECK_EQ(res_clamp(99), RES_COUNT - 1);
    CHECK(!res_above_1x(0)); CHECK(!res_above_1x(1)); CHECK(!res_above_1x(2)); CHECK(res_above_1x(3)); CHECK(res_above_1x(7));
    CHECK(!res_above_1x(-1)); CHECK(!res_above_1x(8));
}

static void ids() {
    CHECK_EQ(idx(L"360p"), 0);
    CHECK_EQ(idx(L"480P"), 1);   // an edited file: any case
    CHECK_EQ(idx(L"1x"), 2);
    CHECK_EQ(idx(L"4x"), 7);
    CHECK_EQ(idx(L""), -1);
    CHECK_EQ(idx(nullptr), -1);
    CHECK_EQ(idx(L"720p"), -1);
    CHECK_EQ(idx(L"5x"), -1);
    CHECK_EQ(idx(L"480"), -1);
    CHECK_EQ(idx(L"1x "), -1);
}

static void quarters() {
    // from 1x up: the largest entry not above q; below 4 is 1x
    CHECK_EQ(res_index_of_q(-5), RES_1X);
    CHECK_EQ(res_index_of_q(0), RES_1X);
    CHECK_EQ(res_index_of_q(3), RES_1X);
    CHECK_EQ(res_index_of_q(4), 2);
    CHECK_EQ(res_index_of_q(5), 3);
    CHECK_EQ(res_index_of_q(6), 4);
    CHECK_EQ(res_index_of_q(7), 4);
    CHECK_EQ(res_index_of_q(8), 5);
    CHECK_EQ(res_index_of_q(11), 5);
    CHECK_EQ(res_index_of_q(12), 6);
    CHECK_EQ(res_index_of_q(16), 7);
    CHECK_EQ(res_index_of_q(1000), 7);
    // same answers as the old launcher's res_index, shifted by the two new entries
    for (int q = 0; q <= 20; q++) CHECK_EQ(res_index_of_q(q), old_launcher_index(q) + RES_1X);
}

static void load() {
    // a fresh install: nothing in the file
    CHECK_EQ(res_load(L"", -1, -1), RES_1X);
    CHECK_EQ(res_load(nullptr, -1, -1), RES_1X);

    // a launcher.ini from before fix 108: res_scale only (1-4, anything outside clamps)
    CHECK_EQ(res_load(L"", -1, 1), 2);
    CHECK_EQ(res_load(L"", -1, 2), 5);
    CHECK_EQ(res_load(L"", -1, 3), 6);
    CHECK_EQ(res_load(L"", -1, 4), 7);
    CHECK_EQ(res_load(L"", -1, 0), 2);
    CHECK_EQ(res_load(L"", -1, 9), 7);

    // fix 108: res_q (with res_scale beside it); res_q wins
    CHECK_EQ(res_load(L"", 4, 1), 2);
    CHECK_EQ(res_load(L"", 5, 1), 3);
    CHECK_EQ(res_load(L"", 6, 1), 4);
    CHECK_EQ(res_load(L"", 8, 2), 5);
    CHECK_EQ(res_load(L"", 12, 3), 6);
    CHECK_EQ(res_load(L"", 16, 4), 7);
    CHECK_EQ(res_load(L"", 8, 1), 5);   // disagreeing res_scale: res_q wins as it always did
    CHECK_EQ(res_load(L"", 0, 4), 2);   // res_q=0 is "a q below 4" = 1x, as before
    for (int q = 0; q <= 20; q++) CHECK_EQ(res_load(L"", q, -1), old_launcher_index(q) + RES_1X);

    // a new launcher.ini: every entry written by save round-trips
    for (int i = 0; i < RES_COUNT; i++)
        CHECK_EQ(res_load(res_save_id(i), res_save_q(i), res_save_scale(i)), i);
    // ... also without the old keys, with only res_q, and with only res_scale where that is unambiguous
    for (int i = 0; i < RES_COUNT; i++) {
        CHECK_EQ(res_load(res_save_id(i), -1, -1), i);
        CHECK_EQ(res_load(res_save_id(i), res_save_q(i), -1), i);
        CHECK_EQ(res_load(res_save_id(i), -1, res_save_scale(i)), i);
    }

    // an older launcher rewrote res_q=4 / res_scale=1 over a stale res_id=480p, then... that is 1x, which also
    // looks like "480p" saved by a new launcher: that case cannot be told apart (documented), 480p stays.
    CHECK_EQ(res_load(L"480p", 4, 1), 1);
    // but an older launcher choosing anything above 1x disagrees with the stale id: res_q wins
    CHECK_EQ(res_load(L"480p", 8, 2), 5);
    CHECK_EQ(res_load(L"360p", 6, 1), 4);
    CHECK_EQ(res_load(L"360p", 16, 4), 7);
    CHECK_EQ(res_load(L"2x", 4, 1), 2);    // 2x was chosen, then an older launcher saved 1x
    CHECK_EQ(res_load(L"2x", 5, 1), 3);
    CHECK_EQ(res_load(L"1.5x", 12, 3), 6);
    CHECK_EQ(res_load(L"4x", 12, 3), 6);
    // only res_scale beside a stale id (res_q removed by hand)
    CHECK_EQ(res_load(L"480p", -1, 3), 6);
    CHECK_EQ(res_load(L"2x", -1, 3), 6);
    CHECK_EQ(res_load(L"2x", -1, 2), 5);

    // unknown ids are ignored: res_q, then res_scale, then 1x
    CHECK_EQ(res_load(L"720p", -1, -1), RES_1X);
    CHECK_EQ(res_load(L"bogus", 8, 2), 5);
    CHECK_EQ(res_load(L"bogus", -1, 3), 6);
    CHECK_EQ(res_load(L"5x", 16, 4), 7);
    CHECK_EQ(res_load(L"8k", 4, 1), 2);
}

static void save_values() {
    CHECK(same(res_save_id(0), L"360p"));
    CHECK(same(res_save_id(1), L"480p"));
    CHECK(same(res_save_id(2), L"1x"));
    CHECK(same(res_save_id(4), L"1.5x"));
    CHECK_EQ(res_save_q(0), 4); CHECK_EQ(res_save_scale(0), 1);
    CHECK_EQ(res_save_q(1), 4); CHECK_EQ(res_save_scale(1), 1);
    CHECK_EQ(res_save_q(2), 4); CHECK_EQ(res_save_scale(2), 1);
    CHECK_EQ(res_save_q(3), 5); CHECK_EQ(res_save_scale(3), 1);
    CHECK_EQ(res_save_q(4), 6); CHECK_EQ(res_save_scale(4), 1);
    CHECK_EQ(res_save_q(5), 8); CHECK_EQ(res_save_scale(5), 2);
    CHECK_EQ(res_save_q(6), 12); CHECK_EQ(res_save_scale(6), 3);
    CHECK_EQ(res_save_q(7), 16); CHECK_EQ(res_save_scale(7), 4);
    // for every entry an OLD launcher reading res_q / res_scale lands on 1x or on the very same entry
    for (int i = 0; i < RES_COUNT; i++) {
        const int oldidx = old_launcher_index(res_save_q(i));
        const int want = i < RES_1X ? RES_1X : i;
        CHECK_EQ(oldidx + RES_1X, want);
        // and the old res_scale-only reader (before fix 108) clamps 1..4 to the whole part
        CHECK(res_save_scale(i) >= 1 && res_save_scale(i) <= 4);
    }
}

static void env() {
    // DES_RES_SCALE
    CHECK(same(res_env(0), L"0.5"));
    CHECK(same(res_env(1), L"0.6667"));
    CHECK(res_env(2) == nullptr);
    CHECK(same(res_env(3), L"1.25"));
    CHECK(same(res_env(7), L"4"));
    CHECK(same(res_env(-4), L"0.5"));   // out of range clamps, never reads outside the table
    CHECK(same(res_env(99), L"4"));
    // Sharper shadows: only at 1x and above
    for (int i = 0; i < RES_COUNT; i++) {
        CHECK(res_shadow_env(i, true) == (i > RES_1X));
        CHECK(!res_shadow_env(i, false));
    }
}

static const EnvVar* find(const std::vector<EnvVar>& v, const wchar_t* name) {
    for (const EnvVar& e : v) if (same(e.name, name)) return &e;
    return nullptr;
}

static void pictures() {
    CHECK_EQ(PIC_COUNT, 13);
    CHECK(PIC_COUNT <= 20);   // ID_PIC0 / ID_PIC_LBL0 are 20 apart
    for (int i = 0; i < PIC_COUNT; i++) {
        const PicOpt& p = PICS[i];
        CHECK(p.n >= 2 && p.n <= PIC_MAX_CHOICES);
        CHECK(p.def >= 0 && p.def < p.n);
        CHECK(p.ini && p.label && p.env && p.tip);
        for (int k = 0; k < p.n; k++) CHECK(p.names[k] != nullptr);
        // names are unique, and so are the stored values (a value is how load finds its choice again)
        for (int a = 0; a < p.n; a++)
            for (int b = a + 1; b < p.n; b++) {
                CHECK(!same(p.names[a], p.names[b]));
                CHECK(!(p.vals[a] && p.vals[b] && same(p.vals[a], p.vals[b])));
            }
        // a default choice writes nothing (Vibrance and Contrast keep theirs in the middle of the list)
        CHECK(p.vals[p.def] == nullptr);
        for (int j = 0; j < i; j++) {
            CHECK(!same(PICS[j].ini, p.ini));
            CHECK(!same(PICS[j].env, p.env));
        }
    }
    // the first nine are the ones the launcher has on main (HDR output is the ninth), in the same order
    const wchar_t* oldini[] = {L"pic_aa", L"pic_sharpen", L"pic_vibrance", L"pic_contrast", L"pic_grade", L"pic_vignette",
                               L"pic_grain", L"pic_aniso", L"pic_hdr"};
    const wchar_t* oldenv[] = {L"PS3_AA", L"PS3_SHARPEN", L"PS3_VIBRANCE", L"PS3_CONTRAST", L"PS3_LUT_PRESET",
                               L"PS3_VIGNETTE", L"PS3_GRAIN", L"PS3_ANISO", L"DES_HDR"};
    const int olddef[] = {0, 0, 2, 1, 0, 0, 0, 0, 0};
    for (int i = 0; i < 9; i++) {
        CHECK(same(PICS[i].ini, oldini[i]));
        CHECK(same(PICS[i].env, oldenv[i]));
        CHECK_EQ(PICS[i].def, olddef[i]);
    }

    // the 13th: the true picture shape (DES_SCREEN, NOTES fix 248)
    const PicOpt& sc = PICS[12];
    CHECK(same(sc.ini, L"pic_screen")); CHECK(same(sc.env, L"DES_SCREEN")); CHECK_EQ(sc.def, 0); CHECK_EQ(sc.n, 6);
    CHECK(sc.vals[0] == nullptr); CHECK(same(sc.vals[1], L"4:3")); CHECK(same(sc.vals[5], L"window"));

    // the new three
    const PicOpt& sz = PICS[9];
    const PicOpt& sh = PICS[10];
    const PicOpt& up = PICS[11];
    CHECK(same(sz.env, L"DES_SIZE")); CHECK(same(sh.env, L"DES_ASPECT")); CHECK(same(up.env, L"DES_UPSCALE"));
    CHECK(same(sz.label, L"Window size")); CHECK(same(sh.label, L"Picture shape")); CHECK(same(up.label, L"Upscale filter"));
    CHECK_EQ(sz.def, 0); CHECK_EQ(sh.def, 0); CHECK_EQ(up.def, 0);
    // window sizes: Default (nothing set), the 4:3 family, then 16:9 / 16:10
    const wchar_t* sizes[] = {nullptr, L"640x480", L"800x600", L"960x720", L"1024x768", L"1280x960", L"1440x1080",
                              L"1280x800", L"1600x900", L"1920x1080", L"2560x1440"};
    CHECK_EQ(sz.n, 11);
    for (int k = 0; k < sz.n; k++) {
        CHECK(same(sz.vals[k], sizes[k]));
        if (!sizes[k]) continue;
        unsigned w = 0, h = 0;
        wchar_t x = 0;
        CHECK(std::swscanf(sizes[k], L"%u%lc%u", &w, &x, &h) == 3 && x == L'x' && w >= 320 && h >= 180);
    }
    CHECK(std::wcsstr(sz.names[0], L"Default") != nullptr);
    CHECK(std::wcsstr(sz.names[7], L"Deck") != nullptr);
    CHECK_EQ(sh.n, 3);
    CHECK(same(sh.names[0], L"Letterbox")); CHECK(sh.vals[0] == nullptr);
    CHECK(same(sh.names[1], L"Stretch"));   CHECK(same(sh.vals[1], L"stretch"));
    CHECK(same(sh.names[2], L"Crop"));      CHECK(same(sh.vals[2], L"crop"));
    CHECK_EQ(up.n, 2);
    CHECK(same(up.names[0], L"Smooth"));  CHECK(up.vals[0] == nullptr);
    CHECK(same(up.names[1], L"Nearest")); CHECK(same(up.vals[1], L"nearest"));

    // save / load round trip for every choice of every option, and the stored text
    for (int i = 0; i < PIC_COUNT; i++)
        for (int k = 0; k < PICS[i].n; k++) {
            const wchar_t* t = pic_save_text(i, k);
            CHECK(t != nullptr);
            CHECK(PICS[i].vals[k] ? same(t, PICS[i].vals[k]) : same(t, L"off"));
            CHECK_EQ(pic_load(i, t), k);
        }
    CHECK(same(pic_save_text(9, 0), L"off"));
    CHECK(same(pic_save_text(9, 3), L"960x720"));
    CHECK(same(pic_save_text(10, 2), L"crop"));
    // an old launcher.ini has no pic_size / pic_shape / pic_upscale: the default (nothing set)
    CHECK_EQ(pic_load(9, L""), 0); CHECK_EQ(pic_load(10, nullptr), 0); CHECK_EQ(pic_load(11, L""), 0);
    // a hand-edited file: other case works, junk = the default, and "off" is the unset choice
    CHECK_EQ(pic_load(10, L"STRETCH"), 1);
    CHECK_EQ(pic_load(11, L"Nearest"), 1);
    CHECK_EQ(pic_load(9, L"1920X1080"), 9);
    CHECK_EQ(pic_load(9, L"1920x1081"), 0);
    CHECK_EQ(pic_load(10, L"fill"), 0);
    CHECK_EQ(pic_load(11, L"off"), 0);
    CHECK_EQ(pic_load(2, L"off"), 2);   // Vibrance: "off" is its middle default
    CHECK_EQ(pic_load(2, L"-0.50"), 0);
    CHECK_EQ(pic_load(3, L"1.10"), 2);
    CHECK_EQ(pic_load(2, L"junk"), 2);
    // out-of-range choices clamp
    CHECK_EQ(pic_clamp(9, -3), 0);
    CHECK_EQ(pic_clamp(9, 99), 10);
    CHECK(same(pic_env_value(9, 99), L"2560x1440"));
    CHECK(same(pic_env_value(10, -1), nullptr));
}

static void picture_environment() {
    int pic[PIC_COUNT];
    for (int i = 0; i < PIC_COUNT; i++) pic[i] = PICS[i].def;

    // all defaults: DES_RES_SCALE and every DES_ picture variable are cleared, none is set (the old behaviour)
    std::vector<EnvVar> e = picture_env(RES_1X, false, pic);
    CHECK_EQ((int)e.size(), 5 + PIC_COUNT);
    CHECK(find(e, L"LD_RES_SCALE") && find(e, L"LD_RES_SCALE")->value == nullptr);
    CHECK(find(e, L"DES_RES_SCALE") && find(e, L"DES_RES_SCALE")->value == nullptr);
    CHECK(find(e, L"LD_RES_SCALE_SHADOW") && find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);
    // LD_ASPECT / LD_UPSCALE win over the DES_ ones in the game: always cleared, so a leftover cannot override the boxes
    for (const wchar_t* n : {L"LD_ASPECT", L"LD_UPSCALE", L"DES_SIZE", L"DES_ASPECT", L"DES_UPSCALE"})
        CHECK(find(e, n) && find(e, n)->value == nullptr);
    // vibrance / contrast sit at their own middle default: unset too
    CHECK(find(e, L"PS3_VIBRANCE")->value == nullptr);
    CHECK(find(e, L"PS3_CONTRAST")->value == nullptr);
    for (const EnvVar& v : e) CHECK(v.value == nullptr);

    // 480p with shadows ticked: the number goes out, the shadows variable does not
    e = picture_env(1, true, pic);
    CHECK(same(find(e, L"DES_RES_SCALE")->value, L"0.6667"));
    CHECK(find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);
    CHECK(find(e, L"LD_RES_SCALE")->value == nullptr);
    e = picture_env(0, true, pic);
    CHECK(same(find(e, L"DES_RES_SCALE")->value, L"0.5"));
    CHECK(find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);
    // 2x with shadows
    e = picture_env(5, true, pic);
    CHECK(same(find(e, L"DES_RES_SCALE")->value, L"2"));
    CHECK(same(find(e, L"LD_RES_SCALE_SHADOW")->value, L"1"));
    e = picture_env(5, false, pic);
    CHECK(find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);
    // 1x (and below) with shadows ticked: not exported, as before ("res > 0" was false at 1x)
    e = picture_env(RES_1X, true, pic);
    CHECK(find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);
    e = picture_env(0, true, pic);
    CHECK(find(e, L"LD_RES_SCALE_SHADOW")->value == nullptr);

    // the three new options
    pic[9] = 3; pic[10] = 2; pic[11] = 1;
    e = picture_env(RES_1X, false, pic);
    CHECK(same(find(e, L"DES_SIZE")->value, L"960x720"));
    CHECK(same(find(e, L"DES_ASPECT")->value, L"crop"));
    CHECK(same(find(e, L"DES_UPSCALE")->value, L"nearest"));
    pic[9] = 7; pic[10] = 1; pic[11] = 0;
    e = picture_env(1, false, pic);
    CHECK(same(find(e, L"DES_SIZE")->value, L"1280x800"));
    CHECK(same(find(e, L"DES_ASPECT")->value, L"stretch"));
    CHECK(find(e, L"DES_UPSCALE")->value == nullptr);
    // a bad stored choice clamps instead of reading outside the table
    pic[9] = 200; pic[10] = -7;
    e = picture_env(RES_1X, false, pic);
    CHECK(same(find(e, L"DES_SIZE")->value, L"2560x1440"));
    CHECK(find(e, L"DES_ASPECT")->value == nullptr);
    // names are unique (the launcher applies them in order, before the Extra settings, which win)
    for (size_t a = 0; a < e.size(); a++)
        for (size_t b = a + 1; b < e.size(); b++) CHECK(!same(e[a].name, e[b].name));
}

// The launcher composes: picture_env first, then the language, then the Extra settings last, so an Extra NAME=value
// wins (EnvBlock::set, last write wins). Model that with a plain list to pin the order the header promises.
static void extra_wins() {
    int pic[PIC_COUNT];
    for (int i = 0; i < PIC_COUNT; i++) pic[i] = PICS[i].def;
    pic[9] = 4;   // dropdown: 1024x768
    std::vector<std::pair<std::wstring, std::wstring>> kv;
    for (const EnvVar& v : picture_env(1, false, pic))
        if (v.value) kv.emplace_back(v.name, v.value);
    kv.emplace_back(L"DES_SIZE", L"333x222");   // Extra settings: DES_SIZE=333x222
    std::wstring size, scale;
    for (auto& p : kv) {
        if (p.first == L"DES_SIZE") size = p.second;
        if (p.first == L"DES_RES_SCALE") scale = p.second;
    }
    CHECK(size == L"333x222");
    CHECK(scale == L"0.6667");   // not overridden: the dropdown still decides what Extra does not name
}

int main() {
    table();
    ids();
    quarters();
    load();
    save_values();
    env();
    pictures();
    picture_environment();
    extra_wins();
    if (g_fail) { std::printf("%d check(s) failed\n", g_fail); return 1; }
    std::printf("test_launcher_res: ok\n");
    return 0;
}
