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
    box(1, 1, 11, 9, "#fdfdfd", "#d0d0d0", "#bababa", radius=3.5),   # normal
    box(1, 1, 11, 9, "#e0eef9", "#0078d4", "#006bbe", radius=3.5),   # hot
    box(1, 1, 11, 9, "#cce4f7", "#005499", radius=3.5),              # pressed
    box(1, 1, 11, 9, "#f9f9f9", "#e9e9e9", radius=3.5),              # disabled
    box(1, 1, 11, 9, "#fdfdfd", "#0078d4", "#006bbe", radius=3.5),   # default
    box(1, 1, 11, 9, "#fdfdfd", "#0078d4", "#006bbe", radius=3.5),   # default, animated
])

# ---- check box and radio button: normal, hot, pressed, disabled for each value ----
OFF = [("#f3f3f3", "#626262"), ("#eaeaea", "#626262"), ("#e2e2e2", "#c3c3c3"), ("#f9f9f9", "#c3c3c3")]
ON = [(ACCENT, "#ffffff"), (ACCENT_HOT, "#ffffff"), (ACCENT_PRESSED, "#ffffff"), (ACCENT_OFF, "#ffffff")]
TICK = [(0.25, 0.52), (0.43, 0.69), (0.76, 0.33)]
CROSS = [[(0.31, 0.31), (0.69, 0.69)], [(0.69, 0.31), (0.31, 0.69)]]
GLYPH_SIZES = {13: 96, 16: 120, 26: 192, 32: 240, 38: 288}


def check_box(size, value, state, off=OFF, on=ON):
    width = 2 if size >= 26 else 1
    radius = size * 0.17
    if value == "off":
        fill, border = off[state]
        return box(0, 0, size, size, fill, border, radius=radius, line=width)
    fill, mark = on[state]
    back = f'<rect width="{size}" height="{size}" rx="{size * 0.2:.2f}" fill="{fill}"/>'
    stroke = max(1.1, size / 13)
    if value == "on":
        return back + line(scaled(TICK, size), mark, stroke)
    if value == "mixed":
        return back + line(scaled([(0.29, 0.5), (0.71, 0.5)], size), mark, stroke * 0.8)
    return back + "".join(line(scaled(c, size), mark, stroke) for c in CROSS)


def radio_button(size, checked, state, off=OFF, on=ON, pressed="#ffffff"):
    middle = size / 2
    width = 2 if size >= 26 else 1
    if checked:
        fill, mark = on[state]
        dot = (0.23, 0.27, 0.19, 0.23)[state] * size
        return (f'<circle cx="{middle}" cy="{middle}" r="{middle}" fill="{fill}"/>'
                f'<circle cx="{middle}" cy="{middle}" r="{dot:.3f}" fill="{mark}"/>')
    fill, border = off[state]
    dot = f'<circle cx="{middle}" cy="{middle}" r="{size * 0.15:.3f}" fill="{pressed}"/>' if state == 2 else ""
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
CHEVRON_SIZES = ((9, 5), (11, 6), (14, 8), (18, 10), (22, 12), (27, 15))
for width, height in CHEVRON_SIZES:
    chevron = [(0.7, 0.7), (width / 2, height - 0.7), (width - 0.7, 0.7)]
    picture(f"COMBOARROW{width}", width, height, [line(chevron, c, width / 9 * 1.05) for c in ("#3d3d3d", "#3d3d3d", "#3d3d3d", "#a6a6a6")])

# ---- scroll bar: a line that becomes a thick bar while the mouse is on the scroll bar; one white line at the left or at the top ----
BAR, EDGE, THUMB = "#f0f0f0", "#ffffff", "#858585"
# DPI: width of the bar, where the line starts and how wide it is, the same for the thick bar
SCROLL_SIZES = {96: (17, 8, 2, 6, 6), 120: (21, 9, 3, 7, 7), 144: (26, 10, 6, 7, 12), 192: (34, 12, 10, 7, 20), 240: (43, 13, 17, 7, 29), 288: (51, 15, 21, 7, 37)}
ARROW_SIZES = {96: 8, 120: 9, 144: 11, 192: 15, 240: 18, 288: 22}


def track(width, height, vertical, bar=BAR, line_colour=EDGE):
    edge = f'width="1" height="{height}"' if vertical else f'width="{width}" height="1"'
    return f'<rect width="{width}" height="{height}" fill="{bar}"/><rect {edge} fill="{line_colour}"/>'


def thumb(width, vertical, start, thick, colour=THUMB, bar=BAR, line_colour=EDGE):
    # the length is stretched; only the ends are drawn as they are
    length, radius = 15, min(thick * 0.4, 3)
    place = (f'x="{start}" y="0" width="{thick}" height="{length}"' if vertical else f'x="0" y="{start}" width="{length}" height="{thick}"')
    size = (width, length) if vertical else (length, width)
    return track(*size, vertical, bar, line_colour) + (f'<rect {place} rx="{radius}" fill="{colour}"/>' if thick else "")


def scroll_arrow(size, turn, colour, scale):
    """A triangle with round corners that points up, turned by turn degrees."""
    points = " ".join(f"{(x - 0.5) * scale * size:.3f},{(y - 0.5) * scale * size:.3f}" for x, y in ((0.1, 0.78), (0.5, 0.26), (0.9, 0.78)))
    return (f'<g transform="translate({size / 2},{size / 2}) rotate({turn})"><polygon points="{points}" fill="{colour}" stroke="{colour}" '
            f'stroke-width="{size / 9:.3f}" stroke-linejoin="round"/></g>')


picture("SCROLLTRACKVERT", 3, 1, [track(3, 1, True)])
picture("SCROLLTRACKHORZ", 1, 3, [track(1, 3, False)])
for dpi, (width, start, thin, hot_start, hot) in SCROLL_SIZES.items():
    # normal, hot, pressed, disabled, the mouse on another part of the bar
    states = [(start, thin), (hot_start, hot), (hot_start, hot), (0, 0), (hot_start, hot)]
    picture(f"SCROLLTHUMBVERT{dpi}", width, 15, [thumb(width, True, *s) for s in states])
    picture(f"SCROLLTHUMBHORZ{dpi}", 15, width, [thumb(width, False, *s) for s in states])
# the arrows are there only while the mouse is on the bar, or when they are disabled
picture("SCROLLBUTTON", 3, 3, [track(3, 3, i in (0, 1, 2, 3, 4, 5, 6, 7, 16, 17)) for i in range(20)])
for dpi, size in ARROW_SIZES.items():
    looks = [None, ("#666666", 1), ("#666666", 0.8), ("#a4a4a4", 1)]
    picture(f"SCROLLARROW{dpi}", size, size,
            [scroll_arrow(size, turn, *look) if look else f'<rect width="{size}" height="{size}" fill="none"/>'
             for turn in (0, 180, 270, 90) for look in looks] + [scroll_arrow(size, turn, "#858585", 0.9) for turn in (0, 180, 270, 90)])
# size grip: six dots in the corner that is dragged
DOTS = [(11, 5), (8, 8), (11, 8), (5, 11), (8, 11), (11, 11)]
for size, dot in ((16, 2), (20, 3)):
    places = [(x * size // 16, y * size // 16) for x, y in DOTS]
    far = size - dot
    picture(f"SIZEBOX{size}", size, size,
            ["".join(f'<rect x="{x if right else far - x}" y="{y if low else far - y}" width="{dot}" height="{dot}" fill="#bfbfbf" shape-rendering="crispEdges"/>'
                     for x, y in places) for right, low in ((1, 1), (0, 1), (1, 0), (0, 0)) * 2])

# ---- tab: the tabs share the line between them ----
TAB = [("#f3f3f3", "#e5e5e5"), ("#ededed", "#e5e5e5"), ("#f9f9f9", "#e5e5e5"), ("#ececec", "#d9d9d9"), ("#ffffff", "#0078d7")]


def tab(fill, border, left, right, width=9):
    """No line below; left and right: "line", "round" for the end of the row, or "" where the neighbour has the line. Two clear pixels follow the last tab."""
    low, end = 9, width - 0.5
    path = f"M0.5,{low} V2 Q0.5,0.5 2,0.5" if left == "round" else f"M0.5,{low} V0.5" if left else "M0,0.5"
    path += f" H{end - 1.5} Q{end},0.5 {end},2 V{low}" if right == "round" else f" H{end} V{low}"
    inside = f'<path d="{path} H{0.5 if left else 0} Z" fill="{fill}"/>'
    return inside + f'<path d="{path}" fill="none" stroke="{border}"/>'


picture("TABITEM", 9, 9, [tab(f, b, *(("round", "round") if i == 2 else ("", "line"))) for i, (f, b) in enumerate(TAB)])
picture("TABITEMLEFT", 9, 9, [tab(f, b, "round", "line") for f, b in TAB])
picture("TABITEMRIGHT", 11, 9, [tab(f, b, "round" if i == 2 else "", "round") for i, (f, b) in enumerate(TAB)])
picture("TABPANE", 9, 9, ['<rect width="9" height="9" fill="#f3f3f3"/>' + box(0, 0, 7, 7, "#f9f9f9", "#e5e5e5", radius=0)])

# ---- header: the columns are parted by a thin line, the empty rest has it at its end, too ----
picture("HEADERITEM", 5, 3, [f'<rect width="5" height="3" fill="{f}"/><rect x="4" width="1" height="3" fill="{e}"/>'
                            for f, e in (("#ffffff", "#e5e5e5"), ("#d9ebf9", "#d9ebf9"), ("#bcdcf4", "#bcdcf4"))])

# ---- tree view: the box with a plus or a minus ----
for size in (9, 11, 18):
    middle, reach, width = size / 2, size * 0.28, 2 if size >= 18 else 1
    across = f'<rect x="{middle - reach:.2f}" y="{middle - width / 2}" width="{2 * reach:.2f}" height="{width}" fill="#4b63a7" shape-rendering="crispEdges"/>'
    down = f'<rect x="{middle - width / 2}" y="{middle - reach:.2f}" width="{width}" height="{2 * reach:.2f}" fill="#4b63a7" shape-rendering="crispEdges"/>'
    back = box(0, 0, size, size, "#fafafa", "#919191", radius=size / 9, line=width)
    picture(f"TREEGLYPH{size}", size, size, [back + across + down, back + across])

# ---- status bar: a line at the end of a pane ----
picture("STATUSPANE", 3, 3, ['<rect x="2" width="1" height="3" fill="#d7d7d7"/>'])

# ---- progress bar: normal, error, paused, partial ----
picture("PROGRESSBAR", 5, 5, [box(0, 0, 5, 5, "#e6e6e6", "#bcbcbc", radius=0)])
picture("PROGRESSFILL", 5, 5, [f'<rect width="5" height="5" fill="{c}"/>' for c in ("#0f7b0f", "#c42b1c", "#9d5d00", "#0070cb")])

# ---- up-down control ----
SPIN = [("#fafafa", "#d2d2d2", "#bcbcbc", "#1a1a1a"), ("#d8e6f1", "#0078d4", "#006bbe", "#17181a"),
        ("#f3f3f3", "#e5e5e5", None, "#5f5f5f"), ("#f3f3f3", "#e5e5e5", None, "#9b9b9b")]
picture("SPINBUTTON", 7, 7, [f'<rect width="7" height="7" fill="#f0f0f0"/>' + box(0, 0, 7, 7, f, b, l, radius=1) for f, b, l, _ in SPIN])
for size in (7, 9, 11, 14):
    for name, turn in (("UP", 0), ("DOWN", 180), ("RIGHT", 90), ("LEFT", 270)):
        picture(f"SPIN{name}{size}", size, size, [scroll_arrow(size, turn, c, 0.65) for _, _, _, c in SPIN])

# ---- trackbar: a square thumb, or one that points to the marks; normal, hot, pressed, focused, disabled ----
THUMBS = ["#0078d7", "#171717", "#cccccc", "#0078d7", "#cccccc"]
picture("TRACK", 3, 3, [box(0, 0, 3, 3, "#e7eaea", "#d6d6d6", radius=0)])
picture("TRACKTHUMB", 3, 3, [f'<rect width="3" height="3" fill="{c}"/>' for c in THUMBS])
for name, points, size in (("DOWN", "0,0 11,0 11,13.5 5.5,19 0,13.5", (11, 19)), ("UP", "0,19 11,19 11,5.5 5.5,0 0,5.5", (11, 19)),
                           ("RIGHT", "0,0 13.5,0 19,5.5 13.5,11 0,11", (19, 11)), ("LEFT", "19,0 5.5,0 0,5.5 5.5,11 19,11", (19, 11))):
    picture(f"TRACKTHUMB{name}", *size, [f'<polygon points="{points}" fill="{c}"/>' for c in THUMBS])

# ---- toolbar: nothing until the mouse is on the button; one clear line below it; normal, hot, pressed, disabled, checked, both ----
CLEAR = '<rect width="7" height="8" fill="none"/>'
HOT, PRESSED = ("#e5f3ff", "#cce8ff"), ("#cce8ff", "#99d1ff")
tool_states = [None, HOT, PRESSED, None, PRESSED, PRESSED]
picture("TOOLBUTTON", 7, 8, [box(0, 0, 7, 7, *s, radius=1) if s else CLEAR for s in tool_states])
for size in (5, 6, 8, 10, 13):
    chevron = [(0.7, size * 0.28), (size / 2, size * 0.72), (size - 0.7, size * 0.28)]
    picture(f"TOOLARROW{size}", size, size, [line(chevron, "#707276" if i == 3 else "#282828", size / 6) for i in range(6)])
picture("TOOLSEPARATOR", 5, 1, ['<rect x="2" width="1" height="1" fill="rgba(0,0,0,0.16)"/>'])
picture("TOOLSEPARATORVERT", 1, 5, ['<rect y="2" width="1" height="1" fill="rgba(0,0,0,0.16)"/>'])

# ---- menu: the line below the bar; a veil on the item of the bar; the items of popup menus, three clear pixels at each side ----
picture("MENUBAR", 1, 3, ['<rect width="1" height="2" fill="#ffffff"/><rect y="2" width="1" height="1" fill="#f2f2f2"/>'])


def veil(x, width, height, colour, radius):
    return f'<rect x="{x}" width="{width}" height="{height}" rx="{radius}" fill="{colour}"/>'


NOTHING = '<rect width="1" height="1" fill="none"/>'
picture("MENUBARITEM", 11, 9, [NOTHING, veil(1, 9, 9, "rgba(0,0,0,0.04)", 1), veil(1, 9, 9, "rgba(0,0,0,0.024)", 1), NOTHING, NOTHING, NOTHING])
picture("MENUITEM", 17, 11, [NOTHING, veil(3, 11, 11, "#f0f0f0", 3), NOTHING, veil(3, 11, 11, "#f0f0f0", 3)])
picture("TASKSECONDARY", 1, 2, ['<rect width="1" height="1" fill="#dfdfdf"/><rect y="1" width="1" height="1" fill="#f0f0f0"/>'])
picture("TASKLINE", 1, 2, ['<rect width="1" height="1" fill="#dfdfdf"/><rect y="1" width="1" height="1" fill="#ffffff"/>'])
# the arrow that opens the details: normal, hot, pressed for closed and for open, then both disabled
for size, width, height in ((19, 11, 5.5), (24, 13, 6.5), (29, 17, 8.5), (38, 22, 11), (48, 28, 14), (57, 33, 16.5)):
    left, top = (size - width) / 2, (size - height) / 2
    down = [(left + 0.7, top), (size / 2, top + height - 0.7), (left + width - 0.7, top)]
    up = [(x, size - y) for x, y in down]
    picture(f"TASKEXPANDO{size}", size, size, [line(p, c, size / 19) for p, c in ((down, "#666666"), (down, "#404040"), (down, "#202020"), (up, "#666666"),
                                               (up, "#404040"), (up, "#202020"), (down, "#b0b0b0"), (up, "#b0b0b0"))])
picture("MENUSEPARATOR", 13, 9, ['<rect x="6" y="4" width="1" height="1" fill="#d7d7d7"/>'])
picture("MENUITEMKEY", 17, 11, [box(3, 0, 11, 11, "none", "#000000", radius=3)] * 2)
# for the menus that programs draw themselves
picture("MENUITEMOLD", 7, 7, [NOTHING, veil(0, 7, 7, "rgba(0,140,255,0.4)", 0), NOTHING, veil(0, 7, 7, "rgba(0,0,0,0.05)", 0)])
MARKS = ("rgba(0,0,0,0.9)", "rgba(0,0,0,0.36)")
for size in (16, 20, 24, 32, 40, 48):
    tick = [line(scaled([(0.24, 0.53), (0.42, 0.7), (0.77, 0.34)], size), c, size / 15) for c in MARKS]
    dot = [f'<circle cx="{size / 2}" cy="{size / 2}" r="{size * 0.125}" fill="{c}"/>' for c in MARKS]
    picture(f"MENUCHECK{size}", size, size, tick + dot)
    picture(f"MENUARROW{size}", size, size, [line(scaled([(0.36, 0.26), (0.6, 0.5), (0.36, 0.74)], size), c, size / 15) for c in MARKS])

# ---- tooltip ----
picture("TOOLTIP", 9, 9, [box(0, 0, 9, 9, "#f9f9f9", "#e5e5e5", radius=2)])

# ---- the items of lists and trees that ask for the look of Explorer: hot, selected, without the focus, hot and selected ----
SELECTED = "rgba(0,140,255,0.2)"


def item(fill, edge):
    inside = f'<rect x="1" y="1" width="5" height="5" fill="{fill}"/>'
    return inside + (f'<rect x="0.5" y="0.5" width="6" height="6" rx="0.8" fill="none" stroke="{edge}"/>' if edge else "")


ITEMS = [NOTHING, veil(0, 7, 7, "rgba(0,137,255,0.102)", 0.8), item(SELECTED, "#0078d4"), NOTHING,
         item("rgba(0,0,0,0.149)", "rgba(0,0,0,0.42)"), item(SELECTED, "#000000")]
picture("LISTITEM", 7, 7, ITEMS)
picture("TREEITEM", 7, 7, ITEMS[:5] + [ITEMS[2]])
for size in (16, 20, 24, 32, 40, 48):
    picture(f"TREECHEVRON{size}", size, size, [line(scaled(p, size), c, size / 14) for p, c in
                                              (([(0.4, 0.27), (0.63, 0.5), (0.4, 0.73)], "#858585"), ([(0.27, 0.4), (0.5, 0.63), (0.73, 0.4)], "#404040"))])

# ---- the taskbar (docs/FLUENT_TASKBAR.md): its background with the line at the upper edge, the plates of its buttons, the arrows ----
BAR_LIGHT = {"bar": "#eeeeee", "lines": {96: ["#bebebe"], 144: ["#bebebe", "#d6d6d6"], 192: ["#bebebe", "#bebebe", "#cfcfcf"]}, "arrow": "#191919",
             # fill, border, lower border
             "hot": ("#f7f7f7", "#e9e9e9", "#e0e0e0"), "pressed": ("#f3f3f3", "#e9e9e9", None),
             "active": ("#f7f7f7", "#e7e7e7", "#d9d9d9"), "active hot": ("#fafafa", "#e9e9e9", "#e0e0e0"),
             # held down is not measured for the light bar
             "attention": ("#e9afaa", "#e9afaa", None), "attention hot": ("#f8e7e5", "#f8e7e5", None)}


def plate(dpi, colours, name):
    """A round box that is stretched; nothing for a button without a plate. One size of picture serves every DPI."""
    if name is None:
        return '<rect width="19" height="19" fill="none"/>'
    width = 2 if dpi >= 144 else 1
    fill, border, lower = colours[name]
    return box(0, 0, 19, 19, fill, border, lower, radius=dpi / 24 - width / 2, line=width, bottom_line=width)


def taskbar(prefix, colours):
    for dpi, lines in colours["lines"].items():
        rows = "".join(f'<rect y="{y}" width="1" height="1" fill="{c}"/>' for y, c in enumerate(lines))
        picture(f"{prefix}TASKBAR{dpi}", 1, 8, [f'<rect width="1" height="8" fill="{colours["bar"]}"/>' + rows])
    for dpi in (96, 120, 144, 192):
        # as a toolbar's button: normal, hot, pressed, disabled, active, active and hot
        picture(f"{prefix}TASKBUTTON{dpi}", 19, 19, [plate(dpi, colours, n) for n in (None, "hot", "pressed", None, "active", "active hot")])
        # normal, hot, pressed, open
        picture(f"{prefix}STARTBUTTON{dpi}", 19, 19, [plate(dpi, colours, n) for n in (None, "hot", "pressed", "active")])
        picture(f"{prefix}TASKFLASH{dpi}", 19, 19, [plate(dpi, colours, n) for n in ("attention", "attention hot", "attention hot")])
    for size in (16, 20, 24, 32):
        for name, points in (("LEFT", [(0.62, 0.22), (0.34, 0.5), (0.62, 0.78)]), ("RIGHT", [(0.38, 0.22), (0.66, 0.5), (0.38, 0.78)])):
            picture(f"{prefix}TASKARROW{name}{size}", size, size, [line(scaled(points, size), colours["arrow"], size / 14)] * 3)


taskbar("", BAR_LIGHT)

# ---- the Start menu (docs/FLUENT_START_MENU.md): the lines, the lower part, the plates of rows and buttons, the keyboard's frame ----
MENU_LIGHT = {"menu": "#f2f2f2", "foot": "#eeeeee", "line": "#e0e0e0", "row": ("#fbfbfb", "#f9f9f9"), "button": ("#fafafa", "#f9f9f9"), "focus": "#1a1a1a"}


def start_menu(prefix, colours):
    for dpi, width in ((96, 1), (144, 2), (192, 2)):
        across, down = (f'<rect width="{w}" height="{h}" fill="{colours["line"]}"/>' for w, h in ((8, width), (width, 8)))
        picture(f"{prefix}STARTLINE{dpi}", 1, width, [f'<rect width="1" height="{width}" fill="{colours["line"]}"/>'])
        picture(f"{prefix}STARTPLACES{dpi}", 8, 1, [f'<rect width="8" height="1" fill="{colours["menu"]}"/>' + down])
        picture(f"{prefix}STARTFOOTER{dpi}", 1, 8, [f'<rect width="1" height="8" fill="{colours["foot"]}"/>' + across])
    for dpi, width in ((96, 2), (120, 2), (144, 3), (192, 4)):
        def round_box(fill): return f'<rect width="19" height="19" rx="{dpi / 24}" fill="{fill}"/>'
        nothing = plate(dpi, None, None)
        frame = f'<rect x="{width / 2}" y="{width / 2}" width="{19 - width}" height="{19 - width}" rx="{dpi / 24 - width / 2}" fill="none" stroke="{colours["focus"]}" stroke-width="{width}"/>'
        hot, pressed = colours["row"]
        picture(f"{prefix}STARTROW{dpi}", 19, 19, [nothing, round_box(hot), round_box(pressed), nothing, frame])
        hot, pressed = colours["button"]
        picture(f"{prefix}STARTFOOT{dpi}", 19, 19, [nothing, round_box(hot), round_box(pressed)])


start_menu("", MENU_LIGHT)

# ---- the dark look: programs ask for it with SetWindowTheme, L"DarkMode_Explorer" or L"DarkMode_CFD" for boxes with a border ----
picture("DARKBUTTON", 13, 11, [
    box(1, 1, 11, 9, "#333333", "#9b9b9b", "#8b8b8b", radius=3.5),
    box(1, 1, 11, 9, "#454545", "#9b9b9b", "#8b8b8b", radius=3.5),
    box(1, 1, 11, 9, "#666666", "#9b9b9b", radius=3.5),
    box(1, 1, 11, 9, "#333333", "#404040", radius=3.5),
    box(1, 1, 11, 9, "#333333", "#ffffff", "#e5e5e5", radius=3.5),
    box(1, 1, 11, 9, "#333333", "#ffffff", "#e5e5e5", radius=3.5),
])
DARK_OFF = [("#242424", "#aaaaaa"), ("#313131", "#aaaaaa"), ("#373737", "#4a4a4a"), ("#282828", "#4a4a4a")]
DARK_RADIO_OFF = [("#242424", "#aaaaaa"), ("#313131", "#aaaaaa"), ("#323232", "#454545"), ("#373737", "#4a4a4a")]
DARK_ON = [("#60cdff", "#000000"), ("#5bbde9", "#000000"), ("#55acd4", "#2b566a"), ("#4a4a4a", "#aaaaaa")]
DARK_RADIO_ON = [(c, "#000000") for c, _ in DARK_ON]
for size in GLYPH_SIZES:
    picture(f"DARKCHECKBOX{size}", size, size,
            [check_box(size, v, s, DARK_OFF, DARK_ON) for v in ("off", "on", "mixed", "on", "excluded") for s in range(4)])
    picture(f"DARKRADIOBUTTON{size}", size, size,
            [radio_button(size, on, s, DARK_RADIO_OFF, DARK_RADIO_ON, "#000000") for on in (False, True) for s in range(4)])

DARK_COMBO = [("#333333", "#9b9b9b"), ("#454545", "#9b9b9b"), ("#666666", "#9b9b9b"), ("#333333", "#404040")]
picture("DARKCOMBOBUTTON", 9, 9, [box(0, 0, 9, 9, f, b, radius=0) for f, b in DARK_COMBO])
picture("DARKCOMBOBUTTONEND", 9, 9, ['<rect width="9" height="9" fill="none"/>', box(0, 0, 9, 9, "#454545", "#c8c8c8", radius=0),
                                   box(0, 0, 9, 9, "#666666", "#ffffff", radius=0), '<rect width="9" height="9" fill="none"/>'])
for name, off in (("COMBOBORDER", "#333333"), ("EDITBORDER", "#383838")):
    picture(f"DARK{name}", 9, 9, [box(0, 0, 9, 9, f, b, radius=0) for f, b in
                                (("#383838", "#9b9b9b"), ("#383838", "#c8c8c8"), ("#383838", "#ffffff"), (off, "#404040"))])
for width, height in CHEVRON_SIZES:
    chevron = [(0.7, 0.7), (width / 2, height - 0.7), (width - 0.7, 0.7)]
    picture(f"DARKCOMBOARROW{width}", width, height, [line(chevron, c, width / 9 * 1.05) for c in ("#cccccc", "#ffffff", "#cccccc", "#5c5c5c")])

DARK_BAR, DARK_THUMB = "#171717", "#959595"
picture("DARKSCROLLTRACK", 1, 1, [f'<rect width="1" height="1" fill="{DARK_BAR}"/>'])
picture("DARKSCROLLBUTTON", 3, 3, [f'<rect width="3" height="3" fill="{DARK_BAR}"/>'] * 20)
for dpi, (width, start, thin, hot_start, hot) in SCROLL_SIZES.items():
    states = [(start, thin), (hot_start, hot), (hot_start, hot), (0, 0), (hot_start, hot)]
    for name, vertical in (("VERT", True), ("HORZ", False)):
        size = (width, 15) if vertical else (15, width)
        picture(f"DARKSCROLLTHUMB{name}{dpi}", *size, [thumb(width, vertical, *s, DARK_THUMB, DARK_BAR, DARK_BAR) for s in states])
for dpi, size in ARROW_SIZES.items():
    looks = [None, ("#cdcdcd", 1), ("#cdcdcd", 0.8), ("#505050", 1)]
    picture(f"DARKSCROLLARROW{dpi}", size, size,
            [scroll_arrow(size, turn, *look) if look else f'<rect width="{size}" height="{size}" fill="none"/>'
             for turn in (0, 180, 270, 90) for look in looks] + [scroll_arrow(size, turn, DARK_THUMB, 0.9) for turn in (0, 180, 270, 90)])

picture("DARKTREEITEM", 7, 7, [NOTHING, veil(0, 7, 7, "#4d4d4d", 0.8), item("#626262", "#60cdff"), NOTHING,
                             veil(0, 7, 7, "#333333", 0.8), item("#505050", "#c3c3c3")])
# closed and open, and the same with the mouse on it
for size in (16, 20, 24, 32, 40, 48):
    for name, colours in (("", ("#d9d9d9", "#ffffff")), ("HOT", ("#ffffff", "#d9d9d9"))):
        picture(f"DARKTREECHEVRON{name}{size}", size, size, [line(scaled(p, size), c, size / 14) for p, c in
                zip(([(0.4, 0.27), (0.63, 0.5), (0.4, 0.73)], [(0.27, 0.4), (0.5, 0.63), (0.73, 0.4)]), colours)])
picture("DARKHEADERITEM", 5, 3, [f'<rect width="5" height="3" fill="{f}"/><rect x="4" width="1" height="3" fill="{e}"/>'
                                for f, e in (("#191919", "#636363"), ("#434343", "#434343"), ("#838383", "#838383"))])
# popup menus
picture("DARKMENUITEM", 17, 11, [NOTHING, veil(3, 11, 11, "#353535", 3), NOTHING, veil(3, 11, 11, "#353535", 3)])
picture("DARKMENUITEMOLD", 7, 7, [NOTHING, veil(0, 7, 7, "#414141", 0), NOTHING, veil(0, 7, 7, "#414141", 0)])
picture("DARKMENUITEMKEY", 17, 11, [box(3, 0, 11, 11, "none", "#ffffff", radius=3)] * 2)
picture("DARKMENUSEPARATOR", 13, 9, ['<rect x="6" y="4" width="1" height="1" fill="#3e3e3e"/>'])
DARK_MARKS = ("#ffffff", "rgba(255,255,255,0.365)")
for size in (16, 20, 24, 32, 40, 48):
    tick = [line(scaled([(0.24, 0.53), (0.42, 0.7), (0.77, 0.34)], size), c, size / 15) for c in DARK_MARKS]
    dot = [f'<circle cx="{size / 2}" cy="{size / 2}" r="{size * 0.125}" fill="{c}"/>' for c in DARK_MARKS]
    picture(f"DARKMENUCHECK{size}", size, size, tick + dot)
    picture(f"DARKMENUARROW{size}", size, size, [line(scaled([(0.36, 0.26), (0.6, 0.5), (0.36, 0.74)], size), c, size / 15) for c in DARK_MARKS])
picture("DARKTOOLTIP", 5, 5, [box(0, 0, 5, 5, "#2b2b2b", "#767676", radius=0)])


def main():
    out = Path(sys.argv[1])
    (out / "svg").mkdir(parents=True, exist_ok=True)
    for name, svg in pictures.items():
        (out / "svg" / f"FLUENT_{name}.svg").write_text(svg, encoding="utf-8")
    (out / "parts.rc").write_text("".join(f'FLUENT_{n}_BMP BITMAP "bitmaps/FLUENT_{n}.bmp"\n' for n in pictures), encoding="utf-8")


if __name__ == "__main__":
    main()
