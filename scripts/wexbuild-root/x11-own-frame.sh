#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-own-frame.sh: a Linux program that draws its own frame, in the X11 session: maximized it leaves the taskbar free, in full
# screen it covers it, and it comes back to its place (BINT-123). Xvfb, explorer /shell in the virtual desktop,
# x11-own-frame-client.c. W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or
# FAIL. About one minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11own-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11own-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc Xvfb import
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}/state"
gcc -o "$TOOLS/x11-own-frame-client" "$SELF_DIR/../x11-own-frame-client.c" -lX11 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
RC=0
"$TOOLS/x11-own-frame-client" "$OUT/state" >"$OUT/client.txt" 2>/dev/null &
# is STATE PLACE: the program asks for the state, and is there within five seconds and still after two more
is() { local got; echo "$1" >"$OUT/state"; i=$((i + 1))
    till 10 '[ "$(tail -1 "$OUT/client.txt" | cut -d" " -f2-)" = "'"$2"'" ]'; sleep 2
    got=$(tail -1 "$OUT/client.txt" | cut -d' ' -f2-); import -window root "$OUT/$i-$1.png"
    [ "$got" = "$2" ] && echo "PASS $i $1: $got" || { RC=1; echo "FAIL $i $1: at $got, expected $2"; }; }
place="430,236 420x300" work="0,0 1280x772" full="0,0 1280x800" i=0   # the taskbar is 28 pixels high
sleep 5
is none "$place"; is max "$work"; is none "$place"; is fs "$full"; is none "$place"
is max "$work"; is fs "$full"; is max "$work"; is none "$place"
[ $RC = 0 ] && echo "PASS x11 own-frame" || echo "FAIL x11 own-frame"
exit $RC
