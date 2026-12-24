#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-dwm-frame.sh: frames of plain windows with all DWM settings on in the X11 session, without a VM (visual audit of
# 2026-12-22, rows 2, 14, 15, 16, 21, 25, 27, 28 and 31): the sizes of frames are those of Windows, also maximized and
# for a window with a frame of its own; Aero's caption buttons grow with the DPI; a theme without a colour of its own does
# not keep Aero's; border, shadows and round corners are those measured on Windows, light and dark; a theme that does not
# ask for the modern frame keeps its own; and a window made again for another visual keeps the keyboard.
# W: the Wine build under test. PROBE_CC: i686-w64-mingw32-gcc for the 32-bit program. OUT, WINEPREFIX (made new,
# removed at the end). Pictures: OUT/*.png. The last line is PASS or FAIL. About nine minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11dwmframe-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11dwmframe-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools Xvfb import convert python3 rsvg-convert "$PROBE_CC"
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png "$OUT"/*.txt
# frames depend on the subsystem version: also as a program for a Windows before Vista
for v in "6 0 dwm-frame-probe" "5 2 dwm-frame-old"; do set -- $v
    "$PROBE_CC" -municode -Wl,--major-subsystem-version=$1,--minor-subsystem-version=$2 -o "$OUT/$3.exe" \
        "$SELF_DIR/../dwm-frame-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
done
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
# as scripts/build_iconpack.py makes Fluent's
(cat "$themes/Classic.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/WexModern.theme"
(cat "$themes/Classic.theme"; printf '\n[WineExplorer]\nFrameStyle=flat8\n') >"$dir/WexFlat.theme"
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
theme WexModern; shot flat
# the flat frame's title is F3F3F3 when no colour is chosen
same "a theme without a colour does not keep Aero's: the title" "$(pixel 600 212)" '#F3F3F3'
# without any colour, whatever the check above found: border and title would be the same
./wine reg delete 'HKCU\Software\Microsoft\Windows\DWM' /v ColorizationColor /f >/dev/null 2>&1; shot border
same "without a colour: the title" "$(pixel 600 212)" '#F3F3F3'
same "its buttons" "$(get close) $(get button)" "46 46"
# measured on Windows 11: sizing frame, padding, caption, smallest size, and what a window, a dialog and popups add
timeout 60 ./wine "$OUT/dwm-frame-probe.exe" metrics 2>/dev/null | tr -d '\r' >"$OUT/metrics.txt"
while read -r dpi want; do same "sizes at $dpi" "$(sed -n "s/^$dpi //p" "$OUT/metrics.txt")" "$want"; done <<'END'
96: 4 4 23 136 39 8,31 8,31 3,3 7,7
120: 4 5 29 166 47 9,38 9,38 3,3 8,8
144: 5 6 34 198 56 11,45 11,45 3,3 10,10
192: 5 8 45 258 71 13,58 13,58 3,3 12,12
END
same "what a program sees itself" "$(sed -n 's/^own: //p' "$OUT/metrics.txt")" "4 4 1 4 8,31"
same "what a program before Vista sees itself" "$(timeout 60 ./wine "$OUT/dwm-frame-old.exe" metrics 2>/dev/null | tr -d '\r' | sed -n 's/^own: //p')" "8 0 5 0 3,26"
# shadows and corners, over white
two() { tag=$1; (timeout 60 ./wine "$OUT/${PROBE:-dwm-frame-probe}.exe" 6 $2 $3 >"$OUT/$tag.txt" 2>/dev/null &)
    till 60 'grep -q height "$OUT/$tag.txt"' || bad "$tag: no window"; sleep 1; import -window root "$OUT/$tag.png"; sleep 7; }
two round round; two square square; two small small; two moved round moved; two plain plain; two large large; two dark dark; two max max; two own own; two fixed fixed; PROBE=dwm-frame-old; two fixed-old fixed; PROBE=
two plain-red plain 2020C0; two own-red own 2020C0; two plain-none plain FFFFFFFE; two own-none own FFFFFFFE
tag=plain; same "plain: the bounds of its frame" "$(get bounds)" "307 100 893 343"
same "plain: the bounds of its buttons" "$(get buttons)" "447 0 593 30"
tag=fixed; same "fixed: the bounds of its frame" "$(get bounds)" "307 100 893 343"
same "fixed: the bounds of its buttons" "$(get buttons)" "544 0 593 30"
tag=fixed-old; same "fixed, a program before Vista: the bounds of its frame" "$(get bounds)" "302 100 898 348"
same "fixed, a program before Vista: the bounds of its buttons" "$(get buttons)" "549 0 598 25"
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
# the border, measured: #757575 at 40 % over the shadow; also above and beside the buttons, which are at 747 to 885
im = Image.open(sys.argv[1] + "/own.png").convert("RGB")
got = [im.getpixel(p)[1] for p in ((600, 100), (300, 225), (899, 225), (600, 349))]
check("own: the border", near(got, [0xb7, 0xae, 0xae, 0x99], 5), got)
im = Image.open(sys.argv[1] + "/plain.png").convert("RGB")
got = [im.getpixel(p)[1] for p in ((600, 100), (307, 220), (892, 220), (600, 342))]
check("plain, active: the border", near(got, [0xb7, 0xae, 0xae, 0x99], 5), got)
got = [im.getpixel(p)[1] for p in ((350, 450), (107, 546), (592, 546), (350, 642))]
check("plain, inactive: the border", near(got, [0xbd, 0xb5, 0xb5, 0xa5], 5), got)
got = [im.getpixel((x, 100))[1] for x in (760, 800, 850, 870, 880)] + [im.getpixel((892, y))[1] for y in (112, 120, 130)]
check("plain: the border runs above and beside the buttons", all(0xae <= v <= 0xc8 for v in got), got)
# without a sizing frame: the same border and shadow, for a program before Vista around another rectangle
for name, box in (("fixed", ACTIVE), ("fixed-old", (302, 100, 898, 348))):
    im = Image.open(f"{sys.argv[1]}/{name}.png").convert("RGB"); got = [s[0] for s in sides(*box, 1)]
    check(f"{name}: the shadow", near(got, [42, 28, 42, 78], 5), got)
    got = [im.getpixel(p)[1] for p in ((600, 100), (box[0], 220), (box[2] - 1, 220), (600, box[3] - 1))]
    check(f"{name}: the border", near(got, [0xb7, 0xae, 0xae, 0x99], 5), got)
# a chosen colour is opaque; without a border only the shadow is there, and a caption reaches the top
for name, x, y in (("plain", 307, 100), ("own", 300, 100)):
    at = ((600, y), (x, 220), (1199 - x, 220), (600, 342 if x == 307 else 349))
    im = Image.open(f"{sys.argv[1]}/{name}-red.png").convert("RGB"); got = [im.getpixel(p) for p in at]
    check(f"{name}: a border of a chosen colour", got == [(0xc0, 0x20, 0x20)] * 4, got)
    im = Image.open(f"{sys.argv[1]}/{name}-none.png").convert("RGB"); got = [255 - im.getpixel(p)[1] for p in at]
    check(f"{name}: no border, only the shadow", near(got[1:], [44, 44, 78], 5) and (x == 300 or got[0] == 12), got)
# stretched along a side: beside a window of 1000x700, the first pixel at these distances from the frame's corner
im = Image.open(sys.argv[1] + "/large.png").convert("RGB")
ll, lt = 107, 30
# (on the right, where the other window's shadow does not reach, and not behind the popup)
got = [dark(ll + 1000, lt + y) for y in (0, 13, 65, 117, 169, 221, 350, 635, 686)]
check("large: along the right side", near(got, [14, 24, 27, 30, 33, 36, 42, 48, 48], 6), got)
got = [dark(ll + x, lt + 700) for x in (0, 24, 96, 192, 288, 360, 500, 640, 808, 904, 976, 998)]
check("large: along the bottom", near(got, [45, 63, 67, 72, 74, 76, 78, 76, 71, 66, 63, 47], 6), got)
# not the same along a side: measured on Windows 11 beside a window of 386x233, at the same distance from the corners
im = Image.open(sys.argv[1] + "/plain.png").convert("RGB")
got = [dark(l - 1, t + 13), dark(l + 24, t - 1), dark(r - 25, t - 1), dark(l + 24, b), dark(l - 1, b - 12)]
check("plain: weaker above, stronger below, softer at the corners", near(got, [25, 22, 22, 65, 48], 7), got)
got = [dark(r + i, b + i) for i in range(0, 32, 4)]
im2 = [dark(l - 46, y) for y in range(t, b + 40, 20)] + [dark(x, t - 36) for x in range(l, r, 40)]
check("plain: nothing beyond the shadow's reach", max(im2) <= 1, max(im2))
check("plain: the diagonal", near(got, [42, 32, 25, 18, 13, 8, 5, 3], 5), got)
title = im.getpixel((600, 110)); check("plain: the title is opaque", title == (243, 243, 243), title)
im = Image.open(sys.argv[1] + "/round.png").convert("RGB")
diagonal = [im.getpixel((l + i, t + i))[1] for i in range(8)]
check("round: the corner is smooth, and no hole is left beside the shadow", diagonal[0] < 253 and levels(l, t, 8) > 12, diagonal)
check("round: the border follows the corner", min(diagonal[1:5]) < 215 and diagonal[6] == 255, diagonal)
moved = Image.open(sys.argv[1] + "/moved.png").convert("RGB")
# the sides, measured on Windows 11 with a light and with a dark title
im = Image.open(sys.argv[1] + "/plain.png").convert("RGB"); got = sides(*ACTIVE, 24)
want = "42 40 38 37 34 32 30 28 26 25 23 21 20 18 17 15 15 13 12 11 10 9 8 8"
check("plain, active: left", near(got[0], [int(v) for v in want.split()], 4), got[0])
want = "28 25 24 22 20 18 17 16 14 12 11 10 9 9 8 6 5 5 4 4 3 3 2 2"
check("plain, active: top", near(got[1], [int(v) for v in want.split()], 4), got[1])
want = "78 76 75 74 73 70 70 68 66 65 63 62 60 59 57 55 54 52 51 50 48 47 45 44"
check("plain, active: below", near(got[3], [int(v) for v in want.split()], 4), got[3])
im = Image.open(sys.argv[1] + "/plain.png").convert("RGB"); got = sides(*INACTIVE, 24)
want = "29 26 24 22 20 19 16 15 13 12 10 9 9 7 7 6 5 5 5 4 4 4 4 3"
check("plain, inactive: left", near(got[0], [int(v) for v in want.split()], 4), got[0])
want = "17 14 12 11 9 7 6 5 4 3 3 2 2 0 0 0 0 0 0 0 0 0 0 0"
check("plain, inactive: top", near(got[1], [int(v) for v in want.split()], 4), got[1])
want = "56 54 52 51 48 46 45 44 42 40 39 37 37 36 35 34 33 32 31 30 30 29 28 28"
check("plain, inactive: below", near(got[3], [int(v) for v in want.split()], 4), got[3])
im = Image.open(sys.argv[1] + "/dark.png").convert("RGB"); got = sides(*ACTIVE, 24)
want = "92 88 83 79 75 71 66 63 58 54 50 47 43 39 37 34 30 28 26 24 22 20 17 16"
check("dark, active: left", near(got[0], [int(v) for v in want.split()], 4), got[0])
want = "64 60 56 52 48 44 41 38 35 30 28 25 23 20 18 15 14 12 10 9 8 7 6 5"
check("dark, active: top", near(got[1], [int(v) for v in want.split()], 4), got[1])
want = "151 149 147 144 141 139 136 134 131 128 125 122 119 117 114 110 108 105 102 99 96 94 90 87"
check("dark, active: below", near(got[3], [int(v) for v in want.split()], 4), got[3])
for name, (dl, dt, dr, db) in (("active", ACTIVE), ("inactive", INACTIVE)):
    pixels = [im.getpixel((x, y)) for y in range(dt + 6, dt + 26) for x in range(dl + 30, dl + 130)]
    title = max(set(pixels), key=pixels.count); text = max(min(p) for p in pixels)
    check("dark, %s: the title" % name, near(title, (32, 32, 32), 1), title)
    check("dark, %s: its text is light" % name, text > (200 if name == "active" else 100), text)
im = Image.open(sys.argv[1] + "/dark.png").convert("RGB"); got = sides(*INACTIVE, 24)
want = "64 59 53 48 43 38 34 30 26 23 20 19 17 14 13 12 11 10 9 8 8 7 7 6"
check("dark, inactive: left", near(got[0], [int(v) for v in want.split()], 4), got[0])
want = "39 34 29 25 20 17 14 11 8 7 5 3 3 2 2 1 0 0 0 0 0 0 0 0"
check("dark, inactive: top", near(got[1], [int(v) for v in want.split()], 4), got[1])
want = "111 108 104 99 96 92 88 85 81 78 76 74 70 69 68 66 64 62 61 59 58 57 55 54"
check("dark, inactive: below", near(got[3], [int(v) for v in want.split()], 4), got[3])
im = Image.open(sys.argv[1] + "/round.png").convert("RGB")
trail = sum(im.getpixel((x, y)) != moved.getpixel((x, y)) for x in range(1280) for y in range(760))
check("moved and activated: the picture is the same, no trail", trail == 0, f"{trail} other pixels")
im = Image.open(sys.argv[1] + "/small.png").convert("RGB")
got = [s[0] for s in sides(*ACTIVE, 1)]
check("small corners: a weak shadow", near(got, [8, 2, 8, 26]), got)
sys.exit(bad)
PY
# the program's part in a new colour: no messages of a move, no paint of its client area, its frame once; nothing for the same
timeout 60 ./wine "$OUT/dwm-frame-probe.exe" colors 2>/dev/null | tr -d '\r' >"$OUT/colors.txt"
for a in "20 dark mode" "34 border colour" "35 caption colour" "36 text colour"; do set -- $a; n=$1; shift
    same "a new $*: messages of a move, paints, frame paints" "$(sed -n "s/^$n new: //p" "$OUT/colors.txt")" "0 0 1"
    same "the same $* again" "$(sed -n "s/^$n again: //p" "$OUT/colors.txt")" "0 0 0"
done
same "a program that sets its colour while its frame is painted comes to rest" "$(sed -n 's/^at rest: //p' "$OUT/colors.txt")" 0
# windows that live while the themes change: modern, own frames, modern; and own frames, modern. The first with glass keeps it
watch() { # NAME MODE SECONDS
    (timeout 120 ./wine "$OUT/dwm-frame-probe.exe" watch $3 $2 "Z:$OUT/watch-$1.txt" >/dev/null 2>&1 &); }
now() { tail -1 "$OUT/watch-$1.txt" | tr -d '\r'; }
modern=(glass "frame 1 asked 0 alpha 1 top 40 deep no" zero "frame 1 asked 0 alpha 1 top 0 deep no"
    plain "frame 1 asked 1 alpha 1 top 0 deep no" deaf "frame 1 asked 1 alpha 1 top 0 deep no")
own=(glass "frame 0 asked 0 alpha 1 top 40 deep no" zero "frame 0 asked 0 alpha 0 top -1 deep no"
    plain "frame 0 asked 0 alpha 0 top -1 deep no" deaf "frame 0 asked 0 alpha 0 top -1 deep no")
# after its margins of 0 are gone, uxtheme asks for the frame of "zero" as for any
back=("${modern[@]}"); back[3]=${modern[5]}
# the Windows 8 frame is opaque: no glass, but the program's margins come back after it
flat=(glass "frame 3 asked 0 alpha 0 top -1 deep no" zero "frame 3 asked 1 alpha 0 top -1 deep no"
    plain "frame 3 asked 1 alpha 0 top -1 deep no" deaf "frame 3 asked 1 alpha 0 top -1 deep no")
states() { # WHEN SUFFIX KIND
    local i; local -n want=$3
    for i in 0 2 4 6; do same "$1, ${want[i]}" "$(now ${want[i]}$2)" "${want[i+1]}"; done
}
theme WexModern; for m in glass zero plain deaf; do watch $m $m 100; done; sleep 8; states "a modern theme" "" modern
theme WexClassic; states "then one with its own frames" "" own
for m in glass zero plain deaf; do watch $m-own $m 80; done; sleep 8; states "started under that" -own own
theme WexModern; states "the modern theme again" "" back; states "and for those started before it" -own back
theme WexFlat; states "the Windows 8 frame" "" flat; states "and for those started under own frames" -own flat
theme WexModern; states "modern after Windows 8" "" back; states "and for those started under own frames, after Windows 8" -own back
theme WexFlat; theme WexClassic; states "own frames after Windows 8" "" own
for m in glass zero plain deaf; do for s in "" -own; do
    grep -q "deep yes" "$OUT/watch-$m$s.txt" && bad "$m$s: paints without an end" || ok "$m$s: no paint without an end"
done; done
till 80 '! pgrep -f "dwm-frame-probe.exe watch" >/dev/null'
for d in 144 192; do
    ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $d /f >/dev/null 2>&1
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    session; theme AeroOpen; shot aero-$d
    same "Aero at $d dpi" "$(get dpi)" $d
    for i in "close $c" "button $b" "height $h"; do set -- $i
        same "$1 of its buttons" "$(get $1)" $((($2 * d + 48) / 96))
    done
done
# buttons higher than 63 pixels are buttons down to their last row (20 HTCLOSE)
./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
session; theme WexModern; shot modern-288
same "a modern frame at 300 %: dpi, the close button's lowest and highest row" "$(get dpi) $(get hits)" "288 20 20"
# the name of the X window with the keyboard
focus() { python3 - <<'PY'
import ctypes
x = ctypes.CDLL("libX11.so.6"); x.XOpenDisplay.restype = ctypes.c_void_p
d, w, n = ctypes.c_void_p(x.XOpenDisplay(None)), ctypes.c_ulong(), ctypes.c_char_p()
x.XGetInputFocus(d, ctypes.byref(w), ctypes.byref(ctypes.c_int()))
if w.value > 1: x.XFetchName(d, w, ctypes.byref(n))
print((n.value or b"none").decode())
PY
}
# a theme without FrameStyle keeps its own frames, also those of a window that lived with others
./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
session; theme WexModern
(timeout 90 ./wine "$OUT/dwm-frame-probe.exe" 45 >/dev/null 2>&1 &); sleep 6; tag=before; import -window root "$OUT/$tag.png"
[ "$(pixel 600 212)" = '#F3F3F3' ] && ok "a modern theme: the modern frame" || bad "no modern frame ($(pixel 600 212))"
theme WexClassic; sleep 3; tag=classic; import -window root "$OUT/$tag.png"
case $(pixel 500 212) in '#F3F3F3'|'#FFFFFF') bad "Classic: not its own frame ($(pixel 500 212))" ;; *) ok "Classic: its own frame ($(pixel 500 212))" ;; esac
same "Classic: a sizing frame of 4 pixels" "$(pixel 304 300) $(pixel 303 300)" '#FFFFFF #D4D0C8'
same "Classic: the window has a new X window, and that has the keyboard" "$(focus)" Frame
theme WexModern; sleep 3; tag=after; import -window root "$OUT/$tag.png"
same "and back: the same picture" "$(compare -metric AE -extract 700x400+250+150 "$OUT/before.png" "$OUT/after.png" null: 2>&1 | cut -d' ' -f1)" 0
same "and the keyboard" "$(focus)" Frame
[ $RC = 0 ] && echo "PASS x11 dwm-frame" || echo "FAIL x11 dwm-frame"
exit $RC
