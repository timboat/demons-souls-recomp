/* The mod menu's Items page without the game: the items.tsv parser / validator, categories and type constants,
 * search, letter jump, the letter picker, quantity logic and the give state machine (project/ds_modmenu_items.h). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include "ds_modmenu_items.h"

using namespace moditems;

static std::string tsv(const std::string& body, const std::string& head = "DES_MODMENU_ITEMS 1 US") { return head + "\n" + body; }

static void test_types()
{
    assert(cat_type(C_WEAPON) == 0 && cat_type(C_SHIELD) == 0);
    assert(cat_type(C_ARMOR) == 0x10000000u && cat_type(C_RING) == 0x20000000u);
    assert(cat_type(C_GOODS) == 0x40000000u && cat_type(C_SPELL) == 0x40000000u && cat_type(C_MATERIAL) == 0x40000000u && cat_type(C_KEY) == 0x40000000u);
    assert(cat_from_text("Weapons") == C_WEAPON && cat_from_text("PROTECTOR") == C_ARMOR && cat_from_text("accessory") == C_RING);
    assert(cat_from_text("magic") == C_SPELL && cat_from_text("key_items") == C_KEY && cat_from_text("souls") == C_MATERIAL);
    assert(cat_from_text("") == -1 && cat_from_text("potato") == -1);
    for (int c = 0; c < C_N; c++) assert(*cat_name(c) && *cat_singular(c));
}
static void test_parse_good()
{
    const std::string t = tsv("goods\t5000\t99\tBlue Berries\n"
                              "weapon\t160000\t1\tBroadsword\r\n"          /* CRLF */
                              "# a comment\n\n"
                              "spell\t3000\t1\tSoul Arrow\n"
                              "ring\t100\t1\tRing of Avarice\n"
                              "armor\t10000\t1\tPlain Helm\n"
                              "key\t9000\t0\t  Ed's Key  \n"                /* trimmed, max 0 = unknown */
                              "goods\t5001\t0\tUnknown max goods\n"
                              "shield\t1000\t1\tSmall Shield\n"
                              "material\t7000\t200\tSoul of a Lost Soul\n");  /* max above 99 */
    Catalog c = parse(t);
    assert(c.ok && c.region == "US" && c.items.size() == 9 && c.ignored == 0 && !c.truncated);
    for (size_t i = 1; i < c.items.size(); i++) assert(c.items[i - 1].lname <= c.items[i].lname);     /* sorted */
    int n = 0; for (const Item& i : c.items) { if (i.name == "Ed's Key") { assert(i.max == 1 && i.cat == C_KEY); n++; }
                                               if (i.name == "Unknown max goods") { assert(i.max == 99); n++; }
                                               if (i.name == "Soul of a Lost Soul") { assert(i.max == 99); n++; }
                                               if (i.name == "Broadsword") { assert(i.id == 160000 && cat_type(i.cat) == 0); n++; } }
    assert(n == 4);
    assert(c.count(-1) == 9 && c.count(C_GOODS) == 2 && c.count(C_SPELL) == 1);
    /* header variants: BOM, no region, extra spaces, tab separated */
    assert(parse("\xEF\xBB\xBF" "DES_MODMENU_ITEMS 1\n").ok);
    assert(parse("\xEF\xBB\xBF" "DES_MODMENU_ITEMS 1\n").region.empty());
    assert(parse("DES_MODMENU_ITEMS\t1\tEU\r\ngoods\t1\t5\tA\r\n").items.size() == 1);
    assert(parse("DES_MODMENU_ITEMS 1 US").ok);                                         /* header only: empty but valid */
    { Catalog z = parse("DES_MODMENU_ITEMS 1 US\narmor\t10000\t99\tX\nkey\t9\t99\tK\nring\t3\t50\tR\nspell\t5\t9\tS\nshield\t4\t9\tSh\ngoods\t6\t50\tG\nmaterial\t7\t0\tM\nweapon\t8\t99\tArrow\n");
      for (const Item& i : z.items) { const bool st = i.cat == C_GOODS || i.cat == C_MATERIAL || i.cat == C_WEAPON; assert(st ? i.max > 1 : i.max == 1); } }   /* only goods, materials and ammo stack */
}
static void test_parse_bad()
{
    assert(!parse("").ok && !parse("\n").ok && !parse("garbage").ok);
    assert(!parse("DES_MODMENU_ITEMS 2 US\ngoods\t1\t1\tA\n").ok);
    assert(!parse("DES_MODMENU_ITEMS 1x\ngoods\t1\t1\tA\n").ok);
    assert(!parse("des_modmenu_items 1\n").ok);
    assert(parse("DES_MODMENU_ITEMS 1 US\n").items.empty());
    assert(!parse(std::string(kMaxFileBytes + 1, 'x')).ok);                             /* too large */
    /* bad rows are skipped, good ones stay */
    const std::string t = tsv("goods\t1\t1\tOK One\n"
                              "goods\tx\t1\tbad id\n"
                              "goods\t-5\t1\tneg id\n"
                              "goods\t99999999999\t1\ttoo big id\n"
                              "goods\t268435456\t1\tabove the limit\n"           /* > 0x0FFFFFFF */
                              "goods\t2\tx\tbad max\n"
                              "goods\t3\t1\n"                                    /* 3 fields */
                              "goods\t4\t1\tname\textra\n"                        /* 5 fields */
                              "nothing\t5\t1\tbad cat\n"
                              "goods\t6\t1\t\n"                                  /* empty name */
                              "goods\t7\t1\tcontrol\x01" "char\n"
                              "goods\t8\t1\t\xC3\x28 bad utf8\n"
                              "goods\t9\t1\t\xED\xA0\x80 surrogate\n"
                              "goods\t10\t1\t\xC0\xAF overlong\n"
                              "goods\t11\t1\ttruncated \xE2\x82\n"
                              "goods\t12\t1\t" + std::string(61, 'a') + "\n"       /* name too long */
                              "goods\t1\t7\tOK One duplicate\n"                   /* same type + id */
                              "spell\t1\t1\tSame id as a goods item\n"            /* a spell id is a Magic.param id: its own id space, not a duplicate */
                              "weapon\t1\t1\tOK Weapon One\n"                      /* weapon type 0: not a duplicate of goods id 1 */
                              "goods\t13\t1\tFine \xC3\xA9 name\n");
    Catalog c = parse(t);
    assert(c.ok);
    assert(c.items.size() == 4);                                                    /* OK One, the spell, OK Weapon One, Fine e-acute */
    assert(c.ignored == 16);
    assert(c.count(C_SPELL) == 1 && c.count(C_GOODS) == 2);
    /* the row cap */
    std::string big; for (int i = 0; i < kMaxRows + 50; i++) big += "goods\t" + std::to_string(i + 1) + "\t1\tItem " + std::to_string(i) + "\n";
    Catalog b = parse(tsv(big));
    assert(b.ok && (int)b.items.size() == kMaxRows && b.truncated && b.ignored == 50);
}
static void test_fuzz()                       /* garbage never crashes, whatever the bytes (run under ASan / UBSan) */
{
    srand(12345);
    const char* alpha = "\t\n\r #goodsweaponDES_MODMENU_ITEMS 1 0123456789\xC3\xA9\xE2\x82\xAC\xFF\x80\x01";
    const size_t na = strlen(alpha);
    for (int it = 0; it < 3000; it++) {
        std::string s = (it & 1) ? "DES_MODMENU_ITEMS 1 US\n" : "";
        const int len = rand() % 600;
        for (int i = 0; i < len; i++) s += alpha[(size_t)rand() % na];
        Catalog c = parse(s);
        for (const Item& i : c.items) assert(name_ok(i.name) && i.max >= 1 && i.max <= kQtyCap && i.id <= (uint32_t)kMaxIdValue);
        (void)filter(c, rand() % 9 - 1, s.substr(0, 10));
    }
    for (int it = 0; it < 200; it++) { std::string s; const int len = rand() % 100; for (int i = 0; i < len; i++) s += (char)rand(); (void)parse(s); (void)name_ok(s); }
}
static Catalog sample()
{
    return parse(tsv("goods\t1\t99\tBlue Berries\ngoods\t2\t99\tYellow Berries\ngoods\t3\t99\tAmber Berries\n"
                     "spell\t100\t1\tSoul Arrow\nspell\t101\t1\tGreat Soul Arrow\nweapon\t5\t1\tSoul Branding Sword\n"
                     "ring\t7\t1\tRing of Avarice\nkey\t9\t1\t'Tis a Key\ngoods\t11\t5\t1st Prize Token\ngoods\t12\t5\tEd's Grindstone\n"));
}
static void test_search()
{
    Catalog c = sample();
    assert(c.ok && c.items.size() == 10);
    assert(filter(c, -1, "").size() == 10);
    assert(filter(c, -1, "SOUL").size() == 3);                                       /* case-insensitive substring */
    assert(filter(c, C_SPELL, "soul").size() == 2 && filter(c, C_WEAPON, "soul").size() == 1);
    assert(filter(c, -1, "soul arrow").size() == 2 && filter(c, -1, "great arrow").size() == 1);   /* every word must match */
    assert(filter(c, -1, "zzz").empty() && filter(c, -1, "  ").size() == 10);
    assert(filter(c, -1, "ed's").size() == 1 && filter(c, -1, "berr").size() == 3);
    std::vector<int> l = filter(c, -1, "");
    for (size_t i = 1; i < l.size(); i++) assert(c.items[(size_t)l[i - 1]].lname <= c.items[(size_t)l[i]].lname);
    /* letter jump: groups by initial; non-letters are '#' and sort first */
    int cur = 0;
    assert(initial_group(c.items[(size_t)l[0]]) == '#');                              /* "'Tis a Key" or "1st Prize..." */
    std::string seq; int guard = 0;
    for (;;) { const int nx = jump_letter(c, l, cur, +1); if (nx == cur || ++guard > 50) break; cur = nx; seq += (char)initial_group(c.items[(size_t)l[(size_t)cur]]); }
    assert(seq == "abegrsy");
    /* back: from the only 'y' item to the start of the previous group ('s'); inside a group to its start */
    const int last = (int)l.size() - 1;
    int p = jump_letter(c, l, last, -1);
    assert(p == 7 && initial_group(c.items[(size_t)l[(size_t)p]]) == 's');
    assert(jump_letter(c, l, 8, -1) == 7);                                              /* second 's' item -> first 's' item */
    assert(jump_letter(c, l, 7, -1) == 6 && initial_group(c.items[(size_t)l[6]]) == 'r');
    assert(jump_letter(c, l, 7, +1) == 9);
    assert(jump_letter(c, l, 0, -1) == 0 && jump_letter(c, std::vector<int>(), 0, +1) == 0);
    assert(jump_letter(c, l, 999, +1) == (int)l.size() - 1);                         /* out-of-range cursor is clamped */
}
static void test_picker()
{
    assert((int)strlen(pick_chars()) == pick_count());
    assert(pick_step(0, -1) == pick_count() - 1 && pick_step(pick_count() - 1, +1) == 0 && pick_step(3, 1) == 4);
    std::string q;
    assert(!query_append(q, ' '));                                                    /* no leading space */
    assert(query_append(q, 'S') && query_append(q, 'O') && query_append(q, ' ') && !query_append(q, ' ') && query_append(q, 'A'));
    assert(q == "SO A");
    assert(query_backspace(q) && query_backspace(q) && q == "SO");
    while (query_append(q, 'X')) {}
    assert((int)q.size() == kMaxQuery && !query_append(q, 'Y'));
    std::string e; assert(!query_backspace(e));
}
static void test_qty()
{
    assert(clamp_qty(0, 99) == 1 && clamp_qty(-5, 99) == 1 && clamp_qty(500, 99) == 99 && clamp_qty(5, 3) == 3 && clamp_qty(5, 0) == 1 && clamp_qty(5, 1000) == 5);
    assert(qty_step(1, -1, false, 99) == 1 && qty_step(99, +1, false, 99) == 99);       /* stops at the ends */
    assert(qty_step(5, +1, false, 99) == 6 && qty_step(5, +1, true, 99) == 15 && qty_step(95, +1, true, 99) == 99 && qty_step(5, -1, true, 99) == 1);
    assert(qty_step(3, +1, false, 3) == 3 && qty_step(1, +1, true, 5) == 5);
    Item it; it.max = 0; assert(qty_max(it) == 1); it.max = 500; assert(qty_max(it) == 99); it.max = 7; assert(qty_max(it) == 7);
    HoldTracker h; uint64_t t = 1000000;
    for (int i = 0; i < 4; i++) { assert(!h.press(+1, t)); t += 70000; }              /* the first presses: single steps */
    assert(h.press(+1, t)); t += 70000; assert(h.press(+1, t));                         /* ... then held */
    t += 500000; assert(!h.press(+1, t));                                              /* a pause resets */
    assert(!h.press(-1, t + 1000));                                                    /* a direction change resets */
    t = 5000000; for (int i = 0; i < 6; i++) { h.press(-1, t); t += 70000; } assert(h.press(-1, t)); assert(!h.press(+1, t + 1));
}
static void test_machine()
{
    using modworld::G_OK; using modworld::G_MENU; using modworld::G_DEAD; using modworld::G_NO_PLAYER; using modworld::G_LOADING; using modworld::G_SETTLING;
    Machine m; Give g; g.cat = C_GOODS; g.id = 5000; g.qty = 5; g.name = "Blue Berries";
    assert(!m.busy() && step(m, G_OK, 1).type == Cmd::NONE);
    assert(enqueue(m, g, 100) && m.busy() && !enqueue(m, g, 101));                      /* one at a time */
    Cmd c = step(m, G_OK, 200);
    assert(c.type == Cmd::GIVE && c.give.id == 5000 && c.give.qty == 5 && !m.busy());
    /* a game menu: immediate refusal with the gate's words */
    assert(enqueue(m, g, 0)); c = step(m, G_MENU, 10);
    assert(c.type == Cmd::FAIL && c.msg == "Not now: in a menu" && !m.busy());
    assert(enqueue(m, g, 0)); c = step(m, G_DEAD, 10); assert(c.type == Cmd::FAIL && c.msg == "Not now: you are dead");
    assert(enqueue(m, g, 0)); c = step(m, G_NO_PLAYER, 10); assert(c.type == Cmd::FAIL && c.msg == "Not now: no player");
    /* loading / settling are waited for, up to 3 s, then refused */
    assert(enqueue(m, g, 1000000));
    assert(step(m, G_LOADING, 1500000).type == Cmd::NONE && step(m, G_SETTLING, 3999999).type == Cmd::NONE && m.busy());
    assert(step(m, G_OK, 3000000).type == Cmd::GIVE);
    assert(enqueue(m, g, 1000000)); c = step(m, G_SETTLING, 4000000);
    assert(c.type == Cmd::FAIL && c.msg == "Not now: settling");
    assert(enqueue(m, g, 5000000)); assert(step(m, G_LOADING, 1).type == Cmd::FAIL);    /* a clock that went backwards does not hang */
}
static void test_result()
{
    bool bad;
    assert(result_text("Soul Arrow", 5, 1, 0, 5, &bad) == "Added 5x Soul Arrow" && !bad);
    assert(result_text("Blue Berries", 5, 1, 90, 95, &bad) == "Added 5x Blue Berries" && !bad);
    assert(result_text("Blue Berries", 5, 1, 97, 99, &bad) == "Added 2x Blue Berries (limit reached)" && !bad);
    assert(result_text("Blue Berries", 5, 1, 99, 99, &bad).find("Not added") == 0 && bad);
    assert(result_text("Heavy Thing", 1, 0, 0, 0, &bad).find("Not added") == 0 && bad);
    assert(result_text("X", 3, 1, -1, -1, &bad) == "Added 3x X" && !bad);               /* no read-back: trust the game's answer */
    assert(result_text("X", 3, 0, -1, -1, &bad).find("Not added") == 0 && bad);
    assert(spell_text("Soul Arrow", 1, 0, 1, &bad) == "Learned Soul Arrow" && !bad);
    assert(spell_text("Soul Arrow", 1, 1, 1, &bad) == "Already known: Soul Arrow" && bad);
    assert(spell_text("Soul Arrow", 1, 0, 0, &bad).find("Not learned") == 0 && bad);
    assert(spell_text("Soul Arrow", 1, -1, -1, &bad) == "Learned Soul Arrow" && !bad && spell_text("Soul Arrow", 0, -1, -1, &bad).find("Not learned") == 0 && bad);
}
int main()
{
    test_types(); test_parse_good(); test_parse_bad(); test_fuzz(); test_search(); test_picker(); test_qty(); test_machine(); test_result();
    printf("test_modmenu_items: all passed\n");
    return 0;
}
