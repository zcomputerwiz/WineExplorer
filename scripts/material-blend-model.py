#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# material-blend-model.py: the luminosity-then-colour model of docs/MATERIAL_BLEND_NOTE.md, checked against the red-wallpaper
# values measured on Windows 11 (docs/DWM_MEASUREMENTS.md). Exit status 1 if a row is off by more than 1 level.
# The form of the model follows the blend structure of microsoft-ui-xaml AcrylicBrush.cpp (MIT, commit 7e4b0c20); the
# constants are fitted to our own measurements.

import sys


def lum(c):
    return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]


def clip(c):
    l, n, x = lum(c), min(c), max(c)
    if n < 0:
        c = [l + (v - l) * l / (l - n) for v in c]
    if x > 1:
        c = [l + (v - l) * (1 - l) / (x - l) for v in c]
    return c


def set_lum(c, l):
    d = l - lum(c)
    return clip([v + d for v in c])


def model(wall, y, l_op, alpha):
    """wall: 0..1 rgb, y: luminosity colour lightness 0..1, l_op: luminosity opacity, alpha: tint alpha (neutral tint)."""
    x = [(1 - l_op) * w + l_op * s for w, s in zip(wall, set_lum(wall, y))]
    g = lum(x)
    return [255 * ((1 - alpha) * v + alpha * g) for v in x]


ROWS = [  # name, Y, L, alpha, measured over a red wallpaper
    ("Mica light", 243, 1.0, 0.5, (249, 240, 240)),
    ("Mica dark", 32, 1.0, 0.8, (47, 26, 26)),
    ("Mica Alt light", 218, 1.0, 0.5, (236, 210, 210)),
    ("Mica Alt dark", 10, 1.0, 0.0, (33, 0, 0)),
    ("Acrylic light", 211, 0.64, 0.0, (255, 123, 123)),
    ("Acrylic dark", 84, 0.64, 0.0, (255, 7, 7)),
]

bad = 0
for name, y, l_op, alpha, want in ROWS:
    got = model([1, 0, 0], y / 255.0, l_op, alpha)
    off = max(abs(g - w) for g, w in zip(got, want))
    print("%-15s model %s measured %s%s" % (name, tuple(round(v) for v in got), want, "" if off <= 1 else "  OFF"))
    bad += off > 1
sys.exit(1 if bad else 0)
