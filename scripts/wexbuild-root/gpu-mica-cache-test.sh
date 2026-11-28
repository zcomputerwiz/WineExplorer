#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dirty.sh COMP: Mica over a red wall, the wall an ordinary toplevel or the wallpaper (desktop layer), read before and after
# a refresh of Mica's cached blur (the DIRTY client option). The pixel is read at 1.2 s (cache from the first frames) and 5 s.
COMP=$1
cd ~/gpu || exit 1
cell() {
    label=$1; shift
    R=$(mktemp -d /tmp/wexdi-XXXXXX); chmod 700 $R
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0 WEX_BLUR=1
    unset DISPLAY
    mkdir -p $R/cfg
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core><placement><policy>center</policy></placement></labwc_config>\n' > $R/cfg/rc.xml
    $COMP -C $R/cfg > dirty-comp.log 2>&1 &
    CP=$!
    for i in $(seq 1 100); do [ -S $R/wex-shell-0 ] && [ -S $R/wayland-0 ] && break; sleep 0.1; done
    env "$@" WAYLAND_DISPLAY=wex-shell-0 ./wex-material-client mica 0 255 0 0 8 > dirty-client.log 2>&1 &
    CL=$!
    sleep 1.4
    WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 d1.png
    sleep 4
    WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 d2.png
    python3 -c "
from PIL import Image
a = Image.open('d1.png').convert('RGB'); b = Image.open('d2.png').convert('RGB')
m = (a.width // 2, a.height // 2)
print('%-30s before refresh' % '$label', a.getpixel(m), ' after', b.getpixel(m), ' corner after', b.getpixel((20, 20)))"
    kill $CL $CP 2>/dev/null; wait $CL $CP 2>/dev/null
    rm -rf $R
}
cell "plain wall, no refresh" X=1
cell "plain wall, DIRTY" DIRTY=1
cell "WALLPAPER wall, DIRTY" WALLPAPER=1 DIRTY=1
cell "WALLPAPER wall, no refresh" WALLPAPER=1
