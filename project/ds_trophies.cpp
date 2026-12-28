/* The trophy popup (GitHub request, NOTES fix 227): the game unlocks its own PS3 trophies (sceNpTrophyUnlockTrophy;
 * the runtime saves them to <gamedata>/trophies/<commId>.json), and this shows each new one at the top of the screen
 * for a few seconds, the way the PS3 did: the trophy's icon, its grade and its name, read from the player's own disc
 * (PS3_GAME/TROPDIR/<commId>_00/TROPHY.TRP: TROP.SFM / TROP_<lang>.SFM for the text, TROPnnn.PNG for the icon).
 * The letters are the game's own font: textures/ui_font.bin, which tools/kbm_icons.py makes from the game files
 * during the build (the boss rush timer's bossrush/timer_font.bin is the fallback; without either, no text, the icon
 * and grade colour only).
 *
 * It also awards the Platinum trophy, which on a PS3 the system gives once every other trophy is unlocked (the
 * runtime does not know the grades; the archive does): ps3_trophy_unlock_host.
 *
 * Test: DES_TROPHY_TEST=<seconds>:<id>[,<seconds>:<id>...] shows those trophies' popups at those times after start,
 * without unlocking anything; <seconds>:u<id> unlocks one for real through the runtime (a test copy's saves only). DES_TROPHY_POPUP=0 turns the popup off (unlocks are still saved). */
#include "ds_overlay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifndef _WIN32
#include <strings.h>   // strcasecmp
#endif
#include <string>
#include <vector>
#include <deque>
#include <atomic>
#include <thread>
#include <chrono>
#include <algorithm>

extern "C" void ps3_overlay_image(const void* rgba, int w, int h, float cx, float bottom, float height);
extern "C" const char* ps3_game_sfo_path(void);
extern "C" int ps3_settings_open(unsigned* serial);   /* cellPad.c: the Settings menu is open (NOTES 497) */
extern "C" int ps3_trophy_unlock_host(const char* comm_id, int trophy_id);
extern "C" int ps3_trophy_is_unlocked(const char* comm_id, int trophy_id);
extern "C" void (*volatile g_ps3_trophy_unlocked_hook)(const char* comm_id, int trophy_id);
extern "C" unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp,
                                                int req_comp);
extern "C" void stbi_image_free(void* retval_from_stbi_load);

namespace {
/* A spin lock, not std::mutex (see ds_boss_rush.cpp: the newer STL's mutex fails fast against an older msvcp140). */
struct Spin {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    void lock() { while (f.test_and_set(std::memory_order_acquire)) std::this_thread::yield(); }
    void unlock() { f.clear(std::memory_order_release); }
};
struct Hold {
    Spin& s;
    explicit Hold(Spin& x) : s(x) { s.lock(); }
    ~Hold() { s.unlock(); }
};

// ---- the overlay, shared with the boss rush timer -------------------------------------------------------------
struct OvImage { std::vector<unsigned char> px; int w = 0, h = 0; float cx = 0, bottom = 0, height = 0; };
Spin g_ov_mu;
OvImage g_ov[DS_OV_COUNT];
int g_ov_top = -1;   // whose picture the renderer has, -1 = none
}   // namespace

extern "C" void ds_overlay_image(int owner, const void* rgba, int w, int h, float cx, float bottom, float height)
{
    if (owner < 0 || owner >= DS_OV_COUNT) return;
    Hold l(g_ov_mu);
    OvImage& o = g_ov[owner];
    if (!rgba || w <= 0 || h <= 0) { o.px.clear(); o.w = o.h = 0; }
    else {
        o.px.assign((const unsigned char*)rgba, (const unsigned char*)rgba + (size_t)w * h * 4);
        o.w = w; o.h = h; o.cx = cx; o.bottom = bottom; o.height = height;
    }
    int t = -1;
    for (const int k : {DS_OV_SETTINGS, DS_OV_TROPHY, DS_OV_MODMENU, DS_OV_BOSSRUSH, DS_OV_HINT})
        if (!g_ov[k].px.empty()) { t = k; break; }
    if (t == g_ov_top && t != owner) return;   // hidden under another picture, or nothing to hide: no new upload
    g_ov_top = t;
    if (t < 0) { ps3_overlay_image(nullptr, 0, 0, 0, 0, 0); return; }
    const OvImage& top = g_ov[t];
    ps3_overlay_image(top.px.data(), top.w, top.h, top.cx, top.bottom, top.height);
}

namespace {
// ---- the disc's trophy archive ----------------------------------------------------------------------------------
struct Trophy { int id = -1; char grade = 0; std::string name; std::vector<unsigned char> icon; int iw = 0, ih = 0; };
struct TrophySet { bool tried = false, ok = false; std::string dir_comm; std::vector<Trophy> list; std::vector<unsigned char> trp; };
TrophySet g_set;
Spin g_set_mu;

bool read_file(const std::string& p, std::vector<unsigned char>& out)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    const bool ok = n > 0 && fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}
unsigned be32(const unsigned char* p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
unsigned long long be64(const unsigned char* p) { return (unsigned long long)be32(p) << 32 | be32(p + 4); }

// TRP: 'DCA24D00', +16 entry count, +20 entry size, entries from 0x40: name[32], offset u64, size u64.
bool trp_entry(const std::vector<unsigned char>& d, const char* name, size_t& off, size_t& size)
{
    if (d.size() < 0x40 || be32(d.data()) != 0xDCA24D00u) return false;
    const unsigned count = be32(&d[16]), esz = be32(&d[20]);
    if (esz < 48) return false;
    for (unsigned i = 0; i < count && i < 4096; i++) {
        const size_t o = 0x40 + (size_t)i * esz;
        if (o + 48 > d.size()) break;
        char n[33] = {0};
        memcpy(n, &d[o], 32);
#ifdef _WIN32
        if (_stricmp(n, name)) continue;
#else
        if (strcasecmp(n, name)) continue;
#endif
        const unsigned long long a = be64(&d[o + 32]), s = be64(&d[o + 40]);
        if (a + s > d.size()) return false;
        off = (size_t)a; size = (size_t)s;
        return true;
    }
    return false;
}

std::string unescape(std::string s)
{
    static const char* const from[] = {"&quot;", "&apos;", "&lt;", "&gt;", "&amp;"};
    static const char* const to[] = {"\"", "'", "<", ">", "&"};
    for (int k = 0; k < 5; k++)
        for (size_t i; (i = s.find(from[k])) != std::string::npos;) s.replace(i, strlen(from[k]), to[k]);
    return s;
}
std::string tag(const std::string& s, const char* name)
{
    const std::string o = std::string("<") + name + ">", c = std::string("</") + name + ">";
    const size_t a = s.find(o);
    if (a == std::string::npos) return "";
    const size_t b = s.find(c, a + o.size());
    return b == std::string::npos ? "" : s.substr(a + o.size(), b - a - o.size());
}
std::string attr(const std::string& s, const char* name)
{
    const std::string k = std::string(name) + "=\"";
    const size_t a = s.find(k);
    if (a == std::string::npos) return "";
    const size_t b = s.find('"', a + k.size());
    return b == std::string::npos ? "" : s.substr(a + k.size(), b - a - k.size());
}

// The SFM for the game's language (PS3_LANG, the launcher's Language), else TROP.SFM (English on every disc).
const char* lang_sfm()
{
    const char* l = getenv("PS3_LANG");
    if (!l || strlen(l) < 2) return "TROP.SFM";
    static const struct { const char* code; const char* file; } m[] = {
        {"ja", "TROP_00.SFM"}, {"fr", "TROP_02.SFM"}, {"es", "TROP_03.SFM"}, {"de", "TROP_04.SFM"},
        {"it", "TROP_05.SFM"}, {"nl", "TROP_06.SFM"}, {"pt", "TROP_07.SFM"}, {"ru", "TROP_08.SFM"},
        {"ko", "TROP_09.SFM"}, {"zh", "TROP_11.SFM"}};
    for (const auto& e : m)
        if (!strncmp(l, e.code, 2)) return e.file;
    return "TROP.SFM";
}

std::string game_dir()   // .../PS3_GAME
{
    const char* sfo = ps3_game_sfo_path();
    std::string p = sfo ? sfo : "";
    const size_t cut = p.find_last_of("\\/");
    return cut == std::string::npos ? std::string() : p.substr(0, cut);
}

// The archive of comm_id ("NPWR00881": the folder is NPWR00881_00), or the first one on the disc when comm_id is "".
bool load_set(const char* comm_id)
{
    Hold l(g_set_mu);
    if (g_set.tried) return g_set.ok;
    const std::string gd = game_dir();
    if (gd.empty()) return false;   // before boot: try again later
    g_set.tried = true;
    std::string comm = comm_id && *comm_id ? std::string(comm_id) : std::string();
    if (!comm.empty() && comm.find('_') == std::string::npos) comm += "_00";
    std::vector<std::string> tries;
    if (!comm.empty()) tries.push_back(comm);
    tries.push_back("NPWR00881_00");   // the US / European disc
    for (const std::string& c : tries)
        if (read_file(gd + "/TROPDIR/" + c + "/TROPHY.TRP", g_set.trp)) { g_set.dir_comm = c; break; }
    if (g_set.trp.empty()) {
        fprintf(stderr, "[trophy] no TROPHY.TRP under %s/TROPDIR (%s): no popup text\n", gd.c_str(), comm.c_str());
        return false;
    }
    size_t off = 0, size = 0;
    bool have = trp_entry(g_set.trp, lang_sfm(), off, size) || trp_entry(g_set.trp, "TROP.SFM", off, size);
    if (!have) return false;
    const std::string xml((const char*)&g_set.trp[off], size);
    for (size_t p = xml.find("<trophy "); p != std::string::npos; p = xml.find("<trophy ", p + 8)) {
        const size_t gt = xml.find('>', p), end = xml.find("</trophy>", p);
        if (gt == std::string::npos || end == std::string::npos) break;
        const std::string head = xml.substr(p, gt - p), body = xml.substr(gt, end - gt);
        Trophy t;
        t.id = atoi(attr(head, "id").c_str());
        const std::string g = attr(head, "ttype");
        t.grade = g.empty() ? 'B' : g[0];
        t.name = unescape(tag(body, "name"));
        g_set.list.push_back(std::move(t));
    }
    g_set.ok = !g_set.list.empty();
    fprintf(stderr, "[trophy] %s: %d trophies (%s)\n", g_set.dir_comm.c_str(), (int)g_set.list.size(), lang_sfm());
    return g_set.ok;
}

Trophy* find_trophy(int id)
{
    for (Trophy& t : g_set.list)
        if (t.id == id) return &t;
    return nullptr;
}

void load_icon(Trophy& t)
{
    if (!t.icon.empty()) return;
    char n[32];
    snprintf(n, sizeof n, "TROP%03d.PNG", t.id);
    size_t off = 0, size = 0;
    if (!trp_entry(g_set.trp, n, off, size)) return;
    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(&g_set.trp[off], (int)size, &w, &h, &comp, 4);
    if (!px) return;
    t.icon.assign(px, px + (size_t)w * h * 4);
    t.iw = w; t.ih = h;
    stbi_image_free(px);
}

// ---- the game's font (BRF1: tools/kbm_icons.py ui_font / make_boss_rush.py timer_font) ----------------------------
struct Glyph { int pre = 0, adv = 0, w = 0, h = 0; std::vector<unsigned char> la; };
struct Font { int cell = 0; Glyph g[256]; };
Font g_font;
int g_font_state = 0;

std::string root_dir()   // the port's folder: next to hdd0 (PS3_HDD0_ROOT), else the current folder
{
    const char* h = getenv("PS3_HDD0_ROOT");
    std::string d = h && *h ? std::string(h) : std::string();
    while (!d.empty() && (d.back() == '\\' || d.back() == '/')) d.pop_back();
    const size_t cut = d.find_last_of("\\/");
    return cut == std::string::npos ? std::string(".") : d.substr(0, cut);
}

bool font_load_file(const std::string& p)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    unsigned hdr[3] = {0, 0, 0};
    bool ok = fread(hdr, 4, 3, f) == 3 && hdr[0] == 0x31465242u /* BRF1 */ && hdr[1] < 512 && hdr[2] > 0 && hdr[2] < 512;
    for (unsigned i = 0; ok && i < hdr[1]; i++) {
        int r[5];
        if (fread(r, 4, 5, f) != 5 || r[3] < 0 || r[4] < 0 || r[3] > 1024 || r[4] > 1024) { ok = false; break; }
        Glyph gl;
        gl.pre = r[1]; gl.adv = r[2]; gl.w = r[3]; gl.h = r[4];
        gl.la.resize((size_t)gl.w * gl.h * 2);
        if (!gl.la.empty() && fread(gl.la.data(), 1, gl.la.size(), f) != gl.la.size()) { ok = false; break; }
        if (r[0] > 0 && r[0] < 256) g_font.g[r[0]] = std::move(gl);
    }
    fclose(f);
    if (!ok) return false;
    g_font.cell = (int)hdr[2];
    fprintf(stderr, "[trophy] font %s: %u letters, %d px\n", p.c_str(), hdr[1], g_font.cell);
    return true;
}
bool font_load()
{
    if (g_font_state) return g_font_state > 0;
    const std::string r = root_dir();
    const bool ok = font_load_file(r + "/textures/ui_font.bin") || font_load_file(r + "/bossrush/timer_font.bin");
    g_font_state = ok ? 1 : -1;
    if (!ok) fprintf(stderr, "[trophy] no font (textures/ui_font.bin): the popup shows the icon and grade only\n");
    return ok;
}

// UTF-8 -> Latin-1 code points the font may have (anything above 255 is dropped).
std::vector<int> codes(const std::string& s)
{
    std::vector<int> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        int cp = c, n = 1;
        if (c >= 0xF0) { cp = -1; n = 4; }
        else if (c >= 0xE0) { cp = -1; n = 3; }
        else if (c >= 0xC0 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F); n = 2; }
        if (cp > 0 && cp < 256) out.push_back(cp);
        i += n;
    }
    return out;
}

// ---- drawing ---------------------------------------------------------------------------------------------------
struct Canvas {
    int w, h;
    std::vector<float> rgb, a;   // premultiplied
    Canvas(int W, int H) : w(W), h(H), rgb((size_t)W * H * 3, 0.0f), a((size_t)W * H, 0.0f) {}
    void over(int x, int y, float r, float g, float b, float al)   // straight colour, alpha
    {
        if (x < 0 || y < 0 || x >= w || y >= h || al <= 0.0f) return;
        const size_t i = (size_t)y * w + x;
        const float k = 1.0f - al;
        rgb[i * 3] = rgb[i * 3] * k + r * al;
        rgb[i * 3 + 1] = rgb[i * 3 + 1] * k + g * al;
        rgb[i * 3 + 2] = rgb[i * 3 + 2] * k + b * al;
        a[i] = a[i] * k + al;
    }
};

float text_w(const std::vector<int>& t, float scale)
{
    float x = 0;
    for (int c : t) x += g_font.g[c].adv * scale;
    return x;
}

void draw_text(Canvas& cv, const std::vector<int>& t, float x, float y, float scale, float r, float g, float b)
{
    for (int c : t) {
        const Glyph& gl = g_font.g[c];
        if (gl.w) {
            const int dw = (int)(gl.w * scale + 1), dh = (int)(gl.h * scale + 1);
            for (int dy = 0; dy < dh; dy++)
                for (int dx = 0; dx < dw; dx++) {
                    const float sx = (dx + 0.5f) / scale - 0.5f, sy = (dy + 0.5f) / scale - 0.5f;
                    const int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
                    const float fx = sx - x0, fy = sy - y0;
                    float L = 0, A = 0;
                    for (int k = 0; k < 4; k++) {
                        const int xi = x0 + (k & 1), yi = y0 + (k >> 1);
                        if (xi < 0 || yi < 0 || xi >= gl.w || yi >= gl.h) continue;
                        const float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                        const unsigned char* q = &gl.la[((size_t)yi * gl.w + xi) * 2];
                        L += wgt * q[0] * q[1];
                        A += wgt * q[1];
                    }
                    if (A <= 0.5f) continue;
                    const float lum = L / A / 255.0f;
                    cv.over((int)(x + gl.pre * scale) + dx, (int)y + dy, r * lum, g * lum, b * lum, A / 255.0f);
                }
        }
        x += gl.adv * scale;
    }
}

void grade_colour(char g, float c[3])
{
    switch (g) {
    case 'P': c[0] = 0.70f; c[1] = 0.86f; c[2] = 0.98f; break;   // platinum: pale blue
    case 'G': c[0] = 0.98f; c[1] = 0.80f; c[2] = 0.30f; break;
    case 'S': c[0] = 0.80f; c[1] = 0.82f; c[2] = 0.86f; break;
    default: c[0] = 0.84f; c[1] = 0.55f; c[2] = 0.32f; break;   // bronze
    }
}
const char* grade_name(char g)
{
    return g == 'P' ? "Platinum trophy" : g == 'G' ? "Gold trophy" : g == 'S' ? "Silver trophy" : "Bronze trophy";
}

/* The popup at 2 pixels a unit of a 720-unit-tall screen: a dark plate with a gold edge, the icon on the left, the
 * grade (in its colour) over the name. -> premultiplied RGBA, its size in w / h. */
std::vector<unsigned char> compose(Trophy& t, int& W, int& H)
{
    const float S = 2.0f;
    const float pad = 10, icon = 64, gap = 14, line1 = 15, line2 = 21, tgap = 6;
    const bool txt = font_load();
    const std::vector<int> l1 = codes(grade_name(t.grade)), l2 = codes(t.name.empty() ? "Trophy unlocked" : t.name);
    const float s1 = txt ? line1 * S / g_font.cell : 0, s2 = txt ? line2 * S / g_font.cell : 0;
    float tw = txt ? std::max(text_w(l1, s1), text_w(l2, s2)) / S : 120.0f;
    tw = std::min(tw, 1000.0f - (pad + icon + gap + pad));
    W = (int)((pad + icon + gap + tw + pad + 6) * S);
    W = std::max(W, (int)(300 * S));
    H = (int)((pad + icon + pad) * S);
    Canvas cv(W, H);
    // the plate: near-black at 82%, corners rounded 8 units, a 1-unit gold edge
    const float rad = 8 * S, edge = 1.2f * S;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float cx = std::max(0.0f, std::max(rad - (x + 0.5f), (x + 0.5f) - (W - rad)));
            const float cy = std::max(0.0f, std::max(rad - (y + 0.5f), (y + 0.5f) - (H - rad)));
            const float d = rad - sqrtf(cx * cx + cy * cy);   // distance inside the rounded edge
            const float cov = std::min(1.0f, std::max(0.0f, d + 0.5f));
            if (cov <= 0) continue;
            const float e = std::min(1.0f, std::max(0.0f, edge - d + 0.5f));   // the gold rim
            cv.over(x, y, 0.05f, 0.04f, 0.03f, 0.84f * cov);
            cv.over(x, y, 0.79f, 0.65f, 0.35f, 0.9f * e * cov);
        }
    // the icon, bilinear into icon x icon units
    load_icon(t);
    const int ix = (int)(pad * S), iy = (int)(pad * S), isz = (int)(icon * S);
    if (!t.icon.empty())
        for (int y = 0; y < isz; y++)
            for (int x = 0; x < isz; x++) {
                const float sx = (x + 0.5f) * t.iw / isz - 0.5f, sy = (y + 0.5f) * t.ih / isz - 0.5f;
                const int x0 = std::max(0, (int)floorf(sx)), y0 = std::max(0, (int)floorf(sy));
                const int x1 = std::min(t.iw - 1, x0 + 1), y1 = std::min(t.ih - 1, y0 + 1);
                const float fx = std::min(1.0f, std::max(0.0f, sx - x0)), fy = std::min(1.0f, std::max(0.0f, sy - y0));
                float c[4] = {0, 0, 0, 0};
                const int xs[2] = {x0, x1}, ys[2] = {y0, y1};
                for (int k = 0; k < 4; k++) {
                    const unsigned char* q = &t.icon[((size_t)ys[k >> 1] * t.iw + xs[k & 1]) * 4];
                    const float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                    for (int j = 0; j < 4; j++) c[j] += wgt * q[j];
                }
                cv.over(ix + x, iy + y, c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f);
            }
    else {   // no icon: a square of the grade's colour
        float gc[3];
        grade_colour(t.grade, gc);
        for (int y = 0; y < isz; y++)
            for (int x = 0; x < isz; x++) cv.over(ix + x, iy + y, gc[0] * 0.5f, gc[1] * 0.5f, gc[2] * 0.5f, 1.0f);
    }
    if (txt) {
        float gc[3];
        grade_colour(t.grade, gc);
        const float tx = (pad + icon + gap) * S;
        const float block = (line1 + tgap + line2) * S, top = (H - block) * 0.5f;
        draw_text(cv, l1, tx, top, s1, gc[0], gc[1], gc[2]);
        draw_text(cv, l2, tx, top + (line1 + tgap) * S, s2, 0.93f, 0.89f, 0.78f);
    }
    std::vector<unsigned char> px((size_t)W * H * 4);
    for (size_t i = 0; i < (size_t)W * H; i++) {
        for (int c = 0; c < 3; c++) px[i * 4 + c] = (unsigned char)std::min(255.0f, cv.rgb[i * 3 + c] * 255.0f + 0.5f);
        px[i * 4 + 3] = (unsigned char)std::min(255.0f, cv.a[i] * 255.0f + 0.5f);
    }
    return px;
}

// ---- the popup queue -------------------------------------------------------------------------------------------
Spin g_q_mu;
std::deque<std::pair<std::string, int>> g_q;   // (commId, trophy id)
std::atomic<bool> g_worker{false};

bool popup_on()
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("DES_TROPHY_POPUP"); on = !(e && *e == '0'); }
    return on == 1;
}

// ms of time in which the popup can be seen: the open Settings menu covers it
void sleep_seen(int ms)
{
    while (ms > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); if (!ps3_settings_open(nullptr)) ms -= 100; }
}

void show(const std::string& comm, int id)
{
    if (!load_set(comm.c_str())) return;
    Trophy* t;
    {
        Hold l(g_set_mu);
        t = find_trophy(id);
    }
    if (!t) { fprintf(stderr, "[trophy] #%d is not in the archive\n", id); return; }
    int W = 0, H = 0;
    const std::vector<unsigned char> img = compose(*t, W, H);
    if (W > 2048 || H > 512) return;
    fprintf(stderr, "[trophy] popup: #%d %s (%s)\n", id, t->name.c_str(), grade_name(t->grade));
    const float height = (float)H / 2.0f / 720.0f, bottom = 0.035f + height;
    std::vector<unsigned char> f(img.size());
    auto frame = [&](float k) {   // the picture at k of its opacity (premultiplied: every channel scales)
        for (size_t i = 0; i < img.size(); i++) f[i] = (unsigned char)(img[i] * k + 0.5f);
        ds_overlay_image(DS_OV_TROPHY, f.data(), W, H, 0.5f, bottom, height);
    };
    for (int s = 1; s <= 6; s++) { frame(s / 6.0f); std::this_thread::sleep_for(std::chrono::milliseconds(40)); }
    sleep_seen(5200);
    for (int s = 9; s >= 1; s--) { frame(s / 10.0f); std::this_thread::sleep_for(std::chrono::milliseconds(45)); }
    ds_overlay_image(DS_OV_TROPHY, nullptr, 0, 0, 0, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));   // a gap between two popups
}

void worker()
{
    for (;;) {
        std::pair<std::string, int> next;
        bool have = false;
        {
            Hold l(g_q_mu);
            if (!g_q.empty()) { next = g_q.front(); g_q.pop_front(); have = true; }
        }
        if (have) {
            while (ps3_settings_open(nullptr)) std::this_thread::sleep_for(std::chrono::milliseconds(100));   // after the Settings menu
            show(next.first, next.second);
        }
        else std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void enqueue(const char* comm, int id)
{
    if (!popup_on()) return;
    {
        Hold l(g_q_mu);
        g_q.emplace_back(comm ? comm : "", id);
    }
    bool expected = false;
    if (g_worker.compare_exchange_strong(expected, true)) std::thread(worker).detach();
}

/* The Platinum trophy: once every other trophy is unlocked (on the PS3 the system awards it). */
void maybe_platinum(const char* comm)
{
    int plat = -1;
    std::vector<int> others;
    {
        Hold l(g_set_mu);
        if (!g_set.ok) return;
        for (const Trophy& t : g_set.list) {
            if (t.grade == 'P') plat = t.id;
            else others.push_back(t.id);
        }
    }
    if (plat < 0 || ps3_trophy_is_unlocked(comm, plat) != 0) return;
    for (int id : others)
        if (ps3_trophy_is_unlocked(comm, id) != 1) return;
    fprintf(stderr, "[trophy] every other trophy is unlocked: awarding the Platinum (#%d)\n", plat);
    ps3_trophy_unlock_host(comm, plat);   // calls on_unlock again for it
}

void on_unlock(const char* comm, int id)   // the runtime's hook, on the thread that unlocked it
{
    enqueue(comm, id);
    load_set(comm);
    maybe_platinum(comm);
}

void test_thread(std::string spec)
{
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::pair<double, int>> ev;
    for (const char* p = spec.c_str(); *p;) {
        double s = 0;
        int id = -1, n = 0;
        if (sscanf(p, "%lf:u%d%n", &s, &id, &n) == 2) id |= 0x10000;   // "u": a real unlock (test copies only)
        else if (sscanf(p, "%lf:%d%n", &s, &id, &n) != 2) break;
        ev.emplace_back(s, id);
        p += n;
        if (*p == ',') p++;
    }
    std::sort(ev.begin(), ev.end());
    for (const auto& e : ev) {
        std::this_thread::sleep_until(t0 + std::chrono::milliseconds((long long)(e.first * 1000)));
        if (e.second & 0x10000) {   // through the runtime, as the game's own unlock: saved, hook, Platinum check
            const int id = e.second & 0xFFFF;
            load_set("");
            std::string comm = g_set.dir_comm;
            if (comm.size() > 3 && comm.compare(comm.size() - 3, 3, "_00") == 0) comm.resize(comm.size() - 3);
            fprintf(stderr, "[trophy] DES_TROPHY_TEST: unlocking #%d for real -> %d\n", id,
                    ps3_trophy_unlock_host(comm.c_str(), id));
            continue;
        }
        fprintf(stderr, "[trophy] DES_TROPHY_TEST: popup for #%d (nothing unlocked)\n", e.second);
        enqueue("", e.second);
    }
}

struct Init {
    Init()
    {
        g_ps3_trophy_unlocked_hook = on_unlock;
        const char* t = getenv("DES_TROPHY_TEST");
        if (t && *t) std::thread(test_thread, std::string(t)).detach();
    }
} g_init;
}   // namespace
