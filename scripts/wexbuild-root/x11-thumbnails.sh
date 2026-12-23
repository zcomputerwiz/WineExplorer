#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-thumbnails.sh: live thumbnails in the X11 session (rows 5 and 13b of the visual audit of 2026-12-22), without a VM: the
# client of the source is there, at full and at half opacity and with the source minimized, in a window with a frame, and
# rcDestination counts from the client. And the first Alt+Tab of the session shows its preview at once (BINT-69). W: the Wine build under test. THEMES ("default Aero"), OUT, WINEPREFIX (made new,
# removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11thumbs-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11thumbs-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import convert python3 rsvg-convert x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png "$OUT"/*.txt
x86_64-w64-mingw32-gcc -municode -o "$OUT/thumb-frame.exe" "$SELF_DIR/../thumb-frame.c" -lgdi32 -luser32 -ldwmapi || exit 2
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
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects AltTabThumbnails; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
timeout 30 ./server/wineserver -w
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
bad=0
# near WHAT X Y R G B: the pixel X,Y of the teal client, within 12 of the colour; "not" first: further away
near() {
    local want=1 what=$1 x=$(($2 + CX)) y=$(($3 + CY)) r g b d
    [ "$7" = not ] && want=0
    read r g b <<<"$(convert "$pic" -depth 8 -format "%[fx:int(255*p{$x,$y}.r+.5)] %[fx:int(255*p{$x,$y}.g+.5)] %[fx:int(255*p{$x,$y}.b+.5)]" info:)"
    d=$(( (r - $4) ** 2 <= 144 && (g - $5) ** 2 <= 144 && (b - $6) ** 2 <= 144 ))
    if [ $d = $want ]; then echo "PASS $label: $what"; else echo "FAIL $label: $what ($r $g $b)"; bad=1; fi
}
# the first question about a window that the broker gets comes from the shell's own thread here
for p in notepad regedit; do (timeout 600 ./wine $p >/dev/null 2>&1 &); sleep 5; done
xdotool mousemove 500 350 click 1; sleep 1; xdotool keydown alt; sleep 0.3; xdotool key Tab; sleep 1.5
import -window root "$OUT/alttab.png"; sleep 4
# the switcher is wider than an icon and higher than the taskbar; it has no name and no other window of the shell is like it
box=$(xwininfo -root -tree | sed -n 's/.*(has no name): ("explorer.exe".*  \([0-9]*\)x\([0-9]*\)+\([0-9]*\)+\([0-9]*\)  +.*/\1 \2 \3 \4/p' | awk '$1 > 200 && $1 < 1000 && $2 > 150 && $2 < 500 { print $1 - 40 "x100+" $3 + 20 "+" $4 + 12; exit }')
xdotool keyup alt
colours=$(convert "$OUT/alttab.png" -crop "${box:-1x1+0+0}" +repage -unique-colors -format '%w' info:)
if [ -n "$box" ] && [ "$colours" -gt 8 ]; then echo "PASS the first Alt+Tab shows a preview ($colours colours)"
else echo "FAIL the first Alt+Tab shows no preview after 1.5 s (${box:-no switcher}, $colours colours)"; bad=1; fi
for p in notepad.exe regedit.exe; do timeout 20 ./wine taskkill /f /im $p >/dev/null 2>&1; done; sleep 2
for theme in ${THEMES:-default Aero}; do
    if [ $theme = Aero ]; then
        dir=$WINEPREFIX/drive_c/windows/Resources/Themes
        [ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
        themes=$SELF_DIR/../../src/resources/themes
        # not into the folder "aero" of Wine's own style: names differ in case only
        mkdir -p "$dir/AeroOpen"
        python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 ||
            { echo "FAIL the Aero style does not build"; bad=1; continue; }
        sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
        (timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\AeroOpen.theme' >/dev/null 2>&1 &); sleep 10
    fi
    for mode in live half minimized; do
        label="$theme $mode"; pic=$OUT/$theme-$mode.png; log=$OUT/$theme-$mode.txt
        timeout 60 ./wine "$OUT/thumb-frame.exe" "Z:${log//\//\\}" $mode 4 >/dev/null 2>&1 &
        P=$!
        till 40 'grep -q "^client\|^failed" "$log" 2>/dev/null'; import -window root "$pic"
        read word CX CY <<<"$(tr -d "\r" < "$log")"
        if [ "$word" != client ]; then echo "FAIL $label: no thumbnail ($word $CX)"; bad=1; wait $P; continue; fi
        if [ $mode = half ]; then near "the source's client, half" 120 100 128 80 208; else near "the source's client" 120 100 255 0 255; fi
        near "its caption" 120 24 0 160 160 not
        near "nothing above it" 120 16 0 160 160
        near "nothing left of it" 16 100 0 160 160
        near "nothing right of it" 224 100 0 160 160
        near "nothing below it" 120 144 0 160 160
        wait $P
    done
done
[ $bad = 0 ] && { echo "PASS x11 thumbnails"; exit 0; }
echo "FAIL x11 thumbnails"; exit 1
