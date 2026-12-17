// launcher_res.h -- the Windows launcher's resolution and picture-option logic, without any Win32.
//
// launcher.cpp (plain Win32, Windows only) includes this; mac/tests/test_launcher_res.cpp builds it on any
// machine, so the tables and the load/save rules are checked without the window. Standard C++17 only.
//
//   Resolution   The dropdown: 360p, 480p, then 1x ... 4x. The game reads DES_RES_SCALE. The new sub-1x entries
//                are written as NUMBERS ("0.5", "0.6667"): a game build from before 360p/480p reads the value
//                with atof() and clamps it, so a string like "480p" would become 480 -> 4x there, while a number
//                below 1 is clamped up to 1x, harmlessly.
//   launcher.ini res_id (new, text), res_q (quarters) and res_scale (whole part) are all written. Older launchers
//                read only res_q / res_scale, so the sub-1x entries write res_q=4 and res_scale=1 (1x there).
//   Picture      The Advanced page's dropdowns (PICS): name, env variable, choices; a default writes nothing.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace lres {

// ---------------------------------------------------------------------------------------------
// Resolution
// ---------------------------------------------------------------------------------------------
struct ResEntry {
    const wchar_t* id;      // launcher.ini res_id
    int save_q;             // launcher.ini res_q (quarters; what an older launcher reads): 4 for the sub-1x entries
    int save_scale;         // launcher.ini res_scale (whole part, for older launchers): 1..4
    const wchar_t* env;     // DES_RES_SCALE; nullptr = unset (1x). Always a NUMBER, see the top of the file.
    const wchar_t* label;   // the dropdown line
};
inline constexpr ResEntry RES[] = {
    {L"360p",  4,  1, L"0.5",    L"360p  640x360"},
    {L"480p",  4,  1, L"0.6667", L"480p  854x480"},
    {L"1x",    4,  1, nullptr,   L"1x  1280x720"},
    {L"1.25x", 5,  1, L"1.25",   L"1.25x  1600x900"},
    {L"1.5x",  6,  1, L"1.5",    L"1.5x  1920x1080"},
    {L"2x",    8,  2, L"2",      L"2x  2560x1440"},
    {L"3x",    12, 3, L"3",      L"3x  3840x2160"},
    {L"4x",    16, 4, L"4",      L"4x  5120x2880"},
};
inline constexpr int RES_COUNT = (int)(sizeof RES / sizeof *RES);
inline constexpr int RES_1X = 2;   // the index of 1x (the default); the entries before it render below the game's size

inline bool res_valid(int i) { return i >= 0 && i < RES_COUNT; }
inline int res_clamp(int i) { return i < 0 ? 0 : i >= RES_COUNT ? RES_COUNT - 1 : i; }
// 1x and above: the "Sharper shadows" box means something there (the 2048x2048 shadow map is only enlarged above 1x)
inline bool res_above_1x(int i) { return i > RES_1X && i < RES_COUNT; }   /* the sharper-shadows box only means something above 1x (as before) */

// ASCII case-insensitive equality (a launcher.ini is edited by hand; wcsicmp is not portable)
inline bool ieq(const wchar_t* a, const wchar_t* b) {
    if (!a || !b) return a == b;
    for (;; ++a, ++b) {
        wchar_t x = *a, y = *b;
        if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
        if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
        if (x != y) return false;
        if (!x) return true;
    }
}

// res_id text -> index; -1 when it is empty, null or not one of the ids
inline int res_index_of_id(const wchar_t* id) {
    if (!id || !*id) return -1;
    for (int i = 0; i < RES_COUNT; ++i)
        if (ieq(id, RES[i].id)) return i;
    return -1;
}
// res_q (quarters) -> index among the 1x-and-above entries: the largest one not above q; q below 4 is 1x.
// (An older launcher knows only the entries from 1x up, and writes res_q=4 over a sub-1x choice.)
inline int res_index_of_q(int q) {
    int b = RES_1X;
    for (int i = RES_1X; i < RES_COUNT; ++i)
        if (RES[i].save_q <= q) b = i;
    return b;
}

// What load_settings() reads from launcher.ini, -1 = no such key (or empty for id):
//   res_id    "480p" ...      new launchers
//   res_q     quarters        launchers since fix 108
//   res_scale 1..4            the oldest launchers
// The rule: res_id when it is known AND consistent with what is also in the file. An older launcher that rewrote
// res_q=4 over a res_id=480p leaves them disagreeing: then the newer key (res_q) is the one that was written last,
// so it wins. Without res_q, res_scale is checked the same way. An unknown id is ignored (res_q, then res_scale,
// then 1x).
inline int res_load(const wchar_t* id, int q, int scale) {
    const int byid = res_index_of_id(id);
    if (byid >= 0) {
        if (q >= 0) {
            if (q == RES[byid].save_q) return byid;
        } else if (scale >= 0) {
            if (scale == RES[byid].save_scale) return byid;
        } else {
            return byid;
        }
    }
    if (q >= 0) return res_index_of_q(q);
    // res_scale (1-4) only
    int sc = scale < 1 ? 1 : scale > 4 ? 4 : scale;
    return res_index_of_q(4 * sc);
}

// What save_settings() writes
inline const wchar_t* res_save_id(int i) { return RES[res_clamp(i)].id; }
inline int res_save_q(int i) { return RES[res_clamp(i)].save_q; }
inline int res_save_scale(int i) { return RES[res_clamp(i)].save_scale; }
// DES_RES_SCALE for the game; nullptr = leave unset (1x)
inline const wchar_t* res_env(int i) { return RES[res_clamp(i)].env; }
// LD_RES_SCALE_SHADOW=1 only when the box is ticked and the scale is 1x or more
inline bool res_shadow_env(int i, bool shadow) { return shadow && res_above_1x(i); }

// ---------------------------------------------------------------------------------------------
// Picture options (Advanced page)
// ---------------------------------------------------------------------------------------------
inline constexpr int PIC_MAX_CHOICES = 12;   // the longest dropdown: Window size
struct PicOpt {
    const wchar_t* ini; const wchar_t* label; const wchar_t* env;
    const wchar_t* names[PIC_MAX_CHOICES]; const wchar_t* vals[PIC_MAX_CHOICES]; int n, def; const wchar_t* tip;
};

// Picture options (Advanced page, "Picture"): the same variables and values as the Mac launcher's Graphics
// page (libs/video/rsx_post_fx.h reads them on Windows and Linux, rsx_metal_backend.m on the Mac). One dropdown
// each; vals[i] is what the game gets, nullptr = unset (off, or the game's own). A colour LUT file (PS3_LUT=) and
// a gamma override (PS3_DISPLAY_GAMMA=) go in Extra settings.
// HDR output (DES_HDR, NOTES fix 228) is the ninth, as on main. Window size / Picture shape / Upscale filter (DES_SIZE,
// DES_ASPECT, DES_UPSCALE) are the last three: their
// default writes nothing, so a game without them behaves as before.
inline constexpr PicOpt PICS[] = {
    {L"pic_aa", L"Anti-aliasing", L"PS3_AA", {L"Off", L"FXAA", L"SMAA"}, {nullptr, L"fxaa", L"smaa"}, 3, 0,
     L"Smooths jagged edges after the frame is drawn. FXAA: cheapest, a little softer (Sharpen goes well with it). "
     L"SMAA: sharper on text and fine detail, a little more GPU work."},
    {L"pic_sharpen", L"Sharpen", L"PS3_SHARPEN", {L"Off", L"Light", L"Medium", L"Strong", L"Maximum"},
     {nullptr, L"0.25", L"0.50", L"0.75", L"1.00"}, 5, 0,
     L"Contrast-adaptive sharpening (AMD FidelityFX CAS): crisper detail without bright halos."},
    {L"pic_vibrance", L"Vibrance", L"PS3_VIBRANCE", {L"Much less", L"Less", L"Off", L"More", L"Much more"},
     {L"-0.50", L"-0.25", nullptr, L"0.25", L"0.50"}, 5, 2,
     L"More (or less) colour, mostly in dull colours, so skin and sky do not blow out."},
    {L"pic_contrast", L"Contrast", L"PS3_CONTRAST", {L"Lower", L"Off", L"Higher", L"Much higher"},
     {L"0.90", nullptr, L"1.10", L"1.20"}, 4, 1, L"Contrast around mid-grey."},
    {L"pic_grade", L"Colour grade", L"PS3_LUT_PRESET", {L"Off", L"Warm", L"Cool", L"Film", L"Vivid"},
     {nullptr, L"warm", L"cool", L"film", L"vivid"}, 5, 0,
     L"A built-in colour grade. Your own ReShade-style LUT (a 1024x32 PNG): PS3_LUT=C:\\path\\lut.png in Extra "
     L"settings, with this Off."},
    {L"pic_vignette", L"Vignette", L"PS3_VIGNETTE", {L"Off", L"Light", L"Medium", L"Strong"},
     {nullptr, L"0.25", L"0.50", L"0.75"}, 4, 0, L"Darker corners."},
    {L"pic_grain", L"Film grain", L"PS3_GRAIN", {L"Off", L"Light", L"Medium", L"Strong"},
     {nullptr, L"0.25", L"0.50", L"0.75"}, 4, 0, L"Moving film grain."},
    {L"pic_aniso", L"Texture filtering", L"PS3_ANISO", {L"The game's", L"2x", L"4x", L"8x", L"16x"},
     {nullptr, L"2", L"4", L"8", L"16"}, 5, 0,
     L"Anisotropic filtering: sharper textures on floors and walls seen at a slant. The game's = what it asks for "
     L"(up to 16x on some textures). Higher costs a little GPU time."},
    {L"pic_hdr", L"HDR output", L"DES_HDR", {L"Off", L"On", L"On (brighter)", L"On (dimmer)"},
     {nullptr, L"200", L"300", L"120"}, 4, 0,
     L"HDR10 on an HDR screen (turn on Use HDR in Windows' display settings first; without it the game stays SDR). "
     L"Dark places stay readable the way Windows HDR shows them. Brighter / dimmer: how bright the game's white is "
     L"(200, 300 or 120 nits)."},
    {L"pic_size", L"Window size", L"DES_SIZE",
     {L"Default 1280x720", L"640x480", L"800x600", L"960x720", L"1024x768", L"1280x960", L"1440x1080",
      L"1280x800 (Deck)", L"1600x900", L"1920x1080", L"2560x1440"},
     {nullptr, L"640x480", L"800x600", L"960x720", L"1024x768", L"1280x960", L"1440x1080",
      L"1280x800", L"1600x900", L"1920x1080", L"2560x1440"}, 11, 0,
     L"The size the game window opens at, in real pixels (Windows display scaling does not change it; you can still drag it). 640x480 to 1440x1080 are 4:3, 1280x800 is the "
     L"Steam Deck's screen. Fullscreen uses your screen's size instead. The picture inside follows Picture shape. "
     L"Needs a game build that has it; an older one opens at 1280x720."},
    {L"pic_shape", L"Picture shape", L"DES_ASPECT", {L"Letterbox", L"Stretch", L"Crop"},
     {nullptr, L"stretch", L"crop"}, 3, 0,
     L"What the 16:9 picture does when the window is another shape (4:3, say). Letterbox: all of it, with black bars. "
     L"Stretch: fills the window, squashed. Crop: fills the window, the edges are cut off (the HUD may be lost). "
     L"Needs a game build that has it."},
    {L"pic_upscale", L"Upscale filter", L"DES_UPSCALE", {L"Smooth", L"Nearest"}, {nullptr, L"nearest"}, 2, 0,
     L"How the picture is enlarged to the window. Smooth: blended, soft. Nearest: hard, square pixels, crisp at 360p "
     L"and 480p. Needs a game build that has it."},
    {L"pic_screen", L"True picture shape", L"DES_SCREEN", {L"Off (16:9)", L"4:3", L"5:4", L"16:10", L"21:9", L"Window's shape"},
     {nullptr, L"4:3", L"5:4", L"16:10", L"21:9", L"window"}, 6, 0,
     L"The game draws the world for this shape, so nothing is stretched or cropped (the camera is changed). Pick a "
     L"Window size of the same shape (1280x960 is 4:3). It replaces Picture shape: leave that on Letterbox. US, "
     L"Europe, Asia and Japan discs. HUD icons are corrected; loading screens and logos stay squeezed."},
};
inline constexpr int PIC_COUNT = (int)(sizeof PICS / sizeof *PICS);

inline int pic_clamp(int i, int k) { return k < 0 ? 0 : k >= PICS[i].n ? PICS[i].n - 1 : k; }
// The value the game gets (nullptr = unset)
inline const wchar_t* pic_env_value(int i, int k) { return PICS[i].vals[pic_clamp(i, k)]; }
// The text launcher.ini keeps for choice k; "off" stands for an unset value
inline const wchar_t* pic_save_text(int i, int k) {
    const wchar_t* v = pic_env_value(i, k);
    return v ? v : L"off";
}
// launcher.ini text -> the choice; empty or unknown = the option's default
inline int pic_load(int i, const wchar_t* text) {
    int r = PICS[i].def;
    if (text && *text)
        for (int k = 0; k < PICS[i].n; ++k)
            if (ieq(text, PICS[i].vals[k] ? PICS[i].vals[k] : L"off")) r = k;
    return r;
}

// The environment names the launcher always sets or clears (nullptr value = clear), for the picture group:
// the resolution and the picture dropdowns. launcher.cpp applies them in this order, BEFORE the Extra settings,
// so a NAME=value typed there still wins over the box for every one of them.
struct EnvVar { const wchar_t* name; const wchar_t* value; };
inline std::vector<EnvVar> picture_env(int res, bool shadow, const int* pic /* PIC_COUNT choices */) {
    std::vector<EnvVar> v;
    v.push_back({L"LD_RES_SCALE", nullptr});   // it would win over DES_RES_SCALE
    v.push_back({L"LD_ASPECT", nullptr});      // the LD_ names win over DES_ASPECT / DES_UPSCALE in the game too
    v.push_back({L"LD_UPSCALE", nullptr});
    v.push_back({L"DES_RES_SCALE", res_env(res)});
    v.push_back({L"LD_RES_SCALE_SHADOW", res_shadow_env(res, shadow) ? L"1" : nullptr});
    for (int i = 0; i < PIC_COUNT; ++i) v.push_back({PICS[i].env, pic_env_value(i, pic[i])});
    return v;
}

}  // namespace lres
