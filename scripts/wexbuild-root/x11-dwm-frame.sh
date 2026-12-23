#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-dwm-frame.sh: frames of plain windows with all DWM settings on in the X11 session, without a VM (visual audit of
# 2026-12-22, rows 21, 25 and 27): Aero's caption buttons grow with the DPI, a theme without a colour of its own does not keep
# Aero's, and the flat frame's border runs above its buttons. W: the Wine build under test. OUT, WINEPREFIX (made new,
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
x86_64-w64-mingw32-gcc -municode -o "$OUT/dwm-frame-probe.exe" "$SELF_DIR/../dwm-frame-probe.c" -lgdi32 -luser32 || exit 2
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
[ "$border" != '#F3F3F3' ] && ok "the flat frame has a border ($border)" || bad "no border"
for x in 850 870 890 898; do same "the border above the buttons, at $x" "$(pixel $x 200)" "$border"; done
for y in 205 215 225; do same "the border beside the buttons, at $y" "$(pixel 899 $y)" "$border"; done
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
