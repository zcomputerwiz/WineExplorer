#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-menu-glass.sh: under Aero in the X11 session the menu bar and the scroll bars have no holes, and the clock can be read
# (rows 6 and 7 of the visual audit of 2026-12-22), without a VM. W: the Wine build under test. OUT, WINEPREFIX (made new,
# removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11menuglass-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11menuglass-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import convert python3 rsvg-convert x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png "$OUT"/*.txt
x86_64-w64-mingw32-gcc -municode -o "$OUT/menu-glass.exe" "$SELF_DIR/../menu-glass.c" -lgdi32 -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
timeout 30 ./server/wineserver -w
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
# not into the folder "aero" of Wine's own style: names differ in case only
mkdir -p "$dir/AeroOpen"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 ||
    { echo "FAIL the Aero style does not build"; exit 1; }
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
(timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\AeroOpen.theme' >/dev/null 2>&1 &); sleep 10
(timeout 60 ./wine "$OUT/menu-glass.exe" 30 >/dev/null 2>&1 &); sleep 5
import -window root "$OUT/menu.png"
python3 - "$OUT/menu.png" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); bad = 0
def check(what, ok, value):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what} ({value})"); bad |= not ok
def pixels(x0, y0, x1, y1): return [im.getpixel((x, y)) for y in range(y0, y1) for x in range(x0, x1)]
def green(p): return sum(1 for r, g, b in p if g > r + 24 and g > b + 10)
check("the green window is there", im.getpixel((350, 330)) == (0, 255, 0), im.getpixel((350, 330)))
check("the caption is glass", green(pixels(600, 215, 700, 222)) > 500, green(pixels(600, 215, 700, 222)))
menu = pixels(406, 231, 790, 247)       # the frame is 4 px, the caption ends at 230
check("the menu bar has no holes", green(menu) == 0, f"{green(menu)} green pixels")
check("its text is dark", sum(1 for p in menu if max(p) < 90) > 40, f"{sum(1 for p in menu if max(p) < 90)} dark pixels")
for name, box in (("vertical", (780, 251, 795, 438)), ("horizontal", (406, 440, 777, 455))):
    p = pixels(*box); black = sum(1 for q in p if max(q) < 24)
    check(f"the {name} scroll bar has no holes", green(p) == 0 and black == 0, f"{green(p)} green, {black} black pixels")
clock = pixels(1215, 772, 1278, 798)
check("the clock is light on the dark taskbar", sum(1 for p in clock if min(p) > 200) > 30, f"{sum(1 for p in clock if min(p) > 200)} light pixels")
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS x11 menu-glass"; exit 0; }
echo "FAIL x11 menu-glass"; exit 1
