#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-scaled-window.sh: windows of programs that know nothing of the DPI, which Wine enlarges, in the X11 session with all
# DWM settings on, without a VM (BINT-107). A title with the modern frame covers what is behind it; a window with a glass
# title, a region, a picture with alpha or a colour key looks as at 96 DPI; pieces drawn one after the other show no seams.
# A window half transparent as a whole shows what is behind it (BINT-108). A window is painted up to its edge (BINT-111). 64 and 32 bits, at 120 and 144 DPI and at 96,
# where nothing is enlarged.
# W: the Wine build under test. DPIS. OUT: a folder that does not exist yet; the pictures, the time of a frame (*.txt)
# and the prefix go there, and nothing is removed. The last line is PASS or FAIL. About three minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11scaled-out}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
export WINEPREFIX=$OUT/pfx
need_tools Xvfb import convert python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -O2 -municode -Wl,--major-subsystem-version=6,--minor-subsystem-version=0 -o "$OUT/scaled-$a.exe" \
        "$SELF_DIR/../scaled-window-alpha-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; }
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
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
(cat "$SELF_DIR/../../src/resources/themes/Classic.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/WexModern.theme"
RC=0
bad() { RC=1; echo "FAIL $*"; }
for d in ${DPIS:-120 144 96}; do
    lab_step reg-dpi-$d ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $d /f
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); sleep 15
    (timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\WexModern.theme' >/dev/null 2>&1 &); sleep 8
    for a in x86_64 i686; do
        t=$a-$d; (timeout 90 ./wine "$OUT/scaled-$a.exe" 4 >"$OUT/$t.txt" 2>/dev/null &)
        till 80 'grep -q ready "$OUT/$t.txt"' || bad "$t: no windows"
        sleep 0.5; import -window root "$OUT/$t.png"; sleep 6
        echo "NOTE $t: $(tr -d '\r' <"$OUT/$t.txt" | grep -v ready | tr '\n' ' ')"
        python3 - "$OUT/$t.png" $d "$t" <<'PY' || RC=1
import subprocess, sys
png, dpi, tag = sys.argv[1], int(sys.argv[2]), sys.argv[3]
raw = subprocess.run(["convert", png, "-depth", "8", "rgb:-"], stdout=subprocess.PIPE, check=True).stdout
def at(x, y):   # a place in the program's own coordinates
    x, y = (x * dpi + 48) // 96, (y * dpi + 48) // 96
    return tuple(raw[(y * 1280 + x) * 3:(y * 1280 + x) * 3 + 3])
rc = 0
def check(name, xy, want, tol=2):
    global rc
    got = at(*xy); good = all(abs(a - b) <= tol for a, b in zip(got, want)); rc |= not good
    print("PASS" if good else "FAIL", f"{tag}: {name}: {got}" + ("" if good else f", expected {want}"))
back, title, white = (0, 128, 0), (243, 243, 243), (255, 255, 255)
check("the green behind", (700, 470), back)
check("a plain window: its title", (150, 32), title)
check("a plain window: its client area", (150, 100), white)
check("a window that extends its frame: its client area below", (600, 130), white)
check("a region: inside", (60, 240), (0, 0, 255))
check("a region: outside", (160, 240), back)
check("a picture with alpha: half red", (260, 240), (128, 64, 0), 3)
check("a picture with alpha: nothing", (360, 240), back)
check("a colour key: the black half", (460, 240), (0, 0, 0))
check("a colour key: the other half", (560, 240), back)
check("half transparent as a whole: its client area", (700, 270), (128, 192, 128), 8)
check("half transparent as a whole: its title", (658, 186), (122, 186, 122), 8)   # its shadow is behind it too
# where the glass title ends: white over the green in some part, never added to it
edge = [raw[(y * 1280 + 600 * dpi // 96) * 3:][:3] for y in range(40 * dpi // 96, 60 * dpi // 96)]
worst = max(p[1] - (128 + p[0] * 127 // 255) for p in edge); good = worst <= 6 and max(p[0] for p in edge) == 255; rc |= not good
print("PASS" if good else "FAIL", f"{tag}: the edge of a glass title is not brighter than what it is made of ({worst})")
check("pieces: the title", (150, 332), title)
# from edge to edge, each pixel of the screen that is the window's, and the ones round it
left, top, right, bottom = [(v * dpi + 48) // 96 for v in (441, 341, 441 + 101, 341 + 81)]
def pixels(x0, y0, x1, y1): return {tuple(raw[(y * 1280 + x) * 3:(y * 1280 + x) * 3 + 3]) for y in range(y0, y1) for x in range(x0, x1)}
for name, box, want in (("the last column", (right - 1, top, right, bottom), (0, 0, 255)), ("the last row", (left, bottom - 1, right, bottom), (0, 0, 255)),
                        ("the rest", (left, top, right - 1, bottom - 1), (0, 0, 255)),
                        ("right of it", (right, top, right + 1, bottom), back), ("below it", (left, bottom, right, bottom + 1), back)):
    got = pixels(*box); good = got == {want}; rc |= not good
    print("PASS" if good else "FAIL", f"{tag}: a window to its edge, {right - left} x {bottom - top}: {name}: {sorted(got)[:3]}")
row = {at(x, 390) for x in range(35, 320)}
good = row == {(128, 128, 128)}; rc |= not good
print("PASS" if good else "FAIL", f"{tag}: pieces drawn one after the other: {sorted(row)[:4]}")
sys.exit(rc)
PY
    done
done
[ $RC = 0 ] && echo "PASS x11 scaled windows" || echo "FAIL x11 scaled windows"
exit $RC
