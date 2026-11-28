#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# gpu-blend-test.sh: runs on a machine with a GPU (the B136 linked clone, vmwgfx render node). Builds scripts/wex-material-client.c,
# starts wexcomp (~/wexcomp/build/labwc, SceneFX on) headless with the GLES2 renderer, and for each material, light/dark and
# wall colour opens the client, grabs the output with grim and compares the middle pixel with the luminosity-then-colour model
# (the same values as scripts/material-blend-model.py and the Windows measurements). NOBLEND=1 sends no set_material (tint over).
cd ~/gpu || exit 1
SCAN=wayland-scanner
XDG=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
WEX=~/wexcomp/protocols/wex-window-v1.xml
$SCAN client-header $XDG xdg-shell-client-protocol.h && $SCAN private-code $XDG xdg-shell-protocol.c
$SCAN client-header $WEX wex-window-v1-client-protocol.h && $SCAN private-code $WEX wex-window-v1-protocol.c
FT=~/wexcomp/protocols/wlr-foreign-toplevel-management-unstable-v1.xml
$SCAN client-header $FT wlr-foreign-toplevel-client-protocol.h && $SCAN private-code $FT wlr-foreign-toplevel-protocol.c
cc -O1 -I. -o wex-material-client wex-material-client.c xdg-shell-protocol.c wex-window-v1-protocol.c wlr-foreign-toplevel-protocol.c -lwayland-client || exit 1
R=$(mktemp -d /tmp/wexgpu-XXXXXX); chmod 700 $R
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-gles2} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0 WEX_BLUR=1
unset DISPLAY
mkdir -p $R/cfg
cat > $R/cfg/rc.xml <<'EOF'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <placement><policy>center</policy></placement>
</labwc_config>
EOF
~/wexcomp/build/labwc -C $R/cfg > ~/gpu/comp.log 2>&1 &
CPID=$!
for i in $(seq 1 60); do [ -S $R/wex-shell-0 ] && [ -S $R/wayland-0 ] && break; sleep 0.2; done
[ -S $R/wex-shell-0 ] || { echo "compositor socket missing"; head -20 ~/gpu/comp.log; kill $CPID; exit 1; }
grep -iE "renderer|gles|scenefx|egl" ~/gpu/comp.log | head -4
cat > ~/gpu/check.py <<'EOF'
import sys
from PIL import Image
def lum(c): return 0.3*c[0]+0.59*c[1]+0.11*c[2]
def set_lum(c, l):
    d = l - lum(c); c = [v + d for v in c]; n, x = min(c), max(c)
    if n < 0: c = [l + (v - l) * l / (l - n) for v in c]
    if x > 1: c = [l + (v - l) * (1 - l) / (x - l) for v in c]
    return c
def want(b, y, o, a):
    b = [v / 255.0 for v in b]; s = set_lum(b, y / 255.0)
    x = [v + o / 255.0 * (t - v) for v, t in zip(b, s)]; g = lum(x)
    return tuple(round(255 * (v + a / 255.0 * (g - v))) for v in x)
mat, dark, wall, shot = sys.argv[1], int(sys.argv[2]), tuple(int(v) for v in sys.argv[3:6]), sys.argv[6]
P = {"mica": ((243, 255, 0x80), (32, 255, 0xcc)), "micaalt": ((218, 255, 0x80), (10, 255, 0)),
     "acrylic": ((211, 163, 0), (84, 163, 0))}[mat][dark]
im = Image.open(shot).convert("RGB")
got = im.getpixel((im.width // 2, im.height // 2)); w = want(wall, *P)
bg = im.getpixel((20, 20))
ok = max(abs(g - v) for g, v in zip(got, w)) <= int(sys.argv[7])
print("%s %-8s %-5s wall %-15s got %-15s want %-15s (corner %s)" % ("PASS" if ok else "FAIL", mat, "dark" if dark else "light", wall, got, w, bg))
sys.exit(0 if ok else 1)
EOF
RC=0
walls=("0 0 0" "255 255 255" "128 128 128" "255 0 0")
[ -n "$ONLY_RED" ] && walls=("255 0 0")
mats=${MATS:-"mica micaalt acrylic"}
for mat in $mats; do for dark in 0 1; do for wall in "${walls[@]}"; do
    WAYLAND_DISPLAY=wex-shell-0 ./wex-material-client $mat $dark $wall 5 $NOBLEND_ARG > client.log 2>&1 &
    CL=$!
    sleep 3
    WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 shot.png
    python3 check.py $mat $dark $wall shot.png ${TOL:-2} || RC=1
    kill $CL 2>/dev/null; wait $CL 2>/dev/null
done; done; done
head -3 client.log
# the material must not change another blurred surface: a plain blur-behind window (GLASS) is read at a point the material
# window does not cover, alone and with an Acrylic or Mica window above it, over a white and a red wall
glass_pixel() {   # glass_pixel MATERIAL DARK R G B
    GLASS=1 WAYLAND_DISPLAY=wex-shell-0 ./wex-material-client "$@" 5 > client.log 2>&1 &
    GL=$!
    sleep 3
    WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 shot.png
    python3 -c "
from PIL import Image
im = Image.open('shot.png').convert('RGB')
print(im.getpixel((390, im.height // 2)))"
    kill $GL 2>/dev/null; wait $GL 2>/dev/null
}
for wall in "255 255 255" "255 0 0"; do
    alone=$(glass_pixel none 0 $wall); acrylic=$(glass_pixel acrylic 0 $wall); mica=$(glass_pixel mica 0 $wall)
    if [ "$alone" = "$acrylic" ] && [ "$alone" = "$mica" ]; then r=PASS; else r=FAIL; RC=1; fi
    echo "$r glass pixel over wall ($wall): alone $alone, with acrylic $acrylic, with mica $mica"
    # B151: a plain blur-behind window shows the backdrop itself, as the X11 composer draws it (the wall's own colour)
    want=$(echo $wall | awk '{printf "(%d, %d, %d)", $1, $2, $3}')
    if [ "$alone" = "$want" ]; then r=PASS; else r=FAIL; RC=1; fi
    echo "$r glass alone equals the wall $want (X11 parity): $alone"
done
kill $CPID; wait $CPID 2>/dev/null; rm -rf $R
exit $RC
