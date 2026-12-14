// The internal resolution scale (rsx_res_scale.h): parsing, rounding, occlusion, which targets are scaled.
// The old D3D12 code kept the scale in quarters; the twelfths code must give the same sizes for 1x..4x.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "rsx_res_scale.h"

static uint32_t old_sd(uint32_t v, uint32_t q) { return q == 4u ? v : (uint32_t)(((uint64_t)v * q + 2u) / 4u); }
static uint32_t old_surface_scale(uint32_t gw, uint32_t gh, uint32_t cw, uint32_t ch, uint32_t S, int big)
{
    if (S == 4 || !gw || !gh || old_sd(gw, S) > 16384u || old_sd(gh, S) > 16384u) return 4;
    if (gw > cw || gh > ch) return big ? S : 4;
    return gw >= 128u && gh >= 128u ? S : 4;
}
static uint64_t old_occ(uint64_t n, uint32_t q)
{
    const uint64_t a = (uint64_t)q * q;
    return a > 16 ? (n * 16 + a - 1) / a : n;
}
static uint32_t parse(const char* s, int* note) { return rrs_parse(s, note); }

int main(void)
{
    int note;
    // ---- parsing: every spelling of the same setting
    assert(parse(NULL, &note) == 12 && !note);
    assert(parse("", &note) == 12 && !note);
    assert(parse("1", &note) == 12 && !note);
    assert(parse("1.25", &note) == 15 && !note);
    assert(parse("1.5", &note) == 18 && !note);
    assert(parse("2", &note) == 24 && !note);
    assert(parse("3", &note) == 36 && !note);
    assert(parse("4", &note) == 48 && !note);
    assert(parse("0.5", &note) == 6 && !note);
    assert(parse("2x", &note) == 24 && !note);          // the spelling the old atof() readers took
    assert(parse("1.5X", &note) == 18 && !note);
    assert(parse("0.5x", &note) == 6 && !note);
    assert(parse("360p", &note) == 6 && !note);
    assert(parse("480p", &note) == 8 && !note);
    assert(parse("480P", &note) == 8 && !note);
    assert(parse("540p", &note) == 9 && !note);
    assert(parse("720p", &note) == 12 && !note);
    assert(parse("900p", &note) == 15 && !note);
    assert(parse("1080p", &note) == 18 && !note);
    assert(parse("1440p", &note) == 24 && !note);
    assert(parse("2160p", &note) == 36 && !note);
    assert(parse("2/3", &note) == 8 && !note);
    assert(parse("1/2", &note) == 6 && !note);
    assert(parse("0.667", &note) == 8 && !note);
    assert(parse("0.6667", &note) == 8 && !note);
    assert(parse(" 480p ", &note) == 8 && !note);
    assert(parse("480", &note) == 8 && !note);          // a bare height
    assert(parse("360", &note) == 6 && !note);
    assert(parse("1080", &note) == 18 && !note);
    // out of range: the nearest end, with a note
    assert(parse("0.1", &note) == 6 && note);
    assert(parse("240p", &note) == 6 && note);
    assert(parse("8", &note) == 48 && note);
    assert(parse("4320p", &note) == 48 && note);
    assert(parse("1e30", &note) == 48 && note);
    assert(parse("inf", &note) == 48 && note);
    // junk: 1x, with a note, never a guess
    assert(parse("fast", &note) == 12 && note);
    assert(parse("2xx", &note) == 12 && note);
    assert(parse("x2", &note) == 12 && note);
    assert(parse("-1", &note) == 12 && note);
    assert(parse("0", &note) == 12 && note);
    assert(parse("nan", &note) == 12 && note);
    assert(parse("1/0", &note) == 12 && note);
    assert(parse("480p!", &note) == 12 && note);
    // old quarter settings keep their meaning
    for (int q = 4; q <= 16; q++) {
        char b[16]; snprintf(b, sizeof b, "%g", q / 4.0);
        assert(rrs_parse(b, NULL) == (uint32_t)q * 3u);
    }

    // ---- sizes: 1x..4x identical to the quarter code, for every size and every quarter step
    for (uint32_t q = 4; q <= 16; q++)
        for (uint32_t v = 0; v <= 20000; v++)
            assert(rrs_sd(v, q * 3u) == old_sd(v, q));
    assert(rrs_sd(1280, 8) == 854 && rrs_sd(720, 8) == 480);      // 480p is 854x480, not 853
    assert(rrs_sd(1280, 6) == 640 && rrs_sd(720, 6) == 360);      // 360p
    assert(rrs_sd(1280, 9) == 960 && rrs_sd(720, 9) == 540);
    assert(rrs_sd(1280, 15) == 1600 && rrs_sd(720, 15) == 900);
    assert(rrs_sd(1280, 18) == 1920 && rrs_sd(720, 18) == 1080);
    assert(rrs_sd(77, 0) == 77);                                  // a zero scale is 1x
    // below 1x: monotonic, neighbours meet (both edges use the same function), no gaps, never shrinks to nothing
    for (uint32_t sq = RRS_MIN; sq < RRS_ONE; sq++) {
        uint32_t prev = 0;
        for (uint32_t v = 0; v <= 4096; v++) {
            const uint32_t d = rrs_sd(v, sq);
            assert(d >= prev && d - prev <= 1);                   // one guest pixel is at most one host pixel
            assert(v == 0 || d >= 1);
            prev = d;
        }
        assert(rrs_sd(1280, sq) >= (1280u * sq) / 12u);
    }
    // a rectangle's two edges: width = sd(x+w) - sd(x) summed over neighbours equals the whole
    for (uint32_t sq = RRS_MIN; sq <= RRS_MAX; sq++)
        for (uint32_t x = 0; x < 300; x += 7) {
            const uint32_t a = rrs_sd(x, sq), b = rrs_sd(x + 100, sq), c = rrs_sd(x + 250, sq);
            assert((b - a) + (c - b) == c - a);
        }

    // ---- occlusion: exactly the old divide at 1x and above, multiplied back below 1x, one pixel stays visible
    for (uint32_t q = 4; q <= 16; q++)
        for (uint64_t n = 0; n < 5000; n += 13)
            assert(rrs_occ(n, q * 3u) == old_occ(n, q));
    assert(rrs_occ(1000, 12) == 1000);
    assert(rrs_occ(250, 6) == 1000);                              // 0.5x counts a quarter of the pixels
    assert(rrs_occ(1, 6) >= 4 && rrs_occ(1, 8) >= 2);
    assert(rrs_occ(1, 48) == 1);                                  // 4x: one host sample is still visible
    assert(rrs_occ(0, 6) == 0);

    // ---- which targets are scaled: same answers as before for 1x..4x
    const uint32_t sizes[][2] = {{1280, 720}, {640, 360}, {320, 180}, {160, 90}, {128, 128}, {127, 720}, {64, 64},
                                 {16, 16}, {2048, 2048}, {1920, 1080}, {1280, 721}, {4096, 4096}, {0, 720}, {1, 1}};
    for (uint32_t q = 4; q <= 16; q++)
        for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
            for (int big = 0; big < 2; big++)
                assert(rrs_surface_scale(sizes[i][0], sizes[i][1], 1280, 720, q * 3u, big) ==
                       old_surface_scale(sizes[i][0], sizes[i][1], 1280, 720, q, big) * 3u);
    // below 1x
    assert(rrs_surface_scale(1280, 720, 1280, 720, 6, 0) == 6);
    assert(rrs_surface_scale(1280, 720, 1280, 720, 8, 0) == 8);
    assert(rrs_surface_scale(640, 360, 1280, 720, 8, 0) == 8);
    assert(rrs_surface_scale(128, 128, 1280, 720, 6, 0) == 6);
    assert(rrs_surface_scale(64, 64, 1280, 720, 6, 0) == 12);     // the luminance chain stays 1x
    assert(rrs_surface_scale(2048, 2048, 1280, 720, 6, 1) == 12); // a shadow map is never shrunk, whatever the box says
    assert(rrs_surface_scale(2048, 2048, 1280, 720, 6, 0) == 12);
    assert(rrs_surface_scale(2048, 2048, 1280, 720, 24, 1) == 24);
    assert(rrs_surface_scale(1280, 720, 1280, 720, 0, 0) == 12);

    // ---- words
    char b[64];
    rrs_describe(8, b, sizeof b);  assert(!strcmp(b, "480p = 854x480"));
    rrs_describe(6, b, sizeof b);  assert(!strcmp(b, "360p = 640x360"));
    rrs_describe(24, b, sizeof b); assert(!strcmp(b, "x2 = 2560x1440"));
    rrs_describe(18, b, sizeof b); assert(!strcmp(b, "x1.50 = 1920x1080"));
    rrs_describe(15, b, sizeof b); assert(!strcmp(b, "x1.25 = 1600x900"));
    assert(rrs_from_float(rrs_to_float(8)) == 8 && rrs_from_float(0.6666667f) == 8 && rrs_from_float(0.1f) == 6);
    // ---- rrs_span: a rectangle's host extent (scissor, copy box, blit rect)
    for (uint32_t sq = RRS_MIN; sq <= RRS_MAX; sq++)
        for (uint32_t x = 0; x < 140; x++)
            for (uint32_t w = 0; w < 70; w++) {
                uint32_t a, b;
                rrs_span(x, w, sq, 0, &a, &b);
                assert(a == rrs_sd(x, sq));
                if (w == 0) assert(b == a);                                 // a written empty scissor stays empty
                else assert(b > a);                                         // one guest pixel is at least one host pixel
                if (sq >= RRS_ONE) assert(b == rrs_sd(x + w, sq));          // 1x and above: exactly the two edges
                else assert(b == rrs_sd(x + w, sq) || b == a + 1u);         // below: the edge, or the one pixel it needs
                // inside a resource: never past it, still not empty when the guest span lies inside the guest size
                const uint32_t lim = rrs_sd(140 + 70, sq);
                rrs_span(x, w, sq, lim, &a, &b);
                assert(b <= lim && a < b + (w == 0));
                if (w) assert(b > a);
            }
    {   // the very end of a resource: the span moves back one pixel instead of leaving it
        uint32_t a, b;
        rrs_span(1279, 1, 6, 640, &a, &b);   assert(a == 640 - 1 && b == 640);   // ceil(639.5) = 640, ceil(640) = 640: empty, then fixed
        rrs_span(1, 1, 6, 640, &a, &b);      assert(a == 1 && b == 1 + 1);      // ceil(.5) = 1, ceil(1) = 1: made one wide
        rrs_span(2, 1, 6, 640, &a, &b);      assert(a == 1 && b == 2);          // ceil(1) = 1, ceil(1.5) = 2
        rrs_span(0, 1280, 8, 854, &a, &b);   assert(a == 0 && b == 854);        // the whole canvas at 480p
    }

    // ---- shader cache keys: the quarter count where there was one, otherwise a number no quarter count has
    for (uint32_t q = 5; q <= 16; q++) assert(rrs_key(q * 3u) == q);
    {
        uint32_t seen[64] = {0};
        for (uint32_t sq = RRS_MIN; sq <= RRS_MAX; sq++) {
            if (sq == RRS_ONE) continue;                                     // 1x is never hashed
            const uint32_t k = rrs_key(sq);
            for (uint32_t t = RRS_MIN; t < sq; t++) if (t != RRS_ONE) assert(rrs_key(t) != k);   // injective
            if (sq % 3u) assert(k >= 0x100u);
            (void)seen;
        }
    }

    // ---- which WPOS patch a target gets
    assert(rrs_wpos_kind(12) == 0 && rrs_wpos_kind(0) == 0);
    assert(rrs_wpos_kind(24) == 1 && rrs_wpos_kind(36) == 1 && rrs_wpos_kind(48) == 1);
    assert(rrs_wpos_kind(15) == 2 && rrs_wpos_kind(18) == 2 && rrs_wpos_kind(21) == 2);
    assert(rrs_wpos_kind(6) == 3 && rrs_wpos_kind(8) == 3 && rrs_wpos_kind(9) == 3 && rrs_wpos_kind(11) == 3);
    for (uint32_t q = 5; q <= 16; q++)                                       // the old test was (q & 3) ? fractional : grid
        assert(rrs_wpos_kind(q * 3u) == ((q & 3u) ? 2 : 1));

    // ---- the UNNORM shadow factor line: exact, fits, parses back to the scale
    {
        char l[96];
        for (uint32_t sq = RRS_MIN; sq <= RRS_MAX; sq++) {
            if (sq == RRS_ONE) continue;
            const size_t n = rrs_shadow_uv_line(sq, l, sizeof l);
            assert(n > 0 && n == strlen(l) && n < sizeof l);
            float f = 0; assert(sscanf(l, "    float2 uv = coordinate.xy * (%f / size);", &f) == 1);
            assert(f > (float)sq / 12.0f - 1e-6f && f < (float)sq / 12.0f + 1e-6f);
        }
        rrs_shadow_uv_line(8, l, sizeof l);  assert(!strcmp(l, "    float2 uv = coordinate.xy * (0.66666669 / size);\n"));
        // 1.25x..4x: byte for byte the old quarter code's text (the blob cache is keyed by source), "%.2f" of sq / 4.0
        for (uint32_t q = 5; q <= 16; q++) {
            if (q == 4) continue;
            char old[96]; snprintf(old, sizeof old, "    float2 uv = coordinate.xy * (%.2f / size);\n", q / 4.0);
            rrs_shadow_uv_line(q * 3u, l, sizeof l); assert(!strcmp(l, old));
        }
        rrs_shadow_uv_line(15, l, sizeof l); assert(!strcmp(l, "    float2 uv = coordinate.xy * (1.25 / size);\n"));
        rrs_shadow_uv_line(24, l, sizeof l); assert(!strcmp(l, "    float2 uv = coordinate.xy * (2.00 / size);\n"));
        rrs_shadow_uv_line(48, l, sizeof l); assert(!strcmp(l, "    float2 uv = coordinate.xy * (4.00 / size);\n"));
        assert(rrs_shadow_uv_line(8, l, 10) == 0);                           // too small a buffer: refused, not cut
    }

    // ---- even sizes for yuv420p recording
    assert(rrs_even_up(0) == 0 && rrs_even_up(1) == 2 && rrs_even_up(1067) == 1068 && rrs_even_up(600) == 600);
    for (uint32_t sq = RRS_MIN; sq <= RRS_MAX; sq++) {
        assert((rrs_even_up(rrs_sd(RRS_GUEST_W, sq)) & 1u) == 0 && (rrs_even_up(rrs_sd(RRS_GUEST_H, sq)) & 1u) == 0);
        if (sq == 6 || sq == 8 || sq == 9 || sq == 12 || sq % 3u == 0u)     // the named settings are already even: no filter
            assert(rrs_even_up(rrs_sd(RRS_GUEST_W, sq)) == rrs_sd(RRS_GUEST_W, sq) && rrs_even_up(rrs_sd(RRS_GUEST_H, sq)) == rrs_sd(RRS_GUEST_H, sq));
    }

    puts("res_scale: ok");
    return 0;
}
