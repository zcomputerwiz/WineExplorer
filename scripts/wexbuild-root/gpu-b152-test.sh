#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# b152.sh COMP: a Glass window (600x400) under a tint-over Acrylic window (noblend), six fresh compositors; for each, the row
# y = 360 of the screenshot: the x ranges where the Glass window is not the wall colour (255) and the window's own box.
COMP=$1
cd ~/gpu || exit 1
for n in 1 2 3 4 5 6; do
    R=$(mktemp -d /tmp/wexb152-XXXXXX); chmod 700 $R
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0 WEX_BLUR=1
    unset DISPLAY
    mkdir -p $R/cfg
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core><placement><policy>center</policy></placement></labwc_config>\n' > $R/cfg/rc.xml
    $COMP -C $R/cfg > b152-comp.log 2>&1 &
    CP=$!
    for i in $(seq 1 100); do [ -S $R/wex-shell-0 ] && [ -S $R/wayland-0 ] && break; sleep 0.1; done
    GLASS=1 WAYLAND_DISPLAY=wex-shell-0 ./wex-material-client acrylic 0 255 255 255 7 noblend > b152-client.log 2>&1 &
    CL=$!
    sleep 3.5
    WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 b152-$n.png
    python3 - $n <<'PY'
import sys
from PIL import Image
im = Image.open("b152-%s.png" % sys.argv[1]).convert("RGB")
y = im.height // 2
row = [im.getpixel((x, y)) for x in range(im.width)]
runs = []
start = None
for x, px in enumerate(row + [(255, 255, 255)]):
    if px != (255, 255, 255) and start is None: start = x
    if px == (255, 255, 255) and start is not None:
        runs.append((start, x - 1, row[start], row[(start + x - 1) // 2])); start = None
print("run %s (%dx%d): non-white spans on the row y=%d: %s" % (sys.argv[1], im.width, im.height, y, [(a, b, c) for a, b, c, d in runs][:6]))
PY
    kill $CL $CP 2>/dev/null; wait $CL $CP 2>/dev/null
    rm -rf $R
done
