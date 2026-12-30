#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dwm-backdrop-lock-stress.sh: runs scripts/dwm-backdrop-lock-stress.c (the lock order of window_surface_flush against
# apply_window_pos, the Notepad startup stall) RUNS times on Xvfb and prints each verdict: PASS, DEADLOCK, HUNG (killed by
# timeout: a deadlock that holds the user lock blocks the watching thread too) or "no result" (the program died, for example
# on the x11drv BadWindow error of B154, which says nothing about the lock). W, PROBE, SECS, RUNS name the build, the
# program, its duration and the number of runs. Exit status 1 if any run hung or deadlocked.
LIBDIR=$(cd "$(dirname "$0")" && pwd)
W=${W:-/root/WE-prefetch/build/wow64}
PROBE=${PROBE:-/root/dwm-backdrop-lock-stress.exe}
SECS=${SECS:-12}; RUNS=${RUNS:-6}
WINEPREFIX=${WINEPREFIX:-/root/bdl-pfx}; XVFB_DISPLAY=:98
export WINEPREFIX DISPLAY=$XVFB_DISPLAY WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=-all
unset WAYLAND_DISPLAY
. "$LIBDIR/lib-stop-mine.sh"
stop_mine; sleep 1
Xvfb $XVFB_DISPLAY -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER >/dev/null 2>&1 &
sleep 2
cd "$W" || exit 1
[ -d "$WINEPREFIX/drive_c" ] || { timeout 150 ./wine wineboot -i >/dev/null 2>&1; timeout 30 ./server/wineserver -w; }
RC=0
for n in $(seq 1 $RUNS); do
    timeout $((SECS + 30)) ./wine "$PROBE" $SECS > /tmp/bdl-$$.log 2>&1; rc=$?
    res=$(tr -d '\r' < /tmp/bdl-$$.log | grep -a -E 'PASS|DEADLOCK' | head -1)
    [ -z "$res" ] && [ $rc = 124 ] && res="HUNG (killed by timeout)"
    [ -z "$res" ] && res="no result (rc $rc, X errors $(grep -a -c 'X Error' /tmp/bdl-$$.log))"
    case "$res" in HUNG*|DEADLOCK*) RC=1 ;; esac
    echo "run $n: $res"
    stop_mine; sleep 1
    Xvfb $XVFB_DISPLAY -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER >/dev/null 2>&1 & sleep 1
done
rm -f /tmp/bdl-$$.log
stop_mine
exit $RC
