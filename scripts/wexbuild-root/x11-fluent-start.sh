#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fluent-start.sh: the Start menu with Fluent in the X11 session, without a VM (OS-41, step 2): the places of all its parts, their
# colours, and its states, compared with the tables of docs/FLUENT_START_MENU.md (sections 1 and 3). The mouse on one entry and the
# keyboard's frame on another, both on one, an entry held down, the lower part, the submenu across the gap, a click into the gap,
# all thirteen places, larger text, a screen that is too narrow.
# WAYLAND=1: the same in the Wayland session (COMP, WEXCOMP_SRC: see lib-session.sh).
# W: the Wine build under test. BITS=32: the probe is a 32-bit program. DPIS (default "96 120 144"), about a minute each. OUT,
# WINEPREFIX (made new, removed at the end). The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11fluentstart-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11fluentstart-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
. "$SELF_DIR/lib-session.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools python3 rsvg-convert $CC
python3 -c 'import PIL' || { echo "refusing to run: python3-pil is missing"; exit 2; }
DPIS=${DPIS:-96 120 144}
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$CC -O2 -Wall -municode -o "$OUT/names.exe" "$SELF_DIR/../start-menu-probe.c" -loleacc -lole32 -loleaut32 -luuid -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
session_tools
cd "$W" || exit 2
session_start 1600 1100
finish() { ./server/wineserver -k; session_stop; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $dpi: $1"; else echo "FAIL $dpi: $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
set -o pipefail
probe() { timeout 60 ./wine "$OUT/names.exe" "$@" 2>/dev/null | tr -d '\r'; }
reg() { lab_step "reg-$2" ./wine reg add "$1" /v "$2" /t "$3" /d "$4" /f; }
px() { echo $((($1 * dpi + 48) / 96)); }        # a measure for 96 DPI at the DPI in use
cat >"$OUT/look.py" <<'PYEND'
# look.py DPI WIDTH HEIGHT RECTS WHAT ...: prints "as designed" or what is different. RECTS: the menu's place, then its entries
import sys
from PIL import Image
dpi, sw, sh, what, args = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]), sys.argv[5], sys.argv[6:]
px = lambda v: (v * dpi + 48) // 96
MENU, FOOT, LINE, EDGE, TEXT = "f2f2f2", "eeeeee", "e0e0e0", "c0c0c0", 0x1a
thick = 2 if dpi >= 144 else 1
rows = [line.rstrip("\n").split(" ", 4) for line in open(sys.argv[4]) if line.strip()]
x, y, w, h = map(int, rows[0][:4])
entries = [(*map(int, r[:4]), r[4]) for r in rows[1:]]
left = [e for e in entries if e[0] < x + px(200) and e[4] != "All Programs" and e[3] < y + h - px(64)]
right = [e for e in entries if e[0] >= x + px(200) and e[3] < y + h - px(64)]
wrong = []


def near(a, b, off=2):
    return all(abs(int(a[i:i + 2], 16) - int(b[i:i + 2], 16)) <= off for i in (0, 2, 4))


def want(name, at, expected, off=2):
    got = "%02x%02x%02x" % im.getpixel(at)[:3]
    if not near(got, expected, off):
        wrong.append(f"{name} {got} not {expected}")


def number(name, got, expected, off=0):
    if got is None or abs(got - expected) > off:
        wrong.append(f"{name} {got} not {expected}")


def entry(name):
    return next(e for e in entries if e[4] == name)


if what == "text":      # SIZE COUNT PICTURE: larger text, SIZE pixels high. A row has room for its lines, and no letter touches its edge
    size, a = int(args[0]), entry("All Programs")
    line = (a[3] - a[1] - px(8)) // 2
    if not size * 1.1 < line < size * 1.5: wrong.append(f"a line of {line} for text of {size}")
    for part, tall in ((left, 40), (right, 36)):
        for before, e in zip([None] + part, part):
            if before: number(f"{e[4]}: top", e[1], before[3])
            if e[4] == "-": continue
            number(f"{e[4]}: height", e[3] - e[1], max(px(tall), line * (2 if e[4] in ("Internet", "E-mail") else 1) + px(8)))
    number("All Programs' lower edge", a[3], y + h - px(64) - px(8)); number("places", len([e for e in right if e[4] != "-"]), int(args[1]))
    number("menu's lower edge", y + h, sh - px(48) - px(12))
    if y < px(50): wrong.append(f"{y} above the menu")
    im = Image.open(args[2]).convert("RGB")
    ink = lambda i, j: max(im.getpixel((i, j))[:3]) < 0x90
    for l, t, r, b, title in left + right + [a, entry("Log Off"), entry("Turn Off Computer")]:
        if title == "-": continue
        for j in (t, b - 1):
            if any(ink(i, j) for i in range(l, r)): wrong.append(f"{title} is cut at row {j - t}")
        if any(ink(r - 2, j) for j in range(t, b)): wrong.append(f"{title} reaches the right edge")
    if any(ink(i, j) for i in range(sw * 2 // 3, sw) for j in (sh - 1, sh - px(48) + 2 * thick)): wrong.append("the clock is cut")
    print("; ".join(wrong) or "as designed")
    sys.exit()

if what == "places":    # COUNT of the entries in the right column, lines not counted
    number("menu's left", x, px(12)); number("menu's lower edge", y + h, sh - px(48) - px(12))
    if y < px(50): wrong.append(f"{y} above the menu")
    for part, name in ((left, "left"), (right, "right")):
        at = y + px(8)
        for l, t, r, b, title in part:
            number(f"{title}: top", t, at)
            tall = 9 if title == "-" else 36 if part is right else 40
            number(f"{title}: height", b - t, px(tall)); at = b
    column = left[0][2] + px(8)     # where the right one begins
    if column - x < px(200) or (w < sw - 2 * px(12) - 1 and column - x != px(320)): wrong.append(f"left column {column - x}")
    if x + w - column < px(256): wrong.append(f"right column {x + w - column}")
    for e in left: number(f"{e[4]}: left", e[0], x + px(8))
    for e in right: number(f"{e[4]}: left", e[0], column + px(8)); number(f"{e[4]}: right", e[2], x + w - px(8))
    number("places", len([e for e in right if e[4] != "-"]), int(args[0]))
    a, off, turn = entry("All Programs"), entry("Log Off"), entry("Turn Off Computer")
    number("All Programs' lower edge", a[3], y + h - px(64) - px(8)); number("its height", a[3] - a[1], px(40))
    for e in (off, turn): number(f"{e[4]}: height", e[3] - e[1], px(40)); number(f"{e[4]}: top", e[1], y + h - px(64) + (px(64) - px(40)) // 2)
    number("Turn Off Computer's right edge", turn[2], x + w - px(8)); number("between the two buttons", turn[0] - off[2], px(4))
    print("; ".join(wrong) or "as designed")
    sys.exit()

im = Image.open(args.pop(0)).convert("RGB")
if what == "colours":   # nothing under the mouse
    column, foot, bottom = left[0][2] + px(8), y + h - px(64), y + h - 1
    want("beside the menu", (x - 1, y + h // 2), args[0]); want("the corner", (x, y), args[0]); want("the lower corner", (x + w - 1, bottom), args[0])
    for i in range(thick):
        for name, at in (("left", (x + i, y + h // 2)), ("right", (x + w - 1 - i, y + h // 2)), ("upper", (x + w // 2, y + i)), ("lower", (x + w // 2, bottom - i))):
            want(f"{name} edge", at, EDGE)
        want("line over the lower part", (x + w // 2, foot + i), LINE); want("line between the columns", (column + i, y + h // 2), LINE)
        want("line over All Programs", (x + px(100), entry("All Programs")[1] - px(9) + px(9) // 2 + i), LINE)
    want("programs", (x + px(4), y + px(100)), MENU); want("places", (column + px(4), y + px(100)), MENU)
    want("All Programs", (x + px(4), entry("All Programs")[1] + px(20)), MENU); want("lower part", (x + px(6), foot + px(8)), FOOT)
    want("above the line", (x + w // 2, foot - 1), MENU); want("below it", (x + w // 2, foot + thick), FOOT)
    # the pictures and the text of a program, of a place and of the user: first column with something in it
    for name, box, ground, expected in (("Calculator", entry("Calculator"), MENU, (12, 56)), ("My Computer", entry("My Computer"), MENU, (12, 48))):
        l, t, r, b = box[:4]
        full = [i for i in range(l, r) if any(not near("%02x%02x%02x" % im.getpixel((i, j)), ground) for j in range(t, b))]
        number(f"{name}'s picture", full[0] - l, px(expected[0]), px(3))
        number(f"{name}'s text", next(i for i in full if i > l + px(expected[1]) - px(4)) - l, px(expected[1]), px(2))
        dark = min(max(im.getpixel((i, j))) for i in range(l + px(expected[1]), r) for j in range(t, b))
        number(f"{name}'s darkest", dark, TEXT, 0x18)
elif what == "entry":   # NAME PLATE FRAME: none | row | row-down | button | button-down, 0 | 1; the plate is seen left of the picture
    l, t, r, b = entry(args[0])[:4]
    ground = FOOT if t > y + h - px(64) else MENU
    fill = {"none": ground, "row": "fbfbfb", "row-down": "f9f9f9", "button": "fafafa", "button-down": "f9f9f9"}[args[1]]
    frame, wide, mid = args[2] == "1", {96: 2, 120: 2, 144: 3}[dpi], (t + b) // 2
    seen, at = "1a1a1a" if frame else fill, l + px(5)     # an info tip lies right of the mouse
    want("inside", (at, t + px(6)), fill, 1); want("above it", (at, t - 1), ground, 1)
    for i in range(wide):
        for name, p in (("upper", (at, t + i)), ("lower", (at, b - 1 - i)), ("left", (l + i, mid)), ("right", (r - 1 - i, mid))): want(f"{name} edge {i}", p, seen, 1)
    want("within the edge", (at, t + wide), fill, 1)
    if args[1] != "none" or frame: want("the corner", (l, t), ground, 3)
elif what == "user":    # the picture is all red: a circle of 32 in line with the pictures of the programs, smooth at its edge
    size, cx, cy = px(32), x + px(8) + px(12) + px(24) // 2, y + h - px(64) // 2
    reds = [(i, j) for i in range(cx - size, cx + size) for j in range(cy - size, cy + size) if im.getpixel((i, j))[0] - im.getpixel((i, j))[1] > 8]
    if not reds: wrong.append("no picture")
    else:
        for name, k, c in (("width", 0, cx), ("height", 1, cy)):
            low, high = min(p[k] for p in reds), max(p[k] for p in reds)
            number(f"picture's {name}", high - low + 1, size, 1); number(f"its middle ({name})", (low + high + 1) // 2, c, 1)
        number("its surface in hundredths", 100 * sum(im.getpixel(p)[1] < 120 for p in reds) // size ** 2, 78, 3)
        want("its middle", (cx, cy), "ff0000"); want("its corner", (cx - size // 2 + 1, cy - size // 2 + 1), FOOT)
        if len({im.getpixel(p) for p in reds}) < 5: wrong.append("its edge is not smooth")
print("; ".join(wrong) or "as designed")
PYEND
shot() { rm -f "${OUT:?}/$dpi-$1.png"; import -window root "$OUT/$dpi-$1.png"; }
rects() { { probe size; probe rects; } >"$OUT/rects.txt"; }
look() { local what=$1; shift; python3 "$OUT/look.py" "$dpi" $w $h "$OUT/rects.txt" "$what" "$@"; }
entry() { python3 "$OUT/look.py" "$dpi" $w $h "$OUT/rects.txt" entry "$OUT/$dpi-$1.png" "$2" "$3" "$4"; }     # PICTURE NAME PLATE FRAME
visible() { probe size | grep '^[-0-9]' >/dev/null; }
rest() { xdotool mousemove $((w - 100)) 100; sleep 0.7; }
at() { local x y; read -r x y <<<"$(probe place "$1")"; xdotool mousemove "$x" "$y"; sleep 0.8; }
opened()
{
    local i; for i in 1 2 3; do visible && return; xdotool mousemove $(px 25) $((h - $(px 20))) click 1; sleep 1.5; rest; done
    echo "FAIL $dpi: the menu does not open"; fails=$((fails + 1))
}
# the width of the right column, by the place of its first entry
right_column() { awk -v m="$(px 8)" 'NR == 1 { end = $1 + $3 } / My Documents$/ { print end - $1 + m }' "$OUT/rects.txt"; }
closed() { local i; for i in 1 2 3 4; do visible || return; xdotool key Escape; sleep 0.7; done; }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg 'HKCU\Software\Wine\Drivers' Graphics REG_SZ $(session_driver)
reg 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
advanced='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes; mkdir -p "$dir/Fluent"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$dir/Fluent/Fluent.msstyles" >"$OUT/build.log" 2>&1 || { echo "FAIL the style does not build"; exit 1; }
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
pictures=$(ls -d "$WINEPREFIX"/drive_c/ProgramData)/Microsoft/User\ Account\ Pictures; mkdir -p "$pictures"
python3 -c 'import sys; from PIL import Image; Image.new("RGB", (96, 96), (255, 0, 0)).save(sys.argv[1])' "$pictures/$(id -un).bmp"
places="NetConn Printers SetProgramAccessAndDefaults RecentDocs MyComputer MyDocs MyMusic MyPics NetPlaces ControlPanel Help Search Run"
shell()     # WIDTH HEIGHT
{
    w=$1 h=$2
    timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w
    reg 'HKCU\Control Panel\Desktop' LogPixels REG_DWORD "$dpi"; timeout 30 ./server/wineserver -w
    session_shell $w $h; sleep 10
    timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\Fluent.theme' >/dev/null 2>&1; sleep 4
}
for dpi in $DPIS; do
    for p in $places; do timeout 30 ./wine reg delete "$advanced" /v "Start_Show$p" /f >/dev/null 2>&1; done
    shell 1600 1100; rest
    beside=$(import -window root -crop 1x1+$(px 6)+500 -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | head -1 | tr -d '#')
    opened; rects; shot rest; cp "$OUT/rects.txt" "$OUT/$dpi-rects.txt"
    n=$(awk 'NR > 1 && $1 > '$(px 300) "$OUT/rects.txt" | grep -v -e ' -$' -e 'Turn Off' -e 'Log Off' | wc -l)
    check "the places of the entries" "$(look places "$n")" "as designed"
    check "the colours at rest" "$(look colours "$OUT/$dpi-rest.png" "$beside")" "as designed"
    check "the user's picture" "$(look user "$OUT/$dpi-rest.png")" "as designed"
    for e in Calculator "My Computer" "All Programs" "Log Off"; do check "$e at rest" "$(entry rest "$e" none 0)" "as designed"; done
    # the mouse: a plate, and no focus with it
    at Calculator; shot mouse; check "a program under the mouse" "$(entry mouse Calculator row 0)" "as designed"
    check "its neighbour" "$(entry mouse Notepad none 0)" "as designed"
    check "the mouse does not take the focus" "$(probe list | grep -c -v '"Start menu"' >/dev/null; probe list | grep ' focus' | grep -v '"Start menu"')" ""
    # the keyboard: its frame on another entry, then on the one with the mouse
    xdotool key Down; sleep 0.8; shot both; check "the keyboard's frame on the first" "$(entry both Internet none 1)" "as designed"
    check "the mouse's plate stays" "$(entry both Calculator row 0)" "as designed"
    probe focus Calculator >/dev/null; sleep 0.8; shot same; check "the frame on the entry under the mouse" "$(entry same Calculator row 1)" "as designed"
    at "My Computer"; shot place; check "a place under the mouse" "$(entry place "My Computer" row 0)" "as designed"
    check "the frame stays where it was" "$(entry place Calculator none 1)" "as designed"
    xdotool mousedown 1; sleep 0.7; shot down; check "held down" "$(entry down "My Computer" row-down 0)" "as designed"
    check "the frame is gone with the click" "$(entry down Calculator none 0)" "as designed"
    rest; shot left; check "still held, outside of the menu" "$(entry left "My Computer" none 0)" "as designed"; xdotool mouseup 1; sleep 0.5
    check "released outside: the menu is still open" "$(visible && echo open)" open
    at "Turn Off Computer"; shot button; check "\"Turn Off Computer\" under the mouse" "$(entry button "Turn Off Computer" button 0)" "as designed"
    xdotool key Up; sleep 0.5; probe focus "Log Off" >/dev/null; sleep 0.7; shot button-frame; check "\"Log Off\" with the frame" "$(entry button-frame "Log Off" none 1)" "as designed"
    closed; opened; shot again; check "opened again: no frame" "$(entry again "Log Off" none 0)" "as designed"
    # "All Programs" and the gap: the mouse goes over it with the submenu open; a click there closes everything
    at "All Programs"; sleep 1.5; shot programs; check "All Programs is open" "$(probe list | grep -c '"All Programs" submenu open')" 1
    check "its plate stays" "$(entry programs "All Programs" row 0)" "as designed"
    xdotool mousemove $(px 100) $((h - $(px 48) - $(px 6))); sleep 1.5; check "the mouse in the gap: still open" "$(probe list | grep -c '"All Programs" submenu open')" 1
    xdotool click 1; sleep 1; visible && xdotool click 1; sleep 1; shot gap; check "a click there closes the menu" "$(visible && echo open)" ""
    # all places, the longest name among them
    for p in $places; do reg "$advanced" Start_Show$p REG_DWORD 1; done; reg "$advanced" Start_ShowNetConn REG_DWORD 2
    opened; rects; shot all; cp "$OUT/rects.txt" "$OUT/$dpi-all.txt"
    check "all thirteen places" "$(look places 13)" "as designed"
    read -r _ _ _ tall <"$OUT/rects.txt"; check "the menu's height with them" "$tall" $((13 * $(px 36) + 2 * $(px 9) + 2 * $(px 8) + $(px 64)))
    closed; column=$(right_column)
    # text of 19 (Windows XP's extra large) and of 26: the rows grow with it. The style comes with its own font, so this is set after it
    metrics='HKCU\Control Panel\Desktop\WindowMetrics'
    font=$(timeout 30 ./wine reg query "$metrics" /v MessageFont 2>/dev/null | tr -d '\r' | awk '/REG_BINARY/ { print $NF }')
    for size in 19 26; do
        reg "$metrics" MessageFont REG_BINARY "$(python3 -c '
import struct, sys
print((struct.pack("<5i8B", -int(sys.argv[1]), 0, 0, 0, 400, *[0] * 8) + "Tahoma".encode("utf-16-le").ljust(64, b"\0")).hex())' "$size")"
        timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w; session_shell $w $h; sleep 12
        opened; rects; shot "text-$size"; cp "$OUT/rects.txt" "$OUT/$dpi-text-$size.txt"
        check "text of $size" "$(look text "$(px $size)" 13 "$OUT/$dpi-text-$size.png")" "as designed"; closed
    done
    [ ${#font} = 184 ]; check "the style's own font is set again" $? 0; reg "$metrics" MessageFont REG_BINARY "$font"
    # a screen without room for both columns: the left one gives way, the longest name stays whole; the columns scroll
    case $dpi in 120) shell 640 480;; 144) shell 800 600;; *) continue;; esac     # no mode is narrow enough at 96
    opened; rects; shot narrow; read -r x y wide tall <"$OUT/rects.txt"
    check "a narrow screen: the menu's width" "$x+$wide" "$(px 12)+$((w - 2 * $(px 12)))"
    check "its height" "$y+$tall" "$(px 50)+$((h - $(px 48) - $(px 12) - $(px 50)))"
    check "its right column is as wide as before" "$(right_column)" "$column"
    check "an entry that is out" "$(probe list | grep -c '"Run..." out')" 1; closed
done
if [ $fails = 0 ]; then echo "PASS x11 fluent-start"; else echo "FAIL x11 fluent-start: $fails (pictures in $OUT)"; exit 1; fi
