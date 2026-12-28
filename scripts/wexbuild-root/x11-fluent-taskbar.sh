#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fluent-taskbar.sh: the taskbar with Fluent in the X11 session, without a VM (OS-41, step 2): each state of its parts is brought about,
# and colours and places are compared with what Windows 11 shows (docs/FLUENT_TASKBAR.md, section 1).
# The programs' buttons: normal, under the mouse, held down, active, active under the mouse, wanting attention, in a second row; Start:
# normal, under the mouse with its tool tip, menu open, from the screen's corner; a toolbar's button; an icon and the clock in the notification
# area, the clock held down; "Cancel" in "Turn off computer". "Beta" is a program that does not know the scale. At the end maximized programs,
# one of them busy, while the theme and with it the bar's height changes to Classic and back.
# WAYLAND=1: the same in the Wayland session (COMP, WEXCOMP_SRC: see lib-session.sh).
# W: the Wine build under test. BITS=32: the programs are 32-bit. DPIS (default "96 120 144"), about a minute and a half each. OUT,
# WINEPREFIX (made new, removed at the end). The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11fluentbar-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11fluentbar-pfx}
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
$CC -O2 -municode -o "$OUT/bar.exe" "$SELF_DIR/../fluent-bar-probe.c" -lshell32 -lgdi32 -luser32 || exit 2
$CC -O2 -municode -o "$OUT/names.exe" "$SELF_DIR/../start-menu-probe.c" -loleacc -lole32 -loleaut32 -luuid -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
session_tools
cd "$W" || exit 2
w=1600 h=1000
session_start 1600 1000
finish() { ./server/wineserver -k; session_stop; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $dpi: $1"; else echo "FAIL $dpi: $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
set -o pipefail
bar() { timeout 60 ./wine "$OUT/bar.exe" "$@" 2>/dev/null | tr -d '\r'; }
reg() { lab_step "reg-$2" ./wine reg add "$1" /v "$2" /t "$3" /d "$4" /f; }
px() { echo $((($1 * dpi + 48) / 96)); }        # a measure for 96 DPI at the DPI in use
cat >"$OUT/look.py" <<'PYEND'
# look.py DPI PICTURE WHAT ...: prints "as designed" or what is different
import os
import sys
from PIL import Image
dpi, what, args = int(sys.argv[1]), sys.argv[3], sys.argv[4:]
px = lambda v: (v * dpi + 48) // 96
BAR, LINE = "eeeeee", {96: ["bebebe"], 120: ["bebebe"], 144: ["bebebe", "d6d6d6"]}
PLATES = {  # fill, border, lower border
    "none": (BAR,) * 3, "hot": ("f7f7f7", "e9e9e9", "e0e0e0"), "pressed": ("f3f3f3", "e9e9e9", "e9e9e9"),
    "active": ("f7f7f7", "e7e7e7", "d9d9d9"), "active-hot": ("fafafa", "e9e9e9", "e0e0e0"),
    "attention": ("e9afaa",) * 3, "attention-hot": ("f8e7e5",) * 3}
wrong = []


def pixel(im, x, y):
    return "%02x%02x%02x" % im.getpixel((x, y))[:3]


def near(a, b, off=2):
    return all(abs(int(a[i:i + 2], 16) - int(b[i:i + 2], 16)) <= off for i in (0, 2, 4))


def want(name, got, expected):
    if not near(got, expected):
        wrong.append(f"{name} {got} not {expected}")


def number(name, got, expected, off=0):
    if got is None or abs(got - expected) > off:
        wrong.append(f"{name} {got} not {expected}")


def columns(im, box, test):
    """First and last column, first and last row with such a pixel, counted from the box."""
    hits = [(x, y) for x in range(box[0], box[2]) for y in range(box[1], box[3]) if test(im.getpixel((x, y))[:3])]
    if not hits:
        return None, None, None, None
    xs, ys = [h[0] for h in hits], [h[1] for h in hits]
    return min(xs) - box[0], max(xs) - box[0], min(ys) - box[1], max(ys) - box[1]


def dark(p, limit=0x90):
    return max(p) < limit and max(p) - min(p) < 24


def plate(im, name, l, t, r, b):
    fill, border, lower = PLATES[name]
    l, t, r, b = l + px(2), t + px(4), r - px(2) - 1, b - px(4) - 1
    line = 2 if dpi >= 144 else 1
    x, y = r - px(6), (t + b) // 2      # clear of picture, text and mark
    want("fill", pixel(im, x, t + line), fill)
    want("fill below", pixel(im, x, b - line), fill)
    for n, p in (("upper border", (x, t)), ("left border", (l, y)), ("right border", (r, y))):
        want(n, pixel(im, *p), border)
    want("lower border", pixel(im, x, b), lower)
    for n, p in (("above", (x, t - 1)), ("below", (x, b + 1)), ("beside", (l - 1, y))):
        want(n, pixel(im, *p), BAR)
    if fill != BAR and near(pixel(im, l, t), border, 1):
        wrong.append("the corner is not round")


def numbers(first=0):
    return [int(a) for a in args[first:first + 4]]


if what == "flash":     # X Y PICTURE...: the colours of one place, one after the other
    x, y, seen = int(args[0]), int(args[1]), []
    for path in args[2:]:
        with Image.open(path) as im:
            p = pixel(im.convert("RGB"), x, y)
        seen.append("bar" if near(p, BAR) else "attention" if near(p, "e9afaa") else p)
    turns = sum(a != b for a, b in zip(seen, seen[1:]))
    other = sorted(set(seen) - {"bar", "attention"})
    if other: wrong.append("other colours: " + " ".join(other))
    if not 5 <= turns <= 7: wrong.append(f"{turns} changes")
    if seen[-8:] != ["attention"] * 8: wrong.append("it does not keep the colour: " + " ".join(seen[-8:]))
    print("; ".join(wrong) or "as designed")
    sys.exit()

im = Image.open(sys.argv[2]).convert("RGB")
if what == "bar":       # L T R B
    l, t, r, b = numbers()
    number("height", b - t, px(48)); number("lower edge", b, im.height); number("left", l, 0); number("right", r, im.width)
    x = r * 3 // 5
    for i, c in enumerate(LINE[dpi]): want(f"line {i}", pixel(im, x, t + i), c)
    want("under the line", pixel(im, x, t + len(LINE[dpi])), BAR); want("lowest row", pixel(im, x, b - 1), BAR)
elif what == "plate":   # NAME L T R B
    plate(im, args[0], *numbers(1))
elif what == "program":     # PLATE MARK L T R B: the plate, the mark, the picture and the text
    l, t, r, b = numbers(2)
    plate(im, args[0], l, t, r, b)
    width, colour = {"idle": (6, "848484"), "idle-hot": (6, "898989"), "idle-pressed": (6, "868686"), "active": (16, "0078d4"),
                     "attention": (32, "c42b1c")}[args[1]]
    x, y = l + px(8) + px(24) // 2, t + px(40)
    want("mark", pixel(im, x, y + px(3) // 2), colour)
    fill, n = PLATES[args[0]][0], 0
    if args[1] == "attention" and near(pixel(im, r - px(8), (t + b) // 2), BAR): fill = BAR
    for step in (-1, 1):
        i = 0 if step > 0 else -1
        while not near(pixel(im, x + i, y + px(3) // 2), fill, 12): i += step; n += 1
    number("width of the mark", n, px(width), 1)
    want("above the mark", pixel(im, x, y - 1), fill)
    green = columns(im, (l, t, r, b), lambda p: p == (0, 128, 0))
    # in the Wayland session a program's own icon does not reach the taskbar (BINT-176)
    if os.environ.get("WAYLAND") == "1": green = ()
    for n, got, expected in zip(("left", "right", "top", "bottom"), green, (px(8), px(8) + px(24) - 1, (px(48) - px(24)) // 2, (px(48) - px(24)) // 2 + px(24) - 1)):
        number(f"picture's {n}", got, expected, 1)
    text = columns(im, (l + px(34), t + px(6), r - px(6), t + px(38)), dark)
    number("text from", None if text[0] is None else text[0] + px(34), px(40), px(2))
    low = min(max(im.getpixel((x, y))[:3]) for x in range(l + px(38), r - px(6)) for y in range(t + px(6), t + px(38)))
    number("text's darkest", low, 0x19, 0x18)
elif what == "start":   # NAME L T R B: the place with the 10 pixels before the button
    l, t, r, b = numbers(1)
    number("width", r - l, px(55), 1)
    plate(im, args[0], l + px(10), t, r, b)
    mark = columns(im, (l, t, r, b), lambda p: p[0] > p[1] + 60)
    number("picture's width", None if mark[0] is None else mark[1] - mark[0] + 1, px(24), 2)
    if mark[0] is not None: number("picture's middle", mark[0] + mark[1], 2 * px(10) + (r - l - px(10)) - 1, 3)
elif what == "clock":   # PLATE normal|pressed L T R B
    l, t, r, b = numbers(2)
    plate(im, args[0], l, t, r, b)
    if r - l < px(70): wrong.append(f"width {r - l} less than {px(70)}")
    for name, top, bottom in (("time", t + px(6), (t + b) // 2 - 1), ("date", (t + b) // 2 + 1, b - px(6))):
        box = columns(im, (l + px(3), top, r - px(3), bottom), lambda p: dark(p, 0x90 if args[1] == "normal" else 0xb8))
        number(f"{name}'s right end", None if box[1] is None else box[1] + 1 + px(3), r - l - px(6), 2)
        if box[0] is None or box[0] < 1: wrong.append(f"{name} is cut off")
    low = min(max(im.getpixel((x, y))[:3]) for x in range(l + px(3), r - px(3)) for y in range(t + px(6), b - px(6)))
    number("text's darkest", low, 0x19 if args[1] == "normal" else 0x5c, 0x18)
elif what == "cancel":  # L T R B of the dialog, which has one size for every DPI
    l, t, r, b = numbers()
    x, y = l + 1 + 313 - 69, t + 1 + 198 - 30       # power_mgmt.c
    want("fill", pixel(im, x + 6, y + 10), "fdfdfd"); want("upper border", pixel(im, x + 29, y + 1), "d0d0d0")
print("; ".join(wrong) or "as designed")
PYEND
shot() { rm -f "${OUT:?}/$dpi-$1.png"; import -window root "$OUT/$dpi-$1.png"; }
look() { local p=$1; shift; WAYLAND=$WAYLAND python3 "$OUT/look.py" "$dpi" "$OUT/$dpi-$p.png" "$@"; }     # PICTURE WHAT ...
# the mouse on a part (L T R B), low and left of its middle: a picture of the Wayland session shows the pointer, and it must hide nothing
# that look.py measures
middle() { xdotool mousemove $(($1 + ($3 - $1) / 4)) $(($4 - $(px 5))); sleep 1; }
rest() { xdotool mousemove $((w - 300)) 300; sleep 1; }
closed() { local i; for i in 1 2 3; do xdotool key Escape; sleep 0.4; done; }
place() { awk -v c="$1" -v n="${2:-1}" '$1 == c && ++i == n { print $2, $3, $4, $5 }' "$OUT/places.txt"; }       # CLASS [NUMBER]
button()    # NUMBER from 0: the place of a program's button; $band is known
{
    local l t r b wide each; read -r l t r b <<<"$band"; wide=$(px 180); each=$(((r - l) / wide))
    l=$((l + $1 % each * wide)); t=$((t + $1 / each * $(px 44))); echo $l $t $((l + wide)) $((t + $(px 48)))
}
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg 'HKCU\Software\Wine\Drivers' Graphics REG_SZ $(session_driver)
reg 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
reg 'HKCU\Control Panel\International' sTimeFormat REG_SZ "'12:34 PM'"
reg 'HKCU\Control Panel\International' sShortTime REG_SZ "'12:34 PM'"
reg 'HKCU\Control Panel\International' sShortDate REG_SZ "'12/27/2026'"
explorer='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer'
reg "$explorer\\Taskbar" QuickLaunch REG_DWORD 1
reg "$explorer\\Advanced" TaskbarGlomming REG_DWORD 0
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes; mkdir -p "$dir/Fluent"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$dir/Fluent/Fluent.msstyles" >"$OUT/build.log" 2>&1 || { echo "FAIL the style does not build"; exit 1; }
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
cp "$themes/Classic.theme" "$dir/"
theme() { timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1; }
maximized()     # WHEN: work area and maximized windows end at the bar
{
    local top; top=$(bar places | awk '$1 == "Shell_TrayWnd" { print $3 }')
    check "$1: the work area ends at the bar" "$(bar area)" "$top"
    check "$1: a maximized program ends there" "$(bar bottom Delta)" "$top"
    check "$1: a busy one too" "$(bar bottom Epsilon)" "$top"
}
for dpi in $DPIS; do
    timeout 30 ./server/wineserver -w || ./server/wineserver -k
    reg 'HKCU\Control Panel\Desktop' LogPixels REG_DWORD "$dpi"
    reg 'HKCU\Software\WineExplorer\Taskbar' Rows REG_DWORD 1
    reg "$explorer\\Advanced" TaskbarSizeMove REG_DWORD 0
    timeout 30 ./server/wineserver -w || ./server/wineserver -k
    session_shell $w $h
    bar window Shell_TrayWnd >/dev/null || { echo "FAIL $dpi: no taskbar"; exit 1; }; sleep 5
    theme Fluent; sleep 4
    for p in Alpha Beta icon; do
        kind=program; [ $p = Beta ] && kind=unaware
        (timeout 900 ./wine "$OUT/bar.exe" $kind $p >/dev/null 2>&1 &); sleep 2
    done; rest; sleep 1
    bar places >"$OUT/places.txt"; cp "$OUT/places.txt" "$OUT/$dpi-places.txt"
    tray=$(place Shell_TrayWnd) band=$(place MSTaskListWClass) start=$(place Start) clock=$(place TrayClockWClass) tool=$(place WineTaskbarToolbar)
    icon=$(awk '$1 == "__wine_tray_icon" { print $2, $3, $4, $5 }' "$OUT/places.txt" | sort -n | head -1)
    [ -n "$tray" ] && [ -n "$band" ] && [ -n "$start" ] && [ -n "$clock" ] && [ -n "$tool" ] && [ -n "$icon" ] || { cat "$OUT/places.txt"; echo "FAIL $dpi: a part of the taskbar is missing"; exit 1; }
    shot rest
    check "the bar" "$(look rest bar $tray)" "as designed"
    check "a program" "$(look rest program none idle $(button 0))" "as designed"
    check "the active program" "$(look rest program active active $(button 2))" "as designed"
    check "Start" "$(look rest start none $start)" "as designed"
    check "Start's name" "$(awk '$1 == "Start" { print $6 }' "$OUT/places.txt")" Start
    check "the clock" "$(look rest clock none normal $clock)" "as designed"
    read -r l t r b <<<"$icon"; check "an icon's place" "$((r - l))x$((b - t))" "$(px 32)x$(px 48)"
    middle $(button 0); shot hot; check "a program under the mouse" "$(look hot program hot idle-hot $(button 0))" "as designed"
    xdotool mousedown 1; sleep 0.7; shot down; check "a program held down" "$(look down program pressed idle-pressed $(button 0))" "as designed"
    rest; xdotool mouseup 1
    middle $(button 2); shot active-hot; check "the active program under the mouse" "$(look active-hot program active-hot active $(button 2))" "as designed"
    # without its menu open the button shows a tip above the bar
    middle $start; sleep 1; shot start-hot; check "Start under the mouse" "$(look start-hot start hot $start)" "as designed"
    read -r l t r b <<<"$(bar window tooltips_class32 | cut -d' ' -f2-5)"
    [ -n "$b" ] && [ "$b" -le $((h - $(px 48))) ] && [ "$l" -lt "$(px 55)" ]; check "Start's tool tip is above the bar" $? 0
    # the menu opens before the tip comes: there must be none over it
    middle $clock; xdotool mousemove $(px 30) $((h - $(px 20))) click 1; sleep 2
    check "no tool tip over the open menu" "$(bar window tooltips_class32)" ""
    rest; shot start-open; check "Start while its menu is open" "$(look start-open start active $start)" "as designed"
    closed; xdotool mousemove 0 $((h - 1)) click 1; sleep 2
    entry=$(timeout 60 ./wine "$OUT/names.exe" place "Turn Off Computer" 2>/dev/null | tr -d '\r')
    [ -n "$entry" ]; check "the screen's corner opens the menu" $? 0
    if [ -n "$entry" ]; then
        xdotool mousemove $entry click 1; sleep 3; rest; dialog=$(bar window WineExplorerTurnOff | cut -d' ' -f2-5); shot turn-off
        check "\"Cancel\" in \"Turn off computer\"" "$(look turn-off cancel $dialog)" "as designed"
    fi
    closed; sleep 1
    read -r l t r b <<<"$tool"; l=$((l + $(px 1))) one="$l $t $((l + $(px 44))) $b"       # a locked toolbar has one pixel before its buttons
    middle $one; shot tool-hot; check "a toolbar's button under the mouse" "$(look tool-hot plate hot $one)" "as designed"
    xdotool mousedown 1; sleep 0.7; shot tool-down; check "a toolbar's button held down" "$(look tool-down plate pressed $one)" "as designed"
    rest; xdotool mouseup 1
    middle $icon; shot icon-hot; check "an icon under the mouse" "$(look icon-hot plate hot $icon)" "as designed"
    middle $clock; shot clock-hot; check "the clock under the mouse" "$(look clock-hot clock hot normal $clock)" "as designed"
    xdotool mousedown 1; sleep 0.7; shot clock-down; check "the clock held down" "$(look clock-down clock pressed pressed $clock)" "as designed"
    rest; xdotool mouseup 1; closed
    # attention: a picture every 0.2 s or so for eight seconds
    read -r l t r b <<<"$(button 1)"; rm -f "${OUT:?}"/flash-*.png; bar flash Beta; e=$((SECONDS + 9)) n=100
    while [ $SECONDS -lt $e ]; do import -window root -crop "$((r - l))x$((b - t))+$l+$t" +repage "$OUT/flash-$n.png"; n=$((n + 1)); sleep 0.1; done
    check "attention goes back and forth and stays" "$(python3 "$OUT/look.py" "$dpi" - flash $((r - l - $(px 8))) $(px 10) "$OUT"/flash-*.png)" "as designed"
    shot attention; check "a program that wants attention" "$(look attention program attention attention $(button 1))" "as designed"
    middle $(button 1); shot attention-hot; check "the same under the mouse" "$(look attention-hot program attention-hot attention $(button 1))" "as designed"
    xdotool click 1; sleep 1; rest; shot answered; check "the same after a click" "$(look answered program active active $(button 1))" "as designed"
    # one button for all windows of a program, the only one then: one of them is active and another wants attention
    for p in Delta Epsilon Zeta Eta Theta; do (timeout 900 ./wine "$OUT/bar.exe" program $p >/dev/null 2>&1 &); sleep 1.5; done
    reg "$explorer\\Advanced" TaskbarGlomming REG_DWORD 1; bar settings; sleep 2; rest; shot group
    check "a group with the active program" "$(look group program active active $(button 0))" "as designed"
    bar flash Beta; sleep 9; shot group-attention; check "a group in which another program wants attention" "$(look group-attention program attention attention $(button 0))" "as designed"
    middle $(button 0); shot group-hot; check "the same under the mouse" "$(look group-hot program attention-hot attention $(button 0))" "as designed"
    rest; reg "$explorer\\Advanced" TaskbarGlomming REG_DWORD 0; bar settings; sleep 2
    # a second row: the taskbar unlocked and its upper edge dragged
    reg "$explorer\\Advanced" TaskbarSizeMove REG_DWORD 1; bar settings; sleep 2
    # the programs' left end, dragged to the right and back
    drag()      # FROM TO: prints where the programs begin then
    {
        local i; xdotool mousemove $1 $((h - $(px 24))) mousedown 1; sleep 0.5
        for i in 1 2 3 4; do xdotool mousemove $(($1 + ($2 - $1) * i / 4)) $((h - $(px 24))); sleep 0.2; done; xdotool mouseup 1; sleep 1; rest
        bar places >"$OUT/places.txt"; place MSTaskListWClass | cut -d' ' -f1
    }
    bar places >"$OUT/places.txt"; one=$(place MSTaskListWClass | cut -d' ' -f1); from=$((one - $(px 5)))
    check "the programs' left end dragged by 60" "$(drag $from $((from + $(px 60))))" $((one + $(px 60))); shot dragged
    check "and back" "$(drag $((from + $(px 60))) $from)" "$one"
    y=$((h - $(px 48) + 1)); xdotool mousemove $((w / 2)) $y mousedown 1; sleep 0.5
    for i in 1 2 3 4; do xdotool mousemove $((w / 2)) $((y - i * $(px 11))); sleep 0.3; done; xdotool mouseup 1; sleep 1
    rest; sleep 1
    bar places >"$OUT/places.txt"; cp "$OUT/places.txt" "$OUT/$dpi-places2.txt"; band=$(place MSTaskListWClass); shot rows
    read -r l t r b <<<"$(place Shell_TrayWnd)"; check "height of two rows" $((b - t)) $(($(px 48) + $(px 44)))
    [ "$(button 7 | cut -d' ' -f2)" -gt "$t" ]; check "the last button is in the second row" $? 0
    check "the active program in the second row" "$(look rows program active active $(button 7))" "as designed"
    bar maximize Delta; bar maximize Epsilon; sleep 2; before=$(bar area); maximized "two rows"
    for t in Classic Fluent; do bar busy Epsilon; theme $t; sleep 7; shot "maximized-$t"; maximized "after the change to $t"; done
    check "the work area is as before" "$(bar area)" "$before"
    # a bar that hides itself: away from the mouse two pixels are left of it, and it takes nothing from the work area
    rest; reg "$explorer\\Taskbar" AutoHide REG_DWORD 1; bar settings; sleep 3; bar places >"$OUT/places.txt"; shot hidden
    check "hidden: its place" "$(place Shell_TrayWnd | cut -d' ' -f2)" $((h - 2))
    check "hidden: the work area" "$(bar area)" $h
    xdotool mousemove $((w * 3 / 5)) $((h - 1)); sleep 2; bar places >"$OUT/places.txt"; shot shown
    check "shown again: its place" "$(place Shell_TrayWnd | cut -d' ' -f2)" $((h - $(px 48) - $(px 44)))
    check "shown again: the last button" "$(look shown program active active $(button 7))" "as designed"
    xdotool mousemove $(px 20) $((h - $(px 48) - $(px 20))) click 1; sleep 2; rest; sleep 1; bar places >"$OUT/places.txt"
    check "it stays while the Start menu is open" "$(place Shell_TrayWnd | cut -d' ' -f2)" $((h - $(px 48) - $(px 44)))
    closed; sleep 2; bar places >"$OUT/places.txt"; check "and hides after it" "$(place Shell_TrayWnd | cut -d' ' -f2)" $((h - 2))
    reg "$explorer\\Taskbar" AutoHide REG_DWORD 0
    timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w
done
if [ $fails = 0 ]; then echo "PASS x11 fluent-taskbar"; else echo "FAIL x11 fluent-taskbar: $fails (pictures in $OUT)"; exit 1; fi
