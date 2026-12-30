#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# folder-focus.sh: a folder window that becomes active again gives the keyboard back to the part that had it (BINT-178): after a
# question of its own, after another program, after it was minimized; the files, the address, the folder tree, the search
# and the Control Panel by category. No VM.
# W: the Wine build under test. OUT, WINEPREFIX. WAYLAND=1: in the Wayland session (COMP, WEXCOMP_SRC). The last line is PASS or FAIL. Three minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/folderfocus-out}; export WINEPREFIX=${WINEPREFIX:-/root/folderfocus-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd); TOOLS=${TOOLS:-$OUT/tools}
. "$SELF_DIR/lib-lab-tools.sh"; . "$SELF_DIR/lib-session.sh"
own_x11_dir "$@"
mkdir -p "$OUT" "$TOOLS"; unset WAYLAND_DISPLAY DISPLAY; session_tools; need_tools import
x86_64-w64-mingw32-gcc -O2 -municode -o "$TOOLS/focus.exe" "$SELF_DIR/../folder-focus-probe.c" >"$OUT/build.log" 2>&1 || tool_failed focus "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" XDG_DATA_HOME=$OUT/data
RC=0
shot() { if [ "$WAYLAND" = 1 ]; then WAYLAND_DISPLAY=wayland-0 grim "$1"; else import -window root "$1"; fi 2>/dev/null; }
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; shot "$OUT/fail-$((++SHOTS)).png"; }
probe() { timeout 30 ./wine "Z:$TOOLS/focus.exe" "$@" 2>/dev/null | tr -d '\r'; }
# has TEXT WANT: the keyboard is there within five seconds, and stays
has() {
    local i got
    for i in $(seq 10); do got=$(probe focus); [ "$got" = "$2" ] && break; sleep 0.5; done
    sleep 0.5; got=$(probe focus)
    [ "$got" = "$2" ] && ok "$1" || bad "$1: $got, not $2"
}
if [ "$WAYLAND" = 1 ]; then
    key() {
        local k codes=""
        for k in ${1//+/ }; do case $k in alt) codes="$codes 56";; ctrl) codes="$codes 29";; Tab) codes="$codes 15";; Escape) codes="$codes 1";; Return) codes="$codes 28";;
            BackSpace) codes="$codes 14";; Down) codes="$codes 108";; Delete) codes="$codes 111";; Home) codes="$codes 102";; F2) codes="$codes 60";; F3) codes="$codes 61";;
            a) codes="$codes 30";; o) codes="$codes 24";; n) codes="$codes 49";; l) codes="$codes 38";; y) codes="$codes 21";; d) codes="$codes 32";; e) codes="$codes 18";; p) codes="$codes 25";; esac; done
        WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" $(for k in $codes; do echo d$k s60; done) $(for k in $(echo $codes | tr ' ' '\n' | tac); do echo u$k s40; done) >/dev/null 2>&1; sleep 0.7
    }
    click() { xdotool() { :; }; move $1 $2; sleep 0.3; echo down >&7; sleep 0.1; echo up >&7; sleep 0.7; }
    move() { echo "move $1 $2" >&7; }
else
    key() { xdotool key --delay 60 $1; sleep 0.7; }
    click() { xdotool mousemove $1 $2; sleep 0.3; xdotool click 1; sleep 0.7; }
fi
session_start 1280 800; cd "$W" || exit 2
trap './server/wineserver -k; session_stop' EXIT
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d $(session_driver) /f
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
mkdir -p "$WINEPREFIX/drive_c/files/box"; for i in a b c; do echo $i >"$WINEPREFIX/drive_c/files/$i.txt"; echo $i >"$WINEPREFIX/drive_c/files/box/$i.txt"; done
mkdir -p "$WINEPREFIX/drive_c/files/box/deep"; echo only >"$WINEPREFIX/drive_c/files/box/only.txt"
session_shell 1280 800; sleep 12
(timeout 600 ./wine explorer.exe 'C:\files' >"$OUT/folder.log" 2>&1 7>&- &); sleep 5
LIST="CabinetWClass SysListView32 in SHELLDLL_DefView"; RESULTS="CabinetWClass SysListView32 in SearchResultsView"
notepad() { (timeout 300 ./wine notepad.exe >/dev/null 2>&1 7>&- &); sleep 4; }
no_notepad() { ./wine taskkill /f /im notepad.exe >/dev/null 2>&1; sleep 1; }
has "a new folder window: the files" "$LIST"
click $(probe place SysListView32); key Down; key Delete
has "Delete asks" "#32770 Button"
key Escape
has "after the question was answered with Esc: the files" "$LIST"
key Delete
has "Delete asks once more, without a click" "#32770 Button"
key Escape
(timeout 300 ./wine notepad.exe >/dev/null 2>&1 7>&- &); sleep 4
has "Notepad is in front" "Notepad Edit"
key alt+Tab
has "switched back from Notepad: the files" "$LIST"
key alt+Tab; has "Notepad again" "Notepad Edit"
probe press 102; sleep 3          # Up
has "the folder window goes to another folder: Notepad keeps the keyboard" "Notepad Edit"
probe press 100; sleep 3          # Back
./wine taskkill /f /im notepad.exe >/dev/null 2>&1; sleep 1
has "Notepad has ended: the files" "$LIST"
probe show 6; sleep 1; key alt+Tab; sleep 1
case $(probe focus) in *"in a menu"*) echo "NOTE Alt has opened the menu bar (BINT-191, Wayland)"; key Escape; key Escape; key Escape;; esac
has "minimized and restored: the files" "$LIST"
key Down; key Home; key Return; sleep 2
has "into a folder with Enter: its files" "$LIST"
key BackSpace; sleep 2
has "and up again: the files" "$LIST"
key Down; key F2
has "F2: the name" "CabinetWClass Edit"
key Escape
has "Esc: the files" "$LIST"
click $(probe place Edit)
has "a click into the address" "CabinetWClass Edit"
(timeout 300 ./wine notepad.exe >/dev/null 2>&1 7>&- &); sleep 4
key alt+Tab
has "switched back from Notepad: the address" "CabinetWClass Edit"
./wine taskkill /f /im notepad.exe >/dev/null 2>&1; sleep 1
probe press 104; sleep 2          # Folders
click $(probe place SysTreeView32)
has "a click into the folder tree" "CabinetWClass SysTreeView32"
(timeout 300 ./wine notepad.exe >/dev/null 2>&1 7>&- &); sleep 4
key alt+Tab
has "switched back from Notepad: the folder tree" "CabinetWClass SysTreeView32"
no_notepad
probe press 104; sleep 2
has "the folder tree is closed: the files" "$LIST"
# the Search Companion and its results, which are shown in place of the files: those must not have the keyboard then
probe press 100; sleep 2; key F3; sleep 1; click $(probe place Edit SearchCompanionContent)
has "a click into the Search Companion" "CabinetWClass Edit"
for k in o n l y; do key $k; done
notepad; key alt+Tab
has "switched back from Notepad: the Search Companion" "CabinetWClass Edit"
no_notepad; key Return; sleep 5
case $(probe focus) in *Content|*Pane) bad "searched: $(probe focus)";; CabinetWClass*) ok "searched: $(probe focus)";; *) bad "searched: $(probe focus)";; esac
probe press 103; sleep 2          # Search: closes the Search Companion
has "the Search Companion is closed: the results" "$RESULTS"
key Home; key Delete
has "Delete asks" "#32770 Button"
key Return; sleep 1
left=$(cd "$WINEPREFIX/drive_c/files" && find . -type f | LC_ALL=C sort | tr '\n' ' ')
[ "$left" = "./a.txt ./b.txt ./box/a.txt ./box/b.txt ./box/c.txt ./c.txt " ] && ok "the file that was found is deleted, and no other" || bad "after Delete there are $left"
notepad; no_notepad
has "Notepad has ended: the results" "$RESULTS"
key F3; sleep 1; click $(probe place Edit SearchCompanionContent); probe press 103; sleep 2
has "the Search Companion is closed while it has the keyboard: the results" "$RESULTS"
probe press 102; sleep 3
has "from the results to another folder: its files" "$LIST"
# a new search needs a new window: the page after a search has no place for a name
probe press 204; sleep 2; (timeout 600 ./wine explorer.exe 'C:\files' >>"$OUT/folder.log" 2>&1 7>&- &); sleep 5
key F3; sleep 1; click $(probe place Edit SearchCompanionContent); for k in d e e p; do key $k; done; key Return; sleep 5
probe press 103; sleep 2; key Home; key Return; sleep 3
has "Enter opens the folder that was found: its files" "$LIST"
(timeout 300 ./wine explorer.exe '::{E17D4FC0-5564-11D1-83F2-00A0C90DC849}' >/dev/null 2>&1 7>&- &); sleep 6
case $(probe focus) in "$LIST") bad "a new window with the Search Companion: the folder behind it has the keyboard";; CabinetWClass*) ok "a new window with the Search Companion: $(probe focus)";; *) bad "no new window with the Search Companion: $(probe focus)";; esac
probe press 100; sleep 3
has "Back from there: the files" "$LIST"
# the Control Panel by category: its page lies over the icons, which must not have the keyboard then
probe press 204; sleep 2; probe press 204; sleep 2
(timeout 300 ./wine explorer.exe '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\::{21EC2020-3AEA-1069-A2DD-08002B30309D}' >/dev/null 2>&1 7>&- &); sleep 8
PAGE="CabinetWClass ControlPanelCategories"
has "the Control Panel by category: the page" "$PAGE"
notepad; key alt+Tab
has "switched back from Notepad: the page" "$PAGE"
no_notepad
has "Notepad has ended: the page" "$PAGE"
probe show 6; sleep 1; key alt+Tab; sleep 1
case $(probe focus) in *"in a menu"*) key Escape; key Escape; key Escape;; esac
has "minimized and restored: the page" "$PAGE"
key F3; sleep 1
click 60 211; sleep 1             # here it begins with a question, "What do you want to search for?": the first answer. Then there is a box
click $(probe place Edit SearchCompanionContent)
has "a click into the Search Companion beside the page" "CabinetWClass Edit"
probe press 103; sleep 2
has "the Search Companion is closed: the page" "$PAGE"
probe press 102; sleep 3
has "from the page to another folder: its files" "$LIST"
probe press 100; sleep 3
has "and Back: the page" "$PAGE"
[ $RC = 0 ] && echo "PASS folder-focus" || echo "FAIL folder-focus"
exit $RC
