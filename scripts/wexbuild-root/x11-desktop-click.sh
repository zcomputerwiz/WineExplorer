#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-desktop-click.sh: the desktop's icons with Folder Options' "Single-click to open an item", without a VM: an icon opens when the
# button is released, not when it goes down and not after a drag; it stays where the user put it when a folder option changes; pointing at
# an icon selects it, but not while a menu is open: "Delete" there deletes the icon the menu was opened for. Then a deletion with the
# question and with the Recycle Bin off. Properties in the menu shows the file's page, also for a program, which must not start; a program that
# is opened starts in its own folder. The icon of the Recycle Bin says whether something is in it. At last Properties in the menus of the Start panel, for My Documents and for a program.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11deskclick-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11deskclick-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import x86_64-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -rf "$OUT/display" "$OUT"/*.png "$OUT/data"
x86_64-w64-mingw32-gcc -municode -o "$TOOLS/shell-setting.exe" "$SELF_DIR/../shell-setting.c" -lshell32 >"$OUT/build.log" 2>&1 || tool_failed shell-setting "$OUT/build.log"
x86_64-w64-mingw32-gcc -municode -mwindows -o "$TOOLS/start-mark.exe" "$SELF_DIR/../start-mark.c" >>"$OUT/build.log" 2>&1 || tool_failed start-mark "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
export XDG_DATA_HOME=$OUT/data   # the Recycle Bin of this test only
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
D=$(ls -d "$WINEPREFIX"/drive_c/users/"$(id -un)"/Desktop) || exit 2
mkdir -p "$D/ddd"; for f in aaa bbb ccc; do echo $f >"$D/$f.txt"; done; cp "$TOOLS/start-mark.exe" "$D/eee.exe"
MARK=$WINEPREFIX/drive_c/started.txt
timeout 30 ./server/wineserver -w
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; echo "FAIL x11 desktop click"; exit 1; }
sleep 5
# five special folders, then the files by name, 81 pixels apart in the first column; the program is the first of the second one
BIN=40x34+20+246 AAA="40 425" BBB="40 506" CCC="40 587" DDD="40 668" EEE="121 20"
region() { import -window root -crop "$1" +repage -depth 8 rgb:- | sha256sum; }     # region WxH+X+Y
opened() { xdotool search --onlyvisible --name '^ddd$' >/dev/null 2>&1; }
option() { lab_step "option-$1-$2" ./wine "Z:$TOOLS/shell-setting.exe" "$@"; sleep 1.5; }
away() { xdotool mousemove 900 600; sleep 0.5; }
import -window root "$OUT/start.png"; bin_empty=$(region $BIN)

away; xdotool mousemove $DDD click 1; sleep 3; opened && bad "double click mode: one click opened the folder" || ok "double click mode: one click opens nothing"
away; xdotool click 1; option single 1 confirm 0
close_folder() { xdotool search --onlyvisible --name '^ddd$' | while read -r w; do xdotool windowkill "$w"; done; sleep 2; opened && bad "the folder window does not close"; }
# a click first: how long the window takes here says how long "opens nothing" has to be watched
s=$SECONDS; xdotool mousemove $DDD; sleep 0.3; xdotool click 1; till 60 opened && ok "a click opens the folder" || bad "a click does not open the folder"
watch=$(((SECONDS - s) * 2 + 3)); import -window root "$OUT/opened.png"; close_folder
away; xdotool mousemove $DDD; sleep 0.3; xdotool mousedown 1; sleep $watch; opened && bad "pressing the button opened the folder" || ok "pressing the button opens nothing ($watch s)"
xdotool mouseup 1; till 60 opened && ok "releasing it opens the folder" || bad "releasing it does not open the folder"
close_folder

# to 500,300 and, with the same press, back to near its start: that is a drag, not a click
xdotool mousemove $CCC; sleep 0.3; xdotool mousedown 1; for p in "100 500" "300 400" "500 300"; do xdotool mousemove $p; sleep 0.2; done; xdotool mouseup 1; sleep 1
away; xdotool click 1; sleep 0.5; import -window root "$OUT/dragged.png"
empty=$(region 78x78+700+300)
[ "$(region 78x78+1+550)" != "$empty" ] && bad "the dragged icon is still in its cell" || ok "the icon was dragged away"
placed=$(region 81x81+460+262); [ "$placed" != "$(region 81x81+700+262)" ] && ok "it is at its new place" || bad "it is not at its new place"
option hidden 1; away; import -window root "$OUT/option.png"
[ "$(region 81x81+460+262)" = "$placed" ] && ok "a folder option changes: the icon stays there" || bad "a folder option changes: the icon moved"
option hidden 0; away
xdotool mousemove $DDD; sleep 0.3; xdotool mousedown 1; for p in "80 640" "200 600" "80 650" "$DDD"; do xdotool mousemove $p; sleep 0.2; done; xdotool mouseup 1; sleep $watch
opened && bad "an icon dragged away and back opened" || ok "an icon dragged away and back does not open"

away; xdotool click 1; before=$(region 81x81+0+405); xdotool mousemove $AAA; sleep 1.5; import -window root "$OUT/pointed.png"
[ "$(region 81x81+0+405)" != "$before" ] && ok "pointing at an icon selects it" || bad "pointing at an icon does not select it"

# Properties in the menu: the page of a file and of a program, and the program does not start
page() { xdotool search --onlyvisible --name "$1.*Properties|Properties.*$1" 2>/dev/null | head -1; }
for icon in "aaa $AAA" "eee $EEE"; do
    set -- $icon; away; xdotool click 1; xdotool mousemove $2 $3 click 3; sleep 0.7; xdotool key r
    till 40 '[ -n "$(page '$1')" ]' && ok "Properties in the menu shows the page of $1" || bad "Properties in the menu: no page of $1"
    import -window root "$OUT/properties-$1.png"; w=$(page $1); [ -z "$w" ] || { xdotool windowfocus "$w" 2>/dev/null; xdotool key --window "$w" Escape; xdotool key Escape; }
    till 20 '[ -z "$(page '$1')" ]' || bad "the page of $1 does not close"
done
[ ! -e "$MARK" ] && ok "Properties of a program does not start it" || bad "Properties of a program started it"
rm -f "$MARK"; away; xdotool click 1; xdotool mousemove $EEE; sleep 0.3; xdotool click 1; till 60 '[ -s "$MARK" ]'; sleep 1
[ "$(wc -l <"$MARK" 2>/dev/null)" = 1 ] && ok "a click starts the program once" || bad "a click on the program: $(wc -l <"$MARK" 2>/dev/null) starts"
tr -d '\r' <"$MARK" 2>/dev/null | grep -qi 'desktop$' && ok "it starts in its own folder" || bad "it starts in $(cat "$MARK" 2>/dev/null)"

# the menu of aaa, and before a choice the pointer rests on bbb, left of the menu
away; xdotool click 1; xdotool mousemove $AAA click 3; sleep 0.2; xdotool mousemove 30 500; sleep 2; import -window root "$OUT/menu.png"
xdotool key d; till 20 '[ ! -e "$D/aaa.txt" ]'; sleep 1; import -window root "$OUT/deleted.png"
[ ! -e "$D/aaa.txt" ] && ok "Delete in the menu deletes the icon it was opened for" || bad "Delete in the menu: aaa.txt is still there"
[ -e "$D/bbb.txt" ] && ok "and not the one under the pointer" || bad "Delete in the menu took bbb.txt, the icon under the pointer"
[ -e "$D/ccc.txt" ] && [ -d "$D/ddd" ] && [ -e "$D/eee.exe" ] && ok "and nothing else" || bad "another icon is gone"
[ -e "$XDG_DATA_HOME/Trash/files/aaa.txt" ] && ok "it is in the Recycle Bin, without a question" || bad "aaa.txt is not in the Recycle Bin"
[ "$(region 81x81+460+262)" = "$placed" ] && ok "the dragged icon stays after a deletion" || bad "the dragged icon moved after a deletion"

# the bin's icon follows, also when another program puts files in or takes them out
bin_is() { till 12 '[ "$(region '$BIN')" '"$1"' "$bin_empty" ]'; }
away; bin_is != && ok "the icon of the Recycle Bin is the full one" || bad "the icon of the Recycle Bin is still the empty one"
import -window root "$OUT/bin-full.png"; rm -f "$XDG_DATA_HOME"/Trash/files/* "$XDG_DATA_HOME"/Trash/info/*
bin_is = && ok "another program empties the bin: the empty icon" || bad "another program empties the bin: still the full icon"
echo zzz >"$XDG_DATA_HOME/Trash/files/zzz"; printf '[Trash Info]\nPath=/tmp/zzz\nDeletionDate=2026-12-31T12:00:00\n' >"$XDG_DATA_HOME/Trash/info/zzz.trashinfo"
bin_is != && ok "another program deletes a file: the full icon" || bad "another program deletes a file: still the empty icon"

# "Do not move files to the Recycle Bin", with the question
lab_step reg-nuke ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket' /v NukeOnDelete /t REG_DWORD /d 1 /f
option confirm 1
question() { xdotool search --onlyvisible --name '^Confirm' >/dev/null 2>&1; }
for answer in n y; do
    away; xdotool click 1; xdotool mousemove $BBB click 3; sleep 0.7; xdotool key d
    till 20 question && ok "bin off: a question before the deletion" || bad "bin off: no question"
    import -window root "$OUT/question-$answer.png"; xdotool key alt+$answer; till 20 '! question'; sleep 1
    if [ $answer = n ]; then [ -e "$D/bbb.txt" ] && ok "bin off, No: the file stays" || bad "bin off, No: the file is gone"
    else [ ! -e "$D/bbb.txt" ] && ok "bin off, Yes: the file is gone" || bad "bin off, Yes: the file is still there"; fi
done
[ ! -e "$XDG_DATA_HOME/Trash/files/bbb.txt" ] && ok "and not in the Recycle Bin" || bad "bbb.txt is in the Recycle Bin"
[ -e "$D/ccc.txt" ] && [ -d "$D/ddd" ] && ok "nothing else was deleted" || bad "another icon is gone"
opened && bad "the folder is open at the end" || ok "nothing was opened late"

# Properties in the menus of the Start panel: the page comes, and nothing starts
lab_step reg-panel ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v Start_Style /t REG_DWORD /d 1 /f
started() { ./wine tasklist 2>/dev/null | tr -d '\r' | grep -ic '^notepad'; }
for item in "Documents 262 411" "Notepad 70 535"; do
    set -- $item; away; xdotool click 1; sleep 0.5; xdotool mousemove 25 785 click 1; sleep 2; xdotool mousemove $2 $3; sleep 0.5; xdotool click 3; sleep 1
    import -window root "$OUT/panel-$1.png"; xdotool key r
    till 40 '[ -n "$(page '$1')" ]' && ok "Properties in the Start panel shows the page of $1" || bad "Properties in the Start panel: no page of $1"
    sleep 1; import -window root "$OUT/panel-properties-$1.png"; w=$(page $1); [ -z "$w" ] || { xdotool windowfocus "$w" 2>/dev/null; xdotool key Escape; }
    till 20 '[ -z "$(page '$1')" ]' || bad "the page of $1 does not close"
done
[ "$(started)" = 0 ] && ok "and does not start the program" || bad "Properties in the Start panel started the program"

[ $RC = 0 ] && { echo "PASS x11 desktop click"; exit 0; }
echo "FAIL x11 desktop click"; exit 1
