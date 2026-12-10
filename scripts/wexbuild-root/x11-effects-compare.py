#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-effects-compare.py SCREENSHOT [REFERENCE [MAXDIFF]]: the pixel check of x11-effects-compare.sh.
# Without REFERENCE: sanity checks on the windows of scripts/dwm-effects-probe.c (the popup's shadow darkens the
# desktop beside it, a rounded popup's corner shows the desktop). With REFERENCE: the number of pixels that differ by
# more than 3 in a channel must not exceed MAXDIFF (default 0); the box of the differences is printed.
import sys
from PIL import Image, ImageChops

im = Image.open(sys.argv[1]).convert("RGB")
px = im.load()
rc = 0


def say(ok, what):
    global rc
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        rc = 1


def near(a, b, tol=6):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


# the desktop colour is read where nothing is drawn
bg = px[1000, 700]
say(near(px[150, 300], (255, 0, 0)), "popup interior is red")
say(near(px[41, 241], (255, 0, 0), 20), "square popup keeps its corner pixel")
say(near(px[290, 240], bg, 24), "rounded popup's corner pixel shows the desktop")
shadow = px[262, 330]    # right of the square popup (x 40..260), below its top
say(sum(shadow) < sum(bg) - 6, "square popup has a shadow to its right: %s against desktop %s" % (shadow, bg))

if len(sys.argv) > 2:
    ref = Image.open(sys.argv[2]).convert("RGB")
    maxdiff = int(sys.argv[3]) if len(sys.argv) > 3 else 0
    if ref.size != im.size:
        say(False, "reference size %s differs from %s" % (ref.size, im.size))
    else:
        # the taskbar (the clock changes) is not part of the comparison
        area = (0, 0, im.size[0], im.size[1] - 40)
        diff = ImageChops.difference(im.crop(area), ref.crop(area)).convert("L").point(lambda v: 255 if v > 3 else 0)
        n = sum(1 for v in diff.getdata() if v)
        box = diff.getbbox()
        say(n <= maxdiff, "%d pixels differ from the reference (max %d)%s" % (n, maxdiff, " in " + str(box) if box else ""))
sys.exit(rc)
