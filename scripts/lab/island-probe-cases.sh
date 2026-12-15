#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# island-probe-cases.sh ARCH: BINT-22 and BINT-7 probe cases of scripts/island-backdrop-probe.cpp on a headless
# labwc with the shell socket (the B136 VM; wlr-randr must be installed for SCALE). ARCH is x86_64 or i686: the probe is
# built as ibp2-ARCH.exe in IBP_DIR (default /home/wexb136). B=<wine build dir> is required.
#   MODE=z (default)  island z-order, four steps, PASS when the compositor's top island is Win32's:
#                     LAYERS=3..5 islands, ZCHILD=1 islands in a child window, POPUP=1|2 SHOWNA=1 the popup cases,
#                     WEXP=dcomplayers the layer route (flag on)
#   MODE=owned        owned popups: OWNED=1 six popups at offsets covering the fractions at 150%, OWNED=2 adds popups flush
#                     with the owner's right and bottom edges, SIZE=w,h the owner's size, SCALE=1.5 the output scale
# Concurrent runs corrupt each other (/tmp/b20sh, /tmp/ibz.log): one at a time.
a=${1:-x86_64}
b=${B:?}
R=/tmp/b20sh; rm -rf $R; mkdir -p $R/cfg; chmod 700 $R
cat > $R/cfg/rc.xml <<'X'
<?xml version="1.0"?>
<labwc_config><core><decoration>none</decoration></core><placement><policy>center</policy></placement></labwc_config>
X
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_RENDERER_ALLOW_SOFTWARE=1 WLR_HEADLESS_OUTPUTS=1 LABWC_WEX_SHELL_SOCKET=wex-shell-0
unset DISPLAY
$HOME/labwc -C $R/cfg > $R/comp.log 2>&1 &
C=$!
for i in $(seq 1 60); do [ -S $R/wex-shell-0 ] && [ -S $R/wayland-0 ] && break; sleep .2; done
WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --custom-mode 1280x800 >/dev/null 2>&1 || true
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
export ${WEXP:+WINE_EXPERIMENTAL=$WEXP} WINEPREFIX=$HOME/shpfx WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WDEBUG:--all}
L=$R/wine.log
cd $b
(timeout 120 ./wine explorer.exe /shell >>$L 2>&1 &)
sleep 15
[ -n "$SCALE" ] && { WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --scale $SCALE; sleep 4; }
rm -f /tmp/ibz.log
MODE=${MODE:-z}
if [ $MODE = z ]; then
 (env ISLAND_ZORDER=1 ${LAYERS:+ISLAND_LAYERS=$LAYERS} ${ZCHILD:+ISLAND_ZCHILD=1} ${POPUP:+ISLAND_POPUP=$POPUP} ${SHOWNA:+ISLAND_SHOWNA=1} ISLAND_FOCUS_LOG=/tmp/ibz.log ISLAND_SECONDS=30 timeout 60 ./wine Z:${IBP_DIR:-/home/wexb136}/ibp2-$a.exe >>$L 2>&1 &)
 for n in 0 1 2 3; do
  for i in $(seq 1 200); do grep -q "^step $n" /tmp/ibz.log 2>/dev/null && break; sleep .2; done
  sleep 1.5
  grim -t ppm $R/z$n.ppm
 done
else
 (env ISLAND_OWNED=${OWNED:-1} ${SIZE:+ISLAND_SIZE=$SIZE} ISLAND_FOCUS_LOG=/tmp/ibz.log ISLAND_SECONDS=30 timeout 60 ./wine Z:${IBP_DIR:-/home/wexb136}/ibp2-$a.exe >>$L 2>&1 &)
 for i in $(seq 1 200); do grep -q "^owned 5" /tmp/ibz.log 2>/dev/null && break; sleep .2; done
 sleep 4
 grim -t ppm $R/z0.ppm
 sleep 10
 grim -t ppm $R/z1.ppm
fi
[ -n "$SCALE" ] && WAYLAND_DISPLAY=wex-shell-0 wlr-randr 2>&1 | grep -a "Scale" | head -2
python3 "$(dirname "$0")/island-probe-cases.py" $R $MODE
$b/server/wineserver -k; kill $C; wait $C 2>/dev/null
echo RUNDONE
