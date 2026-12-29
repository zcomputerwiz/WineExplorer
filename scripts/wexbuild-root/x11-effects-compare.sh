#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-effects-compare.sh: the X11 composer's corners, shadows and backdrops as pixels, to compare before and after a
# change to src/dlls/wexhost/compose.c or x11wm.c (docs/TOOLING.md; scripts/lab/test-map.txt). Xvfb with composition on
# (as x11-material-parity.sh), a flat desktop colour, explorer /shell (the X11 window manager and composer),
# scripts/dwm-effects-probe.c with six windows; the screen is read with import.
#   x11-effects-compare.sh               sanity checks on the screenshot (x11-effects-compare.py)
#   SAVE=DIR x11-effects-compare.sh      the same, and keeps the screenshot as DIR/ref.png (run it on the old build)
#   COMPARE=DIR x11-effects-compare.sh   the same, and fails when the screenshot differs from DIR/ref.png by more than
#                                        MAXDIFF pixels (default 0; run it on the new build)
# W (the Wine build, default /root/WE-prefetch/build/wow64), PROBE (the built probe), OUT, BG (desktop colour, default
# 3a6ea5), WINEPREFIX (made when missing; it is not removed). Takes display :97; it stops only its own
# prefix's Wine and its own Xvfb, so two runs at once need two prefixes and are not possible on one display.
RC=0
HERE=$(cd "$(dirname "$0")" && pwd)
W=${W:-/root/WE-prefetch/build/wow64}
PROBE=${PROBE:-/root/dwm-effects-probe.exe}
OUT=${OUT:-/root/x11fx-out}
BG=${BG:-3a6ea5}
export DISPLAY=:97 WINEPREFIX=${WINEPREFIX:-/root/x11fx-pfx} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
unset WAYLAND_DISPLAY
# a recycle bin of its own: the account's one can be full, and its icon is in the picture (batch 1265)
export XDG_DATA_HOME=$OUT/data; rm -rf "${XDG_DATA_HOME:?}"
mkdir -p "$OUT"
XVFB_DISPLAY=$DISPLAY; . "$(dirname "$(readlink -f "$0")")/lib-stop-mine.sh"; stop_mine; sleep 1
Xvfb :97 -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER >"$OUT/xvfb.log" 2>&1 &
XPID=$!; sleep 2
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    timeout 150 ./wine wineboot -i >"$OUT/boot.log" 2>&1
    timeout 30 ./server/wineserver -w
fi
R=$((16#${BG:0:2})); G=$((16#${BG:2:2})); B=$((16#${BG:4:2}))
./wine reg add 'HKCU\Control Panel\Colors' /v Background /t REG_SZ /d "$R $G $B" /f >/dev/null 2>&1
./wine reg add 'HKCU\Control Panel\Desktop' /v Wallpaper /t REG_SZ /d "" /f >/dev/null 2>&1
timeout 30 ./server/wineserver -w
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f >/dev/null 2>&1
done
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -w
# the X11 composer needs a Wine virtual desktop to compose in
(timeout 120 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
(timeout 90 ./wine "Z:$PROBE" 60 >"$OUT/probe.log" 2>&1 &)
sleep 12
import -window root "$OUT/screen.png" 2>/dev/null
if [ -n "$COMPARE" ]; then
    python3 "$HERE/x11-effects-compare.py" "$OUT/screen.png" "$COMPARE/ref.png" "${MAXDIFF:-0}" || RC=1
else
    python3 "$HERE/x11-effects-compare.py" "$OUT/screen.png" || RC=1
fi
if [ -n "$SAVE" ]; then mkdir -p "$SAVE"; cp "$OUT/screen.png" "$SAVE/ref.png"; fi
./server/wineserver -k; kill $XPID
exit $RC
