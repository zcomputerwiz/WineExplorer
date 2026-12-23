#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# folder-options-check.sh: Folder Options through its dialog, without a VM: settings are changed with the mouse or the keyboard, then the
# registry and an open folder window are looked at.
#   View page: hidden files, protected system files with their warning, extensions, the full path in the title bar, Cancel, Restore
#   Defaults; the open window follows each at once.
#   General page: single click (opens when the button is released, not when it goes down, and not after a drag; pointing selects),
#   underlined names, double click, a window for each folder.
#   Apply to All Folders, and Recycle Bin Properties' two choices.
# Not covered: the full path in the address bar, Control Panel in My Computer, common tasks, Reset All Folders, File Types. The desktop:
# wexbuild-root/x11-desktop-click.sh.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/fopt-out}
export WINEPREFIX=${WINEPREFIX:-/root/fopt-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # own_x11_dir starts this script again from there
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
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
compare() { python3 - "$OUT/$1.png" "$OUT/$2.png" <<'PY'
import sys
try:
    from PIL import Image, ImageChops
    a, b = (Image.open(f).convert("RGB") for f in sys.argv[1:3])
    # the list with the names: right of the task pane, below the address bar, without the title
    box = (215, 125, a.width - 5, a.height - 32)
    sys.exit(4 if a.size != b.size else 3 if ImageChops.difference(a.crop(box), b.crop(box)).getbbox() else 0)
except Exception as e:
    print(e); sys.exit(5)
PY
}
changed() { compare "$1" "$2"; case $? in 3) pass "$3";; 0) bad "$3: the window looks the same ($1, $2)";; *) bad "$3: no comparison ($1, $2)";; esac; }
same() { compare "$1" "$2"; case $? in 0) pass "$3";; 3) bad "$3: the window differs ($1, $2)";; *) bad "$3: no comparison ($1, $2)";; esac; }

options() {     # options PAGE: open the dialog; click X Y in it
    (timeout 600 ./wine rundll32.exe "shell32.dll,Options_RunDLL" "$1" >/dev/null 2>&1 &)
    till 160 '[ "$(count "^Folder Options$")" = 1 ]' || quit "no Folder Options dialog"
    FWIN=$(windows "^Folder Options$" | tail -n1); sleep 1.5
}
click() { xdotool mousemove --window "$FWIN" "$1" "$2"; sleep 0.2; xdotool click 1; sleep 0.4; }
ok_button() { click 212 438; till 60 '[ "$(count "^Folder Options$")" = 0 ]' || quit "the dialog does not close"; sleep 1; }
row() { echo $((213 + 16 * $1)); }     # a line of the Advanced settings list, sorted by its text:
# 0 Files and Folders, 6 full path in the title bar, 8 Hidden files and folders, 9 Do not show, 10 Show, 11 extensions, 12 protected files
from_heading() { click 150 "$(row 8)"; for _ in $(seq "$1"); do xdotool key Down; sleep 0.05; done; xdotool key space; sleep 0.8; }
at() { xdotool mousemove --window "$EWIN" "$1" "$2"; sleep 0.3; }
title() { xdotool getwindowname "$EWIN" 2>/dev/null; }
is() { for _ in $(seq 24); do [ "$(title)" = "$1" ] && { pass "$2"; return; }; sleep 0.25; done; bad "$2: the window is $(title)"; }
stays() { sleep 1.5; [ "$(title)" = fopt-test ] && pass "$1" || bad "$1: the window is $(title)"; }
goback() { at 45 66; xdotool click 1; is "${1:-fopt-test}" "Back"; sleep 1.5; }
dblclick() { xdotool click --repeat 2 --delay 120 1; }

shot defaults
options 2; import -window "$FWIN" "$OUT/view-page.png"
click 327 398; ok_button                 # Restore Defaults
check_reg Hidden 0x2; check_reg HideFileExt 0x1; check_reg ShowSuperHidden 0x0
shot restored; same defaults restored "Restore Defaults is what a new user has"

options 2; click 150 "$(row 10)"; import -window "$FWIN" "$OUT/view-hidden.png"; ok_button
check_reg Hidden 0x1; check_reg ShowSuperHidden 0x0
shot hidden; changed restored hidden "the open window shows the hidden file"

options 2; from_heading 4; import -window root "$OUT/warning.png"
[ "$(count "^Warning$")" = 1 ] && pass "protected files: a warning" || bad "protected files: no warning"
xdotool key alt+n; sleep 0.8; ok_button; check_reg ShowSuperHidden 0x0
shot no; same hidden no "warning answered with No: nothing changes"
options 2; from_heading 4; xdotool key alt+y; sleep 0.8; import -window "$FWIN" "$OUT/view-super.png"; ok_button
check_reg ShowSuperHidden 0x1; check_reg Hidden 0x1
shot super; changed hidden super "the open window shows the system file"

options 2; from_heading 3; ok_button; check_reg HideFileExt 0x0
shot extensions; changed super extensions "the open window shows the extensions"

options 2; click 150 "$(row 9)"; click 291 438                      # Do not show, then Cancel
till 60 '[ "$(count "^Folder Options$")" = 0 ]' || quit "Cancel does not close the dialog"
check_reg Hidden 0x1; shot cancelled; same extensions cancelled "Cancel changes nothing"
options 2; click 327 398; ok_button
check_reg Hidden 0x2; check_reg HideFileExt 0x1; check_reg ShowSuperHidden 0x0
shot back; same defaults back "after Restore Defaults the open window is as before"

options 2; click 150 "$(row 6)"; ok_button; is 'C:\fopt-test' "full path in the title bar, at once"
at 290 155; dblclick; is 'C:\fopt-test\asub' "full path in the title bar, after going to a folder"; goback 'C:\fopt-test'
options 2; click 150 "$(row 6)"; ok_button; is fopt-test "the title is the folder's name again"

# the first item is the folder asub, in Tiles
# (an item that was clicked keeps the dotted rectangle in every picture)
at 290 155; xdotool click 1; sleep 1; at 500 380; xdotool click 1; shot unselected; at 290 155; xdotool click 1; stays "double click mode: one click only selects"
shot selected; changed unselected selected "the click selected the item"
at 290 155; dblclick; is asub "double click mode: a double click opens"; goback

options 0; import -window "$FWIN" "$OUT/general-page.png"; click 200 261; import -window "$FWIN" "$OUT/general-single.png"; ok_button
at 500 380; xdotool click 1; shot single; changed unselected single "single click mode: the names are underlined"
at 290 155; sleep 1.2; import -window "$EWIN" "$OUT/pointed.png"; changed single pointed "single click mode: pointing at an item selects it"
xdotool mousedown 1; stays "single click mode: pressing the button opens nothing"
xdotool mouseup 1; is asub "single click mode: releasing it opens"; goback
at 290 155; xdotool mousedown 1; sleep 0.3; for x in 296 310 330 360; do xdotool mousemove --window "$EWIN" $x 300; sleep 0.15; done
xdotool mouseup 1; stays "single click mode: a drag opens nothing"
at 500 380; xdotool click 1; at 290 155; xdotool keydown ctrl click 1 keyup ctrl; stays "single click mode: Ctrl and a click open nothing"

options 0; click 200 299; ok_button      # underline only when pointed at
at 500 380; xdotool click 1; shot hover0; same unselected hover0 "underline when pointed at: nothing is underlined"
at 290 155; import -window "$EWIN" "$OUT/hover1.png"; changed hover0 hover1 "underline when pointed at: the name pointed at is"

options 0; click 200 320; ok_button     # double click again
# Apply to All Folders: only with the folder window it was opened from, and with the view that has now
V='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\WineExplorer\FolderViews'
apply_all() { click 83 47; import -window "$FWIN" "$OUT/apply-$1.png"; click 122 148; sleep 0.6; }
options 2; apply_all none; [ "$(count "^Folder views$")" = 0 ] && pass "Apply to All Folders does nothing without a folder window" || bad "Apply to All Folders asks although no folder window opened the dialog"
click 291 438; till 60 '[ "$(count "^Folder Options$")" = 0 ]' || quit "Cancel does not close the dialog"
at 500 380; xdotool click 1; sleep 0.5; xdotool key alt+t; sleep 0.8; import -window root "$OUT/tools-menu.png"; xdotool key f
till 160 '[ "$(count "^Folder Options$")" = 1 ]' || quit "the Tools menu does not open Folder Options"
FWIN=$(windows "^Folder Options$" | tail -n1); sleep 1.5; apply_all caller
[ "$(count "^Folder views$")" = 1 ] && pass "Apply to All Folders asks" || bad "Apply to All Folders does not ask"
xdotool key alt+y; sleep 1; got=$(reg_get "$V" DefaultViewMode); [ "$got" = 0x6 ] && pass "it stores the window's view, Tiles" || bad "DefaultViewMode is ${got:-missing}, not 0x6"
ok_button

# Recycle Bin Properties: the two choices exclude each other, both ways
BIN='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket'
bin_sheet() {   # bin_sheet NAME X Y WANTED: a click there, OK, the registry
    (timeout 600 ./wine rundll32.exe "shell32.dll,Options_RunDLL" 1000 >/dev/null 2>&1 &)
    till 160 '[ "$(count "^Recycle Bin Properties$")" = 1 ]' || quit "no Recycle Bin Properties"
    FWIN=$(windows "^Recycle Bin Properties$" | tail -n1); sleep 1.5; click "$2" "$3"; import -window "$FWIN" "$OUT/bin-$1.png"
    xdotool key Return; till 60 '[ "$(count "^Recycle Bin Properties$")" = 0 ]' || quit "Recycle Bin Properties does not close"
    sleep 0.5; got=$(reg_get "$BIN" NukeOnDelete); [ "$got" = "$4" ] && pass "Recycle Bin Properties, $1: NukeOnDelete is $4" || bad "Recycle Bin Properties, $1: NukeOnDelete is ${got:-missing}, not $4"
}
bin_sheet off 160 240 0x1
bin_sheet on 160 172 0x0

options 0; click 180 199; click 200 320; ok_button     # each folder in its own window, double click
at 500 380; xdotool click 1; sleep 1; at 290 155; xdotool click --repeat 2 --delay 120 1
till 80 '[ "$(count "^asub$")" -ge 1 ]' && pass "own window: the folder opened in a new one" || bad "own window: no new window"
stays "own window: the first window stays where it is"
import -window root "$OUT/own-window.png"

[ "$FAIL" = 0 ] && { echo "PASS folder-options-check"; exit 0; }
echo "FAIL folder-options-check"; exit 1
