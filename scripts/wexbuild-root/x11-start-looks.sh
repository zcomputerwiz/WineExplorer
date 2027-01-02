#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-start-looks.sh: what a user sees first, in the X11 session, without a VM: each program of the Start menu has a picture and can be
# started by its name, the shortcuts made at the first start lead somewhere, and the names on the desktop can be read in high contrast
# and on a light desktop colour.
# W: the Wine build under test. BITS=32: the probe is a 32-bit program. OUT, WINEPREFIX (made new, removed at the end).
# The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11looks-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11looks-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import convert xdotool $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$CC -O2 -municode -o "$OUT/looks.exe" "$SELF_DIR/../start-looks-probe.c" -lshell32 -lole32 -luuid -lgdi32 -luser32 || exit 2
$CC -O2 -municode -o "$OUT/names.exe" "$SELF_DIR/../start-menu-probe.c" -loleacc -lole32 -loleaut32 -luuid -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
set -o pipefail
probe() { timeout 60 ./wine "$OUT/looks.exe" "$@" 2>/dev/null | tr -d '\r'; }
entry() { timeout 60 ./wine "$OUT/names.exe" place "$1" 2>/dev/null | tr -d '\r'; }      # NAME: its middle in the open Start menu, X Y
to_entry() { local x y; read -r x y <<<"$(entry "$1")"; [ -n "$x" ] && xdotool mousemove "$x" "$y"; }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
check "ExtractIconEx, a program that is there" "$(probe icon notepad.exe | cut -d' ' -f3-)" "large icon small icon"
check "ExtractIconEx, a file that is not there: no handles" "$(probe icon none-such.exe | cut -d' ' -f3-)" "large none small none"
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w || ./server/wineserver -k   # the desktop that the first probes started has to be gone
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes
cp "$themes/Classic.theme" "$themes/HighContrastBlack.theme" "$themes/HighContrastWhite.theme" "$dir/"
shell()
{
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    sleep 5; probe taskbar wait >/dev/null || { echo "FAIL no taskbar"; exit 1; }; sleep 5
}
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 7; }
shell
# the shortcuts of the Programs menu, made when it is opened for the first time
programs() { xdotool mousemove 30 788 click 1; sleep 2; to_entry "All Programs"; sleep 1; xdotool click 1; sleep 3; }
close_menus() { xdotool key Escape; sleep 0.5; xdotool key Escape; sleep 0.5; xdotool key Escape; sleep 0.5; }
programs; import -window root "$OUT/programs.png"
menu=$(find "$WINEPREFIX/drive_c" -name Notepad.lnk -path '*/Programs/*' ! -path '*/Accessories/*' -printf '%h\n' | head -1); close_menus
[ -n "$menu" ] || { echo "FAIL no Programs menu"; exit 1; }
shortcuts() { find "$menu" -name '*.lnk' | sort | while read -r f; do echo "$(basename "$f" .lnk): $(probe target "$(./wine winepath -w "$f" 2>/dev/null | tr -d '\r')")"; done; }
shortcuts >"$OUT/shortcuts.txt"
[ "$(wc -l <"$OUT/shortcuts.txt")" -ge 12 ]; check "the first start makes the shortcuts" $? 0
check "shortcuts that lead nowhere" "$(grep -c ': nowhere\|: no ' "$OUT/shortcuts.txt")" 0
check "shortcuts to the 32-bit copy of a program" "$(grep -c '(x86)' "$OUT/shortcuts.txt")" 0
for p in wmplayer wordpad; do
    (timeout 40 ./wine cmd /c "start $p.exe" >/dev/null 2>&1 &)
    check "$p.exe started by its name has a window" "$(probe window $p.exe | cut -d' ' -f1)" window
    timeout 30 ./wine taskkill /f /im $p.exe >/dev/null 2>&1
done
# the names on the desktop: the darkest and the lightest of the label under the second icon, against the desktop next to it
grey() { convert "$OUT/$1.png" -crop "$2" +repage -colorspace Gray -format '%[fx:int(255*minima+.5)] %[fx:int(255*maxima+.5)]' info:; }
look() { xdotool mousemove 900 300; sleep 1; import -window root "$OUT/$1.png"; }
label()     # NAME WANT: "dark" text on a light desktop or "light" text on a dark one, at least 100 of 255 apart, and nothing on the other
            # side of the desktop's own brightness: white text with a black shadow on a light desktop is not "dark"
{
    local lo hi back; read -r lo hi <<<"$(grey "$1" 78x16+1+121)"; read -r back _ <<<"$(grey "$1" 20x20+600+300)"; look=unreadable
    [ $((back - lo)) -ge 100 ] && [ $((hi - back)) -le 1 ] && look=dark
    [ $((hi - back)) -ge 100 ] && [ $((back - lo)) -le 1 ] && look=light
    [ $look = unreadable ] && [ $((hi - back)) -ge 60 ] && look=shadow
    check "$1: names on the desktop (from $lo to $hi on $back)" $look "$2"
}
start_menu()    # NAME: the five programs of the Start menu each have a picture; then the first one starts by a click
{
    local p y n; xdotool mousemove 30 788 click 1; sleep 3; import -window root "$OUT/$1-start.png"
    for p in "Windows Media Player" Notepad Calculator Paint "Command Prompt"; do
        read -r _ y <<<"$(entry "$p")"; n=0
        [ -n "$y" ] && n=$(convert "$OUT/$1-start.png" -crop 32x32+5+$((y - 16)) +repage -format %k info:)
        [ "$n" -ge 8 ]; check "$1: picture of $p in the Start menu ($n colours)" $? 0
    done
}
theme HighContrastWhite; look white; label white dark; start_menu white
to_entry "Windows Media Player"; xdotool click 1
check "a click on the first entry starts Media Player" "$(probe window wmplayer.exe | cut -d' ' -f1)" window
timeout 30 ./wine taskkill /f /im wmplayer.exe >/dev/null 2>&1
theme HighContrastBlack; look black; label black light; start_menu black; xdotool key Escape
theme Classic; look classic; label classic shadow
probe desk fffbe0; sleep 3; look light-desktop; label light-desktop dark
# a shortcut left over from a version that did not find the program is made again; one the user changed stays
timeout 30 ./wine taskkill /f /im explorer.exe >/dev/null 2>&1; timeout 20 ./server/wineserver -w || ./server/wineserver -k
w=$(./wine winepath -w "$menu" 2>/dev/null | tr -d '\r')
probe lnk "$w\\Windows Media Player.lnk" 'C:\windows\system32\wmplayer.exe'; probe lnk "$w\\Notepad.lnk" 'C:\mine\editor.exe'
check "the old shortcut leads nowhere" "$(probe target "$w\\Windows Media Player.lnk" | cut -d' ' -f1)" nowhere
timeout 20 ./server/wineserver -w || ./server/wineserver -k
shell; programs; close_menus
check "the old shortcut is made again" "$(probe target "$w\\Windows Media Player.lnk" | cut -d' ' -f1)" there
check "the user's own shortcut stays" "$(probe target "$w\\Notepad.lnk")" 'nowhere C:\mine\editor.exe'
if [ $fails = 0 ]; then echo "PASS x11 start looks"; else echo "FAIL x11 start looks: $fails (pictures in $OUT)"; exit 1; fi
