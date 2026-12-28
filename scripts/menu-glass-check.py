# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""menu-glass-check.py PICTURE [clock | fluent]: the picture of menu-glass.exe under Aero, for x11-menu-glass.sh and wayland-menu-glass.sh:
the green window behind is seen through the caption (not with Fluent), but not through the menu bar and the scroll bars."""
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); bad = 0
def check(what, ok, value):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what} ({value})"); bad |= not ok
def pixels(x0, y0, x1, y1): return [im.getpixel((x, y)) for y in range(y0, y1) for x in range(x0, x1)]
def green(p): return sum(1 for r, g, b in p if g > r + 24 and g > b + 10)
check("the green window is there", im.getpixel((350, 330)) == (0, 255, 0), im.getpixel((350, 330)))
fluent = "fluent" in sys.argv[2:]        # its visible frame is 1 px, 7 px inside the window, and the caption ends at 231
if not fluent: check("the caption is glass", green(pixels(600, 215, 700, 222)) > 500, green(pixels(600, 215, 700, 222)))
menu = pixels(*((410, 233, 786, 249) if fluent else (406, 231, 790, 247)))       # Aero: the frame is 4 px, the caption ends at 230
check("the menu bar has no holes", green(menu) == 0, f"{green(menu)} green pixels")
check("its text is dark", sum(1 for p in menu if max(p) < 90) > 40, f"{sum(1 for p in menu if max(p) < 90)} dark pixels")
bars = ((777, 252, 790, 434), (420, 437, 775, 449)) if fluent else ((780, 251, 795, 438), (406, 440, 777, 455))
for name, box in zip(("vertical", "horizontal"), bars):
    p = pixels(*box); black = sum(1 for q in p if max(q) < 24)
    check(f"the {name} scroll bar has no holes", green(p) == 0 and black == 0, f"{green(p)} green, {black} black pixels")
if "clock" in sys.argv[2:]:
    clock = pixels(1215, 772, 1278, 798)
    check("the clock is light on the dark taskbar", sum(1 for p in clock if min(p) > 200) > 30, f"{sum(1 for p in clock if min(p) > 200)} light pixels")
sys.exit(bad)
