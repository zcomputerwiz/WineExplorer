#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-new-programs.sh: "Highlight newly installed programs" of the Start menu, without a VM: nothing is new in a new account; a
# program that comes while the shell runs is highlighted in both menu styles, with its folder and "All Programs", also after the
# shell has started again; not when the option is off, not any more once it was started or a week is over; the option in the dialog.
# Seen by the highlight's color in pictures of the screen, OUT/*.png.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. Two and a half minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11newprograms-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11newprograms-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import convert python3 x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT"/*.png "$OUT/display" "$OUT/shell.log"
printf '%s\n' '#include <windows.h>' 'int WINAPI WinMain(HINSTANCE a, HINSTANCE b, char *c, int d) { return 0; }' >"$OUT/tool.c"
x86_64-w64-mingw32-gcc -mwindows -o "$OUT/tool.exe" "$OUT/tool.c" >"$OUT/build.log" 2>&1 || tool_failed tool "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
start_shell() {
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; exit 1; }
    sleep 3
}
stop_shell() { ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1; }
ADVANCED='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' KNOWN='HKCU\Software\WineExplorer\StartMenu\Programs'
setting() { ./wine reg add "$ADVANCED" /v "$1" /t REG_DWORD /d "$2" /f >/dev/null 2>&1; }

menu() { xdotool mousemove 25 785; sleep 0.2; xdotool click 1; sleep 1; }
point() { xdotool mousemove $PLACE; sleep 1; }   # at the highlighted row: a cascade opens
all_programs() { xdotool mousemove 100 "$MORE_Y" click 1; sleep 1; }
close_menu() { xdotool key Escape; sleep 0.3; xdotool key Escape; sleep 0.3; xdotool key Escape; sleep 0.5; }
# rows NAME: takes a picture; how many rows are pale orange, and a place in the last one (X Y)
rows() {
    import -window root "$OUT/$1.png"
    convert "$OUT/$1.png" -depth 8 rgb:- | python3 -c '
import sys
d = sys.stdin.buffer.read(); w = 1280; n = 0; seen = -99; place = "0 0"
for y in range(len(d) // (3 * w)):
    line = d[3 * w * y:3 * w * (y + 1)]; best = run = 0; last = None
    for x in range(700):
        c = line[3 * x:3 * x + 3]; r, g, b = c
        run = run + 1 if c == last else 1
        last = c
        if r - b >= 50 and r > g > b and r >= 200 and g >= 150 and run > best: best = run; right = x
    if best < 20: continue
    if y - seen > 12: n += 1; place = "%d %d" % (right - 10, y + 8)   # the text of a short row leaves a gap
    seen = y
print(n, place)'
}
expect() { local n; read -r n PLACE <<<"$(rows "$2")"; [ "$n" = "$3" ] && ok "$1" || bad "$1: $n highlighted rows, not $3 ($OUT/$2.png)"; }

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
setting Start_Style 1
OWN=$(ls -d "$WINEPREFIX"/drive_c/users/"$(id -un)"/AppData/Roaming/Microsoft/Windows/"Start Menu"/Programs) || exit 2
COMMON="$WINEPREFIX/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs"
timeout 30 ./server/wineserver -w
start_shell
MORE_Y=${MORE_Y:-715}

menu; expect "a new account has nothing new" 1-nothing 0
all_programs; expect "nor has All Programs" 2-nothing-in-all 0; close_menu

mkdir -p "$OWN/Zebra"; cp "$OUT/tool.exe" "$OWN/Zebra/Stripes.exe"
menu; expect "All Programs is highlighted after an installation" 3-panel 1
all_programs; expect "and the folder" 4-folder 1
point; expect "and the program in it" 5-program 1; close_menu

setting Start_NotifyNewApps 0
menu; expect "not when the option is off" 6-off 0; close_menu
setting Start_NotifyNewApps 1
stop_shell; start_shell
menu; expect "still new after a restart" 7-restart 1; close_menu

setting Start_Style 0
stop_shell; start_shell
menu; expect "the classic menu: Programs" 8-classic 1; close_menu
menu; xdotool key p; sleep 1; expect "the classic menu: the folder" 9-classic-folder 1
point; expect "the classic menu: the program" 9-classic-program 1
xdotool mousemove $PLACE; sleep 0.3; xdotool click 1; sleep 2; close_menu
menu; xdotool key p; sleep 1; expect "once it was started it is not new any more" 10-started 0; close_menu
# the folder for all users has nothing on a new computer; the menu reads the folders when it opens
again() { menu; close_menu; menu; expect "$@"; close_menu; }
[ -z "$(find "$COMMON" -name '*.lnk' -o -name '*.exe')" ] || bad "$COMMON is not empty"
mkdir -p "$COMMON/Zebra"; cp "$OUT/tool.exe" "$COMMON/Yak.exe"
again "the first one for all users is new, too" 11-common 1
known() { ./wine reg query "$KNOWN" 2>/dev/null | tr -d '\r' | grep -ic "$1"; }
yak='c:\programdata\microsoft\windows\start menu\programs\yak.exe'
# 2020 is more than a week ago
./wine reg add "$KNOWN" /v "$yak" /t REG_QWORD /d 0x01d5c03100000000 /f >/dev/null 2>&1
again "not after a week" 12-week 0
./wine reg add "$KNOWN" /v "$yak" /t REG_BINARY /d ffffff /f >/dev/null 2>&1
again "not with a value that is too short" 12-short 0
./wine reg add "$KNOWN" /v "$yak" /t REG_BINARY /d ffffffffffffffffffffffffffffffff /f >/dev/null 2>&1
again "nor with one that is too long" 12-long 0
cp "$OUT/tool.exe" "$COMMON/Zebra/Stripes.exe"
again "one that the menu does not show, behind another of its name, highlights nothing" 12-hidden 0
[ "$(known 'zebra.*stripes')" = 2 ] && ok "both are remembered" || bad "$(known 'zebra.*stripes') of 2 are remembered"
rm "$COMMON/Yak.exe"; menu; close_menu; menu; close_menu
[ "$(known yak)" = 0 ] && ok "one that was removed is forgotten" || bad "one that was removed is still remembered"
mkdir "$OWN/Many"; for i in $(seq 2001); do : >"$OWN/Many/$i.exe"; done
again "too many are not looked after" 12-many 0
[ "$(known '\\many\\')" = 0 ] && ok "and not remembered" || bad "$(known '\\many\\') of too many are remembered"
rm -r "$OWN/Many"

# the option: Start button, Properties, Start Menu, Customize, Advanced
setting Start_Style 1
stop_shell; start_shell
xdotool mousemove 25 785 click 3; sleep 0.7; xdotool key r
till 20 'xdotool search --onlyvisible --name "^Taskbar and Start Menu Properties" >/dev/null 2>&1' || bad "no Properties dialog"
sleep 1; xdotool key ctrl+Tab; sleep 0.7
xdotool mousemove 778 442; sleep 0.3; xdotool click 1
till 20 'xdotool search --onlyvisible --name "^Customize Start Menu" >/dev/null 2>&1' || bad "no Customize dialog"
sleep 1; xdotool key ctrl+Tab; sleep 0.7; import -window root "$OUT/13-dialog.png"
xdotool key alt+n; sleep 0.3; xdotool key Return
sleep 1
./wine reg query "$ADVANCED" /v Start_NotifyNewApps 2>/dev/null | grep -q '0x0' && ok "the option in the dialog turns it off" || bad "the option in the dialog does not turn it off ($OUT/13-dialog.png)"

[ $RC = 0 ] && { echo "PASS newly installed programs"; exit 0; }
echo "FAIL newly installed programs"; exit 1
