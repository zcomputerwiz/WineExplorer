#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Generate original procedural shield icons (16, 24, 32, 48 px) for the update UI.

Note: Administrator-only elevation shields use Wine's built-in open LGPL IDI_SHIELD
(wine/dlls/user32/resources/oic_shield.ico); this script intentionally draws no
brand-like 2x2 square motifs.
"""

import os
from PIL import Image, ImageDraw

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SIZES = [16, 24, 32, 48]


def shield_poly(w, h, pad):
    cx = w * 0.5
    top = pad
    mid = h * 0.52
    bot = h - pad
    left = pad + w * 0.06
    right = w - pad - w * 0.06
    return [
        (cx, top),
        (right, top + h * 0.14),
        (right - w * 0.02, mid),
        (cx + w * 0.16, h * 0.80),
        (cx, bot),
        (cx - w * 0.16, h * 0.80),
        (left + w * 0.02, mid),
        (left, top + h * 0.14),
    ]


def draw_shield_base(canvas_size, outer_rgb, inner_top_rgb, inner_bot_rgb):
    s = canvas_size * 4
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    outer = shield_poly(s, s, s * 0.06)
    draw.polygon(outer, fill=outer_rgb + (255,))

    inner = shield_poly(s, s, s * 0.13)
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).polygon(inner, fill=255)

    grad = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    gdraw = ImageDraw.Draw(grad)
    y0 = int(s * 0.13)
    y1 = int(s * 0.87)
    for y in range(y0, y1 + 1):
        t = (y - y0) / max(1, y1 - y0)
        r = int(inner_top_rgb[0] * (1 - t) + inner_bot_rgb[0] * t)
        g = int(inner_top_rgb[1] * (1 - t) + inner_bot_rgb[1] * t)
        b = int(inner_top_rgb[2] * (1 - t) + inner_bot_rgb[2] * t)
        gdraw.line([(0, y), (s, y)], fill=(r, g, b, 255))

    gloss_mask = Image.new("L", (s, s), 0)
    gm = ImageDraw.Draw(gloss_mask)
    gm.polygon(
        [
            (s * 0.50, s * 0.15),
            (s * 0.50, s * 0.82),
            (s * 0.34, s * 0.72),
            (s * 0.21, s * 0.50),
            (s * 0.20, s * 0.25),
        ],
        fill=55,
    )
    white = Image.new("RGBA", (s, s), (255, 255, 255, 255))
    grad = Image.composite(
        Image.alpha_composite(grad, Image.composite(white, Image.new("RGBA", (s, s), (0, 0, 0, 0)), gloss_mask)),
        grad,
        mask,
    )
    img = Image.composite(grad, img, mask)
    return img, ImageDraw.Draw(img), s


def draw_symbol(draw, s, kind):
    fg = (255, 255, 255, 255)
    if kind == "up":
        draw.polygon(
            [(s * 0.50, s * 0.26), (s * 0.69, s * 0.49), (s * 0.57, s * 0.49),
             (s * 0.57, s * 0.70), (s * 0.43, s * 0.70), (s * 0.43, s * 0.49),
             (s * 0.31, s * 0.49)],
            fill=fg,
        )
    elif kind == "down":
        draw.polygon(
            [(s * 0.50, s * 0.72), (s * 0.69, s * 0.49), (s * 0.57, s * 0.49),
             (s * 0.57, s * 0.27), (s * 0.43, s * 0.27), (s * 0.43, s * 0.49),
             (s * 0.31, s * 0.49)],
            fill=fg,
        )
    elif kind == "check":
        draw.line(
            [(s * 0.32, s * 0.51), (s * 0.45, s * 0.65), (s * 0.70, s * 0.36)],
            fill=fg,
            width=int(s * 0.10),
            joint="curve",
        )
    elif kind == "excl":
        draw.rounded_rectangle([s * 0.45, s * 0.27, s * 0.55, s * 0.55], radius=s * 0.04, fill=fg)
        draw.ellipse([s * 0.44, s * 0.60, s * 0.56, s * 0.72], fill=fg)
    elif kind == "cross":
        draw.line([(s * 0.35, s * 0.35), (s * 0.65, s * 0.65)], fill=fg, width=int(s * 0.10))
        draw.line([(s * 0.65, s * 0.35), (s * 0.35, s * 0.65)], fill=fg, width=int(s * 0.10))
    else:
        raise ValueError(f"unsupported shield symbol: {kind}")


def make_ico(rel_path, outer_rgb, top_rgb, bot_rgb, symbol):
    frames = []
    for sz in SIZES:
        img, draw, s = draw_shield_base(sz, outer_rgb, top_rgb, bot_rgb)
        draw_symbol(draw, s, symbol)
        frames.append(img.resize((sz, sz), Image.Resampling.LANCZOS))
    out = os.path.join(ROOT, rel_path)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    frames[-1].save(out, format="ICO", sizes=[(sz, sz) for sz in SIZES], append_images=frames[:-1])
    print("wrote", rel_path)


def main():
    # One consistent blue arrow shield for "updates" everywhere
    blue = ((28, 76, 142), (76, 148, 224), (30, 98, 178), "up")
    green = ((29, 98, 55), (72, 186, 108), (33, 134, 68), "check")
    warn = ((148, 78, 10), (240, 164, 52), (204, 104, 18), "excl")
    off = ((138, 28, 28), (222, 86, 78), (174, 38, 34), "cross")
    ready = ((156, 98, 12), (246, 198, 66), (218, 142, 24), "down")

    make_ico("src/programs/wupdmgr/wupdmgr.ico", *blue)
    make_ico("src/dlls/wuaucpl.cpl/wuaucpl.ico", *blue)
    make_ico("src/dlls/wuaucpl.cpl/update_ok.ico", *green)
    make_ico("src/dlls/wuaucpl.cpl/update_warn.ico", *warn)
    make_ico("src/dlls/wuaucpl.cpl/update_off.ico", *off)

    make_ico("src/dlls/sysdm.cpl/update_main.ico", *blue)
    make_ico("src/dlls/sysdm.cpl/update_ok.ico", *green)
    make_ico("src/dlls/sysdm.cpl/update_warn.ico", *warn)
    make_ico("src/dlls/sysdm.cpl/update_off.ico", *off)

    make_ico("src/dlls/stobject/update_ready.ico", *ready)
    make_ico("src/dlls/stobject/update_warn.ico", *warn)
    make_ico("src/dlls/stobject/update_off.ico", *off)


if __name__ == "__main__":
    main()
