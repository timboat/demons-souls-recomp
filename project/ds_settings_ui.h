/* The look of the in-game Settings menu (NOTES 497). Pure CPU, no guest access: a View becomes a premultiplied RGBA picture
 * which the state code (ds_settings.cpp) hands to ds_overlay_image. The frames, plates, font and icons are the game's own,
 * read at run time from the player's files (ds_settings_art.cpp); while they are missing the menu is drawn with plain boxes
 * and the text of fonts/modmenu.
 *
 * MENU UNITS: 1280 x 720, whatever the picture's size (scale 1 = 1280 x 720 texels, 1.5 = 1920 x 1080).
 * THREADS: draw(), draw_hint() and hit_test() on the game thread only. art_start() starts one worker thread that reads the
 * files; art_state() is one atomic load.
 *
 *   1. View       filled by ds_settings.cpp
 *   2. Functions  implemented in ds_settings_ui.cpp / ds_settings_art.cpp
 *   3. Placement  pure, inline: window <-> menu units
 */
#ifndef DS_SETTINGS_UI_H
#define DS_SETTINGS_UI_H
#include <string>
#include <vector>
#include "ds_modmenu_ui.h"   /* modui::Image: w, h, px = premultiplied RGBA8 */

namespace setui {

/* ---- 1. view ------------------------------------------------------------------------------------------------ */
struct RowView {
    std::string label;         /* "Resolution" */
    std::string value;         /* "2x  (2560 x 1440)"; empty: no value box (a row that acts, "Close the game") */
    std::string note;          /* right of the value box: "at the next start, now 1x"; empty = none */
    std::string group;         /* "SCREEN": a new text starts a new frame with a gap above it */
    float gauge = -1.0f;       /* 0..1: draw a bar behind the value; -1 = none */
    bool enabled = true;       /* false: grey, but it can still be selected (then View::help says why) */
};
struct QuestionView {
    bool on = false;
    std::vector<std::string> lines;
    std::string yes, no;       /* no empty: one button, in the middle */
    bool yes_selected = false;
};
/* The button line's pictures; the values are PS3_SET_DEV_* of settings_input.h. TOUCH: no button line. */
enum Device { DEV_KBM = 0, DEV_PAD_PS = 1, DEV_PAD_XBOX = 2, DEV_TOUCH = 3 };
struct Keys { std::string back, reset, tab_prev, tab_next; };   /* DEV_KBM: "ESC", ...; empty = the pad's picture */
struct View {
    std::string title = "Settings";
    std::vector<std::string> tabs;       /* one or none: no tab bar (Android) */
    int tab = 0;
    std::vector<RowView> rows;           /* the open page's */
    int cursor = 0;                      /* into rows */
    std::string help;                    /* the help bar: the selected row's help, or a reason or message */
    std::string right;                   /* right end of the button line: "The game does not pause" */
    int device = DEV_PAD_PS;
    Keys keys;
    int backdrop = 100;                  /* 0..255, black over the game; 220 over the game's START menu */
    QuestionView question;               /* drawn over the rest, which is dimmed */
};

/* ---- 2. functions ------------------------------------------------------------------------------------------- */
/* Draws v into out at scale (0.5 .. 1.5; out.w = 1280 * scale, out.h = 720 * scale, both rounded). false: nothing could be
 * drawn (no font either): the menu must not open. While art_state() is 0 only the backdrop is drawn (true). Without a
 * change in v or art_state() do not call it: the caller compares. */
bool draw(const View& v, float scale, modui::Image& out);

/* The hint in the button line of the game's START menu: "SELECT:Settings" with the picture for device, or "F2:Settings"
 * (key); hold: "Hold" before it. Fills the place for ds_overlay_image: fractions of the picture, cx centre, bottom edge,
 * height. false: no art yet, or no name for the opener (touch: its button is on the screen).
 * bottom comes back as HINT_START_MENU. The START menu's first screen (mask exactly 0x40) has its button line up there, with
 * the right end free. The screens behind it have theirs at the bottom, and the inventory's fills the whole line: no hint
 * there. On the title set bottom = HINT_TITLE. */
struct Place { float cx = 0.5f, bottom = 1.0f, height = 1.0f; };
constexpr float HINT_START_MENU = 180.0f / 720.0f, HINT_TITLE = 680.0f / 720.0f;
bool draw_hint(int device, const std::string& key, bool hold, float scale, modui::Image& out, Place* at);

/* What is at a place, in menu units. With a question on, only its buttons (and HIT_NONE) are found; its only button is
 * HIT_YES. A grey row is HIT_ROW everywhere: a click selects it and View::help says why. */
enum HitKind {
    HIT_NONE, HIT_ROW,          /* index: the row, its label */
    HIT_PREV, HIT_NEXT,         /* index: the row; the left / right half of its value box, arrows included */
    HIT_TAB,                    /* index: the tab */
    HIT_YES, HIT_NO,            /* the question's buttons */
    HIT_RESET, HIT_CLOSE        /* the button line's texts */
};
struct Hit { HitKind kind = HIT_NONE; int index = -1; };
Hit hit_test(const View& v, float x, float y);

/* Reads the art. root: the folder with PS3_GAME (ppu_vfs_root); font_file: the fallback font. Returns at once; a second call
 * does nothing. Call it when the menu is first wanted, not at the start. */
void art_start(const std::string& root, const std::string& font_file);
/* 0 = not there yet, 1 = the game's art, -1 = not found: the plain look (final). Redraw when it changes. */
int art_state();
/* Tests and tools: the same in the caller's thread, also again with other files. Returns art_state(). */
int art_load_now(const std::string& root, const std::string& font_file);

/* ---- 3. placement ------------------------------------------------------------------------------------------- *
 * dw, dh, u0..v1: rsx_picture (rsx_options.h), the game picture's rectangle on the screen. The menu keeps 16:9 and is as
 * large as fits in it, in the middle, also in a cropped or stretched window. */
inline Place place_menu(int dw, int dh, float u0, float v0, float u1, float v1)
{
    Place p;
    if (dw <= 0 || dh <= 0) return p;
    const float mh = (float)dw * 9.0f / 16.0f < (float)dh ? (float)dw * 9.0f / 16.0f : (float)dh;
    p.cx = (u0 + u1) * 0.5f;
    p.height = mh / (float)dh * (v1 - v0);
    p.bottom = (v0 + v1) * 0.5f + p.height * 0.5f;
    return p;
}
/* An event's place (settings_input.h: 1280 x 720 over the whole game picture) in menu units. */
inline void picture_to_menu(int dw, int dh, float u0, float v0, float u1, float v1, float px, float py, float* mx, float* my)
{
    *mx = px; *my = py;
    if (dw <= 0 || dh <= 0 || u1 <= u0 || v1 <= v0) return;
    const float mh = (float)dw * 9.0f / 16.0f < (float)dh ? (float)dw * 9.0f / 16.0f : (float)dh, mw = mh * 16.0f / 9.0f;
    const float wx = (px / 1280.0f - u0) / (u1 - u0) * (float)dw, wy = (py / 720.0f - v0) / (v1 - v0) * (float)dh;
    *mx = (wx - ((float)dw - mw) * 0.5f) / mw * 1280.0f;
    *my = (wy - ((float)dh - mh) * 0.5f) / mh * 720.0f;
}
/* The scale to draw at: 1.5 when the picture has 1080 lines or more, else 1. Android: always 1. */
inline float draw_scale(int dw, int dh, bool android) { return !android && dh >= 1080 && dw >= 1920 ? 1.5f : 1.0f; }

}   // namespace setui
#endif
