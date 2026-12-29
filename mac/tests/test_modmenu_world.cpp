/* The mod menu's Teleport page without the game: tables, the saved-spots file, safe-to-act / settle, the action
 * queue as a state machine, the page rows (project/ds_modmenu_world.h, pure). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string>
#include <set>
#include <limits>
#include "ds_modmenu_world.h"

using namespace modworld;

static void test_tables()
{
    int n; const WorldDef* w = worlds(&n);
    assert(n == 8);                                                             /* five worlds, the Nexus, Northern Limit 1 and 2 */
    std::set<std::pair<int,int>> seen;
    for (int i = 0; i < n; i++) {
        assert(w[i].area >= 1 && w[i].area <= 7 && w[i].block >= 0 && w[i].block <= 3 && w[i].name && *w[i].name);
        assert(find_stage(w[i].area, w[i].block) && find_stage(w[i].area, w[i].block)->point == w[i].point);
        assert(w[i].area == 1 ? w[i].point == -1 : w[i].point == 999);          /* archstone 999 in every world */
        assert(seen.insert({ w[i].area, w[i].block }).second);                  /* no duplicates */
        assert(archstone_of(w[i].area) == &w[i] || (w[i].area == 7 && w[i].block == 1));   /* Northern Limit 2 shares its area with NL1 */
    }
    assert(archstone_of(8) == nullptr && archstone_of(7) != nullptr && archstone_of(7)->block == 0);
    const BossDef* b = bosses(&n);
    assert(n == 16);
    std::set<std::string> names; std::set<std::pair<int,int>> blocks;
    for (int i = 0; i < n; i++) {
        assert(b[i].name && *b[i].name && names.insert(b[i].name).second);
        const StageDef* s = find_stage(b[i].area, b[i].block);
        assert(s && s->point == b[i].point);                                    /* the boss table and the stage table agree */
        assert(blocks.insert({ b[i].area, b[i].block }).second);                /* one boss per block */
        for (int k = 0; k < 3; k++) assert(std::isfinite(b[i].fog[k]) && b[i].fog[k] > -5000.f && b[i].fog[k] < 5000.f);
        assert(b[i].point == 999 || b[i].point >= 995);
    }
    const StageDef* st = stages(&n);
    std::set<std::pair<int,int>> ss;
    for (int i = 0; i < n; i++) { assert(st[i].area >= 1 && st[i].area <= 7 && st[i].block >= 0 && st[i].block <= 3); assert(ss.insert({ st[i].area, st[i].block }).second);
                                  assert(st[i].point == 999 || st[i].point == -1 || (st[i].point >= 995 && st[i].point <= 998)); }
    assert(!find_stage(3, 0) && find_stage(7, 0) && find_stage(7, 1) && !find_stage(7, 2) && !find_stage(2, 4));
    /* names */
    assert(stage_tag(2, 0) == "1-1" && stage_tag(2, 3) == "1-4" && stage_tag(6, 2) == "2-3" && stage_tag(4, 0) == "3-1" && stage_tag(3, 1) == "4-1" && stage_tag(3, 3) == "4-3" && stage_tag(5, 2) == "5-3");
    assert(stage_tag(1, 0) == "Hub" && stage_tag(8, 1) == "");
    assert(stage_text(2, 0) == "Boletarian Palace 1-1" && stage_text(1, 0) == "Nexus" && stage_text(8, 1) == "Tutorial (8,1)");
    assert(std::string(area_name(98)) == "Unknown area");
    /* our own test level: a stage to warp to, in none of the tables */
    assert(find_stage(99, 70) && find_stage(99, 70)->point == 999 && !find_stage(99, 60) && !find_stage(2, 70));
    assert(archstone_of(99) == test_level() && stage_text(99, 70) == "Test level" && stage_tag(99, 70) == "Test" && !spot_ids_ok(99, 70));
}

static void test_spots_file()
{
    Spots a; a.s[0] = { true, 2, 0, 17.5f, 30.6f, -42.1f }; a.s[7] = { true, 4, 1, -1.25f, 2.0f, 3.0f };
    const std::string t = spots_serialize(a);
    bool ok = false; int bad = 0;
    Spots b = spots_parse(t, &ok, &bad);
    assert(ok && bad == 0 && b.s[0].used && b.s[7].used && !b.s[3].used);
    assert(b.s[0].area == 2 && b.s[0].block == 0 && fabsf(b.s[0].x - 17.5f) < 1e-3 && fabsf(b.s[0].z + 42.1f) < 1e-3);
    assert(b.s[7].area == 4 && b.s[7].block == 1);
    assert(spots_serialize(b) == t);                                            /* stable round trip */
    /* empty / garbage / wrong header / unknown version load nothing */
    assert(!spots_parse("", &ok).s[0].used && !ok);
    assert(!spots_parse("slot 1 2 0 1 2 3\n", &ok).s[0].used && !ok);          /* no header */
    { /* a UTF-8 BOM before the header is skipped */
      Spots q = spots_parse(std::string("\xEF\xBB\xBF") + "DES_MODMENU_TELEPORTS 1\nslot 2 2 0 1 2 3\n", &ok); assert(ok && q.s[1].used); }
    assert(!spots_parse("DES_MODMENU_TELEPORTS 2\nslot 1 2 0 1 2 3\n", &ok).s[0].used && !ok);
    assert(!spots_parse(std::string("\0\1\2\xff", 4), &ok).s[0].used && !ok);
    /* bad lines are ignored, good ones around them kept */
    const std::string mix = std::string(spots_header()) + "\r\n# comment\n"
        "slot 1 2 0 1 2 3\n"
        "slot 0 2 0 1 2 3\n"          /* slot out of range */
        "slot 9 2 0 1 2 3\n"
        "slot 2 0 0 1 2 3\n"          /* area 0 */
        "slot 3 100 0 1 2 3\n"        /* area 100 */
        "slot 4 2 99 1 2 3\n"         /* block 99 */
        "slot 5 2 0 nan 2 3\n"
        "slot 6 2 0 1 inf 3\n"
        "slot 7 2 0 1 2\n"            /* missing number */
        "slot 8 2 0 1 2 3 junk\n"     /* trailing garbage */
        "slot 8 2 1 3000 -1500 -3000\n"   /* the bounds themselves are fine */
        "slot 7 2 1 3000.5 0 0\n"    /* just outside: ignored (a placement there is the void) */
        "slot 7 2 1 0 -1500.5 0\n"
        "slot 7 2 1 5e9 -5e9 7\n"
        "slot 8 3 1 1 1 1\n"          /* slot repeated: first one stands */
        "spot 2 2 0 1 2 3\n"          /* unknown word */
        "slot 2 abc\n";
    Spots c = spots_parse(mix, &ok, &bad);
    assert(ok && c.s[0].used && !c.s[1].used && !c.s[2].used && !c.s[3].used && !c.s[4].used && !c.s[5].used && !c.s[6].used && c.s[7].used);
    assert(bad >= 12);
    assert(c.s[7].area == 2 && c.s[7].block == 1 && c.s[7].x == 3000.0f && c.s[7].y == -1500.0f && c.s[7].z == -3000.0f);
    /* a long line, a long file */
    std::string lng = std::string(spots_header()) + "\nslot 1 2 0 1 2 3 " + std::string(500, ' ') + "x\n";
    assert(!spots_parse(lng, &ok).s[0].used);
    std::string many = spots_header(); many += "\n"; for (int i = 0; i < 5000; i++) many += "garbage line\n";
    c = spots_parse(many, &ok, &bad); assert(ok && bad > 0);
    for (int i = 0; i < kSpotSlots; i++) assert(!c.s[i].used);
    /* clamp on write too: whatever is in memory, the file only holds values the parser accepts */
    Spots d; d.s[1] = { true, 2, 0, 1e9f, -1e9f, 0 };
    assert(spots_parse(spots_serialize(d)).s[1].x == 3000.0f && spots_parse(spots_serialize(d)).s[1].y == -1500.0f && spots_parse(spots_serialize(d)).s[1].z == 0.0f);
}

static Sample ok_sample(uint32_t chr = 0x1000, int area = 2, int block = 0)
{
    Sample x; x.chr = x.chr_match = x.alive = x.where_ok = true; x.chr_ptr = chr; x.area = area; x.block = block; x.xyz[0] = 1; x.xyz[1] = 2; x.xyz[2] = 3; return x;
}
static void test_gate()
{
    const uint64_t H = 2000000;
    Settle s; Sample x = ok_sample();
    /* first sight of a player: the hold starts, then it opens */
    settle_update(s, x, 1000); assert(gate_of(s, x, 1000, H) == G_SETTLING);
    settle_update(s, x, 1000 + H - 1); assert(gate_of(s, x, 1000 + H - 1, H) == G_SETTLING);
    settle_update(s, x, 1000 + H); assert(gate_of(s, x, 1000 + H, H) == G_OK);
    /* a different block or player object restarts the hold */
    uint64_t t = 10000000; x.block = 1; settle_update(s, x, t); assert(gate_of(s, x, t, H) == G_SETTLING);
    assert(gate_of(s, x, t + H, H) == G_OK);
    t += H; x.chr_ptr = 0x2000; settle_update(s, x, t); assert(gate_of(s, x, t, H) == G_SETTLING);
    t += H; settle_update(s, x, t); assert(gate_of(s, x, t, H) == G_OK);
    /* every blocker, with the right reason */
    Sample y = x; y.menu_mask = 0x20; assert(gate_of(s, y, t, H) == G_MENU);
    y = x; y.alive = false; assert(gate_of(s, y, t, H) == G_DEAD);
    y = x; y.stage_req = true; assert(gate_of(s, y, t, H) == G_LOADING);
    y = x; y.stage_busy = true; assert(gate_of(s, y, t, H) == G_LOADING);
    y = x; y.chr_match = false; assert(gate_of(s, y, t, H) == G_LOADING);
    y = x; y.where_ok = false; assert(gate_of(s, y, t, H) == G_LOADING);
    y = Sample(); assert(gate_of(s, y, t, H) == G_NO_PLAYER);
    y.stage_busy = true; assert(gate_of(s, y, t, H) == G_LOADING);
    /* a load resets the hold */
    settle_update(s, y, t + 1); assert(s.since == 0);
    settle_update(s, x, t + 2); assert(gate_of(s, x, t + 2, H) == G_SETTLING && gate_of(s, x, t + 2 + H, H) == G_OK);
    /* a clock that goes backwards is not "settled" */
    assert(gate_of(s, x, 1, H) == G_SETTLING);
    for (int g = G_OK; g <= G_SETTLING; g++) assert(*gate_text((Gate)g));
}

struct Sim {                 /* a fake game: the machine's commands act on it */
    Machine m; Config c; Settle s; Sample x = ok_sample(); uint64_t now = 100000000;
    int warps = 0, places = 0; Cmd last_warp, last_place; std::string done, fail;
    int load_us = 4000000; uint64_t load_end = 0; int tgt_area = 0, tgt_block = 0; bool warp_works = true;
    uint64_t place_ready = 0;       /* a PLACE is ignored before this time (the game's arrival lock) */
    Sim() { settle_update(s, x, now - 10000000); }
    void tick(uint64_t dt = 50000)
    {
        now += dt;
        if (load_end && now >= load_end) { load_end = 0; x = ok_sample(x.chr_ptr + 0x100, tgt_area, tgt_block); x.stage_busy = false; }
        settle_update(s, x, now);
        const Gate g = gate_of(s, x, now, c.hold_us);
        const Cmd r = step(m, g, x, now, c);
        if (r.type == Cmd::WARP && warp_works) { warps++; last_warp = r; tgt_area = r.area; tgt_block = r.block; x.stage_req = true; load_end = now + load_us;
            x.chr = false; x.where_ok = false; x.chr_match = false; x.stage_req = false; x.stage_busy = true; }
        else if (r.type == Cmd::WARP) { warps++; last_warp = r; }
        else if (r.type == Cmd::PLACE) { places++; last_place = r; if (r.msg.size()) done = r.msg;
            if (now >= place_ready && x.chr && !r.relative) { x.xyz[0] = r.xyz[0]; x.xyz[1] = r.xyz[1]; x.xyz[2] = r.xyz[2]; } }
        else if (r.type == Cmd::DONE) done = r.msg;
        else if (r.type == Cmd::FAIL) fail = r.msg;
    }
    void run(int steps) { for (int i = 0; i < steps; i++) tick(); }
};
static Action go(int a, int b, int p, float x, float y, float z) { Action r; r.kind = Action::GO; r.area = a; r.block = b; r.point = p; r.xyz[0] = x; r.xyz[1] = y; r.xyz[2] = z; r.what = "go"; return r; }

static void test_machine()
{
    { /* same block: one place, +0.25 m, no warp */
      Sim s; assert(enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c)); s.run(4);
      assert(s.warps == 0 && s.places == 1 && fabsf(s.last_place.xyz[1] - 20.25f) < 1e-4 && s.fail.empty());
      assert(s.last_place.record_last); }
    { /* another block: warp, wait for the load and the settle hold, then place at +1 m */
      Sim s; enqueue(s.m, go(4, 0, 999, 5, 6, 7), s.c);
      s.tick(); assert(s.warps == 1 && s.last_warp.area == 4 && s.last_warp.block == 0 && s.last_warp.point == 999 && s.places == 0);
      uint64_t t0 = s.now;
      while (s.places == 0 && s.now - t0 < 30000000) s.tick();
      assert(s.places == 1 && s.fail.empty());
      assert(s.now - t0 >= (uint64_t)s.load_us + s.c.hold_us - 100000);          /* not before load + settle hold */
      assert(fabsf(s.last_place.xyz[0] - 5.0f) < 1e-4 && fabsf(s.last_place.xyz[1] - 7.0f) < 1e-4); }
    { /* the height: y 6 + 1 */
      Sim s; enqueue(s.m, go(4, 0, 999, 5, 6, 7), s.c); while (s.places == 0 && s.now < 200000000) s.tick();
      assert(fabsf(s.last_place.xyz[1] - 7.0f) < 1e-4 && s.last_place.xyz[2] == 7.0f); }
    { /* warp only: DONE after the settle, no place */
      Sim s; Action a; a.kind = Action::WARP; a.area = 6; a.block = 0; a.point = 999; a.what = "warped"; enqueue(s.m, a, s.c);
      s.run(400); assert(s.warps == 1 && s.places == 0 && s.done == "warped" && !s.m.busy()); }
    { /* up: relative place */
      Sim s; Action a; a.kind = Action::UP; a.dy = 2; enqueue(s.m, a, s.c); s.run(3);
      assert(s.places == 1 && s.last_place.relative && s.last_place.xyz[1] == 2.0f); }
    { /* Not now: menu / dead / no player fail at once, with the reason */
      Sim s; s.x.menu_mask = 4; enqueue(s.m, go(2, 0, 999, 0, 0, 0), s.c); s.run(2); assert(s.fail == "Not now: in a menu" && s.places == 0 && !s.m.busy());
      Sim d; d.x.alive = false; enqueue(d.m, go(2, 0, 999, 0, 0, 0), d.c); d.run(2); assert(d.fail == "Not now: you are dead");
      Sim n; n.x = Sample(); settle_update(n.s, n.x, n.now); enqueue(n.m, go(2, 0, 999, 0, 0, 0), n.c); n.run(2); assert(n.fail == "Not now: no player"); }
    { /* loading: waits a few seconds, then gives up with the reason; if it clears it runs */
      Sim s; s.x.stage_busy = true;
      enqueue(s.m, go(2, 0, 999, 0, 0, 0), s.c); s.run(20); assert(s.fail.empty() && s.m.busy());
      s.run(80); assert(s.fail == "Not now: loading" && !s.m.busy());
      Sim t; t.x.stage_busy = true; enqueue(t.m, go(2, 0, 999, 0, 0, 0), t.c); t.run(10); t.x.stage_busy = false; t.x.chr_ptr += 1; t.run(80);
      assert(t.fail.empty() && t.places == 1); }
    { /* the settle hold is waited for after a block change */
      Sim s; s.x.block = 1; settle_update(s.s, s.x, s.now); enqueue(s.m, go(2, 1, 997, 0, 0, 0), s.c);
      uint64_t t0 = s.now; s.tick(); assert(s.places == 0); while (s.places == 0 && s.now - t0 < 10000000) s.tick();
      assert(s.places == 1 && s.now - t0 >= s.c.hold_us - 60000); }
    { /* unknown block: refuse */
      Sim s; enqueue(s.m, go(7, 5, 999, 0, 0, 0), s.c); s.run(3); assert(s.fail == "Cannot warp there" && s.warps == 0); }
    { /* a warp that never starts, and one that never ends */
      Sim s; s.warp_works = false; enqueue(s.m, go(4, 0, 999, 0, 0, 0), s.c); s.run(3); assert(s.warps == 1); s.run(120); assert(s.fail == "Warp did not start" && !s.m.busy());
      Sim t; t.load_us = 100000000; enqueue(t.m, go(4, 0, 999, 0, 0, 0), t.c); t.c.load_timeout_us = 5000000; t.run(500); assert(t.fail == "Warp timed out" && t.places == 0 && !t.m.busy()); }
    { /* queue: FIFO, bounded */
      Sim s; for (size_t i = 0; i < s.c.max_queue; i++) assert(enqueue(s.m, go(2, 0, 999, (float)i, 0, 0), s.c));
      assert(!enqueue(s.m, go(2, 0, 999, 9, 0, 0), s.c));
      float first = -1; s.tick(); first = s.last_place.xyz[0]; assert(first == 0.0f);
      s.run(20); assert(s.places == (int)s.c.max_queue && !s.m.busy()); }
    { /* verify: a placement the game ignores for a while is repeated until it takes, then the banner */
      Sim s; s.place_ready = s.now + 1500000; enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c);
      s.run(200); assert(s.places >= 5 && s.places <= 14 && s.done == "go" && s.fail.empty() && !s.m.busy());
      assert(fabsf(s.x.xyz[0] - 10) < 1e-4); }
    { /* ... it takes at once: one place, no repeats */
      Sim s; enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c); s.run(60); assert(s.places == 1 && s.done == "go" && !s.m.busy()); }
    { /* ... it never takes: gives up with a banner */
      Sim s; s.place_ready = ~0ull; enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c); s.run(300);
      assert(s.fail == "Teleport did not take" && s.done.empty() && !s.m.busy() && s.places >= 40); }
    { /* ... a load in the middle of it ends it */
      Sim s; s.place_ready = ~0ull; enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c); s.run(6); s.x.stage_busy = true; s.run(3);
      assert(s.fail == "Interrupted by a load" && !s.m.busy()); }
    { /* ... a menu or death in the middle of it ends it too (no more placing) */
      Sim s; s.place_ready = ~0ull; enqueue(s.m, go(2, 0, 999, 10, 20, 30), s.c); s.run(6); s.x.menu_mask = 4; const int p0 = s.places; s.run(4);
      assert(s.fail == "Not now: in a menu" && !s.m.busy() && s.places <= p0 + 1);
      Sim d; d.place_ready = ~0ull; enqueue(d.m, go(2, 0, 999, 10, 20, 30), d.c); d.run(6); d.x.alive = false; d.run(4);
      assert(d.fail == "Not now: you are dead" && !d.m.busy()); }
    { /* a failed position read is not a started warp */
      Sim s; s.warp_works = false; enqueue(s.m, go(4, 0, 999, 0, 0, 0), s.c); s.run(2); s.x.where_ok = false; s.run(5); s.x.where_ok = true; s.run(120);
      assert(s.fail == "Warp did not start" && s.done.empty()); }
    { /* after a warp: the same, at +1 m */
      Sim s; s.place_ready = s.now + 4000000 + 2000000 + 800000; enqueue(s.m, go(4, 0, 999, 5, 6, 7), s.c); s.run(400);
      assert(s.done == "go" && s.places >= 3 && s.fail.empty() && fabsf(s.x.xyz[1] - 7.0f) < 1e-4); }
    { /* a second warp while the first one is loading waits its turn */
      Sim s; Action a; a.kind = Action::WARP; a.area = 6; a.block = 0; a.point = 999; Action b = a; b.area = 5; enqueue(s.m, a, s.c); enqueue(s.m, b, s.c);
      s.run(600); assert(s.warps == 2 && s.tgt_area == 5 && !s.m.busy() && s.fail.empty()); }
}

static void test_rows()
{
    Spots sp; sp.s[2] = { true, 2, 3, 1.5f, 2.5f, 3.5f };
    PageState st; st.player = true; st.gate = G_OK; st.spots = &sp; st.cur_area = 2;
    RowOut r;
    build_rows(r, L_TELEPORT, st);
    assert(r.rows.size() == 8 && r.ids[0] == W_WORLDS && r.ids[2] == W_SPOTS && r.ids[3] == W_DEV);
    assert(!r.rows[4].enabled && r.rows[5].enabled && r.rows[6].enabled && r.rows[6].value == "1-1");        /* no last spot yet */
    assert(r.rows[7].kind == modui::Row::READOUT && r.rows[7].value == "Ready");
    st.have_last = true; st.last_area = 4; st.last_block = 0; st.gate = G_SETTLING; r = RowOut(); build_rows(r, L_TELEPORT, st);
    assert(r.rows[4].enabled && r.rows[4].value == "3-1" && r.rows[7].value == "settling");
    st.busy = true; r = RowOut(); build_rows(r, L_TELEPORT, st); assert(r.rows[7].value == "Working...");
    st.player = false; r = RowOut(); build_rows(r, L_TELEPORT, st); assert(!r.rows[5].enabled && !r.rows[6].enabled && !r.rows[4].enabled);
    st.player = true;
    r = RowOut(); build_rows(r, L_WORLDS, st);
    assert(r.rows.size() == 9 && r.rows[0].label == "Nexus" && r.rows[1].label == "Boletarian Palace" && r.rows[8].kind == modui::Row::BACK && r.ids[8] == W_BACK);
    st.test_level = true; r = RowOut(); build_rows(r, L_WORLDS, st);            /* the test level is installed: one more row */
    assert(r.rows.size() == 10 && r.rows[8].label == "Test level" && r.ids[8] == W_WORLD0 + 8 && r.rows[8].enabled && !r.rows[8].help.empty() && r.ids[9] == W_BACK);
    st.test_level = false;
    r = RowOut(); build_rows(r, L_BOSSES, st);
    assert(r.rows.size() == 17 && r.ids[0] == W_BOSS0 && r.ids[15] == W_BOSS0 + 15 && r.rows[0].label == "1-1  Phalanx" && r.rows[0].value == "Boletarian Palace");
    assert(r.rows[10].label == "4-1  Adjudicator" && r.rows[15].label == "5-3  Maiden Astraea");
    r = RowOut(); build_rows(r, L_SPOTS, st);
    assert(r.rows.size() == 9 && r.rows[0].value == "empty" && r.rows[2].value == "Boletarian Palace 1-4" && r.ids[2] == W_SPOT0 + 2 && r.rows[8].kind == modui::Row::BACK);
    for (const auto& row : r.rows) assert(!row.help.empty() && !row.label.empty());
    /* every row of every list has a help line; ids are unique inside a list */
    for (int l = L_TELEPORT; l <= L_DEV; l++) { r = RowOut(); build_rows(r, l, st); std::set<int> ids; for (size_t i = 0; i < r.rows.size(); i++) { assert(!r.rows[i].help.empty()); assert(ids.insert(r.ids[i]).second); } }
}

/* The makers' test maps (NOTES fix 508): four-byte map numbers */
static void test_dev_maps()
{
    int n; const DevMapDef* k = dev_maps(&n);
    assert(n == 21);
    for (int i = 0; i < n; i++) {
        assert(find_dev(k[i].area, k[i].block, k[i].c, k[i].d) == &k[i] && k[i].name[0] && k[i].help[0]);
        assert(!find_stage(k[i].area, k[i].block) || (k[i].c || k[i].d));              /* never one of the normal stages */
    }
    assert(!find_dev(99, 99, 98, 5) && !find_dev(99, 99, 98, 6) && !find_dev(99, 70, 0, 0) && !find_dev(3, 1, 0, 0) && !find_dev(2, 0, 0, 0));
    assert(!find_stage(3, 0) && !find_stage(7, 2) && !find_stage(99, 60));
    assert(dev_only(99, 99, 98, 4) && dev_only(3, 1, 0, 99) && !dev_only(8, 0, 0, 0) && !dev_only(3, 1, 0, 0) && !dev_only(99, 70, 0, 0));
    assert(map_id4(3, 1, 0, 99) == 0x03010063 && (uint32_t)map_id4(255, 255, 255, 255) == 0xFFFFFFFFu);
    Config c; Machine m; Sample x; x.chr = x.chr_match = x.alive = x.where_ok = true; x.chr_ptr = 0x100; x.area = 1; x.block = 0;
    Action a; a.kind = Action::WARP; a.area = 99; a.block = 99; a.c = 98; a.d = 4; a.point = -1; a.what = "AI test";
    assert(enqueue(m, a, c)); Cmd r = step(m, G_OK, x, 1, c); assert(r.type == Cmd::FAIL);          /* not marked as a developer map: refused */
    a.dev = true; assert(enqueue(m, a, c)); r = step(m, G_OK, x, 2, c);
    assert(r.type == Cmd::WARP && r.area == 99 && r.block == 99 && r.c == 98 && r.d == 4 && r.point == -1);
    x.stage_busy = true; r = step(m, G_LOADING, x, 3, c); assert(r.type == Cmd::NONE && m.phase == Machine::LOADING);
    x.stage_busy = false; x.area = 99; x.block = 99; x.c = 98; x.d = 2; r = step(m, G_OK, x, 4, c); assert(r.type == Cmd::NONE);   /* the neighbour is not it */
    x.d = 4; r = step(m, G_OK, x, 5, c); assert(r.type == Cmd::DONE && !m.busy());
    a = Action(); a.dev = true; a.area = 99; a.block = 99; a.c = 98; a.d = 6; assert(enqueue(m, a, c)); r = step(m, G_OK, x, 6, c); assert(r.type == Cmd::FAIL);
    /* the settle hold starts again between two maps that differ in the last byte only */
    Settle s; settle_update(s, x, 10); x.d = 7; settle_update(s, x, 20); assert(s.since == 20);
    /* rows: one per map and Back; from a developer map the archstone is the Nexus */
    Spots sp; PageState st; st.player = true; st.gate = G_OK; st.spots = &sp;
    RowOut o; build_rows(o, L_DEV, st); assert((int)o.rows.size() == n + 1 && o.ids[0] == W_DEV0 && o.ids[(size_t)n] == W_BACK);
    st.cur_area = 99; st.cur_dev = find_dev(99, 99, 98, 4); st.have_last = true; st.last_area = 99; st.last_block = 99; st.last_dev = st.cur_dev;
    o = RowOut(); build_rows(o, L_TELEPORT, st); assert(o.rows[4].value == "98_04" && o.rows[6].value == "Hub");
}

int main()
{
    test_tables(); test_spots_file(); test_gate(); test_machine(); test_rows(); test_dev_maps();
    printf("test_modmenu_world: ok\n");
    return 0;
}
