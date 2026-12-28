/* What ds_settings_art.cpp hands to ds_settings_ui.cpp (NOTES 497): the pictures cut out of the player's files, and the
 * fonts. Nobody else needs this header. Everything is premultiplied RGBA8 and never changes once art() returns it. */
#ifndef DS_SETTINGS_ART_H
#define DS_SETTINGS_ART_H
#include <stdint.h>
#include <vector>

namespace setui {

struct Pic { int w = 0, h = 0; std::vector<uint8_t> px; bool ok() const { return w > 0; } };

/* The rectangles of MENU/menu.tpf (the table is in ds_settings_art.cpp); an empty Pic = draw it by code. */
enum PicId {
    PIC_PLATE, PIC_BUTTON,                     /* Menu03_2 */
    PIC_BOX_L, PIC_BOX_R, PIC_GROUP_TOP, PIC_GROUP_SIDE,   /* Menu08 */
    PIC_HEAD_L, PIC_HEAD_R, PIC_HELP_L, PIC_HELP_R, PIC_FOOT_L, PIC_FOOT_R,   /* Menu04_2 */
    PIC_ARROW_L, PIC_ARROW_R, PIC_GAUGE, PIC_TAB, PIC_L1, PIC_R1,   /* Menu00 */
    PIC_ICON,                                  /* Menu05 */
    PIC_MSG,                                   /* Menu09: 3 x 3 cells, row by row */
    PIC_COUNT = PIC_MSG + 9
};
/* The buttons, one set per device: the font page's 26 x 26 cells. */
enum GlyphId { BTN_TRIANGLE, BTN_CIRCLE, BTN_LEFTRIGHT, BTN_UPDOWN, BTN_SELECT, BTN_L1, BTN_R1, BTN_COUNT };
enum { SET_PS, SET_XBOX, SET_KBM, SET_COUNT };

/* pre, adv, pic: in texels of the font, whose cell is `cell` high. Character codes 32 .. 255. */
struct Letter { bool have = false; float pre = 0, adv = 0; Pic pic; };
struct Font { float cell = 0, top = 0, narrow = 1; Letter l[256]; };   /* top: the letters start this many texels lower; narrow: x scale */

struct Art {
    Pic pic[PIC_COUNT];
    Pic btn[SET_COUNT][BTN_COUNT];
    std::vector<Font> fonts;                   /* best first: the game's, textures/ui_font.bin, the TrueType file */
    int force_pad = 0;                         /* LD_TEX_PAD: 1 always PlayStation, 2 always Xbox, 0 as the pad is */
};
const Art* art();                              /* NULL while art_state() is 0 */

/* For the test: texts that draw() had to make smaller / cut off since the counters were cleared. */
extern int g_text_smaller, g_text_cut;

}   // namespace setui
#endif
