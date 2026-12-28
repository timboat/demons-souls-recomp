/* The look of the in-game Settings menu (ds_settings_ui.h, NOTES 497): layout, drawing, hit test. The places, sizes and
 * colours are those of the game's own Options screen, in 1280 x 720 units; the picture may be larger. Each piece of art and
 * each letter is scaled once per size and kept, so a redraw is little more than copying. */
#include "ds_settings_ui.h"
#include "ds_settings_art.h"
#include <math.h>
#include <string.h>
#include <algorithm>
#include <unordered_map>

namespace setui {
int g_text_smaller, g_text_cut;
namespace {

struct Rgb { int r, g, b; };
const Rgb WHITE = { 255, 255, 255 }, BLACK = { 0, 0, 0 };
const Rgb TEXT = { 218, 186, 153 }, TEXT_OFF = { 110, 102, 88 }, TEXT_NOTE = { 168, 146, 118 };
const Rgb TAB_ON = { 240, 206, 170 }, TAB_OFF = { 150, 128, 105 };
const Rgb CURSOR = { 180, 10, 0 }, GOLD = { 226, 164, 52 }, CREAM = { 232, 222, 196 };
/* the game's text sizes: the height of the font's cell */
const float PX_NOTE = 22, PX_ROW = 24, PX_LINE = 26, PX_TITLE = 32, PX_KEY = 18;

/* ---- scaling ----------------------------------------------------------------------------------------------------
 * One axis: destination texel d covers source position (d + 0.5 - at) / k. Bilinear, or bicubic for letters; a wider filter
 * when it gets smaller. Outside the source: its edge texel (clamp), or nothing. */
struct Axis { std::vector<int> first; std::vector<float> w; int n = 0; };
float kernel(float x, bool cubic)
{
    x = fabsf(x);
    if (!cubic) return x < 1 ? 1 - x : 0;
    return x < 1 ? (1.5f * x - 2.5f) * x * x + 1 : x < 2 ? ((-0.5f * x + 2.5f) * x - 4) * x + 2 : 0;
}
Axis make_axis(int src, int dst, float k, float at, bool cubic, bool clamp)
{
    Axis a;
    const float s = std::max(1.0f, 1.0f / k), r = (cubic ? 2.0f : 1.0f) * s;
    a.n = (int)ceilf(r * 2) + 1;
    a.first.resize(dst); a.w.assign((size_t)dst * a.n, 0.0f);
    for (int d = 0; d < dst; d++) {
        const float c = ((float)d + 0.5f - at) / k;
        const int f0 = (int)floorf(c - r);
        const int f = std::max(0, std::min(f0, src - a.n));      /* all n taps inside; fewer when the source is small */
        float sum = 0;
        for (int i = 0; i <= a.n; i++) sum += kernel(((float)(f0 + i) + 0.5f - c) / s, cubic);
        for (int i = 0; i <= a.n; i++) {
            const float v = kernel(((float)(f0 + i) + 0.5f - c) / s, cubic) / (sum != 0 ? sum : 1);
            int t = f0 + i;
            if (t < 0 || t >= src) { if (!clamp) continue; t = t < 0 ? 0 : src - 1; }
            const int slot = t - f;
            if (slot >= 0 && slot < a.n) a.w[(size_t)d * a.n + slot] += v;
        }
        a.first[d] = f;
    }
    return a;
}
struct Box { int x, y, w, h; };          /* a part of a Pic */
Pic resample(const Pic& s, Box b, int dw, int dh, float kx, float ky, float atx, bool cubic, bool clamp)
{
    Pic o;
    if (!s.ok() || b.w <= 0 || b.h <= 0 || dw <= 0 || dh <= 0) return o;
    o.w = dw; o.h = dh; o.px.resize((size_t)dw * dh * 4);
    if (dw == b.w && dh == b.h && kx == 1 && ky == 1 && atx == 0) {
        for (int y = 0; y < dh; y++) memcpy(&o.px[(size_t)y * dw * 4], &s.px[((size_t)(b.y + y) * s.w + b.x) * 4], (size_t)dw * 4);
        return o;
    }
    const Axis ax = make_axis(b.w, dw, kx, atx, cubic, clamp), ay = make_axis(b.h, dh, ky, 0, cubic, clamp);
    std::vector<float> mid((size_t)dw * b.h * 4);
    for (int y = 0; y < b.h; y++) for (int x = 0; x < dw; x++) {
        float v[4] = { 0, 0, 0, 0 };
        for (int i = 0; i < ax.n && ax.first[x] + i < b.w; i++) {
            const float w = ax.w[(size_t)x * ax.n + i];
            const uint8_t* p = &s.px[((size_t)(b.y + y) * s.w + b.x + ax.first[x] + i) * 4];
            for (int c = 0; c < 4; c++) v[c] += w * p[c];
        }
        memcpy(&mid[((size_t)y * dw + x) * 4], v, sizeof v);
    }
    for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) {
        float v[4] = { 0, 0, 0, 0 };
        for (int i = 0; i < ay.n && ay.first[y] + i < b.h; i++) {
            const float w = ay.w[(size_t)y * ay.n + i];
            const float* p = &mid[((size_t)(ay.first[y] + i) * dw + x) * 4];
            for (int c = 0; c < 4; c++) v[c] += w * p[c];
        }
        const float al = std::min(255.0f, std::max(0.0f, v[3]));
        uint8_t* d = &o.px[((size_t)y * dw + x) * 4];
        for (int c = 0; c < 3; c++) d[c] = (uint8_t)(std::min(al, std::max(0.0f, v[c])) + 0.5f);
        d[3] = (uint8_t)(al + 0.5f);
    }
    return o;
}

/* Scaled pictures by source, part and size. Emptied when the art or the scale changes. */
struct Key {
    const Pic* p; int part, w, h;
    bool operator==(const Key& o) const { return p == o.p && part == o.part && w == o.w && h == o.h; }
};
struct KeyHash { size_t operator()(const Key& k) const { return ((size_t)(uintptr_t)k.p >> 4) * 1000003u ^ (size_t)k.part * 7919u ^ (size_t)k.w << 12 ^ (size_t)k.h; } };
std::unordered_map<Key, Pic, KeyHash> g_scaled;
const Art* g_for_art;
float g_for_scale;
void cache_for(const Art* a, float scale)
{
    if (a == g_for_art && scale == g_for_scale) return;
    g_scaled.clear(); g_for_art = a; g_for_scale = scale;
}

/* ---- the canvas: premultiplied RGBA8, places in menu units ------------------------------------------------------- */
inline int mul(int a, int b) { const int t = a * b + 128; return (t + (t >> 8)) >> 8; }
/* mul() on the four channels of a texel at once; compilers turn loops of it into vector code */
inline uint32_t mul4(uint32_t v, uint32_t k)
{
    uint32_t a = (v & 0x00FF00FFu) * k + 0x00800080u, b = (v >> 8 & 0x00FF00FFu) * k + 0x00800080u;
    a = (a + (a >> 8 & 0x00FF00FFu)) >> 8 & 0x00FF00FFu;
    b = (b + (b >> 8 & 0x00FF00FFu)) & 0xFF00FF00u;
    return a | b;
}
inline uint32_t rgba(int r, int g, int b, int a) { return (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16 | (uint32_t)a << 24; }
/* mem* because the pictures are bytes */
inline uint32_t get4(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline void put4(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

struct Canvas {
    modui::Image& im; float s;
    int px(float v) const { return (int)floorf(v * s + 0.5f); }

    void over(const Pic& p, int x0, int y0, Rgb c = WHITE, int a = 255)
    {
        const int xa = std::max(0, -x0), xe = std::min(p.w, im.w - x0), ye = std::min(p.h, im.h - y0);
        const bool plain = a == 255 && c.r == 255 && c.g == 255 && c.b == 255;
        for (int y = std::max(0, -y0); y < ye; y++) {
            const uint8_t* q = &p.px[((size_t)y * p.w + xa) * 4];
            uint8_t* d = &im.px[((size_t)(y0 + y) * im.w + x0 + xa) * 4];
            if (plain) {         /* colour <= alpha, so nothing can overflow */
                for (int x = 0; x < xe - xa; x++) { const uint32_t v = get4(q + x * 4); put4(d + x * 4, v + mul4(get4(d + x * 4), 255 - (v >> 24))); }
                continue;
            }
            for (int x = xa; x < xe; x++, q += 4, d += 4) {
                if (!q[3]) continue;
                const int r = mul(mul(q[0], c.r), a), g = mul(mul(q[1], c.g), a), b = mul(mul(q[2], c.b), a), al = mul(q[3], a);
                const int k = 255 - al;
                d[0] = (uint8_t)std::min(255, r + mul(d[0], k)); d[1] = (uint8_t)std::min(255, g + mul(d[1], k));
                d[2] = (uint8_t)std::min(255, b + mul(d[2], k)); d[3] = (uint8_t)std::min(255, al + mul(d[3], k));
            }
        }
    }
    /* light on top: the colour grows, what is behind keeps showing (the overlay is blended ONE, 1 - alpha) */
    void add(const Pic& p, int x0, int y0, Rgb c, int a)
    {
        for (int y = std::max(0, -y0); y < std::min(p.h, im.h - y0); y++) for (int x = std::max(0, -x0); x < std::min(p.w, im.w - x0); x++) {
            const uint8_t* q = &p.px[((size_t)y * p.w + x) * 4];
            uint8_t* d = &im.px[((size_t)(y0 + y) * im.w + x0 + x) * 4];
            d[0] = (uint8_t)std::min(255, d[0] + mul(mul(q[0], c.r), a)); d[1] = (uint8_t)std::min(255, d[1] + mul(mul(q[1], c.g), a));
            d[2] = (uint8_t)std::min(255, d[2] + mul(mul(q[2], c.b), a));
        }
    }
    void rect_px(int x0, int y0, int x1, int y1, Rgb c, int a, bool light)
    {
        x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(im.w, x1); y1 = std::min(im.h, y1);
        const int r = mul(c.r, a), g = mul(c.g, a), b = mul(c.b, a);
        const uint32_t v = rgba(r, g, b, a), k = 255 - (uint32_t)a;
        for (int y = y0; y < y1; y++) {
            uint8_t* d = &im.px[((size_t)y * im.w + x0) * 4];
            const int n = x1 - x0;
            if (!light) for (int x = 0; x < n; x++) put4(d + x * 4, v + mul4(get4(d + x * 4), k));
            else for (int x = 0; x < n; x++, d += 4) {
                d[0] = (uint8_t)std::min(255, r + d[0]); d[1] = (uint8_t)std::min(255, g + d[1]); d[2] = (uint8_t)std::min(255, b + d[2]);
            }
        }
    }
    void rect(float x0, float y0, float x1, float y1, Rgb c, int a = 255, bool light = false) { rect_px(px(x0), px(y0), px(x1), px(y1), c, a, light); }
    void hline(float x0, float x1, float y, Rgb c, int a = 255) { rect_px(px(x0), px(y), px(x1), std::max(px(y) + 1, px(y + 1)), c, a, false); }
    void vline(float x, float y0, float y1, Rgb c, int a = 255) { rect_px(px(x), px(y0), std::max(px(x) + 1, px(x + 1)), px(y1), c, a, false); }

    /* any shape: cov(x, y) in menu units, 4 x 4 samples a texel; f -> the colour at a height */
    template <class F> void shape(float x0, float y0, float x1, float y1, Rgb c, int a, F inside)
    {
        for (int y = std::max(0, (int)floorf(y0 * s)); y < std::min(im.h, (int)ceilf(y1 * s)); y++)
            for (int x = std::max(0, (int)floorf(x0 * s)); x < std::min(im.w, (int)ceilf(x1 * s)); x++) {
                int n = 0;
                for (int i = 0; i < 16; i++) n += inside(((float)x + 0.125f + 0.25f * (float)(i & 3)) / s, ((float)y + 0.125f + 0.25f * (float)(i >> 2)) / s) ? 1 : 0;
                if (n) rect_px(x, y, x + 1, y + 1, c, a * n / 16, false);
            }
    }
    void tri(float ax, float ay, float bx, float by, float cx, float cy, Rgb c)
    {
        const float ar = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
        shape(std::min(ax, std::min(bx, cx)), std::min(ay, std::min(by, cy)), std::max(ax, std::max(bx, cx)), std::max(ay, std::max(by, cy)), c, 255,
              [=](float x, float y) {
                  const float u = ((bx - x) * (cy - y) - (cx - x) * (by - y)) / ar, v = ((cx - x) * (ay - y) - (ax - x) * (cy - y)) / ar;
                  return u >= 0 && v >= 0 && u + v <= 1;
              });
    }
    void round_rect(float x0, float y0, float x1, float y1, float r, Rgb c, int a = 255)
    {
        shape(x0, y0, x1, y1, c, a, [=](float x, float y) {
            const float dx = std::max(std::max(x0 + r - x, x - (x1 - r)), 0.0f), dy = std::max(std::max(y0 + r - y, y - (y1 - r)), 0.0f);
            return dx * dx + dy * dy <= r * r;
        });
    }
    void line(float ax, float ay, float bx, float by, float w, Rgb c)
    {
        const float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        shape(std::min(ax, bx) - w, std::min(ay, by) - w, std::max(ax, bx) + w, std::max(ay, by) + w, c, 255, [=](float x, float y) {
            const float t = std::min(1.0f, std::max(0.0f, ((x - ax) * dx + (y - ay) * dy) / l2)), ex = ax + t * dx - x, ey = ay + t * dy - y;
            return ex * ex + ey * ey <= w * w / 4;
        });
    }

    /* A picture stretched into a rectangle. cap > 0: only its middle is stretched downwards, `cap` lines (of a picture
     * `lines` high) at the top and bottom keep their size. false: there is no such picture. */
    bool pic(const Pic& p, float x0, float y0, float x1, float y1, Rgb c = WHITE, int a = 255, bool light = false, float cap = 0, float lines = 0)
    {
        if (!p.ok()) return false;
        const int xa = px(x0), xe = px(x1);
        const auto part = [&](int id, Box b, int ya, int ye) {
            const int w = xe - xa, h = ye - ya;
            if (w <= 0 || h <= 0 || b.h <= 0) return;
            auto it = g_scaled.find(Key{ &p, id, w, h });
            if (it == g_scaled.end())
                it = g_scaled.emplace(Key{ &p, id, w, h }, resample(p, b, w, h, (float)w / (float)b.w, (float)h / (float)b.h, 0, false, true)).first;
            if (light) add(it->second, xa, ya, c, a); else over(it->second, xa, ya, c, a);
        };
        if (cap <= 0 || y1 - y0 <= lines + 0.5f) part(0, Box{ 0, 0, p.w, p.h }, px(y0), px(y1));
        else {
            const int k = (int)(cap * (float)p.h / lines + 0.5f);
            part(1, Box{ 0, 0, p.w, k }, px(y0), px(y0 + cap));
            part(2, Box{ 0, k, p.w, p.h - 2 * k }, px(y0 + cap), px(y1 - cap));
            part(3, Box{ 0, p.h - k, p.w, k }, px(y1 - cap), px(y1));
        }
        return true;
    }
};

/* ---- text ----------------------------------------------------------------------------------------------------------- */
/* UTF-8 -> codes; one above 255 becomes 0, which no font has. */
void codes(const std::string& t, std::vector<int>& out)
{
    out.clear();
    for (size_t i = 0; i < t.size();) {
        const int c = (unsigned char)t[i];
        if (c < 0x80) { out.push_back(c); i++; continue; }
        const int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        out.push_back(n == 2 && c >= 0xC0 && i + 1 < t.size() ? (c & 0x1F) << 6 | ((unsigned char)t[i + 1] & 0x3F) : 0);
        if (out.back() > 255) out.back() = 0;
        i += (size_t)n;
    }
}
/* The first font that has every letter of the text, so that a text is never half in one and half in another. */
const Font* font_for(const std::vector<int>& cs)
{
    const Art* a = art();
    if (!a) return nullptr;
    for (const Font& f : a->fonts) {
        bool all = true;
        for (int c : cs) if (!f.l[c].have && c != ' ') { all = false; break; }
        if (all) return &f;
    }
    return a->fonts.empty() ? nullptr : &a->fonts[0];
}
float advance(const Font& f, int c) { return f.l[c].have ? f.l[c].adv : f.cell * 0.35f; }
std::vector<int> g_codes;
float width(const std::string& t, float size)
{
    codes(t, g_codes);
    const Font* f = font_for(g_codes);
    if (!f) return 0;
    float w = 0;
    for (int c : g_codes) w += advance(*f, c);
    return w * size / f->cell * f->narrow;
}
/* Smaller down to 3/4 of the size, then cut off with dots. */
std::string fit(std::string t, float& size, float maxw)
{
    const float w = width(t, size);
    if (w <= maxw || w <= 0) return t;
    const float k = maxw / w;
    if (k >= 0.75f) { size = floorf(size * k * 4) / 4; g_text_smaller++; return t; }
    g_text_cut++;
    size *= 0.75f;
    while (!t.empty() && width(t + "...", size) > maxw) {
        do t.pop_back(); while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80);
        if (!t.empty() && (unsigned char)t.back() >= 0xC0) t.pop_back();
    }
    return t + "...";
}
enum Align { LEFT, CENTRE, RIGHT };
/* y: the top of the letters' cell. Returns the width. */
float text(Canvas& c, float x, float y, std::string t, float size, Rgb col, Align al = LEFT, float maxw = 0)
{
    if (maxw > 0) { const float was = size; t = fit(std::move(t), size, maxw); y += (was - size) * 0.7f; }    /* same base line */
    const float w = width(t, size);              /* leaves the codes in g_codes */
    const Font* f = font_for(g_codes);
    if (!f) return 0;
    if (al == CENTRE) x -= w / 2;
    if (al == RIGHT) x -= w;
    const float k = size / f->cell * c.s, kx = k * f->narrow;
    const int top = (int)floorf(y * c.s + f->top * k + 0.5f);
    float pen = x * c.s;
    for (int ch : g_codes) {
        const Letter& l = f->l[ch];
        if (l.pic.ok()) {
            const float at = pen + l.pre * kx, fl = floorf(at);
            int q = (int)((at - fl) * 4 + 0.5f), left = (int)fl;
            if (q == 4) { q = 0; left++; }
            const int h = std::max(1, (int)floorf((float)l.pic.h * k + 0.5f));
            const Key key{ &l.pic, 16 + q, (int)(size * 4), h };
            auto it = g_scaled.find(key);
            if (it == g_scaled.end())
                it = g_scaled.emplace(key, resample(l.pic, Box{ 0, 0, l.pic.w, l.pic.h }, (int)ceilf((float)l.pic.w * kx + 0.25f * (float)q) + 1, h,
                                                    kx, (float)h / (float)l.pic.h, 0.25f * (float)q, true, false)).first;
            c.over(it->second, left, top, col);
        }
        pen += advance(*f, ch) * kx;
    }
    return w;
}

/* ---- buttons -------------------------------------------------------------------------------------------------------- */
std::string key_name(const std::string& k)      /* "ESC" -> "Esc" (tools/kbm_icons.py KEY_TEXT) */
{
    static const char* const N[][2] = { { "PGUP", "PgUp" }, { "PGDN", "PgDn" }, { "BACK", "Backspace" }, { "BBACK", "Back" }, { "BFWD", "Fwd" },
        { "LMB", "LMB" }, { "RMB", "RMB" }, { "MMB", "MMB" }, { "MINUS", "-" }, { "EQUALS", "=" }, { "LBRACKET", "[" }, { "RBRACKET", "]" },
        { "BACKSLASH", "\\" }, { "SEMICOLON", ";" }, { "QUOTE", "'" }, { "COMMA", "," }, { "PERIOD", "." }, { "SLASH", "/" }, { "GRAVE", "`" },
        { "RSHIFT", "Shift" }, { "RCTRL", "Ctrl" }, { "RALT", "Alt" } };
    for (const auto& n : N) if (k == n[0]) return n[1];
    std::string s = k;
    if (s.size() > 2) for (size_t i = 1; i < s.size(); i++) if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] + 32);
    return s;
}
void key_plate(Canvas& c, float x0, float y0, float x1, float y1)
{
    c.round_rect(x0, y0, x1, y1, 5, BLACK, 200);
    c.round_rect(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 4, { 120, 120, 126 });
    c.round_rect(x0 + 2, y0 + 2, x1 - 2, y1 - 2, 3.5f, { 26, 26, 29 });
    c.rect(x0 + 4, y0 + 2, x1 - 4, (y0 + y1) / 2, { 58, 58, 62 }, 130);
}
float key_width(const std::string& key) { return std::max(26.0f, width(key_name(key), PX_KEY) + 14); }
/* A key with its name, 26 high; returns its width. */
float draw_key(Canvas& c, float x, float y, const std::string& key)
{
    const float w = key_width(key);
    key_plate(c, x, y, x + w, y + 26);
    text(c, x + w / 2, y + 5, key_name(key), PX_KEY, CREAM, CENTRE);
    return w;
}
int button_set(int device)
{
    const Art* a = art();
    int s = device == DEV_PAD_XBOX ? SET_XBOX : device == DEV_KBM ? SET_KBM : SET_PS;
    if (a && s != SET_KBM && a->force_pad) s = a->force_pad == 2 ? SET_XBOX : SET_PS;
    return s;
}
/* The picture of a pad's button for the device, NULL = draw it by code. An Xbox pad without textures/xbox has the
 * PlayStation pictures, as in the game itself. */
const Pic* button_pic(int set, int id)
{
    const Art* a = art();
    if (!a) return nullptr;
    if (a->btn[set][id].ok()) return &a->btn[set][id];
    if (set == SET_KBM && (id == BTN_UPDOWN || id == BTN_LEFTRIGHT)) return nullptr;
    return a->btn[SET_PS][id].ok() ? &a->btn[SET_PS][id] : nullptr;
}
void draw_button(Canvas& c, int set, int id, float x, float y)     /* 26 x 26 */
{
    if (const Pic* p = button_pic(set, id)) { c.pic(*p, x, y, x + 26, y + 26); return; }
    const float cx = x + 13, cy = y + 13;
    if (id == BTN_UPDOWN || id == BTN_LEFTRIGHT) {
        const bool v = id == BTN_UPDOWN;
        if (set == SET_KBM) for (int i = 0; i < 2; i++) { if (v) key_plate(c, cx - 7, y + 13.0f * (float)i, cx + 7, y + 13.0f * (float)i + 13); else key_plate(c, x + 13.0f * (float)i, cy - 7, x + 13.0f * (float)i + 13, cy + 7); }
        const float o = set == SET_KBM ? 10.0f : 9.0f, i = set == SET_KBM ? 4.0f : 2.0f, w = set == SET_KBM ? 3.5f : 5.0f;
        for (int d = -1; d <= 1; d += 2) {
            const float a = o * (float)d, b = i * (float)d;
            if (v) c.tri(cx, cy + a, cx - w, cy + b, cx + w, cy + b, GOLD); else c.tri(cx + a, cy, cx + b, cy - w, cx + b, cy + w, GOLD);
        }
        return;
    }
    c.round_rect(x + 1, y + 1, x + 25, y + 25, 12, { 74, 74, 78 });
    c.round_rect(x + 2, y + 2, x + 24, y + 24, 11, { 14, 14, 16 });
    if (set == SET_XBOX) {
        text(c, cx, y + 4, id == BTN_CIRCLE ? "B" : "Y", 20, id == BTN_CIRCLE ? Rgb{ 210, 64, 52 } : Rgb{ 232, 190, 52 }, CENTRE);
    } else if (id == BTN_CIRCLE) {
        c.shape(x, y, x + 26, y + 26, { 210, 70, 60 }, 255, [=](float px, float py) { const float d = (px - cx) * (px - cx) + (py - cy) * (py - cy); return d <= 49 && d >= 25; });
    } else {
        const Rgb g = { 70, 180, 150 };
        c.line(cx, cy - 7, cx - 7, cy + 5, 2, g); c.line(cx - 7, cy + 5, cx + 7, cy + 5, 2, g); c.line(cx + 7, cy + 5, cx, cy - 7, 2, g);
    }
}

/* ---- layout, shared by the drawing and the hit test ----------------------------------------------------------------- */
/* Several tabs: the Options screen's rows. One page (Android): fewer rows, higher ones for a finger. */
struct Layout {
    float h = 30, pitch = 37, gap = 13, size = PX_ROW, text_y = 2;
    bool one = false;
    std::vector<float> y;                       /* the rows' tops */
    std::vector<float> tab_x, tab_w;            /* the tabs' texts */
};
const float PLATE_X0 = 285, PLATE_X1 = 555, BOX_X0 = 567, BOX_X1 = 939, FIRST_Y = 154, NOTE_X = 951;
const float TAB_L = 596, TAB_R = 1132, FOOT_Y = 645, FOOT_X = 98, FOOT_R = 1182;

Layout layout(const View& v)
{
    Layout l;
    l.one = v.tabs.size() <= 1;
    if (l.one) { l.h = 48; l.pitch = 58; l.gap = 16; l.size = PX_LINE; l.text_y = 10; }
    float y = FIRST_Y;
    for (size_t i = 0; i < v.rows.size(); i++) {
        if (i && v.rows[i].group != v.rows[i - 1].group) y += l.gap;
        l.y.push_back(y);
        y += l.pitch;
    }
    if (!l.one) {
        float sum = 0;
        for (const std::string& t : v.tabs) { l.tab_w.push_back(width(t, PX_ROW)); sum += l.tab_w.back(); }
        const float gap = (TAB_R - TAB_L - sum) / (float)(v.tabs.size() - 1);
        float x = TAB_L;
        for (float w : l.tab_w) { l.tab_x.push_back(x); x += w + gap; }
    }
    return l;
}

/* The button line. key empty = the button's picture. */
struct Item { HitKind kind; int btn; std::string key, label; float x0, x1; };
std::vector<Item> foot_items(const View& v)
{
    std::vector<Item> f;
    if (v.device == DEV_TOUCH) return f;
    const bool kb = v.device == DEV_KBM;
    f.push_back({ HIT_NONE, BTN_UPDOWN, "", ":Select", 0, 0 });
    f.push_back({ HIT_NONE, BTN_LEFTRIGHT, "", ":Change", 0, 0 });
    f.push_back({ HIT_RESET, BTN_TRIANGLE, kb ? v.keys.reset : "", ":Reset this row", 0, 0 });
    f.push_back({ HIT_CLOSE, BTN_CIRCLE, kb ? v.keys.back : "", ":Close", 0, 0 });
    float x = FOOT_X;
    for (Item& i : f) {
        i.x0 = x;
        x += (i.key.empty() ? 26 : key_width(i.key)) + width(i.label, PX_LINE);
        i.x1 = x;
        x += 10;
    }
    return f;
}

struct Quest { float x0, y0, x1, y1, by, yes, no, bw; };       /* the window, the buttons' tops, left edges and width */
Quest quest(const QuestionView& q)
{
    float w = 456;
    for (const std::string& t : q.lines) w = std::max(w, width(t, PX_LINE));
    w = std::min(w + 64, 1100.0f);
    const float h = std::max(145 + 30 * (float)q.lines.size(), 185.0f);
    Quest r;
    r.x0 = floorf(640 - w / 2); r.x1 = 1280 - r.x0;
    r.y0 = floorf(349.5f - h / 2); r.y1 = r.y0 + h;
    r.by = r.y1 - 62; r.bw = 190;
    r.yes = q.no.empty() ? 545.0f : 434.0f; r.no = 656;
    return r;
}

/* ---- the pieces ----------------------------------------------------------------------------------------------------- */
void plate(Canvas& c, const Art& a, float x0, float y0, float x1, float y1, bool big = false)
{
    if (c.pic(a.pic[big ? PIC_BUTTON : PIC_PLATE], x0, y0, x1, y1, WHITE, 255, false, 5, big ? 40.0f : 30.0f)) return;
    c.rect(x0, y0, x1, y1, { 41, 41, 42 }, 240);
    c.hline(x0, x1, y0, { 98, 99, 99 }); c.vline(x0, y0, y1, { 66, 66, 66 }); c.hline(x0, x1, y1 - 1, { 22, 22, 22 });
}
void light(Canvas& c, float x0, float y0, float x1, float y1, int a = 130) { c.rect(x0, y0, x1, y1, CURSOR, a, true); }

void value_box(Canvas& c, const Art& a, float y, float h, float gauge)
{
    c.rect(BOX_X0, y, BOX_X1, y + h, BLACK, 200);
    if (gauge >= 0) {
        const float x1 = BOX_X0 + (BOX_X1 - BOX_X0) * std::min(1.0f, gauge);
        if (!c.pic(a.pic[PIC_GAUGE], BOX_X0, y, x1, y + h, { 17, 43, 51 }, 240)) {
            const int ya = c.px(y), ye = c.px(y + h);
            for (int i = ya; i < ye; i++) {
                const float t = 0.45f + 0.55f * std::max(0.0f, 1 - fabsf((float)(i - ya) / (float)(ye - ya) - 0.3f) * 3);
                c.rect_px(c.px(BOX_X0), i, c.px(x1), i + 1, { (int)(17 * t), (int)(43 * t), (int)(51 * t) }, 240, false);
            }
        }
    }
    if (a.pic[PIC_BOX_L].ok() && a.pic[PIC_BOX_R].ok()) {
        c.pic(a.pic[PIC_BOX_L], BOX_X0, y, BOX_X0 + 232, y + h, WHITE, 255, false, 11, 30);
        c.pic(a.pic[PIC_BOX_R], BOX_X0 + 232, y, BOX_X1, y + h, WHITE, 255, false, 11, 30);
        return;
    }
    const Rgb f = { 74, 66, 54 };
    c.hline(BOX_X0, BOX_X1, y, f); c.hline(BOX_X0, BOX_X1, y + h - 1, f); c.vline(BOX_X0, y, y + h, f); c.vline(BOX_X1 - 1, y, y + h, f);
}
/* Black behind a group's heading, soft at the edges: the game's item icons are bright there. */
void heading_strip(Canvas& c, float y, float h)
{
    const float X0 = 70, X1 = 285, OUT = 6, SIDE = 14, ENDS = 8;      /* as high as the group, the fading edge a little more */
    const auto edge = [](float d, float over) { const float t = std::min(1.0f, std::max(0.0f, d / over)); return t * t * (3 - 2 * t); };
    const float y0 = y - OUT, y1 = y + h + OUT;
    for (int j = std::max(0, c.px(y0)); j < std::min(c.im.h, c.px(y1)); j++) {
        const float my = ((float)j + 0.5f) / c.s, v = 150 * edge(std::min(my - y0, y1 - my), ENDS);
        uint8_t* d = &c.im.px[((size_t)j * c.im.w + c.px(X0)) * 4];
        for (int i = c.px(X0); i < c.px(X1); i++, d += 4) {
            const uint32_t k = (uint32_t)(v * edge(((float)i + 0.5f) / c.s - X0, SIDE) + 0.5f);
            put4(d, rgba(0, 0, 0, (int)k) + mul4(get4(d), 255 - k));
        }
    }
}
void group_frame(Canvas& c, const Art& a, float y, float h, const std::string& name)
{
    heading_strip(c, y, h);
    if (a.pic[PIC_GROUP_TOP].ok() && a.pic[PIC_GROUP_SIDE].ok()) {
        c.pic(a.pic[PIC_GROUP_TOP], 78, y, 278, y + 10);
        /* the side line lies flat in the texture: its right end is the top */
        static Pic side; static const Art* of;
        if (of != &a) {
            const Pic& s = a.pic[PIC_GROUP_SIDE];
            side.w = s.h; side.h = s.w; side.px.resize(s.px.size());
            for (int sy = 0; sy < s.h; sy++) for (int sx = 0; sx < s.w; sx++)
                memcpy(&side.px[((size_t)(s.w - 1 - sx) * side.w + sy) * 4], &s.px[((size_t)sy * s.w + sx) * 4], 4);
            of = &a;
        }
        c.pic(side, 276, y + 10, 278, y + h);
    } else { c.hline(78, 278, y, { 98, 99, 99 }); c.vline(276, y, y + h, { 98, 99, 99 }, 160); }
    text(c, 270, y + 10, name, PX_ROW, TEXT, RIGHT, 180);
}
void arrow(Canvas& c, const Art& a, float x, float y, float k, bool left)      /* 16 x 32, k times */
{
    if (c.pic(a.pic[left ? PIC_ARROW_L : PIC_ARROW_R], x, y, x + 16 * k, y + 32 * k)) return;
    const float t = left ? x + 14 * k : x + 2 * k, p = left ? x + 3 * k : x + 13 * k;
    c.tri(t, y + 5 * k, t, y + 27 * k, p, y + 16 * k, GOLD);
}
void bar(Canvas& c, const Art& a, int l, float y, Rgb body, Rgb edge)          /* 35 high */
{
    if (a.pic[l].ok() && a.pic[l + 1].ok()) { c.pic(a.pic[l], 0, y, 767, y + 35); c.pic(a.pic[l + 1], 767, y, 1280, y + 35); return; }
    c.rect(0, y, 1280, y + 35, body); c.hline(0, 1280, y, edge);
}

void header(Canvas& c, const Art& a, const View& v, const Layout& l)
{
    if (a.pic[PIC_HEAD_L].ok() && a.pic[PIC_HEAD_R].ok()) { c.pic(a.pic[PIC_HEAD_L], 0, 0, 1024, 107); c.pic(a.pic[PIC_HEAD_R], 1024, 0, 1280, 107); }
    else {
        const int n = c.px(107);
        for (int y = 0; y < n; y++) { const int g = 30 + 18 * y / n; c.rect_px(0, y, c.im.w, y + 1, { g, g, g }, 255, false); }
        c.hline(0, 1280, 106, { 80, 80, 80 });
    }
    bar(c, a, PIC_HELP_L, 110, { 34, 33, 33 }, { 74, 72, 72 });
    c.pic(a.pic[PIC_ICON], 78, 42, 142, 106);
    text(c, 156, 60, v.title, PX_TITLE, TEXT, LEFT, 300);
    text(c, FOOT_X, 115, v.help, PX_LINE, TEXT, LEFT, 1090);
    if (l.one) return;

    for (int i = 0; i < (int)v.tabs.size(); i++) {
        const float x0 = floorf(l.tab_x[i] - 14), x1 = floorf(l.tab_x[i] + l.tab_w[i] + 14);
        if (i == v.tab && !c.pic(a.pic[PIC_TAB], x0, 30, x1, 107, { 255, 25, 30 }, 150, true)) c.rect(x0, 56, x1, 106, { 180, 20, 14 }, 110, true);
        text(c, l.tab_x[i], 66, v.tabs[i], PX_ROW, i == v.tab ? TAB_ON : TAB_OFF);
    }
    if (v.device == DEV_TOUCH) return;
    const int set = button_set(v.device);
    for (int i = 0; i < 2; i++) {
        const std::string& key = i ? v.keys.tab_next : v.keys.tab_prev;
        if (v.device == DEV_KBM && !key.empty()) { draw_key(c, i ? 1166 : 572 - key_width(key), 66, key); continue; }
        const Pic* p = button_pic(set == SET_KBM ? SET_PS : set, i ? BTN_R1 : BTN_L1);
        if (p) { c.pic(*p, i ? 1166.0f : 540.0f, 63, i ? 1198.0f : 572.0f, 95); continue; }
        text(c, i ? 1168 : 546, 66, set == SET_XBOX ? (i ? "RB" : "LB") : (i ? "R1" : "L1"), PX_ROW, TEXT);
    }
}

void rows(Canvas& c, const Art& a, const View& v, const Layout& l)
{
    for (size_t i = 0; i < v.rows.size(); i++) {           /* the frames of the groups */
        if (v.rows[i].group.empty() || (i && v.rows[i].group == v.rows[i - 1].group)) continue;
        size_t e = i;
        while (e + 1 < v.rows.size() && v.rows[e + 1].group == v.rows[i].group) e++;
        const float y = l.y[i] + (i ? 1.0f : 0.0f);
        group_frame(c, a, y, l.y[e] + l.h + 3 - y, v.rows[i].group);
    }
    for (size_t i = 0; i < v.rows.size(); i++) {
        const RowView& r = v.rows[i];
        const float y = l.y[i];
        const bool sel = (int)i == v.cursor;
        const Rgb col = r.enabled ? TEXT : TEXT_OFF;
        plate(c, a, PLATE_X0, y, PLATE_X1, y + l.h);
        if (sel) light(c, PLATE_X0, y, PLATE_X1, y + l.h, r.enabled ? 130 : 60);
        text(c, PLATE_X0 + 12, y + l.text_y, r.label, l.size, col, LEFT, PLATE_X1 - PLATE_X0 - 20);
        if (!r.value.empty()) {
            value_box(c, a, y, l.h, r.gauge);
            if (r.enabled && (sel || v.device == DEV_TOUCH)) {
                const float k = l.h > 40 ? 1.25f : 1.0f, ay = y + l.h / 2 - 16 * k;
                arrow(c, a, BOX_X0 + 3, ay, k, true); arrow(c, a, BOX_X1 - 3 - 16 * k, ay, k, false);
            }
            text(c, (BOX_X0 + BOX_X1) / 2, y + l.text_y, r.value, l.size, col, CENTRE, BOX_X1 - BOX_X0 - 52);
        }
        if (!r.note.empty()) text(c, NOTE_X, y + l.text_y + 1, r.note, PX_NOTE, TEXT_NOTE, LEFT, 1264 - NOTE_X);
    }
}

void footer(Canvas& c, const Art& a, const View& v)
{
    const std::vector<Item> f = foot_items(v);
    if (f.empty() && v.right.empty()) return;
    bar(c, a, PIC_FOOT_L, FOOT_Y, { 26, 26, 26 }, { 60, 60, 60 });
    const int set = button_set(v.device);
    for (const Item& i : f) {
        float x = i.x0;
        if (!i.key.empty()) x += draw_key(c, x, FOOT_Y + 5, i.key);
        else { draw_button(c, set == SET_KBM && i.kind != HIT_NONE ? SET_PS : set, i.btn, x, FOOT_Y + 4); x += 26; }
        text(c, x, FOOT_Y + 4, i.label, PX_LINE, TEXT);
    }
    text(c, FOOT_R, FOOT_Y + 4, v.right, PX_LINE, TEXT, RIGHT, FOOT_R - (f.empty() ? FOOT_X : f.back().x1 + 14));
}

void question(Canvas& c, const Art& a, const QuestionView& q)
{
    c.rect(0, 0, 1280, 720, BLACK, 110);
    const Quest r = quest(q);
    c.rect(r.x0 + 6, r.y0 + 6, r.x1 - 6, r.y1 - 6, BLACK, a.pic[PIC_MSG].ok() ? 225 : 245);
    if (a.pic[PIC_MSG].ok()) {
        const float xs[4] = { r.x0, r.x0 + 100, r.x1 - 100, r.x1 }, ys[4] = { r.y0, r.y0 + 90, r.y1 - 90, r.y1 };
        for (int i = 0; i < 9; i++) c.pic(a.pic[PIC_MSG + i], xs[i % 3], ys[i / 3], xs[i % 3 + 1], ys[i / 3 + 1]);
    } else {
        const Rgb f = { 74, 66, 54 };
        c.hline(r.x0 + 5, r.x1 - 5, r.y0 + 5, f); c.hline(r.x0 + 5, r.x1 - 5, r.y1 - 6, f);
        c.vline(r.x0 + 5, r.y0 + 5, r.y1 - 5, f); c.vline(r.x1 - 6, r.y0 + 5, r.y1 - 5, f);
    }
    for (size_t i = 0; i < q.lines.size(); i++) text(c, 640, r.y0 + 40 + 30 * (float)i, q.lines[i], PX_LINE, TEXT, CENTRE, r.x1 - r.x0 - 48);
    for (int i = 0; i < (q.no.empty() ? 1 : 2); i++) {
        const float x = i ? r.no : r.yes;
        plate(c, a, x, r.by, x + r.bw, r.by + 36, true);
        if (q.no.empty() || (i == 0) == q.yes_selected) light(c, x, r.by, x + r.bw, r.by + 36);
        text(c, x + r.bw / 2, r.by + 5, i ? q.no : q.yes, PX_LINE, TEXT, CENTRE, r.bw - 16);
    }
}

void start(modui::Image& out, int w, int h, int black)      /* one colour, premultiplied */
{
    out.w = w; out.h = h;
    out.px.resize((size_t)w * h * 4);
    const uint32_t v = rgba(0, 0, 0, std::min(255, std::max(0, black)));
    uint8_t* p = out.px.data();
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) put4(p + i * 4, v);
}
bool in(float x, float y, float x0, float y0, float x1, float y1) { return x >= x0 && x < x1 && y >= y0 && y < y1; }

}   // namespace

bool draw(const View& v, float scale, modui::Image& out)
{
    scale = std::min(1.5f, std::max(0.5f, scale));
    const Art* a = art();
    if (a && a->fonts.empty()) return false;
    start(out, (int)floorf(1280 * scale + 0.5f), (int)floorf(720 * scale + 0.5f), v.backdrop);
    if (!a) return true;                       /* the files are still being read: only the dark backdrop */
    cache_for(a, scale);
    Canvas c{ out, scale };
    const Layout l = layout(v);
    header(c, *a, v, l);
    rows(c, *a, v, l);
    footer(c, *a, v);
    if (v.question.on) question(c, *a, v.question);
    return true;
}

bool draw_hint(int device, const std::string& key, bool hold, float scale, modui::Image& out, Place* at)
{
    const Art* a = art();
    if (!a || a->fonts.empty() || (key.empty() && (device == DEV_TOUCH || device == DEV_KBM))) return false;
    scale = std::min(1.5f, std::max(0.5f, scale));
    cache_for(a, scale);
    const int set = button_set(device);
    const Pic* p = key.empty() ? button_pic(set, BTN_SELECT) : nullptr;
    const std::string name = key.empty() ? (set == SET_XBOX ? "VIEW" : "SELECT") : key;       /* no picture: a plate */
    const float lead = hold ? width("Hold ", PX_LINE) : 0, btn = p ? 112 : key_width(name);
    const float w = ceilf(lead + btn + width(":Settings", PX_LINE)) + 4;
    start(out, (int)ceilf(w * scale), (int)floorf(35 * scale + 0.5f), 0);
    Canvas c{ out, scale };
    float x = 2;
    if (hold) { text(c, x, 4, "Hold", PX_LINE, TEXT); x += lead; }
    if (p) c.pic(*p, x, 4, x + 112, 30); else draw_key(c, x, 5, name);
    text(c, x + btn, 4, ":Settings", PX_LINE, TEXT);
    if (at) { at->cx = (FOOT_R + 2 - w / 2) / 1280; at->bottom = HINT_START_MENU; at->height = 35.0f / 720; }
    return true;
}

Hit hit_test(const View& v, float x, float y)
{
    Hit h;
    if (v.question.on) {
        const Quest q = quest(v.question);
        if (in(x, y, q.yes, q.by - 6, q.yes + q.bw, q.by + 42)) h.kind = HIT_YES;
        else if (!v.question.no.empty() && in(x, y, q.no, q.by - 6, q.no + q.bw, q.by + 42)) h.kind = HIT_NO;
        return h;
    }
    const Layout l = layout(v);
    for (int i = 0; i < (int)v.rows.size(); i++) {
        const float edge = (l.pitch - l.h) / 2;                /* no dead lines between the rows */
        if (!in(x, y, PLATE_X0, l.y[i] - edge, BOX_X1, l.y[i] + l.h + edge)) continue;
        const RowView& r = v.rows[i];
        h.index = i;
        if (x < BOX_X0 || !r.enabled) h.kind = HIT_ROW;        /* a grey row: a click selects it, which shows the reason */
        else if (r.value.empty()) { h.kind = x < PLATE_X1 ? HIT_ROW : HIT_NONE; if (h.kind == HIT_NONE) h.index = -1; }
        else h.kind = x < (BOX_X0 + BOX_X1) / 2 ? HIT_PREV : HIT_NEXT;
        return h;
    }
    for (int i = 0; i < (int)l.tab_x.size(); i++)
        if (in(x, y, l.tab_x[i] - 20, 30, l.tab_x[i] + l.tab_w[i] + 20, 107)) { h.kind = HIT_TAB; h.index = i; return h; }
    for (const Item& i : foot_items(v))
        if (i.kind != HIT_NONE && in(x, y, i.x0 - 4, FOOT_Y, i.x1 + 4, FOOT_Y + 35)) { h.kind = i.kind; return h; }
    return h;
}

}   // namespace setui
