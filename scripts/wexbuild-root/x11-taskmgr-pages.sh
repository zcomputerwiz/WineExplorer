#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-taskmgr-pages.sh: Ctrl+Tab and Ctrl+Shift+Tab change the page of Task Manager, Tab the control (BINT-163), in the X11 session,
# without a VM; the 64-bit and the 32-bit Task Manager.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11taskmgrpages-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11taskmgrpages-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import xdotool x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.log
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$OUT/pages.exe" "$SELF_DIR/../taskmgr-pages-probe.c" -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
key() { xdotool key "$1"; sleep 1; }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
page() { timeout 60 ./wine "$OUT/pages.exe" 2>/dev/null | tr -d '\r'; }
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w || ./server/wineserver -k
(timeout 900 ./wine explorer.exe /desktop=Default,1024x768 /shell >"$OUT/shell.log" 2>&1 &); sleep 12
for dir in system32 syswow64; do
    (timeout 300 ./wine "C:\\windows\\$dir\\taskmgr.exe" >"$OUT/$dir.log" 2>&1 &)
    till 60 'page | grep -q "^[0-9]"' || { echo "FAIL $dir: no window"; fails=$((fails + 1)); continue; }
    first=$(page); n=${first%% *}; seen= all=
    check "$dir: opens with something in focus" "${first##* }" seen
    for i in 1 2 3 4 5; do key ctrl+Tab; p=$(page); echo "$dir ctrl+Tab: $p"; all="$all$p;"; seen="$seen${p%% *} "; [ "${p##* }" = seen ] || fails=$((fails + 1)); done
    check "$dir: Ctrl+Tab goes round the five pages" "$seen" "$(((n + 1) % 5)) $(((n + 2) % 5)) $(((n + 3) % 5)) $(((n + 4) % 5)) $n "
    [ "$(grep -c "2 SysTabControl32" <<<"$all")" = 1 ]; check "$dir: from the Performance page on the tabs keep the focus" "$? ${p#* }" "0 SysTabControl32 seen"
    key ctrl+shift+Tab; p=$(page); check "$dir: Ctrl+Shift+Tab goes back" "${p%% *}" $(((n + 4) % 5))
    key ctrl+Tab; import -window root "$OUT/$dir.png"
    key Tab; p=$(page); check "$dir: Tab stays on the page" "${p%% *}" "$n"
    timeout 30 ./wine taskkill /f /im taskmgr.exe >/dev/null 2>&1; sleep 1
done
if [ $fails = 0 ]; then echo "PASS x11 taskmgr pages"; else echo "FAIL x11 taskmgr pages: $fails (files in $OUT)"; exit 1; fi
