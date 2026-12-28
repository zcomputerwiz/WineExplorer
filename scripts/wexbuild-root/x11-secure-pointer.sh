#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-secure-pointer.sh: on the secure desktop in the X11 session (the administrator's prompt) the pointer has the picture of the window
# under it and an arrow beside it, not the X server's cross (BINT-160), without a VM. W: the Wine build under test. BITS=32: a
# 32-bit program. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11secptr-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11secptr-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb xdotool import gcc $CC
mkdir -p "$OUT"; rm -f "$OUT/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt
$CC -municode -o "$OUT/secure-pointer.exe" "$SELF_DIR/../secure-pointer.c" -lgdi32 -luser32 || exit 2
gcc -o "$OUT/cursor-probe" "$SELF_DIR/../cursor-probe.c" -lX11 -lXfixes || exit 2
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
bad=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: $2, not $3"; bad=1; fi; }
# the picture of the pointer after a move to X Y (two moves: the first may only bring it into the window)
picture() { xdotool mousemove $(($1 + 3)) "$2" sleep 0.3 mousemove "$1" "$2" sleep 0.7; "$OUT/cursor-probe" | sed 's/.*\(size=[^ ]* hotspot=[^ ]*\).*\(hash=.*\)/\1 \2/'; }
cross=$("$OUT/cursor-probe" | sed 's/.*\(size=[^ ]* hotspot=[^ ]*\).*\(hash=.*\)/\1 \2/')    # nothing runs yet: the root's
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &); sleep 12
(timeout 60 ./wine "$OUT/secure-pointer.exe" 8 >/dev/null 2>&1 &); sleep 4
arrow=$(picture 230 220); beam=$(picture 400 300)
echo "cross: $cross; arrow: $arrow; text: $beam"
check "three pictures" "$(printf '%s\n' "$cross" "$arrow" "$beam" | sort -u | wc -l)" 3
sleep 5; xdotool mousemove 800 600
(timeout 60 ./wine "$OUT/secure-pointer.exe" 14 secure >"$OUT/secure.txt" 2>&1 &); sleep 5
import -window root "$OUT/secure.png"
check "beside the window an arrow" "$(picture 805 600)" "$arrow"
check "over the window an arrow" "$(picture 230 220)" "$arrow"
check "over its text field the text pointer" "$(picture 400 300)" "$beam"
check "over the window again" "$(picture 230 380)" "$arrow"
picture 400 300 >/dev/null
check "beside the window, from the text field, an arrow" "$(picture 800 600)" "$arrow"
sleep 10
check "back on the desktop" "$(picture 900 500)" "$arrow"
[ $bad = 0 ] && { echo "PASS x11 secure-pointer"; exit 0; }
cat "$OUT/secure.txt"; echo "FAIL x11 secure-pointer (picture in $OUT)"; exit 1
