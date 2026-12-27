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
python3 "$SELF_DIR/dwm-frame-check.py" "$OUT" || RC=1
# the program's part in a new colour: no messages of a move, no paint of its client area, its frame once; nothing for the same
timeout 60 ./wine "$OUT/dwm-frame-probe.exe" colors 2>/dev/null | tr -d '\r' >"$OUT/colors.txt"
for a in "20 dark mode" "34 border colour" "35 caption colour" "36 text colour"; do set -- $a; n=$1; shift
    same "a new $*: messages of a move, paints, frame paints" "$(sed -n "s/^$n new: //p" "$OUT/colors.txt")" "0 0 1"
    same "the same $* again" "$(sed -n "s/^$n again: //p" "$OUT/colors.txt")" "0 0 0"
done
same "a program that sets its colour while its frame is painted comes to rest" "$(sed -n 's/^at rest: //p' "$OUT/colors.txt")" 0
# windows that live while the themes change: modern, own frames, modern; and own frames, modern. A theme with
# its own frames turns the effects off (OS-40), glass too; the program's margins come back with the next theme that has them
watch() { # NAME MODE SECONDS
    (timeout 120 ./wine "$OUT/dwm-frame-probe.exe" watch $3 $2 "Z:$OUT/watch-$1.txt" >/dev/null 2>&1 &); }
now() { tail -1 "$OUT/watch-$1.txt" | tr -d '\r'; }
modern=(glass "frame 1 asked 0 alpha 1 top 40 deep no" zero "frame 1 asked 0 alpha 1 top 0 deep no"
    plain "frame 1 asked 1 alpha 1 top 0 deep no" deaf "frame 1 asked 1 alpha 1 top 0 deep no")
own=(glass "frame 0 asked 0 alpha 0 top -1 deep no" zero "frame 0 asked 0 alpha 0 top -1 deep no"
    plain "frame 0 asked 0 alpha 0 top -1 deep no" deaf "frame 0 asked 0 alpha 0 top -1 deep no")
# then uxtheme asks for the frames of "glass" and "zero" as for any
back=("${modern[@]}"); back[1]="frame 1 asked 1 alpha 1 top 40 deep no"; back[3]=${modern[5]}
# the Windows 8 frame is opaque: no glass, but the program's margins come back after it
flat=(glass "frame 3 asked 1 alpha 0 top -1 deep no" zero "frame 3 asked 1 alpha 0 top -1 deep no"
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
# the client area stays where it was and the border around it gets narrower, as on Windows (BINT-96)
same "Classic: a sizing frame of 4 pixels around the same client area" "$(pixel 308 300) $(pixel 307 300) $(pixel 304 300) $(pixel 303 300)" '#FFFFFF #D4D0C8 #D4D0C8 #3A6EA5'
same "Classic: the window has a new X window, and that has the keyboard" "$(focus)" Frame
theme WexModern; sleep 3; tag=after; import -window root "$OUT/$tag.png"
same "and back: the same picture" "$(compare -metric AE -extract 700x400+250+150 "$OUT/before.png" "$OUT/after.png" null: 2>&1 | cut -d' ' -f1)" 0
same "and the keyboard" "$(focus)" Frame
[ $RC = 0 ] && echo "PASS x11 dwm-frame" || echo "FAIL x11 dwm-frame"
exit $RC
