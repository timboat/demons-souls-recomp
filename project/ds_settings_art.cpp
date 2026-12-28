/* The game's own menu art and font for the Settings menu, read from the player's files (ds_settings_ui.h, NOTES 497).
 *
 *   MENU/menu.tpf(.dcx)               plates, frames, bars, arrows, icon: PIC_TABLE below. The six textures are the same on
 *                                     every disc and update. A texture that is missing or has another shape (a mod): only
 *                                     its pictures are drawn by code. A larger copy (2x, 3x, 4x) works.
 *   FONT/<release>/dsfont24.ccm, .tpf the letters, and the button pictures of the button line (page DSFont24_1000)
 *   textures/xbox, textures/kbm       the Xbox pad's buttons and the arrow keys, where tools/kbm_icons.py made them
 *   textures/ui_font.bin, font_file   the letters without a game font
 *
 * The .dcx is read before the plain file, as the game does. File names are matched without regard to case. With a
 * translation installed the font comes from its backup folder: the Arabic font has other digits in the place of 0 - 9. */
#include "ds_settings_art.h"
#include "ds_settings_ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <strings.h>
#endif

#if defined(__clang__)
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC                 /* own copies of both: no clash with cellFont.c, ds_modmenu_ui.cpp and cellPngDec.c */
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

namespace setui {
namespace {

using Bytes = std::vector<uint8_t>;

/* ---- files ---------------------------------------------------------------------------------------------------- */
bool same_name(const char* a, const char* b)
{
#ifdef _WIN32
    return _stricmp(a, b) == 0;
#else
    return strcasecmp(a, b) == 0;
#endif
}
std::vector<std::string> list_dir(const std::string& dir)
{
    std::vector<std::string> v;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do v.push_back(fd.cFileName); while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return v;
    while (const dirent* e = readdir(d)) v.push_back(e->d_name);
    closedir(d);
#endif
    return v;
}
/* dir + "/" + rel with the names as the folder has them. An exact name wins. */
std::string real_path(const std::string& dir, const std::string& rel)
{
#ifdef _WIN32
    return dir + "/" + rel;          /* the system does not look at the case */
#else
    std::string p = dir;
    for (size_t at = 0; at <= rel.size();) {
        size_t e = rel.find('/', at);
        if (e == std::string::npos) e = rel.size();
        const std::string part = rel.substr(at, e - at);
        std::string found = part;
        const std::vector<std::string> names = list_dir(p);
        if (std::find(names.begin(), names.end(), part) == names.end())
            for (const std::string& n : names) if (same_name(n.c_str(), part.c_str())) { found = n; break; }
        p += "/" + found;
        at = e + 1;
    }
    return p;
#endif
}
bool read_file(const std::string& path, Bytes& out, size_t limit = 64u << 20)
{
    out.clear();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long n = ftell(f);
        if (n > 0 && (size_t)n <= limit && fseek(f, 0, SEEK_SET) == 0) {
            out.resize((size_t)n);
            if (fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
        }
    }
    fclose(f);
    return !out.empty();
}
bool exists(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (f) fclose(f);
    return f != nullptr;
}

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
float bef(const uint8_t* p) { const uint32_t v = be32(p); float f; memcpy(&f, &v, 4); return f; }
size_t find4(const Bytes& b, const char* tag, size_t from)
{
    const size_t end = std::min(b.size(), from + 0x400);     /* the tags are in the header */
    for (size_t i = from; i + 4 <= end; i++) if (!memcmp(&b[i], tag, 4)) return i;
    return std::string::npos;
}

/* A DCX container (tools/dcx.py): EDGE = blocks of raw deflate with a table, DFLT = one zlib stream. */
bool undcx(const Bytes& in, Bytes& out)
{
    out.clear();
    const size_t none = std::string::npos, n = in.size();
    if (n < 0x40 || memcmp(in.data(), "DCX\0", 4)) return false;
    const size_t dcs = find4(in, "DCS\0", 0), dcp = find4(in, "DCP\0", 0);
    const size_t dca = dcp == none ? none : find4(in, "DCA\0", dcp);
    if (dcs == none || dca == none || dcs + 8 > n || dca + 8 > n) return false;
    const size_t usize = be32(&in[dcs + 4]), body = dca + (size_t)be32(&in[dca + 4]);
    if (!usize || usize > (128u << 20) || body >= n) return false;
    out.resize(usize);
    if (!memcmp(&in[dcp + 4], "DFLT", 4)) {
        const int got = stbi_zlib_decode_buffer((char*)out.data(), (int)usize, (const char*)&in[body], (int)(n - body));
        if (got == (int)usize) return true;
        out.clear(); return false;
    }
    const size_t eg = dca + 8;
    if (memcmp(&in[dcp + 4], "EDGE", 4) || eg + 0x24 > n || memcmp(&in[eg], "EgdT", 4)) { out.clear(); return false; }
    const size_t blocks = be32(&in[eg + 0x1C]);
    size_t at = 0;
    for (size_t i = 0; i < blocks && at < usize; i++) {
        const size_t e = eg + 0x24 + i * 16;
        if (e + 16 > n) break;
        const size_t off = body + be32(&in[e + 4]), size = be32(&in[e + 8]);
        if (off > n || size > n - off) break;
        int got = -1;
        if (be32(&in[e + 12])) got = stbi_zlib_decode_noheader_buffer((char*)&out[at], (int)(usize - at), (const char*)&in[off], (int)size);
        else if (size <= usize - at) { memcpy(&out[at], &in[off], size); got = (int)size; }
        if (got <= 0) break;
        at += (size_t)got;
    }
    if (at != usize) { out.clear(); return false; }
    return true;
}
/* A file of the game: its .dcx when there is one (update 1.04 replaces only that one), else the file itself. */
bool game_file(const std::string& dir, const std::string& rel, Bytes& out)
{
    Bytes raw;
    if (read_file(real_path(dir, rel + ".dcx"), raw) && undcx(raw, out)) return true;
    return read_file(real_path(dir, rel), out);
}
bool has_game_file(const std::string& dir, const std::string& rel)
{
    return exists(real_path(dir, rel + ".dcx")) || exists(real_path(dir, rel));
}

/* ---- textures -------------------------------------------------------------------------------------------------- */
struct Tex { std::string name; int fmt = 0, w = 0, h = 0; const uint8_t* data = nullptr; size_t size = 0; };

/* A PS3 TPF (tools/souls_formats.py Tpf); the entries point into `b`. */
std::vector<Tex> tpf_list(const Bytes& b)
{
    std::vector<Tex> v;
    if (b.size() < 0x10 || memcmp(b.data(), "TPF\0", 4) || b[0x0C] != 2) return v;
    const uint32_t n = be32(&b[8]);
    const size_t step = b[0x0D] ? 32 : 28;
    for (uint32_t i = 0; i < n && 0x10 + (i + 1) * step <= b.size(); i++) {
        const uint8_t* e = &b[0x10 + i * step];
        Tex t;
        const size_t off = be32(e), size = be32(e + 4), name = be32(e + step - 8);
        t.fmt = e[8]; t.w = (int)be16(e + 12); t.h = (int)be16(e + 14);
        if (off <= b.size() && size <= b.size() - off) { t.data = b.data() + off; t.size = size; }
        for (size_t k = name; k < b.size() && b[k] && t.name.size() < 64; k++) t.name += (char)b[k];
        v.push_back(t);     /* also a bad one: the font counts its pages */
    }
    return v;
}
int bc_block(int fmt) { return fmt == 0 || fmt == 1 ? 8 : fmt == 5 || fmt == 6 || fmt == 0x18 ? 16 : 0; }   /* BC1, BC3 */

/* One 4 x 4 block -> premultiplied RGBA. */
void bc_decode(const uint8_t* s, int bytes, uint8_t out[64])
{
    uint8_t al[16];
    memset(al, 255, sizeof al);
    if (bytes == 16) {
        int a[8] = { s[0], s[1] };
        if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[1 + i] = ((7 - i) * a[0] + i * a[1]) / 7;
        else { for (int i = 1; i < 5; i++) a[1 + i] = ((5 - i) * a[0] + i * a[1]) / 5; a[6] = 0; a[7] = 255; }
        uint64_t bits = 0;
        for (int i = 0; i < 6; i++) bits |= (uint64_t)s[2 + i] << (8 * i);
        for (int i = 0; i < 16; i++) al[i] = (uint8_t)a[bits >> (3 * i) & 7];
        s += 8;
    }
    const int c0 = s[0] | s[1] << 8, c1 = s[2] | s[3] << 8;
    int c[4][3];
    const int e[2] = { c0, c1 };
    for (int i = 0; i < 2; i++) { c[i][0] = (e[i] >> 11 & 31) * 255 / 31; c[i][1] = (e[i] >> 5 & 63) * 255 / 63; c[i][2] = (e[i] & 31) * 255 / 31; }
    const bool four = bytes == 16 || c0 > c1;
    for (int k = 0; k < 3; k++) {
        c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
        c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
    }
    const uint32_t ix = (uint32_t)s[4] | (uint32_t)s[5] << 8 | (uint32_t)s[6] << 16 | (uint32_t)s[7] << 24;
    for (int i = 0; i < 16; i++) {
        const int j = ix >> (2 * i) & 3;
        const int a = !four && j == 3 ? 0 : al[i];
        for (int k = 0; k < 3; k++) out[i * 4 + k] = (uint8_t)((c[j][k] * a + 127) / 255);
        out[i * 4 + 3] = (uint8_t)a;
    }
}
/* A rectangle of the texture's largest level; only its blocks are decoded. Empty when it does not fit. */
Pic cut(const Tex& t, int x0, int y0, int x1, int y1)
{
    Pic p;
    const int bytes = bc_block(t.fmt), bw = (t.w + 3) / 4, bh = (t.h + 3) / 4;
    if (!bytes || !t.data || x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > t.w || y1 > t.h || (size_t)bw * bh * bytes > t.size) return p;
    p.w = x1 - x0; p.h = y1 - y0;
    p.px.resize((size_t)p.w * p.h * 4);
    uint8_t b[64];
    for (int by = y0 / 4; by * 4 < y1; by++) for (int bx = x0 / 4; bx * 4 < x1; bx++) {
        bc_decode(t.data + ((size_t)by * bw + bx) * bytes, bytes, b);
        for (int y = std::max(y0, by * 4); y < std::min(y1, by * 4 + 4); y++) for (int x = std::max(x0, bx * 4); x < std::min(x1, bx * 4 + 4); x++)
            memcpy(&p.px[((size_t)(y - y0) * p.w + (x - x0)) * 4], &b[((y - by * 4) * 4 + (x - bx * 4)) * 4], 4);
    }
    return p;
}

struct Rect { int id; const char* tex; int tw, th, x0, y0, x1, y1; };
const Rect PIC_TABLE[] = {
    { PIC_PLATE,      "Menu03_2", 1024, 512,   2, 458,  306, 488 }, { PIC_BUTTON,     "Menu03_2", 1024, 512, 311, 458, 615, 498 },
    { PIC_BOX_L,      "Menu08",   1024, 512, 133, 411,  365, 441 }, { PIC_BOX_R,      "Menu08",   1024, 512, 133, 443, 273, 473 },
    { PIC_GROUP_TOP,  "Menu08",   1024, 512, 121, 391,  365, 403 }, { PIC_GROUP_SIDE, "Menu08",   1024, 512, 241, 406, 364, 408 },
    { PIC_HEAD_L,     "Menu04_2", 1024, 256,   0,   0, 1024, 107 }, { PIC_HEAD_R,     "Menu04_2", 1024, 256,   0, 108, 256, 215 },
    { PIC_HELP_L,     "Menu04_2", 1024, 256, 257, 108, 1024, 143 }, { PIC_HELP_R,     "Menu04_2", 1024, 256, 257, 180, 770, 215 },
    { PIC_FOOT_L,     "Menu04_2", 1024, 256, 257, 144, 1024, 179 }, { PIC_FOOT_R,     "Menu04_2", 1024, 256, 257, 216, 770, 251 },
    { PIC_ARROW_L,    "Menu00",    512, 512, 224,   0,  240,  32 }, { PIC_ARROW_R,    "Menu00",    512, 512, 240,   0, 256,  32 },
    { PIC_GAUGE,      "Menu00",    512, 512,   1,  33,    3,  63 }, { PIC_TAB,        "Menu00",    512, 512, 130, 257, 194, 353 },
    { PIC_L1,         "Menu00",    512, 512, 256,   0,  288,  32 }, { PIC_R1,         "Menu00",    512, 512, 256,  32, 288,  64 },
    { PIC_ICON,       "Menu05",    512, 128, 320,   0,  384,  64 },
    { PIC_MSG + 0, "Menu09", 256, 256, 4,  19, 104, 109 }, { PIC_MSG + 1, "Menu09", 256, 256, 108,  19, 146, 109 }, { PIC_MSG + 2, "Menu09", 256, 256, 150,  19, 250, 109 },
    { PIC_MSG + 3, "Menu09", 256, 256, 4, 113, 104, 135 }, { PIC_MSG + 4, "Menu09", 256, 256, 108, 113, 146, 135 }, { PIC_MSG + 5, "Menu09", 256, 256, 150, 113, 250, 135 },
    { PIC_MSG + 6, "Menu09", 256, 256, 4, 139, 104, 229 }, { PIC_MSG + 7, "Menu09", 256, 256, 108, 139, 146, 229 }, { PIC_MSG + 8, "Menu09", 256, 256, 150, 139, 250, 229 },
};
struct Cell { int id, x0, y0, x1, y1; };
const Cell FONT_CELLS[] = {                          /* page DSFont24_1000, 512 x 512 */
    { BTN_TRIANGLE, 0, 0, 26, 26 }, { BTN_CIRCLE, 52, 0, 78, 26 }, { BTN_LEFTRIGHT, 338, 0, 364, 26 },
    { BTN_UPDOWN, 364, 0, 390, 26 }, { BTN_SELECT, 0, 52, 112, 78 } };
const Cell MENU00_CELLS[] = { { BTN_L1, 256, 0, 288, 32 }, { BTN_R1, 256, 32, 288, 64 } };   /* Menu00, 512 x 512 */

/* How much larger the texture is than the disc's: 1 .. 4, 0 = another shape. */
int times(int w, int h, int tw, int th) { const int k = tw > 0 ? w / tw : 0; return k >= 1 && k <= 4 && w == tw * k && h == th * k ? k : 0; }

int load_menu(const std::string& usr, Art& a)
{
    Bytes b;
    if (!game_file(usr, "MENU/menu.tpf", b)) return 0;
    const std::vector<Tex> t = tpf_list(b);
    int n = 0;
    for (const Rect& r : PIC_TABLE) for (const Tex& x : t) if (same_name(x.name.c_str(), r.tex)) {
        const int k = times(x.w, x.h, r.tw, r.th);
        if (k) a.pic[r.id] = cut(x, r.x0 * k, r.y0 * k, r.x1 * k, r.y1 * k);
        n += a.pic[r.id].ok();
        break;
    }
    for (int i = 0; i < 9; i++) if (!a.pic[PIC_MSG + i].ok()) { for (int k = 0; k < 9; k++) a.pic[PIC_MSG + k] = Pic(); break; }
    a.btn[SET_PS][BTN_L1] = a.pic[PIC_L1]; a.btn[SET_PS][BTN_R1] = a.pic[PIC_R1];
    return n;
}

/* ---- the game's font ------------------------------------------------------------------------------------------- */
/* translations/gamefiles.py release_of, font_dir: the European disc has every other release's folders too. */
std::string font_folder(const std::string& usr)
{
    static const char* const R[4][2] = { { "UK_ENGLISH/", "FONT/EU/" }, { "NA_ENGLISH/", "FONT/NA_ENGLISH/" },
                                         { "ASIA_ENGLISH/", "FONT/ASIA_ENGLISH/" }, { "", "FONT/" } };
    for (const auto& r : R)
        if (has_game_file(usr, std::string("MSG/") + r[0] + "menu.msgbnd") && has_game_file(usr, std::string(r[1]) + "dsfont24.ccm")) return r[1];
    for (const auto& r : R) if (has_game_file(usr, std::string(r[1]) + "dsfont24.ccm")) return r[1];
    return std::string();
}
/* <root>/<translation>_backup, or the one of the game folder next to it (boss rush and mods play a copy of the game). */
std::vector<std::string> backup_dirs(const std::string& root)
{
    std::vector<std::string> v;
    for (const std::string& d : { root, root + "/../game" })
        for (const std::string& n : list_dir(d))
            if (n.size() > 7 && same_name(n.c_str() + n.size() - 7, "_backup")) v.push_back(d + "/" + n);
    return v;
}
/* The Japanese disc's Latin letters are a sixth wider than the others' and stand lower. The boxes are made for the others':
 * such a font is drawn a little smaller and narrower, every text alike, on the same base line. */
void same_measures(Font& f)
{
    float w = 0;
    int foot = 0;                                   /* the first empty line under an H */
    for (const char* c = "Mana Regeneration Roll Any Direction The game does not pause"; *c; c++) w += f.l[(int)*c].have ? f.l[(int)*c].adv : f.cell * 0.35f;
    const Pic& h = f.l['H'].pic;
    for (size_t i = 3; i < h.px.size(); i += 4) if (h.px[i]) foot = (int)(i / 4) / h.w + 1;
    const float usual = 30.2f * f.cell;             /* the American font's */
    if (w <= usual * 1.02f || !foot) return;
    f.narrow = sqrtf(usual / w);
    f.cell /= f.narrow;
    f.top = f.cell * 20 / 26 - (float)foot;
}
bool load_game_font(const std::string& root, const std::string& usr, Art& a)
{
    const std::string dir = font_folder(usr);
    if (dir.empty()) return false;
    Bytes ccm, tpf;
    for (const std::string& b : backup_dirs(root)) {
        if (ccm.empty()) game_file(b, dir + "dsfont24.ccm", ccm);
        if (tpf.empty()) game_file(b, dir + "dsfont24.tpf", tpf);
    }
    if (ccm.empty()) game_file(usr, dir + "dsfont24.ccm", ccm);
    if (tpf.empty()) game_file(usr, dir + "dsfont24.tpf", tpf);
    const std::vector<Tex> page = tpf_list(tpf);

    for (const Tex& t : page) if (same_name(t.name.c_str(), "DSFont24_1000"))
        if (const int k = times(t.w, t.h, 512, 512))
            for (const Cell& c : FONT_CELLS) a.btn[SET_PS][c.id] = cut(t, c.x0 * k, c.y0 * k, c.x1 * k, c.y1 * k);

    /* the letters (tools/kbm_icons.py load_font): groups = first code, last code, first letter; a letter = u1 v1 u2 v2,
     * then pre, width, advance, page as shorts; pre and advance in texels of a 512 page */
    if (ccm.size() < 0x20) return false;
    const size_t ng = be16(&ccm[0x10]), nl = be16(&ccm[0x12]), go = be32(&ccm[0x14]), lo = be32(&ccm[0x18]);
    Font f;
    int n = 0;
    for (size_t i = 0; i < ng && go + 12 * (i + 1) <= ccm.size(); i++) {
        const uint32_t c0 = be32(&ccm[go + 12 * i]), c1 = be32(&ccm[go + 12 * i + 4]), first = be32(&ccm[go + 12 * i + 8]);
        for (uint32_t c = std::max(c0, 32u); c <= c1 && c < 256; c++) {
            const size_t at = lo + 24 * ((size_t)first + (c - c0));
            if ((size_t)first + (c - c0) >= nl || at + 24 > ccm.size()) continue;
            const uint8_t* g = &ccm[at];
            const uint32_t pg = be16(g + 22);
            if (pg >= page.size()) continue;
            const Tex& t = page[pg];
            const float k = (float)t.w / 512.0f;
            Letter& l = f.l[c];
            l.pic = cut(t, (int)lroundf(bef(g) * t.w), (int)lroundf(bef(g + 4) * t.h), (int)lroundf(bef(g + 8) * t.w), (int)lroundf(bef(g + 12) * t.h));
            if (!l.pic.ok()) continue;
            l.have = true;
            l.pre = (int16_t)be16(g + 16) * k; l.adv = (int16_t)be16(g + 20) * k;
            f.cell = std::max(f.cell, (float)l.pic.h);
            n++;
        }
    }
    for (int c = 33; c < 127; c++) if (!f.l[c].have) n = 0;      /* half an alphabet is of no use */
    if (n) { same_measures(f); a.fonts.push_back(std::move(f)); }
    return n > 0;
}

/* ---- the other fonts ------------------------------------------------------------------------------------------- */
bool load_brf1(const std::string& path, Art& a)                  /* ds_trophies.cpp font_load_file has the format */
{
    Bytes b;
    if (!read_file(path, b) || b.size() < 12 || memcmp(b.data(), "BRF1", 4)) return false;
    const auto i32 = [&](size_t at) { int32_t v; memcpy(&v, &b[at], 4); return v; };
    const int n = i32(4), cell = i32(8);
    if (n <= 0 || n > 512 || cell <= 0 || cell > 512) return false;
    Font f;
    f.cell = (float)cell;
    size_t at = 12;
    for (int i = 0; i < n; i++) {
        if (at + 20 > b.size()) return false;
        const int code = i32(at), w = i32(at + 12), h = i32(at + 16);
        const size_t px = at + 20;
        if (w < 0 || h < 0 || w > 1024 || h > 1024 || px + (size_t)w * h * 2 > b.size()) return false;
        if (code >= 32 && code < 256) {
            Letter& l = f.l[code];
            l.have = true; l.pre = (float)i32(at + 4); l.adv = (float)i32(at + 8);
            l.pic.w = h > 0 ? w : 0; l.pic.h = w > 0 ? h : 0;
            l.pic.px.resize((size_t)w * h * 4);
            for (size_t k = 0; k < (size_t)w * h; k++) {
                const int al = b[px + k * 2 + 1];
                memset(&l.pic.px[k * 4], (b[px + k * 2] * al + 127) / 255, 3);
                l.pic.px[k * 4 + 3] = (uint8_t)al;
            }
        }
        at = px + (size_t)w * h * 2;
    }
    same_measures(f);
    a.fonts.push_back(std::move(f));
    return true;
}
/* A TrueType file in the measures of the game's font: cell 26, capitals from line 3 to the base line 20, drawn at twice
 * that size, with a dark edge below and to the right. */
bool load_ttf(const std::string& path, Art& a)
{
    Bytes b;
    if (!read_file(path, b)) return false;
    stbtt_fontinfo fi;
    const int off = stbtt_GetFontOffsetForIndex(b.data(), 0);
    if (off < 0 || !stbtt_InitFont(&fi, b.data(), off)) return false;
    int x0, y0, x1, y1;
    if (!stbtt_GetCodepointBox(&fi, 'H', &x0, &y0, &x1, &y1) || y1 <= 0) return false;
    Font f;
    const int cell = 52, base = 40, edge = 2;
    const float sc = 33.0f / (float)y1;
    f.cell = (float)cell;
    for (int c = 32; c < 256; c++) {
        if (c > 126 && c < 160) continue;
        const int gi = stbtt_FindGlyphIndex(&fi, c);
        if (!gi) continue;
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&fi, gi, &adv, &lsb);
        stbtt_GetGlyphBitmapBox(&fi, gi, sc, sc, &x0, &y0, &x1, &y1);
        Letter& l = f.l[c];
        l.have = true; l.pre = (float)(x0 - 1); l.adv = adv * sc + 1.5f;
        const int gw = x1 - x0, gh = y1 - y0;
        if (gw <= 0 || gh <= 0 || gw > 256 || gh > 256) continue;
        Bytes m((size_t)gw * gh);
        stbtt_MakeGlyphBitmap(&fi, m.data(), gw, gh, gw, sc, sc, gi);
        l.pic.w = gw + edge + 2; l.pic.h = cell;
        l.pic.px.assign((size_t)l.pic.w * cell * 4, 0);
        const auto cov = [&](int x, int y) { return x < 0 || y < 0 || x >= gw || y >= gh ? 0 : (int)m[(size_t)y * gw + x]; };
        for (int y = 0; y < cell; y++) for (int x = 0; x < l.pic.w; x++) {
            const int gx = x - 1, gy = y - base - y0, v = cov(gx, gy);
            int dark = 0;
            for (int d = 0; d <= edge; d++) dark = std::max(dark, std::max(cov(gx - d, gy - d), cov(gx + (d ? -1 : 1), gy)));
            uint8_t* o = &l.pic.px[((size_t)y * l.pic.w + x) * 4];
            o[0] = o[1] = o[2] = (uint8_t)v;
            o[3] = (uint8_t)(v + (255 - v) * dark * 200 / 65025);
        }
    }
    for (int c = 32; c < 127; c++) if (!f.l[c].have) return false;
    a.fonts.push_back(std::move(f));
    return true;
}

/* ---- textures/xbox, textures/kbm ---------------------------------------------------------------------------------- */
std::string up(std::string p)
{
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    const size_t c = p.find_last_of("/\\");
    return c == std::string::npos ? std::string(".") : p.substr(0, c);
}
std::string env(const char* k) { const char* v = getenv(k); return v ? std::string(v) : std::string(); }
std::vector<std::string> texture_dirs(const std::string& root)   /* rsx_tex_pack.c; then the port's folder */
{
    std::vector<std::string> v;
    if (!env("LD_TEX_DIR").empty()) v.push_back(env("LD_TEX_DIR"));
    else {
        v.push_back("textures");
        if (!env("PS3_HDD0_ROOT").empty()) v.push_back(up(env("PS3_HDD0_ROOT")) + "/textures");
        if (!root.empty()) v.push_back(root + "/../textures");
    }
    return v;
}
void cut_png(const std::string& file, const Cell* cells, int n, Pic* btn)
{
    Bytes b;
    if (!read_file(file, b)) return;
    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(b.data(), (int)b.size(), &w, &h, &comp, 4);
    if (!px) return;
    if (const int k = times(w, h, 512, 512))
        for (int i = 0; i < n; i++) {
            const Cell& c = cells[i];
            Pic p;
            p.w = (c.x1 - c.x0) * k; p.h = (c.y1 - c.y0) * k;
            p.px.resize((size_t)p.w * p.h * 4);
            for (int y = 0; y < p.h; y++) for (int x = 0; x < p.w; x++) {
                const uint8_t* s = px + ((size_t)(c.y0 * k + y) * w + c.x0 * k + x) * 4;
                uint8_t* d = &p.px[((size_t)y * p.w + x) * 4];
                for (int j = 0; j < 3; j++) d[j] = (uint8_t)((s[j] * s[3] + 127) / 255);
                d[3] = s[3];
            }
            btn[c.id] = std::move(p);
        }
    stbi_image_free(px);
}
/* The files are named <texture key>_<set>_<texture>.png. */
bool load_buttons(const std::string& dir, Pic* btn)
{
    const auto ends = [](const std::string& s, const char* e) { const size_t n = strlen(e); return s.size() >= n && same_name(s.c_str() + s.size() - n, e); };
    for (const std::string& n : list_dir(dir)) {
        if (ends(n, "_DSFont24_1000.png")) cut_png(dir + "/" + n, FONT_CELLS, (int)(sizeof FONT_CELLS / sizeof *FONT_CELLS), btn);
        else if (ends(n, "_Menu00.png")) cut_png(dir + "/" + n, MENU00_CELLS, 2, btn);
    }
    return btn[BTN_TRIANGLE].ok();
}

/* ---- loading ------------------------------------------------------------------------------------------------------- */
std::atomic<int> g_state{0};
std::atomic<bool> g_started{false};
Art* g_art;                          /* written once, before g_state; never freed */

int load(const std::string& root, const std::string& font_file)
{
    std::unique_ptr<Art> a(new Art);
    int pics = 0;
    bool font = false;
    if (!root.empty()) {
        const std::string usr = real_path(root, "PS3_GAME/USRDIR");
        pics = load_menu(usr, *a);
        font = load_game_font(root, usr, *a);
    }
    const std::string pad = env("LD_TEX_PAD");
    a->force_pad = pad == "0" || same_name(pad.c_str(), "ps3") ? 1 : pad == "1" || same_name(pad.c_str(), "xbox") ? 2 : 0;
    const std::string xd = env("LD_TEX_XBOX_DIR"), kd = env("LD_TEX_KBM_DIR");
    bool xbox = !xd.empty() && load_buttons(xd, a->btn[SET_XBOX]), kbm = !kd.empty() && load_buttons(kd, a->btn[SET_KBM]);
    bool brf = false;
    for (const std::string& d : texture_dirs(root)) {
        if (!xbox && xd.empty()) xbox = load_buttons(real_path(d, "xbox"), a->btn[SET_XBOX]);
        if (!kbm && kd.empty()) kbm = load_buttons(real_path(d, "kbm"), a->btn[SET_KBM]);
        if (!brf) brf = load_brf1(real_path(d, "ui_font.bin"), *a);
    }
    const bool ttf = !font_file.empty() && load_ttf(font_file, *a);
    fprintf(stderr, "[settings] art: %d of %d menu pictures, font %s, Xbox buttons %s\n", pics, (int)PIC_COUNT,
            font ? "of the game" : brf ? "ui_font.bin" : ttf ? "fallback" : "none", xbox ? "yes" : "no");
    g_art = a.release();
    const int st = pics || font ? 1 : -1;
    g_state.store(st, std::memory_order_release);
    return st;
}

}   // namespace

const Art* art() { return g_state.load(std::memory_order_acquire) ? g_art : nullptr; }
int art_state() { return g_state.load(std::memory_order_acquire); }
void art_start(const std::string& root, const std::string& font_file)
{
    if (g_started.exchange(true)) return;
    std::thread([root, font_file] { load(root, font_file); }).detach();
}
int art_load_now(const std::string& root, const std::string& font_file)
{
    g_started = true;
    return load(root, font_file);        /* again with other files too; the old Art stays */
}

}   // namespace setui
