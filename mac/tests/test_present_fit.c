// How the 16:9 picture is fitted into windows of other shapes (rsx_present_fit.h): letterbox, stretch, crop.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "rsx_present_fit.h"

static int near(float a, float b) { return fabsf(a - b) < 1e-4f; }

int main(void)
{
    int note, w, h;
    // ---- parsing
    assert(rpf_parse_policy(NULL, RPF_LETTERBOX, &note) == RPF_LETTERBOX && !note);
    assert(rpf_parse_policy("", RPF_STRETCH, &note) == RPF_STRETCH && !note);
    assert(rpf_parse_policy("auto", RPF_STRETCH, &note) == RPF_STRETCH && !note);
    assert(rpf_parse_policy("Letterbox", RPF_CROP, &note) == RPF_LETTERBOX && !note);
    assert(rpf_parse_policy("FIT", RPF_CROP, &note) == RPF_LETTERBOX && !note);
    assert(rpf_parse_policy("stretch", RPF_LETTERBOX, &note) == RPF_STRETCH && !note);
    assert(rpf_parse_policy("crop", RPF_LETTERBOX, &note) == RPF_CROP && !note);
    assert(rpf_parse_policy("fill", RPF_LETTERBOX, &note) == RPF_CROP && !note);
    assert(rpf_parse_policy("sideways", RPF_STRETCH, &note) == RPF_STRETCH && note);
    assert(rpf_parse_filter(NULL, &note) == RPF_SMOOTH && !note);
    assert(rpf_parse_filter("nearest", &note) == RPF_NEAREST && !note);
    assert(rpf_parse_filter("POINT", &note) == RPF_NEAREST && !note);
    assert(rpf_parse_filter("bilinear", &note) == RPF_SMOOTH && !note);
    assert(rpf_parse_filter("lanczos", &note) == RPF_SMOOTH && note);
    assert(rpf_parse_size("960x720", &w, &h, &note) && w == 960 && h == 720 && !note);
    assert(rpf_parse_size(" 1024X768 ", &w, &h, &note) && w == 1024 && h == 768 && !note);
    assert(rpf_parse_size("640*480", &w, &h, &note) && w == 640 && h == 480);
    assert(!rpf_parse_size(NULL, &w, &h, &note) && !note && w == 0);
    assert(!rpf_parse_size("", &w, &h, &note) && !note);
    assert(!rpf_parse_size("0x480", &w, &h, &note) && note);
    assert(!rpf_parse_size("640x", &w, &h, &note) && note);
    assert(!rpf_parse_size("100x100", &w, &h, &note) && note);
    assert(!rpf_parse_size("9000x720", &w, &h, &note) && note);
    assert(!rpf_parse_size("640x480x2", &w, &h, &note) && note);
    assert(!rpf_parse_size("big", &w, &h, &note) && note);

    // ---- a 16:9 window: every policy is the identity
    for (int p = 0; p < 3; p++) {
        rpf_layout L = rpf_compute((rpf_policy)p, 1280, 720, 1920, 1080);
        assert(L.dx == 0 && L.dy == 0 && L.dw == 1920 && L.dh == 1080);
        assert(near(L.u0, 0) && near(L.v0, 0) && near(L.u1, 1) && near(L.v1, 1));
    }
    // ---- 4:3 window 960x720
    rpf_layout L = rpf_compute(RPF_LETTERBOX, 1280, 720, 960, 720);
    assert(L.dw == 960 && L.dh == 540 && L.dx == 0 && L.dy == 90);              // bars above and below
    assert(near(L.u0, 0) && near(L.u1, 1) && near(L.v0, 0) && near(L.v1, 1));
    L = rpf_compute(RPF_STRETCH, 1280, 720, 960, 720);
    assert(L.dx == 0 && L.dy == 0 && L.dw == 960 && L.dh == 720 && near(L.u0, 0) && near(L.u1, 1));
    L = rpf_compute(RPF_CROP, 1280, 720, 960, 720);
    assert(L.dx == 0 && L.dy == 0 && L.dw == 960 && L.dh == 720);
    assert(near(L.v0, 0) && near(L.v1, 1));
    assert(near(L.u0, 0.125f) && near(L.u1, 0.875f));                           // the left and right 12.5% are cut
    // 480p 4:3: the cropped picture of an 854x480 internal picture is exactly 640x480 of its pixels
    L = rpf_compute(RPF_CROP, 1280, 720, 640, 480);
    assert(near(L.u1 - L.u0, 0.75f));                                           // 0.75 * 854 = 640.5 px of 854
    // ---- ultrawide 2560x1080 (21:9)
    L = rpf_compute(RPF_LETTERBOX, 1280, 720, 2560, 1080);
    assert(L.dh == 1080 && L.dw == 1920 && L.dx == 320 && L.dy == 0);           // pillarbox
    L = rpf_compute(RPF_CROP, 1280, 720, 2560, 1080);
    assert(L.dw == 2560 && near(L.u0, 0) && near(L.u1, 1) && near(L.v0, 0.125f) && near(L.v1, 0.875f));
    // ---- Deck 1280x800 (16:10)
    L = rpf_compute(RPF_LETTERBOX, 1280, 720, 1280, 800);
    assert(L.dw == 1280 && L.dh == 720 && L.dy == 40);
    L = rpf_compute(RPF_CROP, 1280, 720, 1280, 800);
    assert(near(L.v0, 0) && near(L.v1, 1) && L.u0 > 0.0f && L.u1 < 1.0f);

    // ---- the truncating letterbox (D3D12: identical to the old present arithmetic)
    L = rpf_compute_ex(RPF_LETTERBOX, 1280, 720, 1366, 768, 1);
    assert(L.dw == 1366 && L.dh == 768 && L.dx == 0 && L.dy == 0);              // no 1 px bar
    L = rpf_compute_ex(RPF_LETTERBOX, 1280, 720, 1176, 664, 1);
    assert(L.dw == 1176 && L.dh == 661 && L.dy == 1);
    L = rpf_compute_ex(RPF_LETTERBOX, 1280, 720, 1920, 1009, 1);
    assert(L.dw == 1793 && L.dh == 1009 && L.dx == 63);
    L = rpf_compute_ex(RPF_LETTERBOX, 1280, 720, 1921, 1081, 1);
    assert(L.dw == 1921 && L.dh == 1080 && L.dy == 0);
    L = rpf_compute_ex(RPF_LETTERBOX, 1280, 720, 960, 720, 1);
    assert(L.dw == 960 && L.dh == 540 && L.dy == 90);
    // ---- trailing whitespace in the enum values
    assert(rpf_parse_policy("crop ", RPF_LETTERBOX, &note) == RPF_CROP && !note);
    assert(rpf_parse_policy("  Stretch \t", RPF_LETTERBOX, &note) == RPF_STRETCH && !note);
    assert(rpf_parse_filter("nearest ", &note) == RPF_NEAREST && !note);
    assert(rpf_parse_filter("   ", &note) == RPF_SMOOTH && !note);
    rpf_parse_policy("cropx ", RPF_LETTERBOX, &note); assert(note);

    // ---- never empty or outside the window, for every shape
    for (int p = 0; p < 3; p++)
        for (int ww = 1; ww <= 300; ww += 7)
            for (int wh = 1; wh <= 300; wh += 11) {
                L = rpf_compute((rpf_policy)p, 1280, 720, ww, wh);
                assert(L.dw >= 1 && L.dh >= 1 && L.dx >= 0 && L.dy >= 0 && L.dx + L.dw <= ww && L.dy + L.dh <= wh);
                assert(L.u0 >= 0 && L.u1 <= 1 && L.u0 < L.u1 && L.v0 >= 0 && L.v1 <= 1 && L.v0 < L.v1);
            }
    L = rpf_compute(RPF_LETTERBOX, 0, 0, 0, 0);                                  // junk in, a valid layout out
    assert(L.dw == 1 && L.dh == 1);

    // ---- mouse mapping: the picture's centre is the window's centre; bars are not the picture; crop agrees
    float u, v;
    L = rpf_compute(RPF_LETTERBOX, 1280, 720, 960, 720);
    assert(rpf_window_to_picture(&L, 480, 360, &u, &v) && fabsf(u - 0.5f) < 0.002f && fabsf(v - 0.5f) < 0.01f);
    assert(!rpf_window_to_picture(&L, 480, 10, &u, &v));                          // top bar
    assert(!rpf_window_to_picture(&L, 480, 715, &u, &v));                         // bottom bar
    assert(!rpf_window_to_picture(&L, -1, 300, &u, &v) && !rpf_window_to_picture(&L, 960, 300, &u, &v));
    L = rpf_compute(RPF_CROP, 1280, 720, 960, 720);
    assert(rpf_window_to_picture(&L, 0, 0, &u, &v) && u > 0.125f && u < 0.13f && v < 0.01f);     // the cut edge
    assert(rpf_window_to_picture(&L, 959, 719, &u, &v) && u < 0.875f && u > 0.87f && v > 0.99f);
    // the continuous version (the D3D12 menu pointer): same answers as the integer one at pixel centres
    {
        double du, dv;
        L = rpf_compute(RPF_LETTERBOX, 1280, 720, 960, 720);
        assert(rpf_point_to_picture(&L, 480.0, 360.0, &du, &dv) && fabs(du - 0.5) < 1e-9 && fabs(dv - 0.5) < 1e-9);
        assert(!rpf_point_to_picture(&L, 480.0, 89.9, &du, &dv) && dv < 0.0);       // just above the picture: not on it, extrapolated
        assert(rpf_point_to_picture(&L, 0.0, 90.0, &du, &dv) && du == 0.0 && dv == 0.0);   // the picture's top-left corner
        assert(!rpf_point_to_picture(&L, 960.0, 300.0, &du, &dv));                   // right edge is exclusive
        L = rpf_compute(RPF_STRETCH, 1280, 720, 960, 720);
        assert(rpf_point_to_picture(&L, 959.5, 719.5, &du, &dv) && du > 0.999 && dv > 0.999);
        L = rpf_compute(RPF_CROP, 1280, 720, 960, 720);
        assert(rpf_point_to_picture(&L, 0.0, 0.0, &du, &dv) && fabs(du - 0.125) < 1e-6 && dv == 0.0);   // the cut edge
        assert(rpf_point_to_picture(&L, 480.0, 360.0, &du, &dv) && fabs(du - 0.5) < 1e-6);
        // menu units as the pointer reports them: u * 1280, v * 720
        assert(rpf_point_to_picture(&L, 480.0, 360.0, &du, &dv) && fabs(du * 1280.0 - 640.0) < 1e-3 && fabs(dv * 720.0 - 360.0) < 1e-3);
        L = rpf_compute(RPF_LETTERBOX, 1280, 720, 1280, 720);                        // the 1x default: identity, as ps3_host_client_to_guest was
        assert(rpf_point_to_picture(&L, 100.5, 200.5, &du, &dv) && fabs(du * 1280.0 - 100.5) < 1e-6 && fabs(dv * 720.0 - 200.5) < 1e-6);
        // never agrees with a degenerate layout
        rpf_layout Z; memset(&Z, 0, sizeof Z);
        assert(!rpf_point_to_picture(&Z, 0.0, 0.0, &du, &dv));
    }
    // the boss rush timer (image overlay): picture-relative, never in a bar, on the visible part when cropped
    {
        float ox, oy, ow_, oh_;
        // 16:9 window, the 1x default: exactly the old fractions of the whole buffer (image 340x37 texels)
        L = rpf_compute(RPF_LETTERBOX, 1280, 720, 1280, 720);
        rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(oh_, 0.05f * 720.0f) && near(ow_, oh_ * 340.0f / 37.0f) && near(ox, 640.0f - ow_ * 0.5f) && near(oy, 0.975f * 720.0f - oh_));
        // letterbox 960x720: the picture is 960x540 at y=90: the timer is inside it, 0.05 of ITS height
        L = rpf_compute(RPF_LETTERBOX, 1280, 720, 960, 720);
        rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(oh_, 27.0f) && oy >= 90.0f && oy + oh_ <= 630.0f + 1e-3f && near(oy + oh_, 90.0f + 0.975f * 540.0f));
        assert(near(ox + ow_ * 0.5f, 480.0f));
        // stretch 960x720: height follows the stretch (0.05 * 720), the width keeps the image's own aspect
        L = rpf_compute(RPF_STRETCH, 1280, 720, 960, 720);
        rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(oh_, 36.0f) && near(ow_, 36.0f * 340.0f / 37.0f) && near(oy + oh_, 0.975f * 720.0f));
        // crop 960x720: the whole height is shown, the centre is the window's centre
        L = rpf_compute(RPF_CROP, 1280, 720, 960, 720);
        rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(oh_, 36.0f) && near(ox + ow_ * 0.5f, 480.0f));
        // an anchor in the cut part (cx = 0.05 is left of the visible 0.125) is pushed to the window's edge
        rpf_overlay_image_rect(&L, 0.05f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(ox, 0.0f));
        // crop on an ultrawide: the bottom band is cut (v1 = 0.875), so the timer is held on the window's bottom edge
        L = rpf_compute(RPF_CROP, 1280, 720, 2560, 1080);
        rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
        assert(near(oy + oh_, 1080.0f) && oy >= 0.0f);
        // every shape: inside the picture's rectangle
        for (int p = 0; p < 3; p++)
            for (int ww = 320; ww <= 2000; ww += 123)
                for (int wh = 180; wh <= 1200; wh += 97) {
                    L = rpf_compute((rpf_policy)p, 1280, 720, ww, wh);
                    rpf_overlay_image_rect(&L, 0.5f, 0.975f, 0.05f, 340.0f, 37.0f, &ox, &oy, &ow_, &oh_);
                    if (ow_ <= (float)L.dw) assert(ox >= (float)L.dx - 1e-3f && ox + ow_ <= (float)(L.dx + L.dw) + 1e-3f);
                    if (oh_ <= (float)L.dh) assert(oy >= (float)L.dy - 1e-3f && oy + oh_ <= (float)(L.dy + L.dh) + 1e-3f);
                }
    }
    // round trip: picture -> window -> picture
    for (int p = 0; p < 3; p++) {
        L = rpf_compute((rpf_policy)p, 1280, 720, 1024, 768);
        for (float pu = 0.0f; pu <= 1.0f; pu += 0.1f)
            for (float pv = 0.0f; pv <= 1.0f; pv += 0.1f) {
                float wx, wy, bu, bv;
                rpf_picture_to_window(&L, pu, pv, &wx, &wy);
                if (wx < L.dx + 1 || wy < L.dy + 1 || wx > L.dx + L.dw - 1 || wy > L.dy + L.dh - 1) continue;   // not visible (cropped / edge)
                assert(rpf_window_to_picture(&L, (int)wx, (int)wy, &bu, &bv));
                assert(fabsf(bu - pu) < 2.0f / L.dw * (L.u1 - L.u0) + 1e-3f && fabsf(bv - pv) < 2.0f / L.dh * (L.v1 - L.v0) + 1e-3f);
            }
    }
    // ---- DES_SCREEN: the picture's own shape (true 4:3: the world is drawn for it, the buffer shown whole)
    {
        int aw = 0, ah = 0;
        assert(rpf_parse_screen(NULL, &aw, &ah, &note) == 0 && !note && aw == 16 && ah == 9);
        assert(rpf_parse_screen("", &aw, &ah, &note) == 0 && !note);
        assert(rpf_parse_screen("off", &aw, &ah, &note) == 0 && !note);
        assert(rpf_parse_screen("0", &aw, &ah, &note) == 0 && !note);
        assert(rpf_parse_screen("16:9", &aw, &ah, &note) == 0 && !note);      // the game's own shape: nothing to do
        assert(rpf_parse_screen("1280x720", &aw, &ah, &note) == 0 && !note);
        assert(rpf_parse_screen("4:3", &aw, &ah, &note) == 1 && !note && aw == 4 && ah == 3);
        assert(rpf_parse_screen(" 16:10 ", &aw, &ah, &note) == 1 && !note && aw == 16 && ah == 10);
        assert(rpf_parse_screen("21/9", &aw, &ah, &note) == 1 && !note && aw == 21 && ah == 9);
        assert(rpf_parse_screen("1024x768", &aw, &ah, &note) == 1 && !note && aw == 1024 && ah == 768);
        assert(rpf_parse_screen("5X4", &aw, &ah, &note) == 1 && !note && aw == 5 && ah == 4);
        assert(rpf_parse_screen("1.3333", &aw, &ah, &note) == 1 && !note && aw == 13333 && ah == 10000);
        assert(rpf_parse_screen("window", &aw, &ah, &note) == 2 && !note);
        assert(rpf_parse_screen("Follow", &aw, &ah, &note) == 2 && !note);
        assert(rpf_parse_screen("4:0", &aw, &ah, &note) == 0 && note && aw == 16 && ah == 9);
        assert(rpf_parse_screen("0:3", &aw, &ah, &note) == 0 && note);
        assert(rpf_parse_screen("4:3:2", &aw, &ah, &note) == 0 && note);
        assert(rpf_parse_screen("banana", &aw, &ah, &note) == 0 && note);
        assert(rpf_parse_screen("1:5", &aw, &ah, &note) == 0 && note);        // narrower than 1:2
        assert(rpf_parse_screen("9:1", &aw, &ah, &note) == 0 && note);        // wider than 4:1
        assert(rpf_parse_screen("-4:3", &aw, &ah, &note) == 0 && note);
        assert(rpf_parse_screen("9.5", &aw, &ah, &note) == 0 && note);
        // a 4:3 picture: in a 4:3 window it is the whole window (any policy), in a 16:9 one pillarboxed
        for (int p = 0; p < 3; p++) {
            L = rpf_compute_ex((rpf_policy)p, 4, 3, 1024, 768, 1);
            assert(L.dx == 0 && L.dy == 0 && L.dw == 1024 && L.dh == 768 && near(L.u0, 0) && near(L.u1, 1));
        }
        L = rpf_compute_ex(RPF_LETTERBOX, 4, 3, 1920, 1080, 1);
        assert(L.dw == 1440 && L.dh == 1080 && L.dx == 240 && L.dy == 0);     // pillarbox, NOT stretched
        L = rpf_compute_ex(RPF_LETTERBOX, 4, 3, 1280, 1024, 1);               // 5:4 window: bars above and below
        assert(L.dw == 1280 && L.dh == 960 && L.dx == 0 && L.dy == 32);
        // window mode: the picture's shape is the window's own, so every policy is the identity at every size
        for (int p = 0; p < 3; p++)
            for (int ww = 320; ww <= 2200; ww += 211)
                for (int wh = 180; wh <= 1300; wh += 173) {
                    L = rpf_compute_ex((rpf_policy)p, ww, wh, ww, wh, 1);
                    assert(L.dx == 0 && L.dy == 0 && L.dw == ww && L.dh == wh);
                }
        // the pointer in a pillarboxed 4:3 picture: the window's centre is the picture's centre, a bar is no pointer
        L = rpf_compute_ex(RPF_LETTERBOX, 4, 3, 1920, 1080, 1);
        double pu, pv;
        assert(rpf_point_to_picture(&L, 960.0, 540.0, &pu, &pv) && fabs(pu - 0.5) < 1e-6 && fabs(pv - 0.5) < 1e-6);
        assert(!rpf_point_to_picture(&L, 100.0, 540.0, &pu, &pv));
        assert(rpf_point_to_picture(&L, 240.5, 0.5, &pu, &pv) && pu < 0.001 && pv < 0.001);
    }
    puts("present_fit: ok");
    return 0;
}
