#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-shell-dpi.sh: the shell at 96, 120, 144 and 192 DPI in the X11 session, without a VM (BINT-143): the taskbar, the Start button, the clock,
# the Start menu and the desktop's icons have the size that belongs to the DPI, and what the user has placed is in the same cell after a
# logon with another DPI, and back. The DPI is chosen in Display Properties > Settings > Advanced > General; until the next logon
# everything keeps the old one.
# W: the Wine build under test. BITS=32: the probe is a 32-bit program. OUT, WINEPREFIX (made new, removed at the end).
# LUNA: the folder "Luna" with the built Luna.msstyles (scripts/build_msstyles.py), for the green button; without it that part is skipped.
# The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11dpi-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11dpi-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import convert xdotool $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$CC -O2 -municode -o "$OUT/dpi.exe" "$SELF_DIR/../shell-dpi-probe.c" -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
w=1920 h=1200
Xvfb -noreset -displayfd 3 -screen 0 ${w}x${h}x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
set -o pipefail
probe() { timeout 60 ./wine "$OUT/dpi.exe" "$@" 2>/dev/null | tr -d '\r'; }
value() { timeout 60 ./wine reg query "$1" /v "$2" 2>/dev/null | tr -d '\r' | awk '$2 == "REG_SZ" || $3 == "REG_SZ" { print $NF }'; }
px() { echo $((($1 * dpi * 2 + 96) / 192)); }      # a measure for 96 DPI at the DPI in use, rounded as MulDiv does
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
cp "$SELF_DIR/../../src/resources/themes/Classic.theme" "$dir/"
themes=Classic; [ -z "$LUNA" ] || { cp -r "$LUNA" "$SELF_DIR/../../src/resources/themes/Luna.theme" "$dir/" && themes="Classic Luna"; }
places='HKCU\Software\WineExplorer\Desktop\ItemPositions'
computer='{20d04fe0-3aea-1069-a2d8-08002b30309d}'
waits() { timeout 60 ./wine reg query 'HKCU\Software\WineExplorer\Shell' /v NewLogPixels 2>/dev/null | tr -d '\r' | awk '$1 == "NewLogPixels" { print $3 }'; }
general()   # opens Settings > Advanced
{
    (timeout 300 ./wine rundll32 shell32.dll,Control_RunDLL desk.cpl desk,@Settings >/dev/null 2>&1 &)
    probe press "Display Properties" 2405
}
answer() { probe press Properties 1; [ -z "$1" ] || probe press "Display Properties" "$1"; sleep 1; probe press "Display Properties" 2; probe gone Properties; }
choose()    # DPI, with the present one in $dpi: in the dialog, "No" to logging off at once
{
    general
    case $1 in 96) probe choose Properties 2420 0;; 120) probe choose Properties 2420 1;; 144) probe choose Properties 2420 2;;
        *) probe choose Properties 2420 3; probe type "Custom DPI" 2426 $(($1 * 100 / 96))%; probe press "Custom DPI" 1; probe gone "Custom DPI";; esac
    sleep 1; check "$dpi: the page shows the new choice" "$(probe text Properties 2421 | sed 's/.*(\([0-9]*\) DPI.*/\1/')" "$1"
    shot "$dpi-to-$1"; answer 7
    check "$dpi: $1 is chosen, a program started now still has $dpi" "$(probe dpi) $(($(waits)))" "$dpi $1"
}
logon()     # DPI: as after logging off and on
{
    dpi=$1; timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w
    (timeout 900 ./wine explorer.exe /desktop=Default,${w}x$h /shell >>"$OUT/shell.log" 2>&1 &)
    sleep 5; probe wait >/dev/null || { echo "FAIL no taskbar"; exit 1; }; sleep 6
    check "$dpi: the DPI of the system" "$(probe dpi)" "$dpi"
}
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 8; }
cell()      # the stored cell of My Computer: places are counted in the grid that is stored with them
{
    local x y gx gy; IFS=, read -r x y <<<"$(value "$places" "$computer")"; IFS=, read -r gx gy <<<"$(value "$places" Grid)"
    echo "$((x / gx)),$((y / gy)) of $((x % gx)),$((y % gy))"
}
size() { probe rect "$1" | cut -d' ' -f3,4; }
at() { xdotool mousemove "$(px "$1")" $((h - $(px "$2"))); }
shot() { import -window root "$OUT/$1.png"; }
measure()   # THEME: what is where
{
    local row=28 button="53 23" n="$dpi $1" left top wide high
    [ "$1" = Classic ] || row=30
    check "$n: the taskbar is $row high for 96 DPI" "$(probe rect Shell_TrayWnd)" "0 $((h - $(px $row))) $w $(px $row)"
    read -r left top wide high <<<"$(probe rect TrayClockWClass)"
    check "$n: the clock's width" "$wide" $(($(px 64) - 2 * $(px 2)))
    check "$n: the clock's right edge" $((left + wide)) $((w - 2 * $(px 2)))
    if [ "$1" = Classic ]; then
        check "$n: the Start button" "$(size Start)" "$(px 53) $(($(px 28) - $(px 5)))"
    fi
    xdotool mousemove 1200 500; sleep 1; shot "$dpi-$1-desktop"
    at 30 12; xdotool click 1; sleep 3; shot "$dpi-$1-start"
    [ "$1" = Classic ] && check "$n: the Start menu" "$(size WineStartMenuWnd)" "$(px 380) $(($(px 64) + $(px 336) + $(px 40)))"
    [ "$1" = Classic ] || { read -r wide high <<<"$(size WineStartMenuWnd)"; [ "$wide" -ge "$(px 370)" ]; check "$n: the Start menu grows too ($wide wide)" $? 0; }
    xdotool key Escape; sleep 1
}
icon()      # COLUMN ROW: width and height of what is drawn above the name in that cell of the desktop
{
    local cell; cell=$(px 81)
    convert "$OUT/$dpi-Classic-desktop.png" -crop "${cell}x$(px 38)+$(($1 * cell))+$(($2 * cell))" +repage -trim -format '%w %h' info:
}
names()     # COLUMN ROW: height of the name under an icon
{
    local cell; cell=$(px 81)
    convert "$OUT/$dpi-Classic-desktop.png" -crop "${cell}x$((cell - $(px 40)))+$(($1 * cell))+$(($2 * cell + $(px 40)))" +repage -trim -format '%h' info:
}
for d in 96 144 120 192 96; do
    [ -z "$dpi" ] || choose $d
    logon $d; check "$d: nothing waits any more" "$(waits)" ""
    if [ $fails = 0 ] && [ ! -e "$OUT/moved" ]; then
        # the user puts My Computer (second in the first column) into another cell
        theme Classic
        xdotool mousemove 40 105 mousedown 1; sleep 0.5; xdotool mousemove 200 200; sleep 0.3; xdotool mousemove 445 267; sleep 0.5; xdotool mouseup 1; sleep 2
        : >"$OUT/moved"
        check "My Computer is moved to the sixth column, fourth row" "$(cell)" "5,3 of 0,0"
    fi
    for t in $themes; do theme $t; measure $t; done
    check "$d: My Computer is in the same cell" "$(cell)" "5,3 of 0,0"
    read -r wide high <<<"$(icon 5 3)"
    [ "$wide" -ge "$(px 26)" ] && [ "$wide" -le "$(px 33)" ] && [ "$high" -ge "$(px 26)" ]; check "$d: its picture there is 32 wide for 96 DPI ($wide x $high)" $? 0
    high=$(names 0 2); [ "$high" -ge "$(px 20)" ]; check "$d: both lines of the name My Network Places ($high high)" $? 0
    if [ -n "$LUNA" ]; then
        # the green of Luna's button, near its right edge
        read -r r g b <<<"$(convert "$OUT/$d-Luna-desktop.png" -format "%[fx:int(255*p{$(px 90),$((h - $(px 15)))}.r)] %[fx:int(255*p{$(px 90),$((h - $(px 15)))}.g)] %[fx:int(255*p{$(px 90),$((h - $(px 15)))}.b)]" info:)"
        [ "$g" -gt "$b" ] && [ "$g" -gt "$r" ]; check "$d Luna: the Start button is green up to its right edge ($r $g $b)" $? 0
    fi
done
rm -f "${OUT:?}/moved"
# a choice taken back before the next logon
choose 144; general; probe choose Properties 2420 0; sleep 1; answer
check "the choice taken back: nothing waits" "$(waits)" ""
# Enter in the box of the custom size closes that dialog; it is WM_USER for a dialog, which was the ruler's message
page() { probe text Properties 2421 | sed 's/.*(\([0-9]*\) DPI.*/\1/'; }
general; probe choose Properties 2420 3; probe type "Custom DPI" 2426 150%; probe enter "Custom DPI" 2426; probe gone "Custom DPI"
check "150 and Enter: the dialog is closed" $? 0
check "150 and Enter: the page shows 144" "$(page)" 144; answer 7
check "150 and Enter: 144 waits" "$(($(waits)))" 144
# a value that is no DPI
timeout 60 ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v NewLogPixels /t REG_DWORD /d 4294967295 /f >/dev/null 2>&1
general; check "a waiting value of 0xffffffff: the page opens and shows the present DPI" "$(page)" 96
probe choose Properties 2420 3; probe press "Custom DPI" 2; probe gone "Custom DPI"; check "... and so does the custom size" $? 0
answer; logon 96; check "... and it is gone after the logon" "$(waits)" ""
[ -n "$LUNA" ] || echo "SKIP Luna's button (LUNA is not set)"
if [ $fails = 0 ]; then echo "PASS x11 shell dpi"; else echo "FAIL x11 shell dpi: $fails (pictures in $OUT)"; exit 1; fi
