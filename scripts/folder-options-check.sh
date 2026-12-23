#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# folder-options-check.sh: Folder Options through its dialog, without a VM: every setting is changed with the mouse or the keyboard, then the
# registry and an open folder window are looked at.
#   View page: hidden files, extensions, protected system files, Restore Defaults; the open window follows each at once.
#   General page: single click (opens when the button is released, not when it goes down, and not after a drag), double click, a window for
#   each folder.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/fopt-out}
export WINEPREFIX=${WINEPREFIX:-/root/fopt-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$(cd "$(dirname "$0")" && pwd)/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import python3
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; import -window root "$OUT/fail-$((++SHOT)).png"; }
quit() { bad "$*"; echo "FAIL folder-options-check"; exit 1; }
reg_get() { ./wine reg query "$1" /v "$2" 2>/dev/null | awk -v k="$2" '$1 == k { print $3 }' | tr -d '\r'; }
ADV='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'
check_reg() { local got; got=$(reg_get "$ADV" "$1"); [ "$got" = "$2" ] && pass "$1 is $2" || bad "$1 is ${got:-missing}, not $2"; }
windows() { xdotool search --onlyvisible --name "$1" 2>/dev/null; }
count() { windows "$1" | wc -l; }

./wine wineboot -i >/dev/null 2>&1; timeout 60 ./server/wineserver -w
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
T="$WINEPREFIX/drive_c/fopt-test"
mkdir -p "$T/asub"; echo visible > "$T/visible.txt"; echo hidden > "$T/secret.txt"; echo system > "$T/sysfile.sys"
./wine attrib +H 'C:\fopt-test\secret.txt' >/dev/null 2>&1
./wine attrib +S +H 'C:\fopt-test\sysfile.sys' >/dev/null 2>&1

(timeout 900 ./wine explorer.exe 'C:\fopt-test' >"$OUT/shell.log" 2>&1 &)
till 240 '[ "$(count "^fopt-test$")" -ge 1 ]' || quit "no folder window"
sleep 3; EWIN=$(windows "^fopt-test$" | tail -n1)
# it stays where it is, below the dialog: without a window manager Wine does not learn that another program moved it

# what the window shows; the tooltip and the caret stay out by keeping the pointer in a corner
shot() { xdotool mousemove 1279 799; sleep 1.5; import -window "$EWIN" "$OUT/$1.png"; }
differ() { ! python3 - "$OUT/$1.png" "$OUT/$2.png" <<'PY'
import sys
from PIL import Image, ImageChops
a, b = (Image.open(f).convert("RGB") for f in sys.argv[1:3])
# the list with the names: right of the task pane, below the address bar, without the title
sys.exit(1 if a.size != b.size or ImageChops.difference(a.crop((215, 125, a.width - 5, a.height - 32)), b.crop((215, 125, b.width - 5, b.height - 32))).getbbox() else 0)
PY
}
changed() { differ "$1" "$2" && pass "$3" || bad "$3: the window looks the same ($1, $2)"; }
same() { differ "$1" "$2" && bad "$3: the window differs ($1, $2)" || pass "$3"; }

options() {     # options PAGE: open the dialog; click X Y in it
    (timeout 600 ./wine rundll32.exe "shell32.dll,Options_RunDLL" "$1" >/dev/null 2>&1 &)
    till 160 '[ "$(count "^Folder Options$")" = 1 ]' || quit "no Folder Options dialog"
    FWIN=$(windows "^Folder Options$" | tail -n1); sleep 1.5
}
click() { xdotool mousemove --window "$FWIN" "$1" "$2"; sleep 0.2; xdotool click 1; sleep 0.4; }
ok_button() { click 212 438; till 60 '[ "$(count "^Folder Options$")" = 0 ]' || quit "the dialog does not close"; sleep 1; }
row() { echo $((213 + 16 * $1)); }     # a line of the Advanced settings list

shot defaults
options 2; import -window "$FWIN" "$OUT/view-page.png"
click 327 398; ok_button                 # Restore Defaults
check_reg Hidden 0x2; check_reg HideFileExt 0x1; check_reg ShowSuperHidden 0x0
shot restored; same defaults restored "Restore Defaults is what a new user has"

options 2; click 150 "$(row 9)"; import -window "$FWIN" "$OUT/view-hidden.png"; ok_button      # Show hidden files and folders
check_reg Hidden 0x1; check_reg ShowSuperHidden 0x0
shot hidden; changed restored hidden "the open window shows the hidden file"

options 2; click 150 "$(row 7)"          # the heading, then down to: Hide protected operating system files; Space
for _ in $(seq 10); do xdotool key Down; sleep 0.05; done; xdotool key space; sleep 0.4
import -window "$FWIN" "$OUT/view-super.png"; ok_button
check_reg ShowSuperHidden 0x1; check_reg Hidden 0x1
shot super; changed hidden super "the open window shows the system file"

options 2; click 150 "$(row 7)"; for _ in 1 2 3; do xdotool key Down; sleep 0.05; done; xdotool key space; sleep 0.4; ok_button
check_reg HideFileExt 0x0
shot extensions; changed super extensions "the open window shows the extensions"

options 2; click 150 "$(row 9)"; click 291 438; till 60 '[ "$(count "^Folder Options$")" = 0 ]'   # Cancel
check_reg Hidden 0x1
options 2; click 327 398; ok_button
check_reg Hidden 0x2; check_reg HideFileExt 0x1; check_reg ShowSuperHidden 0x0
shot back; same defaults back "after Restore Defaults the open window is as before"

# the first item is the folder asub, in Tiles
at() { xdotool mousemove --window "$EWIN" "$1" "$2"; sleep 0.8; }
title() { xdotool getwindowname "$EWIN" 2>/dev/null; }
is() { till 24 '[ "$(title)" = "'"$1"'" ]' && pass "$2" || bad "$2: the window is $(title)"; }
stays() { sleep 1.5; [ "$(title)" = fopt-test ] && pass "$1" || bad "$1: the window is $(title)"; }
goback() { at 45 66; xdotool click 1; is fopt-test "Back"; sleep 1.5; }

shot unselected; at 290 155; xdotool click 1; stays "double click mode: one click only selects"
shot selected; changed unselected selected "the click selected the item"
sleep 1; at 290 155; xdotool click --repeat 2 --delay 120 1; is asub "double click mode: a double click opens"; goback

options 0; import -window "$FWIN" "$OUT/general-page.png"; click 200 261; import -window "$FWIN" "$OUT/general-single.png"; ok_button
shot single; changed defaults single "single click mode: the names are underlined"
at 290 155; xdotool mousedown 1; stays "single click mode: pressing the button opens nothing"
xdotool mouseup 1; is asub "single click mode: releasing it opens"; goback
at 290 155; xdotool mousedown 1; sleep 0.3; for x in 296 310 330 360; do xdotool mousemove --window "$EWIN" $x 300; sleep 0.15; done
xdotool mouseup 1; stays "single click mode: a drag opens nothing"
till 8 '[ ! -e "$T/none" ]'; at 290 155; xdotool keydown ctrl click 1 keyup ctrl; stays "single click mode: Ctrl and a click only select"

options 0; click 180 199; click 200 320; ok_button     # each folder in its own window, double click
at 500 380; xdotool click 1; sleep 1; at 290 155; xdotool click --repeat 2 --delay 120 1
till 80 '[ "$(count "^asub$")" -ge 1 ]' && pass "own window: the folder opened in a new one" || bad "own window: no new window"
stays "own window: the first window stays where it is"
import -window root "$OUT/own-window.png"

[ "$FAIL" = 0 ] && { echo "PASS folder-options-check"; exit 0; }
echo "FAIL folder-options-check"; exit 1
