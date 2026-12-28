#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# folder-tree-many.sh: a folder window with the folder tree where the folder above has thousands of folders (BINT-192): it opens, goes up and
# back within a few seconds, and the program lives. No VM.
# W: the Wine build under test. OUT, WINEPREFIX. NS: how many folders (2000 20000). LIMIT: seconds for each step per 2000 folders (5).
# WAYLAND=1: in the Wayland session (COMP, WEXCOMP_SRC). The last line is PASS or FAIL. Two minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/foldertreemany-out}; export WINEPREFIX=${WINEPREFIX:-/root/foldertreemany-pfx}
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
session_start 1280 800; cd "$W" || exit 2
trap './server/wineserver -k; session_stop' EXIT
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d $(session_driver) /f
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
session_shell 1280 800; sleep 12
now() { date +%s%N; }
# reaches TEXT TITLE SINCE LIMIT: the folder window has that title within LIMIT seconds
reaches() {
    local got ms
    while got=$(probe title); ms=$((($(now) - $3) / 1000000)); [ "$got" != "$2" ] && [ $ms -lt $(($4 * 1000)) ]; do sleep 0.05; done
    [ "$got" = "$2" ] && ok "$1: $ms ms" || bad "$1: '$got', not '$2', after $ms ms (limit $4 s)"
}
# marked TEXT: the tree shows the current folder, so its marked item is in sight
marked() { [ "$(probe marked)" ] && ok "$1" || bad "$1: nothing is marked in the tree"; }
for N in ${NS:-2000 20000}; do
    d="$WINEPREFIX/drive_c/many$N"; mkdir -p "$d"; (cd "$d" && seq -f 'f%05g' "$N" | xargs mkdir); last=$(printf 'f%05d' "$N"); mkdir -p "$d/$last/sub"
    limit=$((${LIMIT:-5} * (N + 1999) / 2000))
    s=$(now); (timeout 900 ./wine explorer.exe "/e,C:\\many$N\\$last\\sub" >>"$OUT/folder.log" 2>&1 7>&- &)
    reaches "$N folders: open with the tree" sub $s $limit; sleep 3; marked "$N folders: the tree at the folder"
    s=$(now); probe press 102; reaches "$N folders: Up" "$last" $s $limit; sleep 3
    s=$(now); probe press 100; reaches "$N folders: Back" sub $s $limit; sleep 3; marked "$N folders: the tree after Back"
    for i in $(seq 60); do [ "$(probe title)" ] || break; probe press 204; sleep 1; done
    [ "$(probe title)" ] && { bad "$N folders: the window does not close"; break; }
done
[ $RC = 0 ] && echo "PASS folder-tree-many" || echo "FAIL folder-tree-many"
exit $RC
