#!/bin/bash
LIBDIR=$(cd "$(dirname "$0")" && pwd)
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# acrylic-bench.sh: the cost of the X11 composer's Acrylic pass (luminosity and colour blend, compose.c) per frame.
# Xvfb of SIZE (default 1920x1080x24), explorer /desktop=Default,SIZE /shell with composition on, then
# scripts/dwm-acrylic-bench-probe.c: an Acrylic window of WIDTH x HEIGHT with a window animating behind it (a new colour
# about every 16 ms). The compositor traces its blend pass (WINEDEBUG=+wexhost: "blend WxH: N calls, mean M ms, worst X ms")
# and this script prints those lines and the CPU seconds the explorer process used during the probe's SECS seconds.
# W, PROBE, OUT name the build, the probe and the output directory.
BENCH_W=${BENCH_W:-1920}; BENCH_H=${BENCH_H:-1080}; SECS=${SECS:-20}
WIN_W=${WIN_W:-$BENCH_W}; WIN_H=${WIN_H:-$BENCH_H}   # the desktop and the Acrylic window sizes
W=${W:-/root/WE-prefetch/build/wow64}
WINEPREFIX=${WINEPREFIX:-/root/ab-pfx}
PROBE=${PROBE:-/root/dwm-acrylic-bench-probe.exe}
OUT=${OUT:-/root/ab-out}
export DISPLAY=:96 WINEPREFIX WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=-all,+wexhost
unset WAYLAND_DISPLAY
mkdir -p "$OUT"
. "$LIBDIR/lib-stop-mine.sh"
XVFB_DISPLAY=:96
stop_mine; sleep 1
Xvfb :96 -screen 0 ${BENCH_W}x${BENCH_H}x24 +extension Composite +extension DAMAGE +extension RENDER >"$OUT/xvfb.log" 2>&1 &
XPID=$!; sleep 2
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    timeout 150 ./wine wineboot -i >"$OUT/boot.log" 2>&1
    timeout 30 ./server/wineserver -w
fi
./wine reg add 'HKCU\Control Panel\Colors' /v Background /t REG_SZ /d "58 110 165" /f >/dev/null 2>&1
./wine reg add 'HKCU\Control Panel\Desktop' /v Wallpaper /t REG_SZ /d "" /f >/dev/null 2>&1
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f >/dev/null 2>&1
done
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -w
(timeout 150 ./wine explorer.exe /desktop=Default,${BENCH_W}x${BENCH_H} /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
EPID=$(pgrep -f "explorer.exe /desktop" | tail -1)   # the last match: not the timeout or wine wrappers
cpu() { awk '{print ($14 + $15) / 100}' /proc/$1/stat 2>/dev/null; }
C0=$(cpu "$EPID")
(timeout 90 ./wine "Z:$PROBE" $WIN_W $WIN_H $SECS >"$OUT/probe.log" 2>&1 &)
sleep $((SECS + 6))
C1=$(cpu "$EPID")
echo "window ${WIN_W}x${WIN_H} on ${BENCH_W}x${BENCH_H}, $SECS s: explorer CPU $(echo "$C1 $C0" | awk '{printf "%.2f", $1 - $2}') s"
grep -a "blend [0-9]*x[0-9]*:" "$OUT/shell.log" | sed 's/^.*trace:wexhost:[a-z_]* //' | tail -4
grep -ac "blend [0-9]*x[0-9]*:" "$OUT/shell.log" | sed 's/^/trace lines: /'
./server/wineserver -k; kill $XPID
