#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-search-folder.sh: "Search..." on a folder opens Search with that folder to look in (OS-16), without a VM: SHFindFiles from 64 and 32
# bit programs, the Start button's menu, My Documents in the Start menu, the desktop's icons, and the shell's menu for folders and drives. A search there finds that folder's files and no others.
# Without a folder, for My Computer and for a folder that is gone, Search opens as from the Start menu; NoFind refuses it, and takes it out
# of the menus. "Open" stays the first and the default one, also for a program that names no verb.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11searchfolder-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11searchfolder-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png
for b in 64:x86_64 32:i686; do
    ${b#*:}-w64-mingw32-gcc -municode -Wall -o "$OUT/probe${b%:*}.exe" "$SELF_DIR/../search-folder-probe.c" -lshell32 -lole32 -lshlwapi -luuid >"$OUT/build.log" 2>&1 || tool_failed search-folder-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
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
folder_of() { ./wine reg query 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders' /v "$1" | tr -d '\r' | sed -n 's/.*REG_SZ *//p'; }
unix_of() { ./wine winepath -u "$1" | tr -d '\r'; }
# a different number of files in each place: a search in the wrong one shows
fill() { mkdir -p "$1"; local i; for i in $(seq "$2"); do echo x >"$1/zz-check-$3$i.txt"; done; }
C=$WINEPREFIX/drive_c
fill "$C/a, b folder/below" 3 a; fill "$C" 1 c
mkdir -p "$C/other"; fill "$(unix_of "$(folder_of Desktop)")/ddd" 6 d
fill "$(unix_of "$(folder_of 'Start Menu')")" 4 s; fill "$(unix_of "$(folder_of Personal)")" 5 p
timeout 30 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; echo "FAIL x11 search folder"; exit 1; }
sleep 4; import -window root "$OUT/start.png"
looks() {   # looks NAME WANTED: the Search window that opens now
    local got; got=$(timeout 90 ./wine "$OUT/probe64.exe" look 'zz-check*' | tr -d '\r')
    [ "$got" = "$2" ] && ok "$1: $got" || bad "$1: $got, not $2"
}
find_files() { timeout 60 ./wine "$OUT/probe$1.exe" find "${@:2}" | tr -d '\r'; }

[ "$(find_files 64 'C:\a, b folder')" = SHFindFiles=1 ] || bad "SHFindFiles"
sleep 3; import -window root "$OUT/folder.png"; looks "a folder" "page=all items=3"
find_files 32 'C:\a, b folder' >/dev/null; looks "a folder, 32 bit" "page=all items=3"
find_files 64 >/dev/null; looks "no folder" "page=start"
find_files 64 mycomputer >/dev/null; looks "My Computer" "page=start"
(timeout 60 ./wine explorer.exe '::{E17D4FC0-5564-11D1-83F2-00A0C90DC849},"C:\gone"' >/dev/null 2>&1 &); looks "a folder that is gone" "page=start"
xdotool mousemove 40 785 click 3; sleep 1.5; import -window root "$OUT/button-menu.png"; xdotool key s; looks "the Start button's menu" "page=all items=4"
xdotool mousemove 40 785 click 1; sleep 2; import -window root "$OUT/start-menu.png"
xdotool mousemove ${DOCS:-260 410} click 3; sleep 1.5; import -window root "$OUT/docs-menu.png"; xdotool key s; sleep 0.3; xdotool key Return
looks "My Documents in the Start menu" "page=all items=5"
probe() { timeout 60 ./wine "$OUT/probe$1.exe" "${@:2}" | tr -d '\r'; }
menu() { local got; got=$(probe "$2" menu "${@:4}"); [ "$got" = "$3" ] && ok "$1: $got" || bad "$1: $got, not $3"; }
menu "a folder's menu" 64 '*&Open|S&earch...' 'C:\a, b folder'
menu "a folder's menu, 32 bit" 32 '*&Open|S&earch...' 'C:\a, b folder'
menu "a drive's menu" 64 '*&Open|S&earch...' 'C:\'
menu "two folders" 64 '*&Open' 'C:\a, b folder' 'C:\other'
probe 64 run find 'C:\a, b folder' >/dev/null; looks "Search in a folder's menu" "page=all items=3"
# a path too long for MAX_PATH, as a deep folder of the Linux file system has: Search without a folder
L=$(printf 'l%.0s' $(seq 100)); mkdir -p "$C/$L/$L/$L"
(timeout 60 ./wine explorer.exe "::{E17D4FC0-5564-11D1-83F2-00A0C90DC849},\"C:\\$L\\$L\\$L\"" >/dev/null 2>&1 &); looks "a path of 305 characters" "page=start"
D=$(for i in $(seq 20); do printf '%s' "\\$L"; done)
(timeout 60 ./wine explorer.exe "::{E17D4FC0-5564-11D1-83F2-00A0C90DC849},\"C:$D\"" >/dev/null 2>&1 &); looks "a path of 2000 characters" "page=start"
probe 64 run find 'C:\' >/dev/null; till 30 'xdotool search --onlyvisible --name "^Search Results" >/dev/null'; sleep 3; import -window root "$OUT/drive.png"
looks "Search in a drive's menu" "page=all items=19"
probe 32 exec find 'C:\a, b folder' >/dev/null; looks "the verb find of a program" "page=all items=3"
got=$(probe 64 default | tr '\n' ' '); [ "$got" = "Folder: open Drive: open Directory: open " ] && ok "without a verb: $got" || bad "without a verb: $got"
(timeout 60 ./wine start 'C:\a, b folder' >/dev/null 2>&1 &); till 40 'xdotool search --onlyvisible --name "^a, b folder" >/dev/null' && ok "without a verb the folder opens" || bad "without a verb the folder does not open"
import -window root "$OUT/opened.png"; probe 64 close 'a, b folder' >/dev/null
till 20 '! xdotool search --onlyvisible --name "^a, b folder" >/dev/null 2>&1' || bad "the folder's window stays"
DDD="40 425"
xdotool mousemove $DDD click 3; sleep 1.5; import -window root "$OUT/desktop-menu.png"; xdotool key s; looks "a folder on the desktop" "page=all items=6"
xdotool mousemove 40 20 click 3; sleep 1.5; import -window root "$OUT/desktop-docs.png"; xdotool key s; looks "My Documents on the desktop" "page=all items=5"
# the default value of "shell" can be a list, and name verbs that are not there
lab_step list ./wine reg add 'HKCR\Folder\shell' /ve /d 'gone, open,find' /f; menu "a list of default verbs" 64 '*&Open|S&earch...' 'C:\a, b folder'
lab_step gone ./wine reg add 'HKCR\Folder\shell' /ve /d gone /f; menu "a default verb that is not there" 32 '*&Open|S&earch...' 'C:\a, b folder'
lab_step other ./wine reg add 'HKCR\Folder\shell' /ve /d find,open /f; menu "another default verb" 64 '*S&earch...|&Open' 'C:\a, b folder'
lab_step nofind ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer' /v NoFind /t REG_DWORD /d 1 /f
got=$(find_files 64 'C:\a, b folder'); [ "$got" = SHFindFiles=0 ] && ok "NoFind: $got" || bad "NoFind: $got"
menu "NoFind, a folder's menu" 64 '*&Open' 'C:\a, b folder'
menu "NoFind, a drive's menu" 32 '*&Open' 'C:\'
xdotool mousemove $DDD click 3; sleep 1.5; import -window root "$OUT/desktop-nofind.png"; xdotool key Escape
[ $RC = 0 ] && echo "PASS x11 search folder" || echo "FAIL x11 search folder"
exit $RC
