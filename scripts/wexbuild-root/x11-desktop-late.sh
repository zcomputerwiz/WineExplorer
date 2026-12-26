#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-desktop-late.sh: the places of the desktop's icons when a folder of the desktop is read late (docs/UI_BLOCKING.md), without a VM.
# 1. The user's Desktop cannot be read when the shell starts, as on a share that is not there:
#    - the special icons and the files of the Public Desktop are shown, and none of them gets the cell of a file that is not listed
#    - an icon is dragged meanwhile, which stores all places: those of the files not listed stay stored
#    - when the folder is back (F5), its files come to their stored places, and nobody else has moved
#    Then it goes while the shell runs, with nothing or an empty folder in its place (a share that is unmounted), and comes back: an
#    icon dragged meanwhile takes no place from its files.
# 2. It hangs when the shell starts (scripts/ui-freeze-preload.c holds it at one entry; the Public Desktop waits too, Wine lists folders
#    under one lock): the taskbar is there, and when the folder answers all icons come to their places by themselves.
# 3. With large icons (Display Properties, 48 pixels) the cells grow and the order of the icons stays.
# 4. Shortcuts on the desktop point to a folder and to a program that do not answer when the shell starts:
#    - the taskbar is there
#    - within 2 seconds the other files are there with their own pictures, and the dead shortcuts with a general one (B389)
#    - a shortcut that is made meanwhile gets its own picture (shell32's lock for its pictures must not be held by the dead program)
#    - when they answer, their pictures come by themselves; a drag goes on and a menu stays open meanwhile
#    - F5 while they hang again leaves every picture as it is
# 5. A first logon while the Desktop hangs: the taskbar is there. (The shell makes "My Pictures" and the like then, on its own thread;
#    Wine must not list all folders under one lock, B383.)
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11late-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11late-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import convert gcc x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -rf "$OUT/display" "$OUT"/*.png "$OUT/gate" "$OUT/stalls.log" "$OUT/shell.log"
gcc -Wall -fPIC -shared -o "$OUT/preload.so" "$SELF_DIR/../ui-freeze-preload.c" -ldl >"$OUT/build.log" 2>&1 || tool_failed ui-freeze-preload "$OUT/build.log"
x86_64-w64-mingw32-gcc -municode -o "$OUT/probe.exe" "$SELF_DIR/../ui-freeze-probe.c" -lole32 -luuid -lgdi32 >"$OUT/build.log" 2>&1 ||
    tool_failed ui-freeze-probe "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { rm -f "$OUT/gate"; ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0; SHOTS=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }

new_prefix() {
    lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
    lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
    lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
}
new_prefix
ME=$(id -un)
D=$WINEPREFIX/drive_c/users/$ME/Desktop; P=$WINEPREFIX/drive_c/users/Public/Desktop
mkdir -p "$P"
KEY='HKCU\Software\WineExplorer\Desktop\ItemPositions'
place() { lab_step "place-$1" ./wine reg add "$KEY" /v "$1" /t REG_SZ /d "$2" /f; }
A="c:\\users\\$ME\\desktop\\late-a.txt"; B="c:\\users\\$ME\\desktop\\late-b.txt"
timeout 30 ./server/wineserver -w

# the cell at column, row: is there an icon? (the background has one colour)
drawn() { [ "$(import -window root -crop "81x81+$((81 * $1))+$((81 * $2))" +repage -format %k info:-)" -gt 1 ]; }
cell() { import -window root -crop "81x81+$((81 * $1))+$((81 * $2))" +repage -depth 8 rgb:- | sha256sum | cut -c1-16; }
stored() { ./wine reg query "$KEY" /v "$1" 2>/dev/null | tr -d '\r' | awk '/REG_SZ/ { print $NF }'; }
away() { xdotool mousemove 900 500; sleep 0.3; }
# how many colours the place of the Start button has: 1 without a taskbar
start_button() { import -window root -crop 60x24+0+775 +repage -format %k info:-; }
# start_shell [HELD [quick]]: with what hangs while the gate is there; quick: without waiting for the pictures
start_shell() {
    (LD_PRELOAD="$OUT/preload.so" WEX_FREEZE_PATH=$(realpath -m "${1:-$D/zz-hold}") WEX_FREEZE_GATE="$OUT/gate" WEX_FREEZE_LOG="$OUT/stalls.log" \
        timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    # the Start button is drawn (the desktop's own window is there earlier)
    till 240 '[ "$(start_button)" -gt 3 ]' || { bad "no taskbar"; return 1; }
    [ "$2" = quick ] || { sleep 4; away; }
}
# the old windows can stay on the screen for a moment after the server has gone
stop_shell() { ./server/wineserver -k; timeout 30 ./server/wineserver -w; till 40 '[ "$(start_button)" = 1 ]' || bad "the old taskbar stays"; sleep 1; }

# the first start makes the folders of a first logon ("My Pictures" and the like), which reads folders on the shell's own thread
start_shell || { echo "FAIL x11 desktop-late"; exit 1; }
stop_shell
echo a >"$D/late-a.txt"; echo b >"$D/late-b.txt"; echo p >"$P/public.txt"
# late-a belongs to the first cell after the five special folders, where a new icon would go; late-b far away
place Grid 81,81; place "$A" 0,405; place "$B" 486,324
timeout 30 ./server/wineserver -w

mv "$D" "$D.away"; : >"$D"   # a file in the folder's place: an error, not an empty folder
start_shell
import -window root "$OUT/unread.png"
drawn 0 0 && drawn 0 4 && ! drawn 6 4 && ok "the special icons are there, the user's files not" || bad "wrong icons while the folder cannot be read"
! drawn 0 5 && drawn 0 6 && ok "the public file leaves the cell of the file that is not there" || bad "the public file is in another one's cell"
public=$(cell 0 6)

# My Documents to column 9, row 2: every place is stored
xdotool mousemove 40 25 mousedown 1; sleep 0.2; xdotool mousemove 400 100; sleep 0.1; xdotool mousemove 769 187; sleep 0.2; xdotool mouseup 1; sleep 0.5; away
import -window root "$OUT/dragged.png"
drawn 9 2 && ! drawn 0 0 && ok "an icon can be dragged meanwhile" || bad "the drag did nothing"
[ "$(stored "$A") $(stored "$B")" = "0,405 486,324" ] && ok "the places of the files not listed stay stored" ||
    bad "stored now: '$(stored "$A")' and '$(stored "$B")'"

rm "$D"; mv "$D.away" "$D"
away; xdotool click 1; sleep 0.3; xdotool key F5
till 40 'drawn 6 4'; sleep 1; import -window root "$OUT/there.png"
drawn 0 5 && drawn 6 4 && ok "the files come to their stored places" || bad "the files are not at their stored places"
[ "$(cell 0 6)" = "$public" ] && drawn 9 2 && ! drawn 0 0 && ok "and nobody else has moved" || bad "another icon has moved"

all() { local c; for c in "0 5" "6 4" "0 6" "9 2"; do cell $c; done; }
# drag FROM TO: the icon at column, row
drag() { local x1=$((81 * ${1% *} + 40)) y1=$((81 * ${1#* } + 25)) x2=$((81 * ${2% *} + 40)) y2=$((81 * ${2#* } + 25))
    xdotool mousemove $x1 $y1 mousedown 1; sleep 0.2; xdotool mousemove 600 400; sleep 0.1; xdotool mousemove $x2 $y2; sleep 0.2; xdotool mouseup 1
    sleep 0.5; away; }
away; xdotool click 1; sleep 0.5; before=$(all)
from="0 1" to="11 1"   # My Computer goes there, and back in the second round
for place in nothing "an empty folder"; do
    mv "$D" "$D.away"; [ "$place" = nothing ] || mkdir "$D"
    xdotool key F5; till 40 '! drawn 6 4'; sleep 1; import -window root "$OUT/gone-${place##* }.png"
    ! drawn 6 4 && ! drawn 0 5 && drawn 0 6 && ok "$place in the Desktop's place: its files are gone" || bad "$place in the Desktop's place: its files are still shown"
    drag "$from" "$to"
    drawn $to && ! drawn $from && [ "$(stored "$A") $(stored "$B")" = "0,405 486,324" ] && ok "an icon is dragged, its files keep their stored places" ||
        bad "stored after the drag: '$(stored "$A")' and '$(stored "$B")'"
    [ "$place" = nothing ] && [ -e "$D" ] && bad "somebody has made the folder again"
    # a folder that was missing is watched again by itself, after 5 seconds at the most; an empty one in its place needs F5
    rmdir "$D" 2>/dev/null; mv "$D.away" "$D"; [ "$place" = nothing ] || { xdotool click 1; sleep 0.3; xdotool key F5; }
    till 60 'drawn 6 4'; sleep 1
    import -window root "$OUT/back-${place##* }.png"
    [ "$(all)" = "$before" ] && drawn $to && ok "it is back, and every icon is where it was" || bad "an icon is elsewhere after the folder is back"
    from="11 1" to="0 1"
done
# a file that is really deleted does lose its place
rm "$D/late-b.txt"; xdotool key F5; sleep 1.5
drag "0 1" "11 1"; drag "11 1" "0 1"
[ -z "$(stored "$B")" ] && ok "a deleted file loses its place" || bad "a deleted file keeps its place: $(stored "$B")"
# nor does the last file of the Public Desktop keep its place: an empty one is not taken for missing
Q="c:\\users\\public\\desktop\\public.txt"
[ "$(stored "$Q")" = 0,486 ] || bad "the public file's place is $(stored "$Q")"
rm "$P/public.txt"; xdotool key F5; sleep 1.5; drag "0 1" "11 1"; drag "11 1" "0 1"
[ -z "$(stored "$Q")" ] && ok "nor does the last file of the Public Desktop keep its place" || bad "the Public Desktop's last file keeps its place: $(stored "$Q")"
place "$Q" 0,486; echo p >"$P/public.txt"; till 40 'drawn 0 6' || bad "the public file does not come back to its place"
place "$B" 486,324; echo b >"$D/late-b.txt"; away; xdotool click 1; sleep 0.3; xdotool key F5
till 40 'drawn 6 4' || bad "a new file does not come to its stored place"
sleep 1; before=$(all)
stop_shell
mkdir "$D/zz-hold"; touch "$OUT/gate"
start_shell
import -window root "$OUT/held.png"
grep -q zz-hold "$OUT/stalls.log" 2>/dev/null && drawn 9 2 && ! drawn 6 4 && ok "the taskbar and the special icons are there while the folder hangs" ||
    bad "wrong icons while the folder hangs"
rm "$OUT/gate"
till 40 'drawn 6 4'; sleep 1; import -window root "$OUT/again.png"
[ "$(all)" = "$before" ] && ok "when it answers all icons come to their places" || bad "something is elsewhere"
drawn 0 0 && ok "the folder without a place takes the first free cell" || bad "the folder without a place is not in the first free cell"

# large icons: 97 pixels a cell; the shell looks at its registry when it refreshes
lab_step large ./wine reg add 'HKCU\Control Panel\Desktop\WindowMetrics' /v "Shell Icon Size" /t REG_SZ /d 48 /f
xdotool mousemove 900 500 click 1; sleep 0.3; xdotool key F5; sleep 3; import -window root "$OUT/large.png"
big() { [ "$(import -window root -crop "97x97+$((97 * $1))+$((97 * $2))" +repage -format %k info:-)" -gt 1 ]; }
big 0 5 && big 6 4 && big 0 6 && big 9 2 && ! big 5 4 && ok "with large icons the cells grow and the order stays" || bad "large icons are in the wrong cells"
[ "$(stored Grid) $(stored "$B")" = "97,97 582,388" ] && ok "their places are stored in the new measure" || bad "stored: $(stored Grid), $(stored "$B")"

# shortcuts to a folder and a program that do not answer; small icons again, and places of their own
stop_shell
rm "$D/late-b.txt" "$P/public.txt"
lab_step small ./wine reg add 'HKCU\Control Panel\Desktop\WindowMetrics' /v "Shell Icon Size" /t REG_SZ /d 32 /f
lab_step places ./wine reg delete "$KEY" /f
mkdir -p "$OUT/stalled/target"; cp "$WINEPREFIX/drive_c/windows/notepad.exe" "$OUT/stalled/program.exe"
Z="Z:${OUT//\//\\}\\stalled"
link() { lab_step "link-$1" ./wine "$OUT/probe.exe" link "C:\\users\\$ME\\Desktop\\$1.lnk" "$2" "${3:-$2}"; }
link good 'C:\windows\regedit.exe'; link new 'C:\windows\system32\taskmgr.exe'
link deadfolder "$Z\\target" folder; link deadprogram "$Z\\program.exe"
for i in 1 2 3 4 5; do cp "$D/deadfolder.lnk" "$D/more$i.lnk"; done
# the toolbar asks for its picture too, on a thread of its own
Q="$WINEPREFIX/drive_c/users/$ME/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch"
mkdir -p "$Q"; cp "$D/deadprogram.lnk" "$Q/dead.lnk"
n=5; place Grid 81,81
for i in good new deadfolder deadprogram; do place "c:\\users\\$ME\\desktop\\$i.lnk" $((81 * n++)),0; done
place "$A" 405,324; timeout 30 ./server/wineserver -w
# what everything looks like when all answer
start_shell "$OUT/stalled"; import -window root "$OUT/link-all.png"
good=$(cell 5 0) new=$(cell 6 0) folder=$(cell 7 0) program=$(cell 8 0) text=$(cell 5 4)
# the upper part of a cell is the picture alone
picture() { import -window root -crop "81x40+$((81 * $1))+$((81 * $2))" +repage -depth 8 rgb:- | sha256sum | cut -c1-16; }
[ "$({ picture 5 0; picture 6 0; picture 7 0; picture 8 0; } | sort -u | wc -l)" = 4 ] && ok "four shortcuts have four pictures" ||
    bad "the shortcuts look alike when everything answers"
stop_shell
mv "$D/new.lnk" "$OUT/new.lnk"
: >"$OUT/stalls.log"; touch "$OUT/gate"
if start_shell "$OUT/stalled" quick; then
    began=$(date +%s%N)
    # one picture of the screen, judged afterwards: each takes a while
    sleep 1.2; import -window root "$OUT/link-held.png"; ms=$((($(date +%s%N) - began) / 1000000))
    shot() { convert "$OUT/link-held.png" -crop "81x81+$((81 * $1))+$((81 * $2))" +repage -depth 8 rgb:- | sha256sum | cut -c1-16; }
    [ "$(shot 5 0) $(shot 5 4)" = "$good $text" ] && [ $ms -lt 2000 ] && drawn 0 0 && drawn 0 4 &&
        ok "the files beside dead shortcuts are there with their own pictures ($ms ms after the taskbar)" ||
        bad "the files beside dead shortcuts after $ms ms (held: $(head -3 "$OUT/stalls.log" | tr '\n' ';'))"
    grep -q '/stalled/' "$OUT/stalls.log" && drawn 7 0 && drawn 8 0 && [ "$(cell 7 0)" != "$folder" ] && [ "$(cell 8 0)" != "$program" ] &&
        ok "the dead shortcuts have a general picture" || bad "the dead shortcuts' pictures while nothing answers"
    # the text to column 10, row 2, with a stop on the way while the dead ones answer
    mv "$OUT/new.lnk" "$D/new.lnk"
    till 20 '[ "$(cell 6 0)" = "$new" ]' && ok "a shortcut made meanwhile gets its own picture" || bad "a shortcut made meanwhile has no picture of its own"
    n=$(awk '{ print $1 }' "$OUT/stalls.log" | sort -u | wc -l)
    [ $n -le 2 ] && ok "seven shortcuts on the desktop and one in Quick Launch to one dead place hold $n thread(s)" ||
        bad "seven shortcuts on the desktop and one in Quick Launch to one dead place hold $n threads"
    xdotool mousemove 445 349 mousedown 1; sleep 0.2; xdotool mousemove 600 400; sleep 0.3
    rm "$OUT/gate"
    till 20 '[ "$(cell 7 0) $(cell 8 0)" = "$folder $program" ]' && ok "their own pictures come when they answer" || bad "the pictures do not come when the targets answer"
    xdotool mousemove 850 187; sleep 0.2; xdotool mouseup 1; sleep 0.5; away; xdotool click 1; sleep 0.5; away
    [ "$(cell 10 2)" = "$text" ] && ! drawn 5 4 && ok "a drag goes on meanwhile" || bad "the drag ended when the pictures came"
    touch "$OUT/gate"; : >"$OUT/stalls.log"
    xdotool key F5; till 20 'grep -q /stalled/ "$OUT/stalls.log"' || bad "F5 does not ask for the pictures again"
    sleep 1.5; import -window root "$OUT/link-again.png"
    [ "$(cell 5 0) $(cell 6 0) $(cell 7 0) $(cell 8 0)" = "$good $new $folder $program" ] && ok "F5 while they hang leaves the pictures" || bad "F5 while they hang changes a picture"
    # a menu over the free part of the desktop
    region() { import -window root -crop 500x400+600+300 +repage -depth 8 rgb:- | sha256sum; }
    none=$(region); xdotool mousemove 700 400 click 3; sleep 1; menu=$(region)
    rm "$OUT/gate"; sleep 2.5; import -window root "$OUT/link-menu.png"
    [ "$menu" != "$none" ] && [ "$(region)" = "$menu" ] && ok "a menu stays open when pictures come" || bad "the menu when pictures come"
    xdotool key Escape; sleep 0.3
fi
rm -f "$OUT/gate"; stop_shell

# a first logon with a Desktop that hangs
rm -rf "${WINEPREFIX:?}"; new_prefix
mkdir -p "$D/zz-hold"; timeout 30 ./server/wineserver -w
: >"$OUT/stalls.log"; touch "$OUT/gate"
if start_shell; then
    import -window root "$OUT/first-held.png"
    grep -q zz-hold "$OUT/stalls.log" && drawn 0 0 && drawn 0 4 && ! drawn 0 5 && ok "a first logon has the taskbar and the special icons while the Desktop hangs" ||
        bad "wrong icons in a first logon while the Desktop hangs"
    rm "$OUT/gate"
    till 40 'drawn 0 5' && ok "and its folder when it answers" || bad "the folder does not come after a first logon"
fi

[ $RC = 0 ] && { echo "PASS x11 desktop-late"; exit 0; }
echo "FAIL x11 desktop-late"; exit 1
