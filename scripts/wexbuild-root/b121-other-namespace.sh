#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# b121-other-namespace.sh: B121 follow-up S1': the orphan scan destroys only the retained desktop windows whose mark is this
# session's (user, boot and pid namespace). As b121-orphan-desktop.sh, run twice (a pair): after the shell is killed the
# retained desktop's _WEX_RETAINED_DESKTOP is (control) left as it is: the new shell destroys the dead shell's window (it
# proves the scan runs and that this window is one it takes), and (other) rewritten in its pid namespace part only, user and
# boot id as they are (a Wine of another container on the same X display, whose _NET_WM_PID means nothing here): the new
# shell must leave that window alone. Without the namespace in the mark the second run would fail. The wow64 build is W.
RC=0
WORK=${WORK:-/root}
SELF_DIR=$(cd "$(dirname "$0")" && pwd); . "$SELF_DIR/lib-stop-mine.sh"
W=${W:-/root/WE-prefetch/build/wow64}
export WINE_X11_RETAIN_DESKTOP=1 DISPLAY=:95 WINEPREFIX=$WORK/b121n-pfx WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=${WINEDEBUG:--all,+x11drv}
unset WAYLAND_DISPLAY
XVFB_DISPLAY=:95
L=$WORK/b121n-wine.log

run_case()   # run_case control|other
{
    local mode=$1
    stop_mine; sleep 1
    Xvfb :95 -screen 0 1280x800x24 >$WORK/b121n-xvfb.log 2>&1 &
    local XPID=$!; sleep 2
    xterm -geometry 10x2+0+0 -e sleep 600 >/dev/null 2>&1 &   # another X client: the X server must not reset when the shell goes
    local TPID=$!; sleep 1
    rm -f $L; rm -rf $WINEPREFIX; cd $W
    WINEDEBUG=-all timeout 150 ./wine wineboot -i >>$L 2>&1
    timeout 30 ./server/wineserver -w
    (timeout 200 ./wine explorer.exe /desktop=Default,1024x768 /shell >>$L 2>&1 &)
    sleep 15
    kill_mine_matching 'C:.windows.system32.explorer.exe /desktop'
    WINEPREFIX=$WINEPREFIX ./server/wineserver -k9 2>/dev/null
    sleep 3
    local id mark
    id=$(xwininfo -root -tree 2>/dev/null | grep '"Wine Desktop"' | head -1 | awk '{print $1}')
    mark=$(xprop -id "$id" _WEX_RETAINED_DESKTOP 2>/dev/null | sed 's/.*= //')
    mark=${mark//\"/}
    echo "[$mode] the retained desktop $id carries the mark $mark"
    case "$mark" in *:pid:\[*\]) ;; *) RC=1; echo "FAIL [$mode] the mark has no pid namespace: $mark";; esac
    if [ "$mode" = other ]; then
        local other="${mark%pid:*}pid:[1]"   # user and boot id as they are; only the namespace differs
        [ "$other" != "$mark" ] || { RC=1; echo "FAIL [$mode] the rewritten mark equals the real one"; }
        xprop -id "$id" -f _WEX_RETAINED_DESKTOP 8s -set _WEX_RETAINED_DESKTOP "$other"
        echo "[$mode] rewritten to $other"
    fi
    (timeout 150 ./wine explorer.exe /desktop=Default,1024x768 /shell >>$L 2>&1 &)
    sleep 15
    local alive=0
    xwininfo -id "$id" >/dev/null 2>&1 && alive=1
    if [ "$mode" = control ]; then
        if [ $alive = 0 ]; then echo "PASS [control] the dead shell's desktop window $id was destroyed"; else RC=1; echo "FAIL [control] the desktop window $id is still there"; fi
    else
        if [ $alive = 1 ]; then echo "PASS [other] the other namespace's desktop window $id is left alone"; else RC=1; echo "FAIL [other] the desktop window $id of another pid namespace was destroyed"; fi
    fi
    stop_mine; kill $TPID $XPID 2>/dev/null; rm -rf $WINEPREFIX
}

run_case control
run_case other
exit $RC
