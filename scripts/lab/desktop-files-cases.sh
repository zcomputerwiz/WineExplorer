#!/bin/bash
# The files on the desktop with a real mouse: drag and drop, the icons' menu commands, a paste without access.
#
#   desktop-files-cases.sh files    before the shell starts: files on the desktop, and places for their icons
#   desktop-files-cases.sh run      with the shell running, 1366x768, a font for the labels
#
# Environment: DISPLAY, or WAYLAND_DISPLAY and VP and VK (wex-vpointer and
# vkey-client, built), WINEPREFIX, WINE (the wine program), RUN (how to run it as the prefix's user, "" when it is that already),
# OUT (a folder that user can write to). Needs xdotool and xterm (X11) or foot (Wayland), and mingw-w64. The Recycle Bin asks a second time when the home folder is on
# another file system; both questions are answered.
#
# Copyright 2026 WineExplorer Desktop Environment Project
#
# SPDX-License-Identifier: GPL-2.0-or-later
S=$(cd "$(dirname "$0")" && pwd)
O=${OUT:?}; P=$WINEPREFIX; WINE=${WINE:-wine}
u() { $RUN "$@"; }
if [ "$1" = files ]; then
u timeout 60 $WINE cmd /c 'echo %USERPROFILE%' 2>/dev/null | tr -d '\r' >"$O/profile"
H=$(u $WINE winepath -u "$(cat "$O/profile")" 2>/dev/null | tr -d '\r'); D=$(readlink -f "$H/Desktop"); C=$P/drive_c
u mkdir -p "$D/fold" "$C/dst"; for f in a b c e g; do echo $f | u tee "$D/$f.txt" >/dev/null; done; mkdir -m 755 "$C/denied"; u mkdir "$D/emptyf" "$D/many"
X=$(sed 's/\\/\\\\/g' "$O/profile" | tr A-Z a-z)'\\desktop\\'
{ echo 'Windows Registry Editor Version 5.00'; echo; echo '[HKEY_CURRENT_USER\Software\WineExplorer\Desktop\ItemPositions]'
  n=0; for f in a.txt b.txt c.txt e.txt g.txt fold emptyf many; do echo "\"$X$f\"=\"$((250 + n % 4 * 100)),$((100 + n / 4 * 120))\""; n=$((n + 1)); done; } >"$O/pos.reg"
u timeout 60 $WINE regedit /S "Z:$O/pos.reg" >/dev/null 2>&1
exit
fi
D=$(readlink -f "$(u $WINE winepath -u "$(cat "$O/profile")" 2>/dev/null | tr -d '\r')/Desktop"); C=$P/drive_c
x86_64-w64-mingw32-gcc -municode -O2 -o "$O/h.exe" "$S/desktop-files-helper.c" -luser32 -lshell32 -lgdi32 || exit 2
h() { u timeout 20 $WINE "$O/h.exe" "$@" 2>/dev/null | tr -d '\r'; }
ok() { echo "ok   $1"; }; bad() { echo "BAD  $1"; }
is() { if [ -e "$1" ]; then ok "$2"; else bad "$2"; fi; }; isnt() { if [ ! -e "$1" ]; then ok "$2"; else bad "$2"; fi; }
at() { local n; case $1 in a) n=0;; b) n=1;; c) n=2;; e) n=3;; g) n=4;; fold) n=5;; emptyf) n=6;; many) n=7;; esac; echo $((250 + n % 4 * 100 + 37)) $((100 + n / 4 * 120 + 22)); }
if [ -n "$WAYLAND_DISPLAY" ]; then
    # evdev codes: wtype makes up its own, which Wine cannot take for Enter, F2 or Ctrl
    vk() { "$VK" "$@" >/dev/null 2>&1; }
    code() { case $1 in c) echo 46;; v) echo 47;; a) echo 30;; Return) echo 28;; Delete) echo 111;; BackSpace) echo 14;; F2) echo 60;; esac; }
    press() { vk s80 d$1 s30 u$1 s120; }
    vp() { "$VP" 1366 768 "$@" >/dev/null 2>&1; }
    click() { vp move $1 $2 sleep 150 down sleep 60 up sleep 100; }
    keys() { case $1 in ctrl+*) local c=$(code ${1#ctrl+}); vk s80 d29 s30 d$c s30 u$c s30 u29 s120;; *) press $(code $1);; esac; }
    typed() { local c; for c in 19 18 49 30 50 18 32; do press $c; done; }   # "renamed"
    ctrl_click() { vk s50 d29 s1500 u29 s50 & sleep 0.4; click $1 $2; wait $!; }
    drag() { # x y x y [ctrl]
        local i path=
        for i in 1 2 3 4 5 6 7 8; do path="$path move $(($1 + ($3 - $1) * i / 8)) $(($2 + ($4 - $2) * i / 8)) sleep 60"; done
        [ -z "$5" ] || { vk s50 d29 s3500 u29 s50 & sleep 0.4; }
        vp move $1 $2 sleep 200 down sleep 100 $path sleep 300 up sleep 200; sleep 1.6; [ -z "$5" ] || wait $!; }
else
    click() { xdotool mousemove $1 $2 click ${3:-1}; }
    keys() { xdotool key $1; }
    typed() { xdotool type "$1"; }
    ctrl_click() { xdotool keydown ctrl; click $1 $2; xdotool keyup ctrl; }
    drag() { # x y x y [ctrl]
        local i
        xdotool mousemove $1 $2; sleep 0.2; xdotool mousedown 1; sleep 0.1; [ -z "$5" ] || xdotool keydown $5
        for i in 1 2 3 4 5 6 7 8; do xdotool mousemove $(($1 + ($3 - $1) * i / 8)) $(($2 + ($4 - $2) * i / 8)); sleep 0.06; done
        sleep 0.3; xdotool mouseup 1; sleep 0.4; [ -z "$5" ] || xdotool keyup $5; sleep 1.2; }
fi
# a new desktop picture shows at once, whether the program saves it (1) and tells all windows (2) or not
if [ -n "$WAYLAND_DISPLAY" ]; then echo "     Wayland: no program can read the screen; the desktop picture is not tested"
else n=0; for k in 3 1 0 2; do n=$((n + 1)); m=$(h wall $k 20${n}0c0 1000 650); [ "${m%% *}" = shown ] && ok "a desktop picture set with flags $k" || bad "a desktop picture set with flags $k: $m"; sleep 0.5; done; fi
drag $(at a) $(at fold); is "$D/fold/a.txt" "an icon dropped on a folder's icon is in the folder"; isnt "$D/a.txt" "and no longer on the desktop"
(u timeout 300 env WINEDEBUG=${DDBG:--all} $WINE explorer.exe 'C:\dst' >"$O/dst.log" 2>&1 &); sleep 3; h place dst 700 100 600 500; sleep 1
drag $(at b) 1150 480; is "$C/dst/b.txt" "an icon dropped on a folder window is in its folder"; isnt "$D/b.txt" "and no longer on the desktop"
# a Linux program in front of the folder window: nothing is dropped, least of all behind it
if [ -n "$WAYLAND_DISPLAY" ]; then LX="foot --title=lxfront"; else LX="xterm -T lxfront -e"; fi
if command -v ${LX%% *} >/dev/null; then
    (u $LX sleep 120 >/dev/null 2>&1 &); sleep 4; h place lxfront 1000 330 280 240; sleep 1; drag $(at c) 1150 480
    isnt "$C/dst/c.txt" "an icon dropped on a Linux window does not fall through to the folder behind"; is "$D/c.txt" "and stays on the desktop"
    pkill -f "sleep 120"; sleep 1.5
else echo "     no ${LX%% *}: the drop on a Linux window is not tested"; fi
drag $(at c) 1150 480 ctrl; is "$C/dst/c.txt" "with Ctrl it is copied"; is "$D/c.txt" "and stays on the desktop"
click $(at c); sleep 0.9; ctrl_click $(at c); sleep 0.6; keys ctrl+c; sleep 0.6; h clip | grep -qi c.txt && bad "Ctrl and a click take an icon out of the selection" || ok "Ctrl and a click take an icon out of the selection"
click $(at e); sleep 0.4; keys ctrl+c; sleep 0.6; h clip | grep -qi 'e.txt' && ok "Ctrl+C on an icon" || bad "Ctrl+C on an icon: $(h clip)"
h place dst 700 100 600 500; click 1150 480; sleep 0.3; keys ctrl+v; sleep 1.2; is "$C/dst/e.txt" "pasted in the folder window"
click $(at g); sleep 0.7; keys F2; sleep 0.5; keys ctrl+a; typed renamed; keys Return; sleep 1.2
ls "$D" | grep -q '^renamed' && ok "F2 renames an icon" || bad "F2 renames an icon: $(ls "$D" | tr '\n' ' ')"
# from the window to the desktop: the first file of the list
[ -z "$ACT" ] || { click 1200 500; sleep 0.8; }; L=$(ls "$C/dst" | wc -l)
drag ${OUTX:-955} ${OUTY:-245} 620 600; [ $(ls "$C/dst" | wc -l) -lt "$L" ] && ok "a file dragged out of a window lands on the desktop" || bad "a file dragged out of a window: $(ls "$C/dst" | tr '\n' ' ')"
click $(at e); sleep 0.3; ctrl_click $(at fold); sleep 0.7
drag $(at e) $(at emptyf); [ -e "$D/emptyf/e.txt" ] && [ -d "$D/emptyf/fold" ] && ok "two selected icons are dragged together" || bad "two selected icons: $(ls "$D/emptyf" | tr "\n" " ")"
u mv "$D/emptyf/e.txt" "$D/"; u mv "$D/emptyf/fold" "$D/"; sleep 1.5
click $(at emptyf); sleep 0.4; keys Delete; sleep 1; echo "     Delete key: $(h title Confirm); $(h fg)"; keys Return; sleep 1; keys Return; sleep 0.8; isnt "$D/emptyf" "the Delete key and Enter"; u mkdir -p "$D/emptyf"; sleep 1.5
drag $(at fold) 38 275; sleep 0.6; m=$(h title Confirm); echo "     asked: $m; $(h fg)"; keys Return; sleep 0.8; keys Return; sleep 1.2; isnt "$D/fold" "dropped on the Recycle Bin it is gone from the desktop"
set -- $(at c); drag $1 $2 $(($1 - 100)) $(($2 + 400)); is "$D/c.txt" "an icon that is only moved stays a file of the desktop"
# no access
for k in e emptyf; do
    h place dst 1500 100 600 500; click $(at $k); sleep 0.4; keys ctrl+c; sleep 0.5
    (u timeout 300 $WINE explorer.exe 'C:\denied' >/dev/null 2>&1 &); sleep 3; h place denied 700 100 600 500; click 1150 480; sleep 0.3; keys ctrl+v; sleep 1.5
    m=$(h title 'Error Copying'); [ -n "$m" ] && ok "no access is said ($k): $m" || bad "no access is not said ($k)"; h close 'Error Copying'; sleep 0.5; h close denied; sleep 0.5
done
# a copy goes on in the background: its folder window can be used and closed meanwhile
files() { ls "$1" 2>/dev/null | wc -l; }
all_there() { local i; for i in $(seq 60); do [ $(files "$1") -ge 20000 ] && [ -z "$(h title Copying...)" ] && return; sleep 0.5; done; }
u mkdir -p "$C/up/pasted" "$C/up/dropped"; u bash -c 'cd "$1" && for i in $(seq 20000); do echo $i >f$i; done' - "$D/many"; sleep 2
for k in pasted dropped; do
    m="605 255"   # the grid has moved the icons a little by now
    (u timeout 300 $WINE explorer.exe "C:\\up\\$k" >/dev/null 2>&1 &); sleep 3; h place $k 700 100 600 500; sleep 0.5
    if [ $k = pasted ]; then click $m; sleep 0.4; keys ctrl+c; sleep 0.6; h place $k 700 100 600 500; click 1150 480; sleep 0.3; keys ctrl+v; sleep 1.5
    else drag $m 1150 480 ctrl; fi
    n=$(files "$C/up/$k/many"); m=$(h title Copying...)
    [ $n -gt 0 ] && [ $n -lt 20000 ] && [ -n "$m" ] && ok "$k: a long copy is under way with its window ($n files)" || bad "$k: no long copy: $n files, $m"
    click 1150 480; sleep 0.2; keys BackSpace; sleep 1; h title up >/dev/null; m=$(h list | grep -c "'up'"); n=$(files "$C/up/$k/many")
    [ $m = 1 ] && [ $n -lt 20000 ] && ok "$k: the folder window goes to another folder meanwhile" || bad "$k: the folder window: $(h list | grep 700,100), $n files"
    h close up; sleep 0.7; m=$(h list | grep -c "'up'"); n=$(files "$C/up/$k/many")
    [ $m = 0 ] && [ $n -lt 20000 ] && ok "$k: and closes ($n files)" || bad "$k: not closed in time: $m, $n files"
    all_there "$C/up/$k/many"; u diff -r "$D/many" "$C/up/$k/many" >/dev/null && ok "$k: every file is copied all the same" || bad "$k: $(files "$C/up/$k/many") files"
    sleep 1; pgrep -f "explorer.exe C:.*$k" >/dev/null && bad "$k: the window's process stays" || ok "$k: the window's process is gone"
done
w=$(u timeout 20 $WINE reg query "HKCU\Software\WineExplorer\Desktop\ItemPositions" 2>/dev/null | tr -d "\r" | grep -i "desktop.b.txt" | awk '{ print $NF }'); echo "     b.txt was dropped at 620,600, its icon is at $w"
