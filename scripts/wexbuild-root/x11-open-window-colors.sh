#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-open-window-colors.sh: a folder window that is open while the system colors change (a color scheme, high contrast) shows
# the new ones in its bars, its left pane and its list, and Date and Time in its calendar, without a visual style and without a VM. Every color of the test is a
# loud one that nothing else uses, so the picture tells old from new. scripts/open-window-colors-probe.c works the window from outside.
# W: the Wine build under test. BITS=32: the 32-bit Explorer. OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL. About a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11openwindowcolors-out} BITS=${BITS:-64}
export WINEPREFIX=${WINEPREFIX:-/root/x11openwindowcolors-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xwininfo import convert x86_64-w64-mingw32-gcc
EXPLORER='C:\windows\explorer.exe'; [ "$BITS" = 64 ] || EXPLORER='C:\windows\syswow64\explorer.exe'
CONTROL='C:\windows\system32\control.exe'; [ "$BITS" = 64 ] || CONTROL='C:\windows\syswow64\control.exe'
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.png "${OUT:?}/display"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$OUT/probe.exe" "$SELF_DIR/../open-window-colors-probe.c" >"$OUT/build.log" 2>&1 || tool_failed probe "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="winedbg.exe=d;mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
probe() { timeout 60 ./wine "$OUT/probe.exe" "$@" 2>/dev/null | tr -d '\r'; }
# pixels PICTURE COLOR [X Y WIDTH HEIGHT]: how many pixels of the part have exactly this color
pixels() {
    local crop=(); [ -z "$3" ] || crop=(-crop "$5x$6+$3+$4" +repage)
    convert "$OUT/$1.png" "${crop[@]}" -alpha off -fill black +opaque "#$2" -fill white -opaque "#$2" -format '%[fx:round(mean*w*h)]' info:
}
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-style ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\ThemeManager' /v ThemeActive /t REG_SZ /d 0 /f
lab_step reg-smooth ./wine reg add 'HKCU\Control Panel\Desktop' /v FontSmoothing /t REG_SZ /d 0 /f   # letters in one color
timeout 30 ./server/wineserver -w
(timeout 300 ./wine "$EXPLORER" '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}' >"$OUT/explorer.log" 2>&1 &)
till 120 'probe window | grep -q "^SysListView32"' || { echo "FAIL no folder window"; exit 1; }
sleep 2
import -window root "$OUT/before.png"
OLD=$(probe colors); probe set; sleep 2; NEW=$(probe colors); PARTS=$(probe window)
import -window root "$OUT/after.png"
printf '%s\n' "== old" "$OLD" "== new" "$NEW" "== parts" "$PARTS" >"$OUT/window.txt"
color() { awk -v n="$2" '$1 == n { print $2; exit }' <<<"$1"; }
part() { awk -v n="$1" '$1 == n && NF == 5 { print $2, $3, $4, $5; exit }' <<<"$PARTS"; }
list=$(part SysListView32) pane=$(part BrowserTaskPane) bars=$(part ReBarWindow32)
for p in list pane bars; do [ -n "${!p}" ] || bad "the window has no $p"; done
window=$(color "$NEW" window)
for n in back text-back; do
    got=$(color "$PARTS" $n); [ "$got" = "$window" ] && ok "list, $n: the new window color" || bad "list, $n: $got, the window color is $window"
done
# old_gone PART COLOR..., new_there PART COLOR...: PART is the name of a variable with the rectangle
old_gone() { local p=$1 c n; shift; for c in "$@"; do n=$(pixels after "$(color "$OLD" $c)" ${!p}); [ "$n" -lt 30 ] && ok "$p: the old $c color is gone ($n)" || bad "$p: $n pixels still have the old $c color"; done; }
new_there() { local p=$1 c n; shift; for c in "$@"; do n=$(pixels after "$(color "$NEW" $c)" ${!p}); [ "$n" -ge 30 ] && ok "$p: the new $c color ($n)" || bad "$p: the new $c color is missing ($n pixels)"; done; }
old_gone list window; new_there list window window-text
n=$(pixels after 0E3DB6 $list); [ "$n" = 0 ] && ok "list: no heading in the blue for a white window" || bad "list: $n pixels of a heading are blue on the dark window"
old_gone bars face; new_there bars face face-text
# as on Windows XP: the first group in the color of a selection, the others in that of a button, the links as text in a window
old_gone pane face select; new_there pane window window-text select select-text face face-text
# a calendar on a page of a property sheet; the colors of the first part end with its server
./server/wineserver -k; timeout 30 ./server/wineserver -w
(timeout 300 ./wine "$CONTROL" timedate.cpl >"$OUT/timedate.log" 2>&1 &)
till 120 'probe calendar | grep -q "^month"' || { echo "FAIL no Date and Time"; exit 1; }
sleep 2; OLD=$(probe colors); probe set; sleep 2; PARTS=$(probe calendar); calendar=$(part SysMonthCal32)
import -window root "$OUT/after.png"; printf '%s\n' "== calendar" "$PARTS" >>"$OUT/window.txt"
got=$(color "$PARTS" month); [ "$got" = "$window" ] && ok "calendar: the new window color" || bad "calendar: $got, the window color is $window"
new_there calendar window window-text
[ $RC = 0 ] && echo "PASS x11 open window colors, $BITS bit" || echo "FAIL x11 open window colors, $BITS bit"
exit $RC
