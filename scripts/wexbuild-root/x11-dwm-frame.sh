#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-dwm-frame.sh: frames of plain windows with all DWM settings on in the X11 session, without a VM (visual audit of
# 2026-12-22, rows 2, 14, 15, 16, 21, 25, 27, 28 and 31): the sizes of frames are
# those of Windows, also maximized and for a window with a frame of its own; Aero's caption buttons grow with the DPI, a theme without a colour of its own does not keep
# Aero's, the flat frame's border runs above its buttons, and shadows and round
# corners are those measured on Windows. W: the Wine build under test. OUT, WINEPREFIX (made new,
# removed at the end). Pictures: OUT/*.png. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11dwmframe-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11dwmframe-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import convert python3 rsvg-convert x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png "$OUT"/*.txt
x86_64-w64-mingw32-gcc -municode -o "$OUT/dwm-frame-probe.exe" "$SELF_DIR/../dwm-frame-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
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
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
# not into the folder "aero" of Wine's own style: names differ in case only
mkdir -p "$dir/AeroOpen"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 ||
    { echo "FAIL the Aero style does not build"; exit 1; }
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$dir/WexClassic.theme"
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
same() { if [ "$2" = "$3" ]; then ok "$1 ($2)"; else bad "$1: $2, expected $3"; fi; }
get() { sed -n "s/^$1 //p" "$OUT/$tag.txt" | tr -d '\r'; }
pixel() { convert "$OUT/$tag.png" -crop 1x1+$1+$2 -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | head -1; }
session() { (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); sleep 15; }
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 10; }
shot() { tag=$1; (timeout 60 ./wine "$OUT/dwm-frame-probe.exe" 6 >"$OUT/$tag.txt" 2>/dev/null &)
    till 60 'grep -q height "$OUT/$tag.txt"' || bad "$tag: no window"; sleep 1; import -window root "$OUT/$tag.png"; sleep 7; }
session; theme AeroOpen; shot aero-96
same "Aero at 96 dpi" "$(get dpi)" 96
c=$(get close) b=$(get button) h=$(get height)
[ "$c" -ge 16 ] && [ "$b" -ge 16 ] && [ "$h" -ge 12 ] && ok "its buttons ($c, $b, $h high)" || bad "no Aero buttons ($c, $b, $h)"
theme WexClassic; shot flat
# the flat frame's title is F3F3F3 when no colour is chosen
same "a theme without a colour does not keep Aero's: the title" "$(pixel 600 212)" '#F3F3F3'
# without any colour, whatever the check above found: border and title would be the same
./wine reg delete 'HKCU\Software\Microsoft\Windows\DWM' /v ColorizationColor /f >/dev/null 2>&1; shot border
same "without a colour: the title" "$(pixel 600 212)" '#F3F3F3'
border=$(pixel 600 200)
same "its buttons" "$(get close) $(get button)" "46 46"
[ "$border" != '#F3F3F3' ] && ok "the flat frame has a border ($border)" || bad "no border"
# the visible frame is 307 to 893: beside it are the invisible resize bands
for x in 760 800 850 870 880; do same "the border above the buttons, at $x" "$(pixel $x 200)" "$border"; done
for y in 212 220 230; do same "the border beside the buttons, at $y" "$(pixel 892 $y)" "$border"; done
# measured on Windows 11: sizing frame, padding, caption, smallest size, and what a window, a dialog and popups add
timeout 60 ./wine "$OUT/dwm-frame-probe.exe" metrics 2>/dev/null | tr -d '\r' >"$OUT/metrics.txt"
while read -r dpi want; do same "sizes at $dpi" "$(sed -n "s/^$dpi //p" "$OUT/metrics.txt")" "$want"; done <<'END'
96: 4 4 23 136 39 8,31 8,31 3,3 7,7
120: 4 5 29 166 47 9,38 9,38 3,3 8,8
144: 5 6 34 198 56 11,45 11,45 3,3 10,10
192: 5 8 45 258 71 13,58 13,58 3,3 12,12
END
# shadows and corners, over white
two() { tag=$1; (timeout 60 ./wine "$OUT/dwm-frame-probe.exe" 6 $2 $3 >"$OUT/$tag.txt" 2>/dev/null &)
    till 60 'grep -q height "$OUT/$tag.txt"' || bad "$tag: no window"; sleep 1; import -window root "$OUT/$tag.png"; sleep 7; }
two round round; two square square; two small small; two moved round moved; two plain plain; two max max; two own own
tag=plain; same "plain: the bounds of its frame" "$(get bounds)" "307 100 893 343"
same "plain: the bounds of its buttons" "$(get buttons)" "446 1 592 31"
tag=own; same "own: its bounds are the window" "$(get bounds)" "300 100 900 350"
tag=max; same "maximized: the window reaches over the screen by its frame" "$(get window | cut -d' ' -f1-3)" "-8 -8 1288"
same "maximized: the title reaches the top" "$(pixel 600 0)" '#F3F3F3'
same "maximized: the title is 23 high" "$(pixel 600 22) $(pixel 600 23)" '#F3F3F3 #FFFFFF'
python3 - "$OUT" <<'PY' || RC=1
import sys
from PIL import Image
bad = 0
def check(what, ok, value):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what} ({value})"); bad |= not ok
def near(a, b, by=1): return len(a) == len(b) and all(abs(x - y) <= by for x, y in zip(a, b))
def dark(x, y): return 255 - im.getpixel((x, y))[1]
def sides(l, t, r, b, n):   # n pixels outwards from the edges of the visible frame l, t, r, b, in the middle of each side
    x, y = (l + r) // 2, (t + b) // 2
    return ([dark(l - 1 - i, y) for i in range(n)], [dark(x, t - 1 - i) for i in range(n)],
            [dark(r + i, y) for i in range(n)], [dark(x, b + i) for i in range(n)])
ACTIVE, INACTIVE, POPUP, OWN = (307, 100, 893, 343), (107, 450, 593, 643), (1050, 450, 1170, 550), (300, 100, 900, 350)
im = Image.open(sys.argv[1] + "/square.png").convert("RGB")
want = ("42 34 28 23 19 16 15 13 11 9 7 5 4 3 2 1 1 0 0 0 0 0", "39 32 26 20 16 14 13 11 9 7 5 4 3 2 1 1 0 0 0 0 0 0",
        "56 48 42 36 31 28 25 22 20 17 15 13 11 9 7 5 4 3 2 1 1 0", "60 52 46 40 36 32 28 25 22 20 17 15 13 11 9 7 5 4 3 2 1 1")
for name, got, w in zip(("left", "above", "right", "below"), sides(*ACTIVE, 22), want):
    check(f"square, active: the shadow {name} is Windows 10's", near(got, [int(v) for v in w.split()]), got)
check("square, inactive: weaker", near([s[0] for s in sides(*INACTIVE, 1)], [30, 28, 50, 54]), [s[0] for s in sides(*INACTIVE, 1)])
for name, got, w in zip(("left", "above", "right", "below"), sides(*POPUP, 6), ([0] * 6, [0] * 6, [113, 84, 43, 14, 3, 0], [113, 84, 43, 14, 3, 0])):
    check(f"a popup's shadow {name}", near(got, w), got)
for file, name, box, first, reach in ((f, *rest) for f in ("round", "plain", "own") for rest in (("active", OWN if f == "own" else ACTIVE, (42, 28, 42, 78), (33, 25, 33, 71)), ("inactive", INACTIVE, (29, 17, 29, 56), (27, 11, 27, 64)))):
    im = Image.open(f"{sys.argv[1]}/{file}.png").convert("RGB")
    got = sides(*box, 80)
    check(f"{file}, {name}: beside the border", near([s[0] for s in got], first, 5), [s[0] for s in got])
    ends = [next(i for i, v in enumerate(s) if v <= 2) for s in got]
    check(f"{file}, {name}: the reach", all(abs(e - w) <= 5 for e, w in zip(ends, reach)), ends)
def levels(l, t, n): return len({im.getpixel((l + x, t + y))[1] for x in range(n) for y in range(n)})
l, t, r, b = ACTIVE
# not the same along a side: measured on Windows 11 beside a window of 386x233, at the same distance from the corners
im = Image.open(sys.argv[1] + "/plain.png").convert("RGB")
got = [dark(l - 1, t + 13), dark(l + 24, t - 1), dark(r - 25, t - 1), dark(l + 24, b), dark(l - 1, b - 12)]
check("plain: weaker above, stronger below, softer at the corners", near(got, [25, 22, 22, 65, 48], 7), got)
got = [dark(r + i, b + i) for i in range(0, 32, 4)]
check("plain: the diagonal", near(got, [42, 32, 25, 18, 13, 8, 5, 3], 5), got)
title = im.getpixel((600, 110)); check("plain: the title is opaque", title == (243, 243, 243), title)
im = Image.open(sys.argv[1] + "/round.png").convert("RGB")
diagonal = [im.getpixel((l + i, t + i))[1] for i in range(8)]
check("round: the corner is smooth, and no hole is left beside the shadow", diagonal[0] < 253 and levels(l, t, 8) > 12, diagonal)
check("round: the border follows the corner", min(diagonal[1:5]) < 215 and diagonal[6] == 255, diagonal)
moved = Image.open(sys.argv[1] + "/moved.png").convert("RGB")
trail = sum(im.getpixel((x, y)) != moved.getpixel((x, y)) for x in range(1280) for y in range(760))
check("moved and activated: the picture is the same, no trail", trail == 0, f"{trail} other pixels")
im = Image.open(sys.argv[1] + "/small.png").convert("RGB")
got = [s[0] for s in sides(*ACTIVE, 1)]
check("small corners: a weak shadow", near(got, [8, 2, 8, 26]), got)
sys.exit(bad)
PY
for d in 144 192; do
    ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $d /f >/dev/null 2>&1
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    session; theme AeroOpen; shot aero-$d
    same "Aero at $d dpi" "$(get dpi)" $d
    for i in "close $c" "button $b" "height $h"; do set -- $i
        same "$1 of its buttons" "$(get $1)" $((($2 * d + 48) / 96))
    done
done
[ $RC = 0 ] && echo "PASS x11 dwm-frame" || echo "FAIL x11 dwm-frame"
exit $RC
