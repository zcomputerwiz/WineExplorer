#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# island-backdrop.sh: Notepad's black tab and status bars without a VM or WinUI. On Xvfb (no compositor, no DwmAlpha),
# scripts/island-backdrop-probe.cpp extends its frame (top 75, bottom 32) with a system backdrop (Mica Alt), fills the
# strips with BLACK_BRUSH as Notepad does, and puts two WinUI-like islands (child windows without a redirection bitmap,
# transparent composition swapchains with an opaque grey square) over them. Checked from the root's screenshot, light
# and dark: the strips show the backdrop's flat colour, not black; the islands' transparent pixels show the strip under
# them; the squares are their grey; the editor is 0xf9f9f9. BGFX-34: in a third run the strips turn red after the
# islands were composed, and every island shows it, also next to opaque content, and when the newest is gone; in a
# fourth the islands come from another window (SetParent). On one processor, where the islands were composed before the window's
# first flush. The wow64 build is W; the probe is built here, or named by PROBE. BITS=64 (default) or 32. Under a minute.
RC=0
W=${W:-/root/WE-prefetch/build/wow64}
OUT=${OUT:-/root/island-out}
[ "$(nproc)" = 1 ] || exec taskset -c "$(taskset -cp $$ | sed 's/.*: //; s/[-,].*//')" bash "$0" "$@"
export DISPLAY=:96 WINEPREFIX=${WINEPREFIX:-/root/island-pfx} WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=${WINEDEBUG:--all}
unset WAYLAND_DISPLAY
mkdir -p "$OUT"
if [ -z "$PROBE" ]; then
    PROBE=$OUT/island.exe CXX=x86_64-w64-mingw32-g++; [ "$BITS" = 32 ] && CXX=i686-w64-mingw32-g++
    $CXX -O2 -municode -mwindows -static -o "$PROBE" "$(dirname "$(readlink -f "$0")")/../island-backdrop-probe.cpp" \
        -ld3d11 -ldxgi -ldcomp -ldwmapi -lcomctl32 -luser32 -lgdi32 -luuid -lole32 || exit 2
fi
XVFB_DISPLAY=$DISPLAY; . "$(dirname "$(readlink -f "$0")")/lib-stop-mine.sh"; stop_mine; sleep 1
Xvfb :96 -screen 0 1280x800x24 >"$OUT/xvfb.log" 2>&1 &
XPID=$!; sleep 2
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    MADE=1
    WINEDEBUG=-all timeout 150 ./wine wineboot -i >"$OUT/boot.log" 2>&1
    timeout 30 ./server/wineserver -w
fi
for dark in 0 1 later moved; do
    env $(case $dark in later) echo ISLAND_LATER=1 ;; moved) echo ISLAND_LATER=2 ;; *) echo ISLAND_DARK=$dark ;; esac) ISLAND_SECONDS=${SECS:-9} timeout 40 ./wine "Z:$PROBE" >"$OUT/dark$dark.log" 2>&1 &
    PROBE_PID=$!; sleep $((${SECS:-9} - 2))
    import -window root "$OUT/dark$dark.png" 2>/dev/null
    python3 - "$OUT/dark$dark.png" "$dark" <<'PY' || RC=1
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); px = im.load(); dark = sys.argv[2] == "1"
# the window is at 40,40 (1016x600); find the client's top left from the editor's colour on the window's middle row
y_mid = 340
x0 = next(x for x in range(40, 200) if px[x, y_mid] == (0xf9, 0xf9, 0xf9))
def at(x, y): return px[x, y]
# screen rows for the window at 40,40 with a 30-pixel caption: the top strip is about 70-145, the menu island 112-145,
# the status bar 604-636
strip_top = at(x0 + 20, 90)                     # inside the top strip, above the menu island
rc = 0
def check(name, ok, value):
    global rc
    print(("PASS" if ok else "FAIL"), name, value)
    if not ok: rc = 1
grey = lambda c: max(c) - min(c) <= 3
if sys.argv[2] in ("later", "moved"): check("top strip is red now", strip_top == (255, 0, 0), strip_top)
else: check("top strip is the backdrop, not black", strip_top != (0, 0, 0) and grey(strip_top) and
            (strip_top[0] < 0x40 if dark else strip_top[0] > 0xc0), strip_top)
island_bg = at(x0 + 20, 128)                    # the menu island's transparent part, over the strip
check("menu island shows the strip under it", island_bg == strip_top, island_bg)
if sys.argv[2] in ("later", "moved"):
    check("beside opaque content the island shows the strip", at(x0 + 850, 88) == strip_top, at(x0 + 850, 88))
    check("the closed island is gone", at(x0 + 705, 275) == (0xf9, 0xf9, 0xf9), at(x0 + 705, 275))
square = at(548, 128)                           # the menu island's square (its middle)
check("menu island's square is grey 0x404040", square == (0x40, 0x40, 0x40), square)
status_bg = at(x0 + 20, 620)
check("status island shows the strip under it", status_bg == strip_top, status_bg)
check("editor keeps 0xf9f9f9", at(x0 + 20, y_mid) == (0xf9, 0xf9, 0xf9), at(x0 + 20, y_mid))
sys.exit(rc)
PY
    wait $PROBE_PID
done
./server/wineserver -k
kill $XPID; timeout 30 ./server/wineserver -w
[ -z "$MADE" ] || rm -rf "${WINEPREFIX:?}"
[ $RC = 0 ] && echo "PASS island-backdrop" || echo "FAIL island-backdrop (pictures in $OUT)"
exit $RC
