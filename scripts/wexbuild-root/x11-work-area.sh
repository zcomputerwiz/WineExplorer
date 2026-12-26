#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-work-area.sh: the work area ends at the taskbar for the first 64-bit and the first 32-bit program of an X11 session
# (BINT-74), and a program of each kind that is maximized stops there. Xvfb, one monitor, no VM.
# Then the taskbar's properties: "Auto-hide" applied, on and off, takes effect at once (BINT-122).
# ELEVATION=1: with elevation enforced, the programs and the shell limited, as on an installed system.
# PROGRAMS: default "x86_64 i686 x86_64", in this order.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11wa-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11wa-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb
mkdir -p "$OUT" "$TOOLS"; rm -f "$OUT/display" "$OUT"/slow-*.txt
for b in x86_64 i686; do
    $b-w64-mingw32-gcc -municode -o "$TOOLS/work-area-$b.exe" "$SELF_DIR/../work-area-probe.c" -luser32 -ladvapi32 >"$OUT/build.log" 2>&1 ||
        tool_failed work-area-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
[ -s "$OUT/display" ] || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
[ "${ELEVATION:-0}" = 0 ] ||
    lab_step reg-elevation ./wine reg add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ /d 'C:\windows\system32\consent.exe' /f
timeout 30 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
RC=0
for b in ${PROGRAMS:-x86_64 i686 x86_64}; do
    r=$(timeout 90 ./wine "Z:$TOOLS/work-area-$b.exe" 2>>"$OUT/probe.err" | tr -d '\r')
    case $r in "PASS "*) echo "$r" ;; *) RC=1; echo "${r:-FAIL $b: no answer}" ;; esac
done
timeout 90 ./wine "Z:$TOOLS/work-area-x86_64.exe" dialog 2>>"$OUT/probe.err" | tr -d '\r' >"$OUT/dialog.txt"; cat "$OUT/dialog.txt"
[ "$(grep -c '^PASS' "$OUT/dialog.txt")" = 2 ] || RC=1
[ $RC = 0 ] && echo "PASS x11 work area" || echo "FAIL x11 work area"
exit $RC
