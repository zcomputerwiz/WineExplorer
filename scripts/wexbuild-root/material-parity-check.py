#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# material-parity-check.py SCREENSHOT BG TOL: the pixel check of x11-material-parity.sh and wayland-material-parity.sh.
# The screenshot holds the eight windows of scripts/dwm-material-parity-probe.c over a flat desktop colour BG (rrggbb).
# Expected pixel = background * (1 - alpha) + tint * alpha, from wex_material_default_tint (src/include/wexhost.h) and
# the app tints the probe sets; TOL per channel.
import sys
from PIL import Image

im = Image.open(sys.argv[1]).convert("RGB")
px = im.load()
bg = tuple(int(sys.argv[2][i:i + 2], 16) for i in (0, 2, 4))
tol = int(sys.argv[3])
rows = [  # name, window x, y, tint 0xAARRGGBB or None (the background), checked
    ("Mica light", 40, 40, 0x80f3f3f3, True), ("Mica dark", 290, 40, 0xcc202020, True),
    ("Glass only", 540, 40, None, True), ("Acrylic light", 40, 240, 0xb3f3f3f3, True),
    ("Acrylic dark", 290, 240, 0xb3202020, True), ("Mica Alt light", 540, 240, 0x80dadada, True),
    # an app's own tint (ACCENT_POLICY): explicit alpha 0 is the blur alone, not the default tint; 50 % red as given
    ("Acrylic tint alpha 0", 40, 440, None, True), ("Gradient red 50 %", 290, 440, 0x80ff0000, True)]

# with the argument "blend": the rows of the shared blend table are drawn by the luminosity and colour blend
# (docs/MATERIAL_BLEND_NOTE.md; scripts/material-blend-model.py is the reference), not as a tint over the background
def lum(c):
    return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]


def set_lum(c, l):
    d = l - lum(c)
    c = [v + d for v in c]
    n, x = min(c), max(c)
    if n < 0:
        c = [l + (v - l) * l / (l - n) for v in c]
    if x > 1:
        c = [l + (v - l) * (1 - l) / (x - l) for v in c]
    return c


def blend_want(b, y, opacity, alpha):
    b = [v / 255.0 for v in b]
    s = set_lum(b, y / 255.0)
    x = [v + opacity / 255.0 * (t - v) for v, t in zip(b, s)]
    g = lum(x)
    return tuple(round(255 * (v + alpha / 255.0 * (g - v))) for v in x)


BLEND = {"Mica light": (243, 255, 0x80), "Mica dark": (32, 255, 0xcc), "Mica Alt light": (218, 255, 0x80),
         "Acrylic light": (211, 163, 0), "Acrylic dark": (84, 163, 0)}
use_blend = len(sys.argv) > 4 and sys.argv[4] == "blend"
rc = 0
for name, x, y, tint, checked in rows:
    got = px[x + 110, y + 90]   # the middle of the 220x150 window
    if use_blend and name in BLEND:
        want = blend_want(bg, *BLEND[name])
    elif tint is None:
        want = bg
    else:
        a = (tint >> 24) / 255.0
        t = ((tint >> 16) & 255, (tint >> 8) & 255, tint & 255)
        want = tuple(round(bg[i] * (1 - a) + t[i] * a) for i in range(3))
    ok = all(abs(got[i] - want[i]) <= tol for i in range(3))
    if not checked:
        print("INFO", name, "got", got, "(no table row; background", bg, ")")
        continue
    print("PASS" if ok else "FAIL", name, "got", got, "want", want)
    if not ok:
        rc = 1
print("desktop background at 1200,700:", px[1200, 700], "expected", bg)
if px[1200, 700] != bg:
    print("INFO the desktop colour is not the one asked for; the Glass row is against it anyway")
sys.exit(rc)
