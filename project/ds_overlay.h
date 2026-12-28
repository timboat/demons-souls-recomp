/* The renderer has one image overlay (ps3_overlay_image). Five things draw into it: the boss rush timer, the
 * trophy popup (ds_trophies.cpp), the mod menu's panel (ds_modmenu.cpp; never together with boss rush), and the Settings
 * menu and its hint line (ds_settings.cpp). They go through ds_overlay_image(owner, ...), which shows the first one that
 * has a picture: Settings, popup, mod menu, timer, hint, and gives the one underneath its picture back after (NOTES fixes
 * 227, 251 and 497). The renderer is only called when what is on screen changes. rgba NULL hides that owner's picture. */
#pragma once
enum { DS_OV_BOSSRUSH = 0, DS_OV_TROPHY = 1, DS_OV_MODMENU = 2, DS_OV_SETTINGS = 3, DS_OV_HINT = 4, DS_OV_COUNT = 5 };
#ifdef __cplusplus
extern "C" {
#endif
void ds_overlay_image(int owner, const void* rgba, int w, int h, float cx, float bottom, float height);
#ifdef __cplusplus
}
#endif
