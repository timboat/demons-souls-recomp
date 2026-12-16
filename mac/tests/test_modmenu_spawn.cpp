/* The mod menu's Spawn page without the game: part grouping, names, slot choice, spawn cap, human pool, candidate offsets,
 * the ground check, the request state machine, the batch banner and the page's selection / rows (project/ds_modmenu_spawnpage.h). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "ds_modmenu_spawnpage.h"

using namespace modsp;
using modworld::Gate;

static PartInfo enemy(int model, int think, int team = 6, uint32_t slot = 1)
{
    PartInfo p; p.P = 0x1000 + slot * 0x100; p.C = 0x2000; p.bi = 0; p.j = slot; p.origslot = slot; p.model = model; p.think = think; p.team = team; p.npc = -1; return p;
}
static PartInfo human(int row, int team = 6, uint32_t slot = 1)
{
    PartInfo p = enemy(0, row, team, slot); p.npc = row; p.human = true; return p;
}

static void test_names()
{
    assert(model_name(2000) == "Dregling" && model_name(2010) == "Soldier" && model_name(3110) == "Crystal Lizard" && model_name(0) == "Human");
    assert(model_name(2005) == "c2005" && model_name(4021) == "c4021" && model_name(99999) == "c99999");
    int n; const ModelName* t = model_names(&n);
    for (int i = 0; i < n; i++) { assert(t[i].name && *t[i].name); for (int k = i + 1; k < n; k++) assert(t[i].model != t[k].model); }
}
static void test_blocked()
{
    assert(!blocked_model(2000, 6) && !blocked_model(3110, 6) && !blocked_model(4021, 6) && !blocked_model(2005, 6));
    assert(blocked_model(5120, 6) && blocked_model(5010, 6) && blocked_model(5001, 6) && blocked_model(4000, 6) && blocked_model(6050, 6));
    assert(blocked_model(7230, 6) && blocked_model(7000, 6) && blocked_model(12000, 6));
    assert(blocked_model(2000, 7));            /* boss team: blocked whatever the model */
    assert(!blocked_model(5000, 6) && !blocked_model(5031, 6));
}
static void test_group()
{
    std::vector<PartInfo> p;
    p.push_back(enemy(2010, 201000, 6, 1)); p.push_back(enemy(2000, 200010, 6, 2)); p.push_back(enemy(2000, 200010, 6, 3));
    p.push_back(enemy(2000, 200011, 6, 4)); p.push_back(enemy(3110, 311005, 6, 5)); p.push_back(enemy(5120, 512000, 7, 6));   /* boss: dropped */
    p.push_back(enemy(7230, 723000, 6, 7));                                                                                       /* c7xxx: dropped */
    p.push_back(enemy(2020, 1, 8, 8));                                                                                            /* friend (team 8): dropped */
    p.push_back(human(37, 6, 9)); p.push_back(human(37, 6, 10)); p.push_back(human(50, 8, 11));
    p.push_back(enemy(4021, 402100, 6, 12));
    PartInfo nodonor = enemy(2000, 200010, 6, 13); nodonor.P = 0; p.push_back(nodonor);                                             /* no part pointer: dropped */
    const std::vector<Group> g = group_parts(p);
    /* one group per model, named first, alphabetical: Crystal Lizard, Dregling, Human, Soldier, then c4021 */
    assert(g.size() == 5);
    assert(g[0].name == "Crystal Lizard" && g[0].variants.size() == 1);
    assert(g[1].name == "Dregling" && g[1].count == 3 && g[1].variants.size() == 2);
    assert(g[1].variants[0].think == 200010 && g[1].variants[0].count == 2 && g[1].variants[1].think == 200011 && g[1].variants[1].count == 1);   /* the most placed first */
    assert(g[1].rep(0).origslot == 2 && g[1].rep(1).origslot == 4 && g[1].rep(99).origslot == 2 && g[1].rep(-1).origslot == 2);              /* the first part of the variant in load order */
    assert(g[2].name == "Human" && g[2].human && g[2].count == 3 && g[2].variants.size() == 1 && g[2].rows.size() == 2 && g[2].rows[0] == 37 && g[2].rows[1] == 50);
    assert(g[3].name == "Soldier" && g[4].name == "c4021");
    assert(area_has_enemies(g));
    /* a tie in the count: the lower think id first */
    { std::vector<PartInfo> t = { enemy(2000, 200012, 6, 1), enemy(2000, 200011, 6, 2) }; const std::vector<Group> gt = group_parts(t); assert(gt[0].variants[0].think == 200011); }
    /* only humans (and friends): nothing to clone (the Nexus) */
    std::vector<PartInfo> nx; for (int i = 0; i < 14; i++) nx.push_back(human(100 + i, 8, (uint32_t)i + 1)); nx.push_back(enemy(2020, 1, 8, 20));
    const std::vector<Group> gn = group_parts(nx);
    assert(!area_has_enemies(gn) && gn.size() == 1 && gn[0].human && gn[0].variants.size() == 1);
    assert(group_parts({}).empty() && !area_has_enemies(group_parts({})));
}
static void test_human_rows()
{
    Group h; h.human = true; h.rows = { 628, 37, 0, -5, 628, 700 };
    const std::vector<int> r = human_rows(&h);
    assert(r.size() == 5 && r[0] == 628 && r[1] == 37 && r[2] == 700 && r[3] == 50 && r[4] == 27);   /* own rows first (valid ones), then the proven ones, no duplicates */
    const std::vector<int> r0 = human_rows(nullptr);
    assert(r0.size() == 3 && r0[0] == 37 && r0[1] == 50 && r0[2] == 27);
}
static void test_donor()
{
    std::vector<DonorLook> l;
    assert(pick_donor(l) == -1);
    l.resize(4); l[0].active = false; l[0].d2 = 1; l[1].active = true; l[1].d2 = 900; l[2].active = true; l[2].d2 = 25; l[3].active = false; l[3].d2 = 0.5f;
    assert(pick_donor(l) == 2);                                    /* the nearest ACTIVE one, not the nearest */
    l[2].active = false; assert(pick_donor(l) == 1);
    l[1].active = false; assert(pick_donor(l) == -1);
    const float p0[3] = { 0, 0, 0 }, p1[3] = { 1, 22, -3 }, p2[3] = { 0, 5, 0 };
    assert(!donor_active(p0, 0x00190040u) && donor_active(p1, 0x00190040u) && !donor_active(p1, 0x00200040u) && donor_active(p2, 0x40u) && !donor_active(p1, 0x00300040u));
    std::vector<PartInfo> ps = { enemy(2000, 200012, 6, 1), enemy(2000, 200012, 6, 2), enemy(2000, 200010, 6, 3) };
    const std::vector<Group> g = group_parts(ps);
    assert(g[0].variants[0].parts.size() == 2 && g[0].variants[0].parts[1].origslot == 2 && g[0].variants[1].parts.size() == 1);
}
static void test_slots()
{
    std::vector<uint32_t> s(353, 1);
    for (int i = 339; i < 353; i++) s[(size_t)i] = 0;                 /* 1-1: cap 353, n 334, 14 free (339..352) */
    assert(choose_slot(s.data(), 353, 334) == 352 && free_slots(s.data(), 353, 334) == 14);
    s[352] = 7; assert(choose_slot(s.data(), 353, 334) == 351);
    for (int i = 339; i < 353; i++) s[(size_t)i] = 7;
    assert(choose_slot(s.data(), 353, 334) == -1 && free_slots(s.data(), 353, 334) == 0);
    /* a free slot below n + 5 is never chosen (the player and net players live there) */
    s[336] = 0; s[338] = 0; assert(choose_slot(s.data(), 353, 334) == -1);
    /* a hole in the middle: the highest hole */
    s[345] = 0; s[341] = 0; assert(choose_slot(s.data(), 353, 334) == 345);
    assert(choose_slot(nullptr, 10, 1) == -1 && choose_slot(s.data(), 0, 0) == -1 && choose_slot(s.data(), 5000, 0) == -1 && choose_slot(s.data(), 353, 400) == -1);
    assert(free_slots(nullptr, 10, 1) == 0);
    /* Nexus: cap 37, n 20 -> slots 25..36 */
    std::vector<uint32_t> nx(37, 1); for (int i = 21; i < 37; i++) nx[(size_t)i] = 0;
    assert(choose_slot(nx.data(), 37, 20) == 36 && free_slots(nx.data(), 37, 20) == 12);
}
static void test_cap_and_pool()
{
    std::string w;
    assert(allowed_count(3, 0, 14, false, 16, &w) == 3 && w.empty());
    assert(allowed_count(5, 8, 14, false, 16, &w) == 2 && !w.empty());                    /* cap 10 */
    assert(allowed_count(1, 10, 14, false, 16, &w) == 0 && w.find("limit") != std::string::npos);
    assert(allowed_count(5, 0, 3, false, 16, &w) == 3 && w == "No free slot");
    assert(allowed_count(2, 0, 0, false, 16, &w) == 0 && w == "No free slot");
    assert(allowed_count(3, 0, 14, true, 1, &w) == 1 && w == "Humans: pool full");
    assert(allowed_count(3, 0, 14, true, 0, &w) == 0 && w == "Humans: pool full");
    assert(allowed_count(3, 0, 14, true, -1, &w) == 0);                                   /* unknown pool: no humans */
    assert(allowed_count(0, 0, 14, false, 16, &w) == 1 && allowed_count(99, 0, 14, false, 16, &w) == kMaxCount);
    assert(allowed_count(3, 9, 14, true, 5, &w) == 1);                                    /* the cap first */
    /* pool arithmetic */
    uint32_t e[16]; for (int i = 0; i < 16; i++) e[i] = 0x1000 + (uint32_t)i;
    assert(pool_free(e) == 0); e[3] = 0; assert(pool_free(e) == 1); for (int i = 0; i < 16; i++) e[i] = 0; assert(pool_free(e) == 16);
    e[0] = 1; e[15] = 1; assert(pool_free(e) == 14); assert(pool_free(nullptr) == 0);
    assert(pool_free(e, 100) == 14);                                                      /* never reads past 16 */
}
static float len2(float x, float z) { return sqrtf(x * x + z * z); }
static void test_heading()
{
    Heading h;
    h.feed(0, 0); assert(!h.have);
    h.feed(0.3f, 0); assert(!h.have);                      /* too little */
    h.feed(1.0f, 0); assert(h.have && fabsf(h.hx - 1.0f) < 1e-5f && fabsf(h.hz) < 1e-5f);
    h.feed(1.0f, 1.0f); assert(fabsf(h.hz - 1.0f) < 1e-5f && fabsf(h.hx) < 1e-5f);
    h.feed(500.0f, 500.0f); assert(!h.have);                  /* a jump: forgotten */
    h.feed(500.0f, 501.0f); assert(h.have && h.hz > 0.99f);
}
static void test_candidates()
{
    Heading h; h.have = true; h.hx = 0.6f; h.hz = 0.8f;
    for (int n = 1; n <= kMaxCount; n++) for (int k = 0; k < kCandidates; k++) {
        float px[kMaxCount], pz[kMaxCount];
        for (int i = 0; i < n; i++) {
            candidate(h, k, i, n, &px[i], &pz[i]);
            const float d = len2(px[i], pz[i]);
            assert(d > 1.9f && d < 3.4f);                                               /* never 16 m: always 2 - 3.4 m out */
            assert(isfinite(px[i]) && isfinite(pz[i]));
        }
        for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) assert(len2(px[i] - px[j], pz[i] - pz[j]) > 0.4f);    /* no two on top of each other */
        if (k == 0) for (int i = 0; i < n; i++) assert((px[i] * h.hx + pz[i] * h.hz) / len2(px[i], pz[i]) > 0.75f);     /* the first choice is in front */
    }
    /* distinct candidates for one character */
    for (int k = 0; k < kCandidates; k++) for (int m = k + 1; m < kCandidates; m++) {
        float ax, az, bx, bz; candidate(h, k, 0, 1, &ax, &az); candidate(h, m, 0, 1, &bx, &bz);
        assert(len2(ax - bx, az - bz) > 0.5f);
    }
    /* no heading: +z */
    Heading none; float x, z; candidate(none, 0, 0, 1, &x, &z); assert(fabsf(x) < 1e-4f && fabsf(z - 2.8f) < 1e-4f);
    /* a single character with the heading +x: straight at +x, 2.8 m */
    Heading e; e.have = true; e.hx = 1; e.hz = 0; candidate(e, 0, 0, 1, &x, &z); assert(fabsf(x - 2.8f) < 1e-4f && fabsf(z) < 1e-4f);
}
static void test_ground()
{
    const float ok[3] = { 3, 10.0f, 4 }, fell[3] = { 3, 3.0f, 4 }, zero[3] = { 0, 0, 0 }, up[3] = { 3, 40.0f, 4 }, fly[3] = { 3, 17.0f, 4 }, slope[3] = { 3, 8.2f, 4 };
    assert(ground_check(10.0f, ok, 100000, 0) == V_WAIT);                       /* too early */
    assert(ground_check(10.0f, ok, 800000, 0) == V_WAIT);                       /* up, but not for long enough yet */
    assert(ground_check(10.0f, ok, 1600000, 0) == V_OK);
    assert(ground_check(10.0f, slope, 1600000, 0) == V_OK);                     /* 1.8 m lower: stairs, fine */
    assert(ground_check(10.0f, fell, 700000, 0) == V_RETRY);                    /* fell: next candidate, at once */
    assert(ground_check(10.0f, fell, 700000, kCandidates - 1) == V_FAIL);       /* no candidate left */
    assert(ground_check(10.0f, up, 700000, 2) == V_RETRY);
    assert(ground_check(10.0f, fly, 1600000, 0) == V_OK);                        /* a flyer 7 m up is fine */
    assert(ground_check(10.0f, zero, 1000000, 0) == V_WAIT);                    /* not active yet */
    assert(ground_check(10.0f, zero, 5000000, 0) == V_WAIT);                    /* a new character takes a few seconds to become active */
    assert(ground_check(10.0f, zero, 9000000, 0) == V_GONE && ground_check(10.0f, zero, 20000000, kCandidates - 1) == V_GONE);
    /* a character that falls late is still caught while it is watched */
    assert(ground_check(10.0f, fell, 1400000, 1) == V_RETRY);
}
static void test_machine()
{
    Machine m; Request r; r.name = "Dregling";
    assert(!m.busy() && enqueue(m, r, 100) && m.busy() && !enqueue(m, r, 101));
    assert(step(m, Gate::G_SETTLING, true, true, 200).type == Cmd::NONE && m.busy());              /* waits */
    assert(step(m, Gate::G_OK, true, false, 300).type == Cmd::NONE && m.busy());                    /* not scanned yet: waits */
    assert(step(m, Gate::G_OK, false, true, 300).type == Cmd::NONE && m.busy());                    /* stage not idle: waits */
    Cmd c = step(m, Gate::G_OK, true, true, 400); assert(c.type == Cmd::SPAWN && c.req.name == "Dregling" && !m.busy());
    assert(step(m, Gate::G_OK, true, true, 500).type == Cmd::NONE);
    /* a game menu is refused at once with its text */
    enqueue(m, r, 1000); c = step(m, Gate::G_MENU, true, true, 1001); assert(c.type == Cmd::FAIL && c.msg == "Not now: in a menu" && !m.busy());
    enqueue(m, r, 1000); c = step(m, Gate::G_DEAD, true, true, 1001); assert(c.type == Cmd::FAIL && c.msg == "Not now: you are dead");
    enqueue(m, r, 1000); c = step(m, Gate::G_NO_PLAYER, true, true, 1001); assert(c.type == Cmd::FAIL);
    /* a gate that never opens times out */
    enqueue(m, r, 1000); assert(step(m, Gate::G_LOADING, true, true, 1000 + 2999999).type == Cmd::NONE);
    c = step(m, Gate::G_LOADING, true, true, 1000 + 3000000); assert(c.type == Cmd::FAIL && c.msg == "Not now: loading" && !m.busy());
    enqueue(m, r, 5000); c = step(m, Gate::G_OK, false, true, 5000 + 3000000); assert(c.type == Cmd::FAIL && c.msg == "Not now: loading");
    /* clock going backwards: fails rather than waiting for ever */
    enqueue(m, r, 9000); c = step(m, Gate::G_LOADING, true, true, 10); assert(c.type == Cmd::FAIL);
}
static void test_batch()
{
    bool bad;
    Batch b; b.name = "Dregling"; b.side = S_HOSTILE; b.wanted = 2; b.created = 2; b.ok = 2;
    assert(!b.pending() && batch_text(b, &bad) == "Spawned 2x Dregling (hostile)" && !bad);
    b.ok = 1; b.failed_ground = 1; assert(batch_text(b, &bad) == "Spawned 1x Dregling (hostile), 1 had no ground" && !bad);
    b.ok = 0; b.failed_ground = 2; assert(batch_text(b, &bad) == "No safe ground in front of you" && bad);
    b.ok = 1; b.failed_ground = 0; b.created = 1; b.limit = "No free slot"; assert(batch_text(b, &bad) == "Spawned 1x Dregling (hostile), No free slot");
    Batch h; h.name = "Human"; h.human = true; h.side = S_FRIENDLY; h.wanted = 1; h.created = 1; h.ok = 1;
    assert(batch_text(h, &bad) == "Spawned 1x Human (friendly). Kills give real souls");
    Batch z; z.name = "Human"; z.human = true; z.wanted = 1; z.failed_create = 1; assert(batch_text(z, &bad) == "Humans: pool full" && bad);
    Batch y; y.name = "Soldier"; y.wanted = 1; y.failed_create = 1; assert(batch_text(y, &bad) == "Could not create Soldier" && bad);
    Batch l; l.name = "Soldier"; l.limit = "No free slot"; assert(batch_text(l, &bad) == "No free slot" && bad);
    Batch g; g.name = "Dregling"; g.wanted = 1; g.created = 1; g.failed_start = 1; assert(!g.pending() && batch_text(g, &bad) == "Did not appear: try again" && bad);
    g.wanted = 2; g.created = 2; g.ok = 1; assert(batch_text(g, &bad) == "Spawned 1x Dregling (hostile), 1 did not appear" && !bad);
    Batch p; p.wanted = 3; p.created = 3; p.ok = 1; p.failed_ground = 1; assert(p.pending());
    assert(team_of(S_HOSTILE) == 6 && team_of(S_FRIENDLY) == 12);
}
static void test_sel_rows()
{
    std::vector<PartInfo> p = { enemy(2000, 200010, 6, 1), enemy(2000, 200011, 6, 4), enemy(2010, 201000, 6, 2), human(37, 6, 3) };
    const std::vector<Group> g = group_parts(p);          /* Dregling (2 variants), Human, Soldier */
    assert(g.size() == 3);
    Sel s; sel_rekey(s, g); assert(s.model == 0 && s.key_model == 2000 && s.variant == 0);
    sel_variant(s, g, +1); assert(s.variant == 1); sel_variant(s, g, +1); assert(s.variant == 0); sel_variant(s, g, -1); assert(s.variant == 1);   /* wraps */
    sel_model(s, g, +1); assert(s.model == 1 && s.key_model == 0 && s.variant == 0);            /* a model change restarts the variant */
    sel_variant(s, g, +1); assert(s.variant == 0);                                                 /* one variant: stays */
    sel_model(s, g, +1); sel_model(s, g, +1); assert(s.model == 0);       /* wraps */
    sel_model(s, g, -1); assert(s.model == 2 && s.key_model == 2010);
    sel_side(s, 1); assert(s.side == S_FRIENDLY); sel_side(s, 1); assert(s.side == S_HOSTILE);
    s.count = 5; sel_count(s, +1); assert(s.count == 1); sel_count(s, -1); assert(s.count == 5);
    const std::vector<int> hr = human_rows(&g[1]); sel_row(s, hr, +1); assert(s.row == 1); s.row = (int)hr.size() - 1; sel_row(s, hr, +1); assert(s.row == 0); sel_row(s, {}, 1); assert(s.row == 0);
    /* a rescan keeps the model: Soldier is now first */
    std::vector<PartInfo> p2 = { enemy(2010, 201000, 6, 2), enemy(3110, 311005, 6, 3) };
    const std::vector<Group> g2 = group_parts(p2);
    s.variant = 3; sel_rekey(s, g2); assert(g2[(size_t)s.model].model == 2010 && s.variant == 0);
    s.key_model = 9999; sel_rekey(s, g2); assert(s.model == 0);                                                                         /* gone: the first */
    sel_rekey(s, {}); assert(s.model == 0 && s.key_model == -1);
    sel_variant(s, {}, 1); assert(s.variant == 0);
    /* rows */
    PageState st; st.player = true; st.gate = Gate::G_OK; st.scanned = true; st.groups = &g; st.hrows = hr; st.free_slots = 14; st.pool = 1; st.alive = 2;
    st.sel.model = 1; st.sel.count = 3;
    assert(g[1].human);
    std::vector<modui::Row> rows; std::vector<int> ids; build_rows(&rows, &ids, st);
    assert(rows.size() == ids.size() && rows.size() == 12);
    auto row = [&](int id) -> const modui::Row& { for (size_t i = 0; i < ids.size(); i++) if (ids[i] == id) return rows[i]; assert(0); return rows[0]; };
    assert(row(SP_MODEL).value == "Human" && row(SP_MODEL).enabled && row(SP_ROW).enabled && row(SP_ROW).value == "Row 37");
    assert(row(SP_COUNT).value == "3" && row(SP_SIDE).value == "Hostile" && row(SP_GO).enabled && row(SP_DESPAWN).enabled && row(SP_DESPAWN).value == "(2)");
    assert(row(SP_SLOTS).value == "14" && row(SP_POOL).value == "1 free of 16" && row(SP_ALIVE).value == "2 / 10");
    assert(row(SP_NOTE_FRIEND).help.find("do not follow") != std::string::npos && row(SP_NOTE_SOULS).help.find("real souls") != std::string::npos);
    for (const modui::Row& r : rows) assert(r.help.size() < 80 && !r.label.empty());          /* a help line fits the panel */
    st.sel.model = 0; rows.clear(); ids.clear(); build_rows(&rows, &ids, st);
    assert(row(SP_MODEL).value == "Dregling" && !row(SP_ROW).enabled && row(SP_ROW).value == "-");
    assert(row(SP_VARIANT).enabled && row(SP_VARIANT).value == "1 / 2" && row(SP_VARIANT).help.find("200010") != std::string::npos);
    st.sel.variant = 1; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(row(SP_VARIANT).value == "2 / 2" && row(SP_VARIANT).help.find("200011") != std::string::npos);
    st.sel.model = 2; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(!row(SP_VARIANT).enabled);      /* Soldier: one variant */
    st.sel.model = 0; st.sel.variant = 0;
    /* availability: a far model is marked and cannot be spawned; humans are always available */
    st.avail = { 1, 0, 1 }; st.sel.model = 2; rows.clear(); ids.clear(); build_rows(&rows, &ids, st);
    assert(row(SP_MODEL).value == "Soldier" && row(SP_GO).enabled);
    st.avail = { 0, 0, 0 }; st.sel.model = 0; rows.clear(); ids.clear(); build_rows(&rows, &ids, st);
    assert(row(SP_MODEL).value == "Dregling (far)" && !row(SP_GO).enabled && row(SP_MODEL).enabled && row(SP_GO).help.find("closer") != std::string::npos);
    st.sel.model = 1; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(row(SP_MODEL).value == "Human (far)" && !row(SP_GO).enabled);
    st.avail = { 0, 1, 0 }; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(row(SP_MODEL).value == "Human" && row(SP_GO).enabled);
    { std::vector<DonorLook> lk(2); assert(!group_available(lk)); lk[1].active = true; assert(group_available(lk)); assert(!group_available({})); }
    assert(ground_id(0, 5) != ground_id(1, 5) && ground_id(0, 5) != ground_id(0, 6) && ground_id(2, 7) == ground_id(2, 7));
    st.avail.clear(); st.sel.model = 0; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(row(SP_GO).enabled);     /* unknown = yes */
    /* the Nexus: friendly NPCs only -> everything off, with a reason */
    std::vector<PartInfo> nx; for (int i = 0; i < 4; i++) nx.push_back(human(600 + i, 8, (uint32_t)i + 1));
    const std::vector<Group> gn = group_parts(nx);
    st.groups = &gn; rows.clear(); ids.clear(); build_rows(&rows, &ids, st);
    assert(!row(SP_MODEL).enabled && row(SP_MODEL).value == "none here" && !row(SP_GO).enabled && !row(SP_SIDE).enabled && !row(SP_COUNT).enabled && !row(SP_ROW).enabled);
    assert(row(SP_MODEL).help.find("1-1") != std::string::npos);
    /* not scanned yet / no player */
    st.scanned = false; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(!row(SP_GO).enabled && row(SP_MODEL).help.find("Reading") != std::string::npos && row(SP_SLOTS).value == "-");
    st.player = false; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(!row(SP_GO).enabled && row(SP_MODEL).help.find("player") != std::string::npos);
    st.groups = nullptr; st.scanned = true; st.player = true; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(!row(SP_GO).enabled);   /* no groups pointer: no crash */
    st.pool = -1; rows.clear(); ids.clear(); build_rows(&rows, &ids, st); assert(row(SP_POOL).value == "-");
}
int main()
{
    test_names(); test_blocked(); test_group(); test_donor(); test_human_rows(); test_slots(); test_cap_and_pool(); test_heading(); test_candidates();
    test_ground(); test_machine(); test_batch(); test_sel_rows();
    printf("test_modmenu_spawn: all passed\n");
    return 0;
}
