#!/usr/bin/env python3
"""Makes the APK's launcher icon from your own disc's art: PS3_GAME/PIC1.PNG (the dragon) behind the
"Demon's Souls" logo keyed out of PS3_GAME/ICON0.PNG. Written into a resource folder that android/build_apk.sh
hands to Gradle as the debug / release resources, so it replaces SDL's placeholder icon in src/main/res.
The images come from the disc: they go into the APK on your device, never into git.

    python3 android/make_icon.py <game folder> <output res folder>

Needs Pillow. Writes an adaptive icon (Android 8+: background + foreground layers, the launcher picks the
mask shape) and plain square icons for older launchers.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter

# Adaptive icon layers are 108 dp; the launcher shows the middle 72 dp under its mask.
DENSITIES = {"mdpi": 1.0, "hdpi": 1.5, "xhdpi": 2.0, "xxhdpi": 3.0, "xxxhdpi": 4.0}
N = 432  # the layers at xxxhdpi (108 dp x 4); scaled down for the others


def layers(game):
    pic = Image.open(os.path.join(game, "PS3_GAME", "PIC1.PNG")).convert("RGB")
    icon0 = Image.open(os.path.join(game, "PS3_GAME", "ICON0.PNG")).convert("RGB")
    # Background: a square around the dragon's mouth (PIC1 is 1920x1080; its own logo sits lower down),
    # dimmed, and darker toward the bottom where the logo goes.
    sw, sh = pic.size
    side = min(sh, int(sw * 880 / 1920))
    x0 = int(sw * 540 / 1920)
    bg = pic.crop((x0, 0, x0 + side, side)).resize((N, N), Image.LANCZOS)
    bg = ImageEnhance.Brightness(bg).enhance(0.72)
    grad = Image.linear_gradient("L").resize((N, N)).point(lambda v: int(v * 0.55))
    bg = Image.composite(Image.new("RGB", (N, N), (12, 10, 8)), bg, grad)
    # Foreground: the bright lettering of ICON0's logo, keyed by brightness (the dragon behind it is darker),
    # without the TM mark at the right edge, with a soft shadow.
    lum = icon0.convert("L").filter(ImageFilter.MedianFilter(3))
    alpha = lum.point(lambda v: max(0, min(255, (v - 115) * 255 // 60)))
    logo = Image.new("RGBA", icon0.size, (242, 238, 228, 0))
    logo.putalpha(alpha)
    logo = logo.crop((0, 0, icon0.size[0] * 300 // 320, icon0.size[1]))
    box = logo.getchannel("A").getbbox()
    if box:
        logo = logo.crop(box)
    w = int(N * 0.50)
    h = max(1, logo.height * w // logo.width)
    logo = logo.resize((w, h), Image.LANCZOS)
    shadow = Image.new("RGBA", logo.size, (0, 0, 0, 0))
    shadow.putalpha(logo.getchannel("A").filter(ImageFilter.GaussianBlur(5)))
    fg = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    pos = ((N - w) // 2, N // 2 - h // 2 + 36)
    for _ in range(3):
        fg.alpha_composite(shadow, pos)
    fg.alpha_composite(logo, pos)
    return bg, fg


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    game, out = sys.argv[1], sys.argv[2]
    bg, fg = layers(game)
    full = bg.convert("RGBA")
    full.alpha_composite(fg)
    # The plain icon (launchers before Android 8): the 72 dp middle, in a rounded square.
    m = N // 6
    legacy = full.crop((m, m, N - m, N - m))
    for name, scale in DENSITIES.items():
        d = os.path.join(out, "mipmap-" + name)
        os.makedirs(d, exist_ok=True)
        px = round(108 * scale)
        bg.resize((px, px), Image.LANCZOS).save(os.path.join(d, "ic_launcher_background.png"))
        fg.resize((px, px), Image.LANCZOS).save(os.path.join(d, "ic_launcher_foreground.png"))
        lp = round(48 * scale)
        mask = Image.new("L", (lp * 4, lp * 4), 0)
        ImageDraw.Draw(mask).rounded_rectangle((0, 0, lp * 4 - 1, lp * 4 - 1), radius=lp * 4 // 5, fill=255)
        sq = Image.new("RGBA", (lp, lp), (0, 0, 0, 0))
        sq.paste(legacy.resize((lp, lp), Image.LANCZOS), (0, 0), mask.resize((lp, lp), Image.LANCZOS))
        sq.save(os.path.join(d, "ic_launcher.png"))
    d = os.path.join(out, "mipmap-anydpi-v26")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "ic_launcher.xml"), "w", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n'
                '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
                '    <background android:drawable="@mipmap/ic_launcher_background" />\n'
                '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
                '</adaptive-icon>\n')
    print("icon:", out)


if __name__ == "__main__":
    main()
