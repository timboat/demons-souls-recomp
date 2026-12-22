/* rsx_ui_edge.h (DES_UI_EDGE, NOTES fix 337): UI sprites cut from an atlas take nothing from the texels beside them
 * above 1x. A small software rasteriser (pixel centres at .5, top-left rule, bilinear) draws one sprite whose own
 * texels are 0 and whose neighbours are 1, so a pixel's value is the share of the neighbours in it. */
#include "rsx_ui_edge.h"
#include <assert.h>
#include <stdio.h>

#define AW 64
#define AH 64
enum { FL = 12, POS = 0, COL = 4, UV = 8 };   /* floats per vertex: position, colour, UV, as the renderers lay them out */

static float sprite[4];                       /* u0, v0, u1, v1 of the sprite in the atlas, texels */
static float texel(int x, int y) { return x >= sprite[0] && x < sprite[2] && y >= sprite[1] && y < sprite[3] ? 0.0f : 1.0f; }
static float bilinear(float u, float v)
{
    const float x = u * AW - 0.5f, y = v * AH - 0.5f;
    const float fx = floorf(x), fy = floorf(y), a = x - fx, b = y - fy;
    const int i = (int)fx, j = (int)fy;
    return (texel(i, j) * (1 - a) + texel(i + 1, j) * a) * (1 - b) + (texel(i, j + 1) * (1 - a) + texel(i + 1, j + 1) * a) * b;
}

static void quad(float* f, float x0, float y0, float x1, float y1, int mirror)
{
    const float x[4] = { x0, x1, x1, x0 }, y[4] = { y0, y0, y1, y1 };
    memset(f, 0, sizeof(float) * FL * 4);
    for (int i = 0; i < 4; i++) {
        const int right = (i == 1 || i == 2) ^ mirror;
        f[i * FL + POS] = x[i] * 8.0f; f[i * FL + POS + 1] = y[i] * 8.0f;   /* 1/8 px, as the Common program takes them */
        f[i * FL + COL] = (float)i;
        f[i * FL + UV] = (right ? sprite[2] : sprite[0]) / AW;
        f[i * FL + UV + 1] = (i >= 2 ? sprite[3] : sprite[1]) / AH;
    }
}

/* Draw at `scale`: the largest neighbour share of any pixel; *covered = pixels drawn, each exactly once. */
static float draw(const float* f, unsigned nq, float scale, int* covered, float* uv_at_middle)
{
    static unsigned char hit[256][256];
    float worst = 0;
    memset(hit, 0, sizeof hit);
    *covered = 0;
    for (unsigned q = 0; q < nq; q++) {
        const float* a = f + q * 4 * FL; const float* c = a + 2 * FL;
        const float x0 = a[0] / 8 * scale, y0 = a[1] / 8 * scale, x1 = c[0] / 8 * scale, y1 = c[1] / 8 * scale;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) {
                const float px = x + 0.5f, py = y + 0.5f;
                if (px < x0 || px >= x1 || py < y0 || py >= y1) continue;
                const float s = (px - x0) / (x1 - x0), t = (py - y0) / (y1 - y0);
                const float u = a[UV] + (c[UV] - a[UV]) * s, v = a[UV + 1] + (c[UV + 1] - a[UV + 1]) * t;
                const float n = bilinear(u, v);
                if (n > worst) worst = n;
                assert(!hit[y][x]);
                hit[y][x] = 1; ++*covered;
                if (uv_at_middle && x == (int)(20 * scale) && y == (int)(20 * scale)) { uv_at_middle[0] = u; uv_at_middle[1] = v; }
            }
    }
    return worst;
}

static float run(int mode, float x, float y, float w, float h, int mirror, float scale, int* covered, float* mid)
{
    const rsx_ui_edge_units k = { 1.0f / 8.0f, AW, AH };
    float in[4 * FL], out[9 * 4 * FL];
    unsigned nq = 1;
    quad(in, x, y, x + w, y + h, mirror);
    if (mode == RSX_UI_EDGE_OFF) memcpy(out, in, sizeof in);
    else nq = rsx_ui_edge_quads(mode, in, 1, FL, POS, UV, &k, out);
    assert(nq == (mode == RSX_UI_EDGE_CLAMP || mode == RSX_UI_EDGE_TEXEL ? 9u : 1u));
    return draw(out, nq, scale, covered, mid);
}

static void test_sprites(void)
{
    static const float scales[] = { 1.25f, 1.5f, 2.0f, 3.0f, 4.0f };
    sprite[0] = 10; sprite[1] = 12; sprite[2] = 26; sprite[3] = 32;   /* 16 x 20 texels */
    int c0, c1;
    for (int mirror = 0; mirror < 2; mirror++) {
        assert(run(RSX_UI_EDGE_OFF, 11, 9, 16, 20, mirror, 1.0f, &c0, NULL) < 1e-4f);      /* 720p, 1:1: clean */
        for (int s = 0; s < 5; s++) {
            float m0[2], m1[2];
            const float off = run(RSX_UI_EDGE_OFF, 11, 9, 16, 20, mirror, scales[s], &c0, m0);
            assert(off > 0.09f);                                                            /* the lines */
            for (int mode = RSX_UI_EDGE_CLAMP; mode <= RSX_UI_EDGE_INSET; mode++) {
                assert(run(mode, 11, 9, 16, 20, mirror, scales[s], &c1, m1) < 1e-4f);
                assert(c1 == c0);                                                           /* no pixel lost or drawn twice */
                if (mode != RSX_UI_EDGE_INSET)
                    assert(fabsf(m0[0] - m1[0]) < 1e-5f && fabsf(m0[1] - m1[1]) < 1e-5f);   /* the inside is unmoved */
            }
        }
    }
    printf("1:1 sprite, 2x: neighbour share %.3f -> %.3f\n", run(RSX_UI_EDGE_OFF, 11, 9, 16, 20, 0, 2, &c0, NULL),
           run(RSX_UI_EDGE_CLAMP, 11, 9, 16, 20, 0, 2, &c0, NULL));
    /* a sprite enlarged by the game (4 x 4 texels over 24 x 24 px) shows its neighbours at 720p too: clamp = the same
     * share as there, texel = none */
    sprite[0] = 10; sprite[1] = 12; sprite[2] = 14; sprite[3] = 16;
    const float g1 = run(RSX_UI_EDGE_OFF, 11, 9, 24, 24, 0, 1, &c0, NULL), g2 = run(RSX_UI_EDGE_OFF, 11, 9, 24, 24, 0, 2, &c0, NULL);
    const float gc = run(RSX_UI_EDGE_CLAMP, 11, 9, 24, 24, 0, 2, &c0, NULL);
    assert(g2 > g1 && fabsf(gc - g1) < 1e-4f);
    assert(run(RSX_UI_EDGE_TEXEL, 11, 9, 24, 24, 0, 2, &c0, NULL) < 1e-4f);
    /* one texel stretched along a bar: every pixel takes the middle of it across, no neighbour with texel */
    sprite[2] = 11;
    assert(run(RSX_UI_EDGE_TEXEL, 11, 9, 20, 4, 0, 2, &c0, NULL) < 1e-4f && c0 == 40 * 8);
}

static void test_draw_state(void)
{
    static rsx_dispatch r;
    rsx_ui_edge_units k;
    memset(&r, 0, sizeof r);
    assert(rsx_ui_program_kind(&r) == 0);
    memcpy(r.vp, RSX_UI_VP_COMMON, sizeof RSX_UI_VP_COMMON);
    assert(rsx_ui_program_kind(&r) == 1);
    memset(r.vp, 0, sizeof r.vp);
    memcpy(r.vp, RSX_UI_VP_FONT, sizeof RSX_UI_VP_FONT);
    assert(rsx_ui_program_kind(&r) == 2);
    assert(!rsx_ui_edge_get_units(&r, 2, &k));   /* no texture */
    r.regs[0x1A0C >> 2] = 0x80000000u;           /* unit 0 enabled, 512 x 256 */
    r.regs[0x1A18 >> 2] = (512u << 16) | 256u;
    assert(rsx_ui_edge_get_units(&r, 2, &k) && k.px == 1 && k.tu == 512 && k.tv == 256);
    assert(!rsx_ui_edge_get_units(&r, 1, &k));   /* Common without its scales */
    const float px = 0.125f, uv = 0.25f;
    memcpy(&r.constants[467][0], &px, 4);
    memcpy(&r.constants[467][2], &uv, 4);
    assert(rsx_ui_edge_get_units(&r, 1, &k) && k.px == 0.125f && k.tu == 128 && k.tv == 64);
    r.regs[0x1A04 >> 2] = 0x40u << 8;            /* unnormalised: the coordinates are texels */
    assert(rsx_ui_edge_get_units(&r, 1, &k) && k.tu == 0.25f && k.tv == 0.25f);
    assert(rsx_ui_edge_get_units(&r, 2, &k) && k.tu == 1 && k.tv == 1);
}

int main(void)
{
    assert(rsx_ui_edge_parse("off") == 0 && rsx_ui_edge_parse("0") == 0);   /* the way back */
    assert(rsx_ui_edge_parse(NULL) == RSX_UI_EDGE_CLAMP && rsx_ui_edge_parse("") == RSX_UI_EDGE_CLAMP &&
           rsx_ui_edge_parse("x") == RSX_UI_EDGE_CLAMP);
    assert(rsx_ui_edge_parse("clamp") == 1 && rsx_ui_edge_parse("1") == 1 && rsx_ui_edge_parse("texel") == 2 &&
           rsx_ui_edge_parse("inset") == 3 && rsx_ui_edge_parse("4") == 4 && rsx_ui_edge_parse("11") == RSX_UI_EDGE_CLAMP);
    if (!getenv("DES_UI_EDGE") && !getenv("LD_UI_EDGE"))
        assert(rsx_ui_edge_mode() == RSX_UI_EDGE_CLAMP);   /* the default */
    test_sprites();
    test_draw_state();
    puts("ui edge: ok");
    return 0;
}
