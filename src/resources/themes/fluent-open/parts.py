#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The pictures of the Fluent visual style, drawn from the colours and sizes below.

build_msstyles.py runs it as "parts.py DIR": it writes DIR/svg/NAME.svg, one for each picture, and DIR/parts.rc.
A picture has the states of a part below each other. Borders are one pixel wide at every DPI, as on Windows 11, so a box has one
picture; check marks, dots and arrows have one for each size. The shapes are our own; the colours and sizes were measured on
Windows 11 with scripts/style-numbers-probe.c.
"""

import sys
from pathlib import Path

ACCENT, ACCENT_HOT, ACCENT_PRESSED, ACCENT_OFF = "#005fb8", "#196ebf", "#327ec5", "#c3c3c3"

pictures = {}


def picture(name, width, height, states):
    """states: the SVG of each state, drawn in a width x height cell"""
    cells = "".join(f'  <g transform="translate(0,{i * height})">{s}</g>\n' for i, s in enumerate(states))
    total = height * len(states)
    pictures[name] = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{total}" viewBox="0 0 {width} {total}">\n'
                      f'  <!-- bmp-bpp: 32 -->\n{cells}</svg>\n')


def box(x, y, w, h, fill, border, bottom=None, radius=1.5, line=1, bottom_line=1):
    """A rounded box with its border inside x, y, w, h. bottom: another colour for the lower edge."""
    half = line / 2
    shape = (f'<rect x="{x + half}" y="{y + half}" width="{w - line}" height="{h - line}" rx="{radius}" '
             f'fill="{fill}" stroke="{border}" stroke-width="{line}"/>')
    if bottom:
        shape += (f'<rect x="{x + radius}" y="{y + h - bottom_line}" width="{w - 2 * radius}" height="{bottom_line}" '
                  f'fill="{bottom}" shape-rendering="crispEdges"/>')
    return shape


def line(points, colour, width):
    path = " ".join(f"{x:.3f},{y:.3f}" for x, y in points)
    return f'<polyline points="{path}" fill="none" stroke="{colour}" stroke-width="{width:.3f}" stroke-linecap="round" stroke-linejoin="round"/>'


def scaled(points, size):
    return [(x * size, y * size) for x, y in points]


# ---- push button: a transparent pixel around it ----
picture("BUTTON", 13, 11, [
    box(1, 1, 11, 9, "#fdfdfd", "#d0d0d0", "#bababa", radius=0.2),   # normal
    box(1, 1, 11, 9, "#e0eef9", "#0078d4", "#006bbe", radius=0.2),   # hot
    box(1, 1, 11, 9, "#cce4f7", "#005499", radius=0.2),              # pressed
    box(1, 1, 11, 9, "#f9f9f9", "#e9e9e9", radius=0.2),              # disabled
    box(1, 1, 11, 9, "#fdfdfd", "#0078d4", "#006bbe", radius=0.2),   # default
    box(1, 1, 11, 9, "#fdfdfd", "#0078d4", "#006bbe", radius=0.2),   # default, animated
])

# ---- check box and radio button: normal, hot, pressed, disabled for each value ----
OFF = [("#f3f3f3", "#626262"), ("#eaeaea", "#626262"), ("#e2e2e2", "#c3c3c3"), ("#f9f9f9", "#c3c3c3")]
ON = [(ACCENT, "#ffffff"), (ACCENT_HOT, "#ffffff"), (ACCENT_PRESSED, "#ffffff"), (ACCENT_OFF, "#ffffff")]
TICK = [(0.25, 0.52), (0.43, 0.69), (0.76, 0.33)]
CROSS = [[(0.31, 0.31), (0.69, 0.69)], [(0.69, 0.31), (0.31, 0.69)]]
GLYPH_SIZES = {13: 96, 16: 120, 26: 192, 32: 240, 38: 288}


def check_box(size, value, state):
    width = 2 if size >= 26 else 1
    radius = size * 0.17
    if value == "off":
        fill, border = OFF[state]
        return box(0, 0, size, size, fill, border, radius=radius, line=width)
    fill, mark = ON[state]
    back = f'<rect width="{size}" height="{size}" rx="{size * 0.2:.2f}" fill="{fill}"/>'
    stroke = max(1.1, size / 13)
    if value == "on":
        return back + line(scaled(TICK, size), mark, stroke)
    if value == "mixed":
        return back + line(scaled([(0.29, 0.5), (0.71, 0.5)], size), mark, stroke * 0.8)
    return back + "".join(line(scaled(c, size), mark, stroke) for c in CROSS)


def radio_button(size, on, state):
    middle = size / 2
    width = 2 if size >= 26 else 1
    if on:
        fill, mark = ON[state]
        dot = (0.23, 0.27, 0.19, 0.23)[state] * size
        return (f'<circle cx="{middle}" cy="{middle}" r="{middle}" fill="{fill}"/>'
                f'<circle cx="{middle}" cy="{middle}" r="{dot:.3f}" fill="{mark}"/>')
    fill, border = OFF[state]
    dot = f'<circle cx="{middle}" cy="{middle}" r="{size * 0.15:.3f}" fill="#ffffff"/>' if state == 2 else ""
    return (f'<circle cx="{middle}" cy="{middle}" r="{middle - width / 2}" fill="{fill}" stroke="{border}" stroke-width="{width}"/>'
            + dot)


for size in GLYPH_SIZES:
    # implicit has the look of checked
    picture(f"CHECKBOX{size}", size, size, [check_box(size, v, s) for v in ("off", "on", "mixed", "on", "excluded") for s in range(4)])
    picture(f"RADIOBUTTON{size}", size, size, [radio_button(size, on, s) for on in (False, True) for s in range(4)])

# ---- group box: only the border ----
picture("GROUPBOX", 5, 5, ['<rect x="0.5" y="0.5" width="4" height="4" fill="none" stroke="#dcdcdc"/>'])

# ---- command link: the box is a veil over the window ----
picture("COMMANDLINK", 11, 11, [
    '<rect width="11" height="11" fill="none"/>',
    box(0, 0, 11, 11, "none", "rgba(0,0,0,0.1)", radius=0),
    '<rect width="11" height="11" fill="rgba(0,0,0,0.1)"/>' + box(0, 0, 11, 11, "none", "rgba(0,0,0,0.112)", radius=0),
    '<rect width="11" height="11" fill="none"/>',
    box(0, 0, 11, 11, "none", "rgba(0,119,215,0.25)", radius=0),
    box(0, 0, 11, 11, "none", "rgba(0,119,215,0.25)", radius=0),
])
ARROW = [[(0.17, 0.5), (0.81, 0.5)], [(0.54, 0.23), (0.81, 0.5), (0.54, 0.77)]]
for size in (20, 25, 40, 50, 60):
    picture(f"COMMANDARROW{size}", size, size, ["".join(line(scaled(p, size), colour, size / 13) for p in ARROW)
                                              for colour in ("#0078d7", "#074ae5", "#062073", "#cccccc", "#0078d7")])

# ---- edit: a line below, two pixels in the accent colour with the focus ----
picture("EDITBORDER", 9, 9, [
    box(0, 0, 9, 9, "#fefefe", "#ececec", "#838383", radius=2),
    box(0, 0, 9, 9, "#fafafa", "#ececec", "#838383", radius=2),
    box(0, 0, 9, 9, "#ffffff", "#ececec", "#0067c0", radius=2, bottom_line=2),
    box(0, 0, 9, 9, "#fbfbfb", "#ececec", radius=2),
])

# ---- combo box ----
COMBO = [("#fdfdfd", "#d2d2d2", "#bcbcbc"), ("#e5f1fb", "#0078d4", "#006cbe"), ("#cce4f7", "#005fb7", None), ("#fafafa", "#eaeaea", None)]
picture("COMBOBUTTON", 9, 9, [box(0, 0, 9, 9, f, b, l, radius=2) for f, b, l in COMBO])
# at the end of a box that is already there: only the arrow until the mouse is on it
picture("COMBOBUTTONEND", 9, 9, ['<rect width="9" height="9" fill="none"/>', box(0, 0, 9, 9, "#e5f1fb", "#0078d4", radius=2),
                               box(0, 0, 9, 9, "#cce4f7", "#005fb7", radius=2), '<rect width="9" height="9" fill="none"/>'])
picture("COMBOBORDER", 9, 9, [box(0, 0, 9, 9, f, b, radius=2) for f, b in
                            (("#ffffff", "#8d8d8d"), ("#fcfcfc", "#8d8d8d"), ("#ffffff", "#0078d4"), ("#fefefe", "#c8c8c8"))])
for width, height in ((9, 5), (11, 6), (14, 8), (18, 10), (22, 12), (27, 15)):
    chevron = [(0.7, 0.7), (width / 2, height - 0.7), (width - 0.7, 0.7)]
    picture(f"COMBOARROW{width}", width, height, [line(chevron, c, width / 9 * 1.05) for c in ("#3d3d3d", "#3d3d3d", "#3d3d3d", "#a6a6a6")])


def main():
    out = Path(sys.argv[1])
    (out / "svg").mkdir(parents=True, exist_ok=True)
    for name, svg in pictures.items():
        (out / "svg" / f"FLUENT_{name}.svg").write_text(svg, encoding="utf-8")
    (out / "parts.rc").write_text("".join(f'FLUENT_{n}_BMP BITMAP "bitmaps/FLUENT_{n}.bmp"\n' for n in pictures), encoding="utf-8")


if __name__ == "__main__":
    main()
