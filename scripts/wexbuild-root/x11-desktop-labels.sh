#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-desktop-labels.sh: the desktop's icons and their names stay on the screen (BGFX-56), without a VM: a name that is one long word is not
# wider than its cell, also when the icon is selected; an icon that was stored partly outside the left or right edge, or is dragged there, is
# whole; at 144 DPI the same, and back at 96 DPI every icon is where it was.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11desklabels-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11desklabels-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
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
RC=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; RC=1; fi; }
region() { import -window root -crop "$1" +repage -depth 8 rgb:- | sha256sum | cut -c1-12; }     # region WxH+X+Y
blank() { [ "$(region "$1x$2+$3+$4")" = "$(region "$1x$2+850+100")" ] && echo empty || echo "not empty"; }   # nothing is ever put at 850,100
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
lab_step reg-free ./wine reg add 'HKCU\Software\Microsoft\Windows\Shell\Bags\1\Desktop' /v FFlags /t REG_DWORD /d 0 /f   # neither Auto Arrange nor Align to Grid
D=$(ls -d "$WINEPREFIX"/drive_c/users/"$(id -un)"/Desktop) || exit 2
places='HKCU\Software\WineExplorer\Desktop\ItemPositions' dir="c:\\users\\$(id -un)\\desktop"
LONG=averylongnamewithoutanybreakinitatall.txt
put() { echo "$1" >"$D/$1"; lab_step "put-$1" ./wine reg add "$places" /v "$dir\\$1" /t REG_SZ /d "$2" /f; }
place() { ./wine reg query "$places" /v "$dir\\$1" 2>/dev/null | tr -d '\r' | awk 'NF > 2 && $(NF - 1) == "REG_SZ" { print $NF }'; }
lab_step grid ./wine reg add "$places" /v Grid /t REG_SZ /d 81,81 /f
put $LONG 324,81; put left.txt -30,500; put right.txt 1240,300; put ref.txt 300,300; put edge.txt 790,200; put drag.txt 600,300
logon()     # DPI: as after logging off and on
{
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w
    lab_step "dpi-$1" ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$1" /f; timeout 30 ./server/wineserver -w
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; echo "FAIL x11 desktop labels"; exit 1; }
    sleep 6; xdotool mousemove 900 600 click 1; sleep 0.7; import -window root "$OUT/at-$1${2:+-$2}.png"
}
# icon PX PY: the picture of the icon whose cell is at PX,PY; all of them are text files
icon() { region "${size}x$size+$(($1 + (cell - size) / 2))+$(($2 + gap))"; }

logon 96; cell=81 size=32 gap=4; ref=$(icon 300 300)
check "96: the other pictures are recognized" "$(icon 600 300)" "$ref"
check "96: a long name does not reach the cell on its left" "$(blank 78 80 245 81)" empty
check "96: nor the one on its right" "$(blank 80 80 406 81)" empty
check "96: it is there" "$(blank 80 30 324 121)" "not empty"
check "96: an icon stored outside the left edge is whole" "$(icon 0 500)" "$ref"
check "96: an icon stored outside the right edge is whole" "$(icon 1199 300)" "$ref"
check "96: the stored places are kept" "$(place left.txt) $(place right.txt)" "-30,500 1240,300"
xdotool mousemove 364 100 click 1; sleep 1; import -window root "$OUT/selected.png"
check "96: selected, the long name does not reach the cell on its left" "$(blank 78 80 245 81)" empty
check "96: nor the one on its right" "$(blank 80 80 406 81)" empty
xdotool mousemove 900 600 click 1; sleep 0.5
xdotool mousemove 640 320; sleep 0.3; xdotool mousedown 1; for p in "500 400" "200 600" "5 650"; do xdotool mousemove $p; sleep 0.2; done; xdotool mouseup 1; sleep 1.5
xdotool mousemove 900 600 click 1; sleep 0.7; import -window root "$OUT/dragged.png"
check "96: an icon dragged over the left edge is whole" "$(icon 0 630)" "$ref"
check "96: and stored so" "$(place drag.txt)" "0,630"
edge=$(region 81x81+790+200) long=$(region 81x81+324+81)

logon 144; cell=122 size=48 gap=6; ref=$(icon 452 452)
check "144: the other pictures are recognized" "$([ "$ref" != "$(region 48x48+850+100)" ] && echo yes)" yes
check "144: a long name does not reach the cell on its left" "$(blank 119 100 368 122)" empty
check "144: nor the one on its right" "$(blank 120 100 611 122)" empty
check "144: an icon that is partly outside at this scale is whole" "$(icon 1158 301)" "$ref"
check "144: the stored places are kept in the new measure" "$(place left.txt | cut -d, -f1 | tr -d 0-9)" -

logon 96 again; cell=81 size=32 gap=4
check "96 again: an icon that had to move is where it was" "$(region 81x81+790+200)" "$edge"
check "96 again: the long name too" "$(region 81x81+324+81)" "$long"
[ $RC = 0 ] && echo "PASS x11 desktop labels" || echo "FAIL x11 desktop labels"
exit $RC
