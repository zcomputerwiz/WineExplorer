#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-themed-menus.sh: the shell's menus with every visual style (B402), without a VM. For each style and each DPI:
# - All Programs: the pictures, the texts and the arrows of the folders have columns of their own, and nothing is cut off
# - the classic Start menu with its big pictures: the same
# - the desktop's and the taskbar's menu: the text starts behind the column of the check marks
# - the Start panel is as wide as the DPI says
# Then scripts/menu-bitmap-probe.c in 64 and 32 bit, with a style that draws menus: the places it measured on Windows 11.
# The styles: plain (Wine's own aero, as a new prefix has it), Classic (none), Luna, AeroOpen, Fluent, HighContrastBlack.
# W: the Wine build under test. STYLES, DPIS (default "96 144"), OUT, WINEPREFIX (made new, removed at the end).
# The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11themedmenus-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11themedmenus-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import python3 rsvg-convert x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt; rm -rf "${OUT:?}/prefix"
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -O2 -municode -mwindows -o "$OUT/probe-$a.exe" "$SELF_DIR/../menu-bitmap-probe.c" -lgdi32 -luser32 -lshell32 \
        >"$OUT/build.log" 2>&1 || tool_failed menu-bitmap-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1600x1200x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}" "${OUT:?}/prefix"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
# Aero not into the folder "aero" of Wine's own style: names differ in case only
for t in luna:Luna:Luna aero:AeroOpen:Aero fluent:Fluent:Fluent; do
    IFS=: read -r src folder name <<<"$t"
    mkdir -p "$dir/$folder"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/$src-open" "$dir/$folder/$name.msstyles" >"$OUT/build-$src.log" 2>&1 ||
        { echo "FAIL the $name style does not build"; exit 1; }
done
cp "$themes/AeroOpen.theme" "$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$themes/Luna.theme" "$themes/HighContrastBlack.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
timeout 60 ./server/wineserver -w
cp -a "$WINEPREFIX" "$OUT/prefix"   # each DPI begins with the style of a new prefix

# the shell's windows that are shown, with their places on the screen (xdotool counts the desktop's window twice)
windows() {
    local w
    for w in $(xdotool search --onlyvisible --class explorer 2>/dev/null); do
        xwininfo -id "$w" 2>/dev/null | awk -v w="$w" '/Absolute upper-left X/ { x = $NF } /Absolute upper-left Y/ { y = $NF } /Width:/ { c = $NF }
            /Height:/ { print w, c "x" $NF "+" x "+" y }'
    done | sort
}
# the window that is there now and was not before: its place
new_window() { join -v2 <(echo "$1") <(windows) | awk '{ print $2 }' | grep -v '^1x1' | tail -1; }
away() { xdotool mousemove 1000 300; sleep 0.3; }
close_menus() { xdotool key Escape; sleep 0.3; xdotool key Escape; sleep 0.3; xdotool key Escape; sleep 0.5; away; }
# look MENU KIND SIZE: the picture of the menu that has just come, looked at column by column
look() {
    local place i
    # on a busy computer it comes later than one thinks (batch 1277: open in the picture, and not yet there 1.5 s after the click)
    for i in $(seq 40); do place=$(new_window "$before"); [ -z "$place" ] || break; sleep 0.25; done
    sleep 1.5; place=$(new_window "$before")   # (it is drawn, and has its last size)
    [ -n "$place" ] || { bad "$name: $1 did not open"; import -window root "$OUT/$name-$1.png"; return; }
    import -window root -crop "$place" +repage "$OUT/$name-$1.png"
    python3 - "$OUT/$name-$1.png" "$name: $1" "$2" "$3" "$dpi" <<'PY' || RC=1
import sys
from collections import Counter
from PIL import Image
path, what, kind, size, dpi = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5])
im = Image.open(path).convert("RGB"); w, h = im.size; m = 4; bad = 0
back = Counter(im.getpixel((x, y)) for y in range(m, h - m) for x in range(m, w - m)).most_common(1)[0][0]
def separator(y):   # a line of one colour through most of the row
    colour, n = Counter(im.getpixel((x, y)) for x in range(m, w - m)).most_common(1)[0]
    return colour != back and n > (w - 2 * m) * 0.6
flat = {y for y in range(m, h - m) if separator(y)}
used = [any(max(abs(a - b) for a, b in zip(im.getpixel((x, y)), back)) > 40 for y in range(m, h - m) if y not in flat) for x in range(m, w - m)]
runs = []       # [first, last] of the columns in use, in the window's coordinates
for x, u in enumerate(used, m):
    if u and runs and runs[-1][1] == x - 1: runs[-1][1] = x
    elif u: runs.append([x, x])
def check(ok, text):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what}, {w}x{h}: {text}"); bad |= not ok
if kind == "pictures":
    # the pictures can have empty columns within; none of the texts begins before them
    end = next((b for (a, b), (c, d) in zip(runs, runs[1:]) if c - b > 2 and b - runs[0][0] >= size // 2), None)
    check(end is not None and end - runs[0][0] < size + 3, f"pictures in columns {runs[0][0]} to {end}, then a gap" if end else f"no gap behind the pictures: {runs[:3]}")
    arrow = runs[-1]
    check(3 <= arrow[1] - arrow[0] + 1 <= 12 * dpi // 96 and arrow[1] < w - m - 1 and arrow[0] - runs[-2][1] > 2,
          f"the arrows in columns {arrow[0]} to {arrow[1]}, the longest text ends at {runs[-2][1]}")
else:
    # a check mark may stand before the texts
    text = next((a for a, b in runs if a >= 15 * dpi // 96), None)
    left = [r for r in runs if r[0] < 15 * dpi // 96]
    check(text is not None and (not left or left[-1][1] < text - 1) and sum(b - a + 1 for a, b in left) <= 16 * dpi // 96, f"text from column {text}, before it {left}")
sys.exit(bad)
PY
}
start_shell() {
    (timeout 1800 ./wine explorer.exe /desktop=Default,1600x1200 /shell >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1600x[2-9][0-9]+"' || { echo "FAIL no taskbar"; exit 1; }
    sleep 6
}
start_style() { ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v Start_Style /t REG_DWORD /d $1 /f >/dev/null 2>&1; }

for dpi in ${DPIS:-96 144}; do
    rm -rf "${WINEPREFIX:?}"; cp -a "$OUT/prefix" "$WINEPREFIX"
    lab_step reg-dpi-$dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $dpi /f
    lab_step reg-fonts-$dpi ./wine reg add 'HKCU\Software\Wine\Fonts' /v LogPixels /t REG_DWORD /d $dpi /f
    timeout 60 ./server/wineserver -w; start_shell
    for style in ${STYLES:-plain Classic Luna AeroOpen Fluent HighContrastBlack}; do
        name=$style-$dpi
        [ $style = plain ] || { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$style.theme" >/dev/null 2>&1 &); sleep 9; }
        away; before=$(windows); xdotool mousemove 1000 300 click 3; look desktop text 0; close_menus
        # in high contrast the check mark has a box that reaches to the text: a picture only
        before=$(windows); xdotool mousemove 1000 $((1200 - 14 * dpi / 96)) click 3
        case $style in High*) sleep 1.5; import -window root "$OUT/$name-taskbar.png" ;; *) look taskbar text 0 ;; esac; close_menus
        # the Start panel; All Programs is the last row of its left column, above the one with Turn Off
        start_style 1; before=$(windows); xdotool mousemove 20 $((1200 - 14 * dpi / 96)) click 1; sleep 2
        IFS='x+' read -r w h x y <<<"$(new_window "$before")"
        # everything of the shell grows with the DPI, as on Windows 10 (BINT-143)
        [ "${w:-0}" = $((380 * dpi / 96)) ] && ok "$name: the Start panel is $w wide" || bad "$name: the Start panel is ${w:-0} wide, not $((380 * dpi / 96))"
        before=$(windows); xdotool mousemove $((${x:-0} + 60)) $((${y:-0} + ${h:-0} - 54 * dpi / 96)); sleep 0.3; xdotool click 1
        look programs pictures $((16 * dpi / 96)); import -window root "$OUT/$name-screen.png"; close_menus
        start_style 0; before=$(windows); xdotool mousemove 20 $((1200 - 14 * dpi / 96)) click 1; sleep 0.5; away
        look classic pictures $((32 * dpi / 96)); close_menus
    done
    ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
done

# where Windows 11 puts the parts, at 96 DPI: scripts/menu-bitmap-probe.c, with Fluent
lab_step reg-dpi-back ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f
lab_step reg-fonts-back ./wine reg add 'HKCU\Software\Wine\Fonts' /v LogPixels /t REG_DWORD /d 96 /f
timeout 60 ./server/wineserver -w; start_shell
(timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\Fluent.theme" >/dev/null 2>&1 &); sleep 9
for a in x86_64 i686; do
    timeout 200 ./wine "$OUT/probe-$a.exe" "Z:$OUT/probe-$a.txt" 0 >/dev/null 2>&1
    python3 - "$OUT/probe-$a.txt" $a <<'PY' || RC=1
import re, sys
lines = open(sys.argv[1], errors="replace").read().splitlines(); bad = 0
cases, case = {}, None
for l in lines:
    if m := re.match(r"\d+\. (.*)", l): case = cases[m[1]] = []
    elif m := re.match(r"  \d: (.*)", l): case.append(m[1])
def number(case, item, what, end=0):
    m = re.search(rf"\b{what} (-?\d+)(?:,-?\d+)?-(-?\d+)", cases[case][item])
    return int(m[1 + end]) if m else None
wrong = []
def want(case, item, what, value, end=0):
    got = number(case, item, what, end)
    if got is None or abs(got - value) > (1 if what == "text" else 0): wrong.append(f"{case}, item {item}: {what} {got} instead of {value}")
# in the coordinates of the window, whose border has 3 pixels
for case, text in (("0, none", 38), ("NOCHECK, none", 10), ("CHECKORBMP, none", 38), ("0, bitmap 16x16", 38), ("0, bitmap 22x18", 44), ("0, bitmap 42x32", 64),
                   ("CHECKORBMP, bitmap 42x32", 64), ("NOCHECK, bitmap 42x32", 10), ("0, POPUP_CLOSE", 38), ("0, bitmaps 10x10 and 42x32", 64)):
    for item in range(6): want(case, item, "text", text)
for case, left, right in (("0, bitmap 16x16", 9, 24), ("0, bitmap 42x32", 9, 50), ("NOCHECK, bitmap 42x32", -1, -1), ("0, bitmaps 10x10 and 42x32", 41, 50), ("0, bitmap 10x10", 15, 24)):
    want(case, 0, "bitmap", left); want(case, 0, "bitmap", right, 1)
want("0, bitmap 42x32", 4, "check", -1); want("CHECKORBMP, bitmap 42x32", 4, "bitmap", -1)
# not drawn by the style: a bitmap of the program is before the text and does not touch it, and the menu is wide enough
for style in ("0", "NOCHECK", "CHECKORBMP", "NOCHECK|CHECKORBMP"):
    for size, cx in (("10x10", 10), ("22x18", 22), ("42x32", 42)):
        case = f"{style}, callback {size}"
        if number(case, 0, "bitmap", 1) != number(case, 0, "bitmap") + cx - 1: wrong.append(f"{case}: the bitmap is not whole: {cases[case][0]}")
        if not number(case, 0, "text") > number(case, 0, "bitmap", 1): wrong.append(f"{case}: the text is on the bitmap: {cases[case][0]}")
        if not number(case, 3, "after", 1) < number(case, 3, "item", 1) - 1: wrong.append(f"{case}: the arrow is cut off: {cases[case][3]}")
# the longest text has no bitmap beside it: it starts behind the bitmaps of the others, and is whole
long = [number(c, 1, "text", 1) - number(c, 1, "text") for c in ("NOCHECK, bitmap 32x32, a long text without one, no short cut", "0, bitmap 32x32, a long text without one, no short cut")]
want("0, bitmap 32x32, a long text without one, no short cut", 1, "text", 54)
if long[0] != long[1]: wrong.append(f"the end of a long text without a bitmap is cut off: {long[1]} of {long[0]}")
ok = len(cases) == 80 and lines[-1] == "done" and not wrong
print(f"{'PASS' if ok else 'FAIL'} {sys.argv[2]}: {len(cases)} menus have their parts where Windows 11 has them"); [print("  " + x) for x in wrong[:20]]
sys.exit(not ok)
PY
done

[ $RC = 0 ] && { echo "PASS x11 themed menus"; exit 0; }
echo "FAIL x11 themed menus"; exit 1
