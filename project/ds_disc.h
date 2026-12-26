/* ds_disc.h: where things are in the program of each disc (NOTES fix 486).
 *
 * The native parts (ds_*_native.cpp, ds_break_test.cpp) need a few addresses of the lifted program. DS_DISC says whose it is: the
 * lifted code's ppu_recomp.h defines it in the patches of the other discs, the US one leaves it out. All values are constants, so the
 * code for one disc is what it would be with the numbers written in.
 * They were read out of the six programs, not taken over from the US one: tools/disc_check.py finds the functions again and compares
 * their instructions. Include ppu_recomp.h before this file: without it every disc would look like the US one. Only a file that reads
 * nothing but the whole table (ds_freeze.cpp) may do without and says so with DS_DISC_TABLE_ONLY.
 * What is NOT in here is the same in all of them: offsets within an object, and the later r2 offsets. The exception are numbers behind
 * the table of a source file, which stand elsewhere on Asia and Japan 1.00; those are constants beside the code that reads them:
 * kClone (ds_break_native.cpp), kObjects and kChars (ds_break_test.cpp), BONES_K and the tables of the box and the sine
 * (ds_draw_native.cpp), FX_NUMBERS (ds_fx_native.cpp). */
#pragma once
#include <stdint.h>
#ifndef DS_DISC
#if !defined(PPU_RESV_FILTER_WORDS) && !defined(DS_DISC_TABLE_ONLY)
#error "include ppu_recomp.h before ds_disc.h"
#endif
#define DS_DISC 0
#endif
enum { DS_US = 0, DS_EU = 1, DS_ASIA = 2, DS_JAPAN = 3, DS_ASIA104 = 4, DS_JAPAN104 = 5 };   /* the last two: with the update 1.04 */

struct DsDisc {
    uint32_t toc;                   /* r2 of the game's own code */
    uint32_t toc_fx;                /* r2 of HighGraphics' particles (the second of the three) */
    uint32_t toc_3;                 /* the third */
    uint32_t step;                  /* the game's step in seconds, a float (NOTES fix 28) */
    int32_t  r2_early;              /* what the first entries behind r2 are shifted by, see ds_r2 */
    uint32_t list_reserve;          /* Havok lists: room for n elements */
    uint32_t list_grow;             /* one more */
    uint32_t filter_table;          /* the game's collision filter: class table */
    uint32_t filter_ask;            /* its question */
    uint32_t join_table;            /* hkpConstrainedSystemFilter */
    uint32_t join_ask;              /* its question */
    uint32_t list_table;            /* hkpCollisionFilterList */
    uint32_t list_ask;              /* its question */
    uint32_t pieces;                /* the class of an object's pieces: entry 2 of its table */
    uint32_t queue_add;             /* the physics queue: one more */
    uint32_t pair_lr;               /* return address of a listener's call */
    uint32_t palette;               /* the lifted functions of ds_draw_native.cpp */
    uint32_t bones;
    uint32_t consts;
    uint32_t box;
    uint32_t sine;
    uint32_t cosine;
    uint32_t copy;
    uint32_t usleep;
    uint32_t usleep_lr;
    uint32_t fx_addr;               /* HighGraphics' billboards */
    uint32_t fx_own;                /* the second form */
    uint32_t fx_lr;                 /* return address of a curve's call */
    uint32_t wake_lr;               /* return addresses the lifted calls give */
    uint32_t room_lr;
    uint32_t direct_get_lr;
    uint32_t direct_context_lr;
    uint32_t direct_handler_lr;
    uint32_t direct_put_lr;
    uint32_t jobs_first;            /* the job queue's three functions: from */
    uint32_t jobs_end;              /* to */
    uint32_t pair_sort;             /* the sort of the pairs */
    uint32_t box_agent;             /* the agent whose blocks are listed */
    uint32_t obj_break;             /* ds_break_test.cpp: breaks an object */
    uint32_t obj_lod;               /* fewer pieces */
    uint32_t obj_boom;              /* an explosion */
    uint32_t step_lr;               /* the step function */
    uint32_t batch_man;             /* ds_freeze.cpp: the pointer to the object with main's batch of animation tasks */
    uint32_t batch_count;           /* and to its count */
    uint32_t curve[3][4];           /* the time curves of a particle: number, whole number, colour; each steps, lines, both modulo */
};
constexpr DsDisc DS_DISCS[] = {
    {   /* US, BLUS-30443 */
        0x019B5040, 0x019D3BAC, 0x019C448C, 0x018C8DB4, 0, 0x01099810, 0x01099730, 0x01858CF0, 0x001CAD70, 0x018B8C98,
        0x0131A590, 0x01886C88, 0x0102F478, 0x001DFD58, 0x001E79E0, 0x015C1DF0, 0x0006DF60, 0x000EF3A8, 0x00CFEC70, 0x00A43718,
        0x0094FB58, 0x0094FCA8, 0x01666594, 0x00B5D8D8, 0x00CFED94, 0x01458358, 0x014553A8, 0x01458938, 0x010CF9FC, 0x0121D384,
        0x011DD520, 0x011DD288, 0x011DD4C8, 0x011DD4DC, 0x010CFEE0, 0x010D43E0, 0x011DDB58, 0x012230C0, 0x00248AC8, 0x00247448,
        0x00446260, 0x0001B8D0, 0x01B3BFE8, 0x01B42444,
        { { 0x013CDE80, 0x013B3FD8, 0x013DF580, 0x013DF6F0 }, { 0x013D93D8, 0x013DD6A0, 0x013D9478, 0x013DE2B0 }, { 0x013D95F0, 0x013D9670, 0x013DE4A8, 0x013DE620 } },
    },
    {   /* Europe, BLES-00932 */
        0x019B5270, 0x019D3DDC, 0x019C46BC, 0x018C8F20, 0, 0x0109B288, 0x0109B1A8, 0x01858CF0, 0x001CBBF8, 0x018B8CE0,
        0x0131C008, 0x01886CD0, 0x01030EF0, 0x001E0BE0, 0x001E8868, 0x015C3868, 0x0006ED48, 0x000F0390, 0x00D006E8, 0x00A45190,
        0x009515D0, 0x00951720, 0x0166800C, 0x00B5F350, 0x00D0080C, 0x01459DD0, 0x01456E20, 0x0145A3B0, 0x010D1474, 0x0121EDFC,
        0x011DEF98, 0x011DED00, 0x011DEF40, 0x011DEF54, 0x010D1958, 0x010D5E58, 0x011DF5D0, 0x01224B38, 0x00249980, 0x00248300,
        0x00447048, 0x0001C4A0, 0x01B3C268, 0x01B426C4,
        { { 0x013CF8F8, 0x013B5A50, 0x013E0FF8, 0x013E1168 }, { 0x013DAE50, 0x013DF118, 0x013DAEF0, 0x013DFD28 }, { 0x013DB068, 0x013DB0E8, 0x013DFF20, 0x013E0098 } },
    },
    {   /* Asia, BCAS-20071 */
        0x01A01CA8, 0x01A20814, 0x01A110F4, 0x0190A710, -4, 0x010CAF20, 0x010CAE40, 0x01898F50, 0x001D5110, 0x018FA738,
        0x0134BCB0, 0x018C8728, 0x01060B88, 0x001E9E58, 0x001F1E88, 0x015FA560, 0x0006C328, 0x000F27D0, 0x00D270A8, 0x00A62620,
        0x0096DCF0, 0x0096DE40, 0x0169F738, 0x00B7E518, 0x00D271CC, 0x0148D5B8, 0x01490278, 0x0148DBAC, 0x0110110C, 0x0124EAA4,
        0x0120EC40, 0x0120E9A8, 0x0120EBE8, 0x0120EBFC, 0x011015F0, 0x01105AF0, 0x0120F278, 0x012547E0, 0x00253CF8, 0x00252650,
        0x00455650, 0x00019718, 0x01B88D10, 0x01B8F174,
        { { 0x01407C68, 0x013ED3E8, 0x01418CA0, 0x01418E10 }, { 0x014133A0, 0x01416EF0, 0x01418FC0, 0x01419138 }, { 0x01413440, 0x014134C0, 0x01419330, 0x014194A8 } },
    },
    {   /* Japan, BCJS-30022 */
        0x019F1A40, 0x01A105AC, 0x01A00E8C, 0x018FA70C, -4, 0x010C74B8, 0x010C73D8, 0x01888F50, 0x001D4AD0, 0x018EA738,
        0x01348248, 0x018B8728, 0x0105D120, 0x001E9818, 0x001F1848, 0x015F6AF8, 0x0006C5F0, 0x000F2A98, 0x00D23680, 0x00A5EBF8,
        0x0096A2C8, 0x0096A418, 0x0169BCD0, 0x00B7AAF0, 0x00D237A4, 0x01489B50, 0x0148C810, 0x0148A144, 0x010FD6A4, 0x0124B03C,
        0x0120B1D8, 0x0120AF40, 0x0120B180, 0x0120B194, 0x010FDB88, 0x01102088, 0x0120B810, 0x01250D78, 0x002536B0, 0x00252008,
        0x00454FA8, 0x00019948, 0x01B78A90, 0x01B7EEF4,
        { { 0x01404200, 0x013E9980, 0x01415238, 0x014153A8 }, { 0x0140F938, 0x01413488, 0x01415558, 0x014156D0 }, { 0x0140F9D8, 0x0140FA58, 0x014158C8, 0x01415A40 } },
    },
    {   /* Asia with 1.04 */
        0x019B5058, 0x019D3BC4, 0x019C44A4, 0x018C8BF8, -4, 0x0109AC48, 0x0109AB68, 0x01858CF0, 0x001C8E48, 0x018B8C80,
        0x0131B9C8, 0x01886C70, 0x010308B0, 0x001DDE30, 0x001E5AB8, 0x015C3228, 0x0006B8F8, 0x000ECD40, 0x00D00138, 0x00A44BE0,
        0x00951020, 0x00951170, 0x016679CC, 0x00B5EDA0, 0x00D0025C, 0x01459790, 0x014567E0, 0x01459D70, 0x010D0E34, 0x0121E7BC,
        0x011DE958, 0x011DE6C0, 0x011DE900, 0x011DE914, 0x010D1318, 0x010D5818, 0x011DEF90, 0x012244F8, 0x00246BA0, 0x00245520,
        0x004445C8, 0x00019700, 0x01B3C018, 0x01B42474,
        { { 0x013CF2B8, 0x013B5410, 0x013E09B8, 0x013E0B28 }, { 0x013DA810, 0x013DEAD8, 0x013DA8B0, 0x013DF6E8 }, { 0x013DAA28, 0x013DAAA8, 0x013DF8E0, 0x013DFA58 } },
    },
    {   /* Japan with 1.04 */
        0x019B5058, 0x019D3BC4, 0x019C44A4, 0x018C8BF8, -4, 0x0109ABD0, 0x0109AAF0, 0x01858CF0, 0x001C8DD0, 0x018B8C80,
        0x0131B950, 0x01886C70, 0x01030838, 0x001DDDB8, 0x001E5A40, 0x015C31B0, 0x0006B880, 0x000ECCC8, 0x00D000C0, 0x00A44B68,
        0x00950FA8, 0x009510F8, 0x01667954, 0x00B5ED28, 0x00D001E4, 0x01459718, 0x01456768, 0x01459CF8, 0x010D0DBC, 0x0121E744,
        0x011DE8E0, 0x011DE648, 0x011DE888, 0x011DE89C, 0x010D12A0, 0x010D57A0, 0x011DEF18, 0x01224480, 0x00246B28, 0x002454A8,
        0x00444550, 0x00019700, 0x01B3C018, 0x01B42474,
        { { 0x013CF240, 0x013B5398, 0x013E0940, 0x013E0AB0 }, { 0x013DA798, 0x013DEA60, 0x013DA838, 0x013DF670 }, { 0x013DA9B0, 0x013DAA30, 0x013DF868, 0x013DF9E0 } },
    },
};
static constexpr DsDisc DS = DS_DISCS[DS_DISC];

/* The displacement of a load from r2 (the game's own code, DS.toc) that is `off` in the US program: up to -0x7750 the entries of the
 * Asian and Japanese programs stand one word lower, from -0x6F48 on they do not. Between the two nothing was looked at. */
template <int32_t off> constexpr uint32_t ds_r2()
{
    static_assert(off <= -0x7750 || off >= -0x6F48, "read this one out of the programs first");
    return (uint32_t)(off <= -0x7750 ? off + DS.r2_early : off);
}
