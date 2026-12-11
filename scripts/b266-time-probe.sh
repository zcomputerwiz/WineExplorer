#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# B266 lab check: scripts/b266-time-probe.c under Xvfb. The probe does not pump for 20 s; a click made meanwhile is
# its first X event, handled 10 s or more late. Clicks after it then show whether GetMessageTime follows
# GetTickCount (fixed: skew about 0) or runs ahead of it by the lateness (not fixed: about +10 s or more).
#   bash scripts/b266-time-probe.sh WINE_BUILD_DIR PROBE_EXE
# Needs xdotool and Xvfb. Exit 0 when the later messages' skew is within 2 s.
set -u
W=${1:?usage: b266-time-probe.sh WINE_BUILD_DIR PROBE_EXE}
PROBE=${2:?usage: b266-time-probe.sh WINE_BUILD_DIR PROBE_EXE}
D=:96
export DISPLAY=$D WINEPREFIX=${WINEPREFIX:-/tmp/b266-pfx} WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY
LOG=${LOG:-/tmp/b266-probe.log}
pkill -x -f "Xvfb $D" 2>/dev/null; sleep 1
Xvfb $D -screen 0 800x600x24 >/dev/null 2>&1 &
XPID=$!
sleep 2
cd "$W" || exit 2
[ -d "$WINEPREFIX/drive_c" ] || { timeout 300 ./wine wineboot -i >/dev/null 2>&1; ./server/wineserver -w; }
: > "$LOG"
./wine "$PROBE" 20 > "$LOG" 2>&1 &
for _ in $(seq 1 60); do grep -q '^ready' "$LOG" && break; sleep 1; done
sleep 3
xdotool mousemove 150 150 click 1          # the first X event with a time, handled about 10 s late
for _ in $(seq 1 60); do grep -q '^pumping' "$LOG" && break; sleep 1; done
sleep 2
for _ in 1 2 3; do xdotool mousemove 160 160 click 1; sleep 1; done
for _ in $(seq 1 30); do grep -q '^done' "$LOG" && break; sleep 1; done
./server/wineserver -k 2>/dev/null; kill $XPID 2>/dev/null
cat "$LOG"
# the skew of the clicks that came after the late first one
rc=0
n=0
while read -r skew; do
    n=$((n + 1))
    [ "${skew#-}" -le 2000 ] || rc=1
done < <(grep '^msg 0x0201' "$LOG" | tail -n 3 | sed 's/.*skew=\(-\?[0-9]*\) ms.*/\1/')
[ "$n" -ge 2 ] || { echo "too few click messages ($n)"; rc=1; }
[ "$rc" = 0 ] && echo "PASS: message times follow GetTickCount" || echo "FAIL: message times are off from GetTickCount"
exit $rc
