#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-desktop-drag.sh: files dragged with the mouse from a folder window to the desktop and back, onto a folder and the Recycle Bin there,
# with Ctrl, Shift and both, several at once, given up with Esc, with the right button and its menu, from a program with a data object of
# its own (BITS=32: a 32-bit one), to a place that cannot be written; and the desktop's own icons moved about, one and several. The
# desktop has to answer while a question of a copy is open.
# W: the Wine build under test. OUT, WINEPREFIX. DPI: 96 or another. WAYLAND=1: in the Wayland session (COMP, WEXCOMP_SRC). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11deskdrag-out}; export WINEPREFIX=${WINEPREFIX:-/root/x11deskdrag-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd); TOOLS=${TOOLS:-$OUT/tools}
. "$SELF_DIR/lib-lab-tools.sh"; . "$SELF_DIR/lib-session.sh"
own_x11_dir "$@"
mkdir -p "$OUT" "$TOOLS"; unset WAYLAND_DISPLAY DISPLAY; session_tools
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
$CC -O2 -municode -o "$TOOLS/source.exe" "$SELF_DIR/../desktop-drag-probe.c" -lole32 -luuid >"$OUT/build.log" 2>&1 || tool_failed source "$OUT/build.log"
x86_64-w64-mingw32-gcc -O2 -municode -o "$TOOLS/drag.exe" "$SELF_DIR/../desktop-drag-probe.c" -lole32 -luuid >"$OUT/build.log" 2>&1 || tool_failed drag "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
export XDG_DATA_HOME=$OUT/data   # the Recycle Bin of this test only
RC=0
DPI=${DPI:-96}
px() { local i; for i in "$@"; do echo -n "$(((i * DPI + 48) / 96)) "; done; }    # measures for 96 DPI at the DPI in use
WIDTH=$((1280 * DPI / 96)) HEIGHT=$((800 * DPI / 96)) C=$(((81 * DPI + 48) / 96))
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
check() { local text=$1; shift; "$@" >/dev/null 2>&1 && ok "$text" || bad "$text"; }
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
probe() { timeout 30 ./wine "Z:$TOOLS/drag.exe" "$@" 2>/dev/null | tr -d '\r'; }

# button 3 and held keys, which lib-session.sh has not
if [ "$WAYLAND" = 1 ]; then
    down() { [ "$1" = 3 ] && echo rdown >&7 || echo down >&7; }
    up() { [ "$1" = 3 ] && echo rup >&7 || echo up >&7; }
    hold() { WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" $(for k in "$@"; do [ $k = ctrl ] && echo d29 || echo d42; done) s60000 >/dev/null 2>&1 & HELD=$!; }
    release() { kill $HELD; wait $HELD 2>/dev/null; }
    undo() { WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" d29 s30 d44 s30 u44 s30 u29 s50 >/dev/null 2>&1; }
else
    down() { xdotool mousedown $1; }; up() { xdotool mouseup $1; }
    hold() { HELD=$*; for k in "$@"; do xdotool keydown $k; done; }
    release() { for k in $HELD; do xdotool keyup $k; done; }
    undo() { xdotool key ctrl+z; }
fi
# drag X Y X Y [BUTTON [KEY...]]: the keys go down on the way, as people do it, and up after the button
move() { xdotool mousemove $1 $2; }
drag_to() {
    local i; [ -n "$4" ] || { bad "no place to drag from or to: $*"; return; }
    move $1 $2; sleep 0.4; down ${5:-1}; sleep 0.3
    for i in 1 2 3 4 5 6 7 8; do move $(($1 + ($3 - $1) * i / 8)) $(($2 + ($4 - $2) * i / 8)); sleep 0.08; done; sleep 0.3
}
drag() {
    drag_to "$@"
    if [ $# -gt 5 ]; then hold "${@:6}"; sleep 0.4; fi
    [ -n "$SHOT" ] && import -window root "$OUT/$SHOT.png"
    up ${5:-1}; sleep 0.4; if [ $# -gt 5 ]; then release; fi; sleep 1.2
}

session_start $WIDTH $HEIGHT; cd "$W" || exit 2
trap './server/wineserver -k; session_stop' EXIT
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d $(session_driver) /f
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
lab_step dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $DPI /f
D=$(ls -d "$WINEPREFIX"/drive_c/users/"$(id -un)"/Desktop) || exit 2
S=$WINEPREFIX/drive_c/drag; mkdir -p "$D/box" "$S/box"; for i in a b c d; do echo "$i of the window" >"$S/$i.txt"; done
for i in m n; do echo "$i of the desktop" >"$D/$i.txt"; done
# where the icons are, in cells of 81 pixels at 96 DPI
KEY='HKCU\Software\WineExplorer\Desktop\ItemPositions' DW="c:\\users\\$(id -un)\\desktop"
{ printf 'Windows Registry Editor Version 5.00\r\n\r\n[HKEY_CURRENT_USER\\Software\\WineExplorer\\Desktop\\ItemPositions]\r\n"Grid"="%d,%d"\r\n' $C $C
  while read -r name col row; do printf '"%s"="%d,%d"\r\n' "${name//\\/\\\\}" $((col * C)) $((row * C)); done <<EOF
$DW\\box 10 1
$DW\\m.txt 10 3
$DW\\n.txt 10 4
$DW\\closed 10 8
$DW\\prog.exe 12 6
{645FF040-5081-101B-9F08-00AA002F954E} 12 1
{20D04FE0-3AEA-1069-A2D8-08002B30309D} 12 3
EOF
} >"$OUT/places.reg"
lab_step places ./wine reg import "Z:$OUT/places.reg"
# a folder on another drive that cannot be written
cp "$TOOLS/drag.exe" "$D/prog.exe"; mkdir -p "$OUT/far" "$OUT/ro"; ln -sfn "$OUT/ro" "$D/closed"; mount -t tmpfs -o ro none "$OUT/ro"
timeout 30 ./server/wineserver -w
session_shell $WIDTH $HEIGHT; sleep 4      # alone: two programs at once on a new server can leave one without the shared data (BINT-185)
till 120 'probe alive >/dev/null; [ "$(probe alive | grep -c " answers")" = 2 ]' || { bad "no desktop"; exit 1; }
sleep 5; (timeout 900 ./wine explorer.exe 'C:\drag' >"$OUT/folder.log" 2>&1 &); sleep 6
import -window root "$OUT/start.png"
cell() { echo $(($1 * C + $(px 40))) $(($2 * C + $(px 20))); }                       # the middle of the picture in that cell
item() { probe item $1; }                                                  # that of an item of the folder window
place() { ./wine reg query "$KEY" /v "$DW\\$1" 2>/dev/null | tr -d '\r' | awk -v c=$C '/REG_SZ/ { split($NF, p, ","); print p[1] / c, p[2] / c }'; }
text() { cat "$1" 2>/dev/null; }
is() { [ "$(text "$1")" = "$2" ]; }
trash() { ls "$XDG_DATA_HOME/Trash/files" 2>/dev/null; }
put() { for i in "$@"; do [ -e "$S/$i.txt" ] || echo "$i of the window" >"$S/$i.txt"; done; sleep 2; }
no_dialogs() { local d; d=$(probe dialogs); [ -z "$d" ] || { bad "a dialog is open: $d"; probe press 2; sleep 1; }; }
BOX=$(cell 10 1) BIN=$(cell 12 1) COMPUTER=$(cell 12 3) CLOSED=$(cell 10 8)

# ONLY=menu: from the right button on
if [ "$ONLY" != menu ]; then
# from the folder window
drag $(item a) $(cell 14 2)
check "a file dropped on the desktop is moved there" eval '[ ! -e "$S/a.txt" ] && is "$D/a.txt" "a of the window"'
[ "$(place a.txt)" = "14 2" ] && ok "its icon is where the mouse was" || bad "its icon is not where the mouse was: $(place a.txt)"
drag $(item b) $(cell 14 3) 1 ctrl
check "with Ctrl it is copied" eval 'is "$S/b.txt" "b of the window" && is "$D/b.txt" "b of the window"'
drag $(item c) $(cell 14 4) 1 ctrl shift
check "with Ctrl and Shift a shortcut is made" eval '[ -e "$D/Shortcut to c.lnk" ] && [ -e "$S/c.txt" ] && [ ! -e "$D/c.txt" ]'
[ "$(place "Shortcut to c.lnk")" = "14 4" ] && ok "its icon is there, too" || bad "the shortcut's icon is at $(place "Shortcut to c.lnk")"
drag_to $(item d) $(cell 14 5); xdotool key Escape; sleep 0.3; up 1; sleep 1
check "Esc gives it up" eval '[ -e "$S/d.txt" ] && [ ! -e "$D/d.txt" ]'
drag $(item d) $BOX
check "a folder on the desktop takes a file" eval '[ ! -e "$S/d.txt" ] && is "$D/box/d.txt" "d of the window"'
put d; drag $(item d) $BIN
check "the Recycle Bin takes a file" eval '[ ! -e "$S/d.txt" ] && trash | grep -q "^d.txt"'
no_dialogs
put d; SHOT=nodrop drag $(item d) $COMPUTER
check "My Computer takes none" test -e "$S/d.txt"
drag $(px 750 600) $(px 750 601); echo gone >"$S/gone.txt"; sleep 2; drag $(item gone) $BIN 1 shift
check "with Shift it is gone for good" eval '[ ! -e "$S/gone.txt" ] && ! trash | grep "^gone"'
no_dialogs
rm -f "${D:?}"/{a,b,c,d}.txt "${D:?}/Shortcut to c.lnk"; put a b c d
# the four files are below each other, in the order they came in; the marquee begins beside the last one
ys=$(for i in a b c d; do item $i | cut -d' ' -f2; done | sort -n); first=$(head -1 <<<"$ys") last=$(tail -1 <<<"$ys")
drag $(px 440) $((last + $(px 15))) $(px 260) $((first - $(px 5))); grab=$(for i in a b c d; do read -r x y < <(item $i); [ "$y" = "$first" ] && echo $i; done)
drag $(item $grab) $(cell 13 3)
check "four selected files are dropped together" eval '[ -e "$D/a.txt" ] && [ -e "$D/b.txt" ] && [ -e "$D/c.txt" ] && [ -e "$D/d.txt" ]'
p=$(for i in a b c d; do place $i.txt; done | sort | tr '\n' ','); [ "$p" = "13 3,13 4,13 5,13 6," ] && [ "$(place $grab.txt)" = "13 3" ] && ok "they lie below each other as in the window, the dragged one at the mouse" || bad "their icons lie at $p, $grab at $(place $grab.txt)"
import -window root "$OUT/several.png"
# a document is as good as an empty place, a program is not
put e; echo f >"$S/f.txt"; sleep 3
drag $(item e) $(cell 13 4)
[ ! -e "$S/e.txt" ] && [ -e "$D/e.txt" ] && ok "a file dropped on a document's icon goes to the desktop, to $(place e.txt)" || bad "a file dropped on a document's icon stays where it was"
p=$(for i in a b c d e; do place $i.txt; done | sort -u | wc -l); [ "$p" = 5 ] && ok "beside it, not on it" || bad "two icons share a cell"
SHOT=program drag $(item f) $(cell 12 6)
check "a program's icon does not take one, nor does the folder" eval '[ -e "$S/f.txt" ] && [ ! -e "$D/f.txt" ]'
drag $(cell $(place e.txt)) $(item f)
check "a document in the folder window passes it to its folder" eval '[ -e "$S/e.txt" ] && [ ! -e "$D/e.txt" ]'
at=$(item box); import -window root "$OUT/box-before.png"; SHOT=box-marked drag $(item e) $at
check "a folder there takes it" test -e "$S/box/e.txt"
# its name, right of the picture, has another background meanwhile
color() { python3 -c 'import sys; from PIL import Image; print(Image.open(sys.argv[1]).convert("RGB").getpixel((int(sys.argv[2]) + int(sys.argv[4]), int(sys.argv[3]) - 5)))' "$@"; }
[ "$(color "$OUT/box-before.png" $at $(px 30))" != "$(color "$OUT/box-marked.png" $at $(px 30))" ] && ok "and is marked" || bad "the folder that would take it is not marked"
rm -f "${S:?}/f.txt"; sleep 2

# from the desktop
drag $(cell 10 3) $(px 420 420)
check "a file of the desktop is moved into the folder window" eval '[ ! -e "$D/m.txt" ] && is "$S/m.txt" "m of the desktop"'
drag $(cell 10 4) $BOX
check "and onto a folder of the desktop" eval '[ ! -e "$D/n.txt" ] && is "$D/box/n.txt" "n of the desktop"'
echo m >"$D/m.txt"; echo n >"$D/n.txt"; sleep 3
drag $(cell $(place m.txt)) $(cell 9 6); drag $(cell $(place n.txt)) $(cell 9 7)
[ "$(place m.txt) $(place n.txt)" = "9 6 9 7" ] && ok "icons are moved about" || bad "icons that are moved about are at $(place m.txt), $(place n.txt)"
drag $(px 700 470) $(px 770 640); drag $(cell 9 6) $(cell 11 6)
[ "$(place m.txt) $(place n.txt)" = "11 6 11 7" ] && ok "two selected ones together" || bad "two selected ones are at $(place m.txt), $(place n.txt)"
drag $COMPUTER $(cell 12 4)
[ "$(./wine reg query "$KEY" /v '{20D04FE0-3AEA-1069-A2D8-08002B30309D}' | tr -d '\r' | awk '/REG_SZ/ { print $NF }')" = $((12 * C)),$((4 * C)) ] && ok "My Computer, too" || bad "My Computer is not moved"
drag_to $(cell 11 6) $(cell 9 6); xdotool key Escape; sleep 0.3; up 1; sleep 1; drag $(cell 11 6) $(cell 11 5)
[ "$(place m.txt)" = "11 5" ] && ok "Esc brings the icon back" || bad "after Esc the icon is at $(place m.txt)"
drag $(cell 11 5) $(cell 9 5) 1 ctrl
check "with Ctrl a copy is made on the desktop" eval 'ls "$D" | grep -i "copy.*m"'
drag $(cell 11 7) $BIN
check "the Recycle Bin takes a file of the desktop" eval '[ ! -e "$D/n.txt" ] && trash | grep "^n.txt"'
no_dialogs

fi

# the right button
rm -f "${D:?}/a.txt"; put a
drag $(item a) $(cell 14 1) 3
import -window root "$OUT/menu.png"
xdotool key Escape; sleep 1
check "Esc closes the right button's menu" eval '[ -e "$S/a.txt" ] && [ ! -e "$D/a.txt" ]'
SHOT=menu-2 drag $(item a) $(cell 14 1) 3; import -window root "$OUT/menu-3.png"; xdotool key Down; sleep 0.3; xdotool key Return; sleep 1.5
check "its first entry copies" eval 'is "$S/a.txt" "a of the window" && is "$D/a.txt" "a of the window"'
drag $(cell 14 1) $(cell 14 7) 3; xdotool key Down; sleep 0.2; xdotool key Down; sleep 0.3; xdotool key Return; sleep 1.5
[ "$(place a.txt)" = "14 7" ] && [ -e "$D/a.txt" ] && ok "Move Here moves an icon of the desktop itself" || bad "Move Here on the desktop: $(place a.txt)"

# a question must not hold the desktop
echo "another a" >"$S/a.txt"; drag $(item a) $(cell 14 5); sleep 1
d=$(probe dialogs); [ -n "$d" ] && ok "it asks before a file is replaced: $d" || bad "it does not ask before a file is replaced"
probe alive | grep -v " answers" >"$OUT/alive"; [ -s "$OUT/alive" ] && bad "$(cat "$OUT/alive")" || ok "the desktop and the taskbar go on meanwhile"
import -window root "$OUT/question.png"; probe press 7; sleep 1   # No
check "No leaves both files" eval 'is "$D/a.txt" "a of the window" && is "$S/a.txt" "another a"'

# a program without the shell, whose files are where it says; the place that cannot be written is a folder of another drive
echo far >"$OUT/far/far.txt"
(timeout 600 ./wine "Z:$TOOLS/source.exe" source $(px 700 20) 7 "Z:$OUT/far/far.txt" >"$OUT/source.txt" 2>&1 &); sleep 3
drag $(px 750 50) $(cell 13 2); sleep 1
check "a file of another program, from another drive, is copied" eval '[ -e "$OUT/far/far.txt" ] && is "$D/far.txt" far'
echo farther >"$OUT/far/far.txt"; drag $(px 750 50) $(cell 14 3) 1 shift; sleep 1; d=$(probe dialogs); probe press 6; sleep 1; d2=$(probe dialogs)   # Yes
is "$D/far.txt" farther && [ ! -e "$OUT/far/far.txt" ] && ok "with Shift it is moved, and Yes replaces the one that was there" || bad "with Shift: here $(text "$D/far.txt"), there $(text "$OUT/far/far.txt"); it asked: $d, then: $d2"
[ "$(tr -d '\r' <"$OUT/source.txt" | awk '{ print $3 }' | tr '\n' ' ')" = "1 0 " ] && ok "the program is told of the copy, not of a file that it would have to delete" || bad "the program is told $(cat "$OUT/source.txt")"
if mountpoint -q "$OUT/ro"; then
    echo far >"$OUT/far/far.txt"; drag $(px 750 50) $CLOSED; sleep 1.5; d=$(probe dialogs); import -window root "$OUT/closed.png"
    [[ $d == *"Cannot copy far.txt"* ]] && ok "a place that cannot be written: $d" || bad "a place that cannot be written: ${d:-nothing is said}"
    probe press 1; umount "$OUT/ro"
fi
# right button, "Move Here", for files of that very folder: they stay, and the program that has them is not told of a move
(timeout 600 ./wine "Z:$TOOLS/source.exe" source $(px 700 90) 7 "$DW\\m.txt" >"$OUT/source2.txt" 2>&1 &); sleep 3
drag $(px 750 120) $(cell 9 2) 3; xdotool key Down; sleep 0.2; xdotool key Down; sleep 0.3; xdotool key Return; sleep 1.5
drag $(px 750 120) $(cell 9 2); sleep 1
[ -e "$D/m.txt" ] && [ "$(tr -d '\r' <"$OUT/source2.txt" | awk '{ print $3 }' | tr '\n' ' ')" = "0 0 " ] && ok "a program that drags a file into the folder it is in is not told of a move" || bad "a file that is in the folder already: $(ls "$D/m.txt" 2>&1), $(cat "$OUT/source2.txt")"
# a program that lets its files only be copied, as browsers do, with a file on the desktop's own drive
source_at() { (timeout 600 ./wine "Z:$TOOLS/source.exe" source $(px 700 $1) "${@:3}" >"$OUT/$2.txt" 2>&1 &); sleep 3; }
told() { tr -d '\r' <"$OUT/$1.txt" | awk '{ print $3 }' | tr '\n' ' '; }
echo only >"$WINEPREFIX/drive_c/only.txt"; source_at 160 copies 1 'C:\only.txt'
drag $(px 750 190) $(cell 14 6) 1 shift; sleep 0.5; [ ! -e "$D/only.txt" ] || bad "a file that may only be copied is moved with Shift"
drag $(px 750 190) $(cell 14 6); sleep 1
is "$D/only.txt" only && [ -e "$WINEPREFIX/drive_c/only.txt" ] && [ "$(told copies)" = "0 1 " ] && ok "a file that may only be copied is copied, though it is on the same drive; with Shift nothing happens" || bad "a file that may only be copied: $(ls "$D/only.txt" 2>&1), $(cat "$OUT/copies.txt")"
# a whole drive: never copied, moved or thrown away
mkdir -p "$OUT/disk/deep"; echo kept | tee "$OUT/disk/kept.txt" >"$OUT/disk/deep/kept.txt"; ln -sfn "$OUT/disk" "$WINEPREFIX/dosdevices/e:"; ls "$D" >"$OUT/before.txt"
source_at 230 drive 7 'E:\'
drag $(px 750 260) $BIN 1 shift; drag $(px 750 260) $BIN; drag $(px 750 260) $(cell 14 8) 1 shift; drag $(px 750 260) $(cell 14 8) 1 ctrl; sleep 1
is "$OUT/disk/kept.txt" kept && is "$OUT/disk/deep/kept.txt" kept && [ "$(told drive)" = "0 0 0 0 " ] && ls "$D" | cmp -s - "$OUT/before.txt" && ok "the Recycle Bin refuses a whole drive, and the desktop to copy or move it" || bad "a whole drive: $(find "$OUT/disk" -type f | wc -l) of 2 files left, $(cat "$OUT/drive.txt"), $(probe dialogs)"
drag $(px 750 260) $(cell 14 8); sleep 1; new=$(ls "$D" | grep -vxFf "$OUT/before.txt")
[[ $new == "Shortcut to "*"(E).lnk" ]] && [ "$(place "$new")" = "14 8" ] && ok "without a key a shortcut to it is made, where the mouse was: $new" || bad "a drive dropped on the desktop makes ${new:-nothing} at $(place "$new")"
drag $(px 750 260) $(px 300 400); sleep 1; [ -e "$S/$new" ] && ok "in the folder window, too" || bad "a drive dropped in the folder window: $(ls "$S" | tr '\n' ' ')"
drag $(px 750 260) $(cell 14 6) 3; import -window root "$OUT/drive-menu.png"; xdotool key Escape; sleep 0.5
# a drive among other things: neither them nor the drive
source_at 370 among 7 'C:\only.txt' 'E:\'; drag $(px 750 400) $BIN 1 shift; drag $(px 750 400) $BIN; drag $(px 750 400) $(cell 13 7) 1 shift; sleep 1
[ -e "$WINEPREFIX/drive_c/only.txt" ] && [ "$(find "$OUT/disk" -type f | wc -l)" = 2 ] && [ "$(told among)" = "0 0 0 " ] && ok "the same with a drive among other files" || bad "a drive among other files: $(find "$OUT/disk" -type f | wc -l) of 2 files left, $(cat "$OUT/among.txt"), $(probe dialogs)"
# while a program waits for its copy, the desktop and the taskbar can be used
echo "p at first" >"$D/p.txt"; echo p >"$OUT/far/p.txt"; echo q >"$OUT/far/q.txt"; echo "q at first" >"$S/q.txt"; echo mv >"$S/mv.txt"; source_at 300 two 1 "Z:$OUT/far/p.txt" "Z:$OUT/far/q.txt"
drag $(px 750 330) $(cell 14 6); sleep 1; d=$(probe dialogs)
move $(px 25) $((HEIGHT - $(px 12))); xdotool click 1; sleep 1.5; probe start && [ -n "$d" ] && ok "the Start menu opens while a program waits for its copy" || bad "while a program waits for its copy: ${d:-no question}, the Start menu does not open"
import -window root "$OUT/waits.png"; xdotool key Escape; sleep 0.5; probe press 7; sleep 1
is "$D/p.txt" "p at first" || bad "after No: $(text "$D/p.txt")"
# Undo: a copy into the folder window that is not done yet, and a move that begins and ends meanwhile
drag $(item mv) $(cell 13 6); sleep 1
drag $(px 750 330) $(px 300 400); sleep 1; d=$(probe dialogs)
drag $(cell $(place mv.txt)) $(px 300 400); sleep 1.5
[ -n "$d" ] && [ -e "$S/mv.txt" ] && [ -e "$S/p.txt" ] && ok "a file is moved into the window while a copy into it waits" || bad "a move beside a copy (${d:-no question}): $(ls "$S" | tr '\n' ' ')"
probe press 7; sleep 1; move $(px 550 400); xdotool click 1; sleep 0.5
undo; sleep 1.5; d=$(probe dialogs); probe press 6; sleep 1.5
[ ! -e "$S/p.txt" ] && is "$S/q.txt" "q at first" && is "$S/mv.txt" mv && ok "Undo takes back the copy alone: $d" || bad "Undo of the copy: $(ls "$S" | tr '\n' ' '), it asked: $d"
move $(px 550 400); xdotool click 1; sleep 0.5; undo; sleep 1.5
[ ! -e "$S/mv.txt" ] && is "$D/mv.txt" mv && ok "and once more the move" || bad "Undo of the move: $(ls "$S" | tr '\n' ' '), $(probe dialogs)"
no_dialogs
# who gave the files, or the window that took them, is gone before the copy is done
echo farthest >"$OUT/far/far.txt"; drag $(px 750 50) $(cell 14 3); sleep 1; before=$(probe dialogs)
./wine taskkill /f /im source.exe >/dev/null 2>&1; sleep 1; probe press 6; sleep 1
[ -n "$before" ] && is "$D/far.txt" farthest && ok "the copy goes on when the program that gave the file has ended" || bad "the program that gave the file has ended: $(text "$D/far.txt"), it asked: $before"
echo "a third a" >"$D/a.txt"; sleep 2; drag $(cell $(place a.txt)) $(px 420 420); sleep 1; before=$(probe dialogs)
probe close; sleep 2; gone=$(probe item a); probe press 6; sleep 1.5
[ -n "$before" ] && [ -z "$gone" ] && is "$S/a.txt" "a third a" && [ ! -e "$D/a.txt" ] && ok "and when the folder window that took it has been closed" || bad "the folder window has been closed (${gone:-yes}): $(text "$S/a.txt"), it asked: $before"
ls -la "$D" "$S" >"$OUT/files.txt"
[ $RC = 0 ] && echo "PASS x11 desktop drag" || echo "FAIL x11 desktop drag"
exit $RC
