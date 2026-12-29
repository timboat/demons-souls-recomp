/* The game's own debug menus and its save switch (project/ds_debugmenu.cpp; docs/NOTES.md fix 508). US disc 1.00 only. */
#ifndef DS_DEBUGMENU_H
#define DS_DEBUGMENU_H
#include <stdint.h>
struct ppu_context;
#ifdef __cplusplus
extern "C" {
#endif
extern int g_ds_dbgmenu;                              /* 1 = the menu's root exists, the render hook runs */
extern int g_ds_save_block;                           /* 1 = the game's two profile save functions write nothing (a developer map) */
uint32_t ds_dbgmenu_zone(uint32_t hi);                /* size >> 16 of the "debug" heap: hi, or 0xC0 with the menu on */
void ds_dbgmenu_create(struct ppu_context* ctx);      /* right after func_00015A58, r3 = the menu object */
void ds_dbgmenu_render(struct ppu_context* ctx);      /* where retail calls the empty func_00015A50 */
int  ds_dbgmenu_mode(void);                           /* -1 not available (yet), 0 hidden, 1 open, 2 shown without input */
void ds_dbgmenu_request(void);                        /* step the mode once, as soon as no menu of ours is open; any thread */
int  ds_dev_map_full_id(uint32_t id);                 /* 1 = load this map by all four bytes of its number */
void ds_dev_map_start(uint32_t id, uint32_t pos);     /* pos: the start position a map load has chosen (4 floats) */
int  ds_debug_title(void);                            /* DES_DEBUG_TITLE=1: the debug menu in place of the title screen */
void ds_debug_title_begin(struct ppu_context* ctx);
void ds_map_list_rows(struct ppu_context* ctx);       /* r3 = the Map Select step, every frame of its list */
void ds_map_select_start(void);                       /* right before Map Select starts a stage */
#ifdef __cplusplus
}
#endif
#endif
