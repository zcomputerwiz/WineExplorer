#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# b121-other-namespace.sh: B121 follow-up S1': the orphan scan destroys only the retained desktop windows whose mark is this
# session's (user, boot and pid namespace). As b121-orphan-desktop.sh, but after the shell is killed the retained desktop's
# _WEX_RETAINED_DESKTOP is rewritten to name another pid namespace (a Wine of another container on the same X display, whose
# _NET_WM_PID means nothing here): the new shell must leave that window alone, where b121-orphan-desktop.sh, with
# the right mark, destroys it. The wow64 build is W.
RC=0
WORK=${WORK:-/root}
SELF_DIR=$(cd "$(dirname "$0")" && pwd); . "$SELF_DIR/lib-stop-mine.sh"
W=${W:-/root/WE-chrome/build/wow64}
export WINE_X11_RETAIN_DESKTOP=1 DISPLAY=:95 WINEPREFIX=$WORK/b121n-pfx WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=${WINEDEBUG:--all,+x11drv}
unset WAYLAND_DISPLAY
XVFB_DISPLAY=:95; stop_mine; sleep 1
Xvfb :95 -screen 0 1280x800x24 >$WORK/b121n-xvfb.log 2>&1 &
XPID=$!; sleep 2
xterm -geometry 10x2+0+0 -e sleep 600 >/dev/null 2>&1 &   # another X client: the X server must not reset when the shell goes
TPID=$!; sleep 1
L=$WORK/b121n-wine.log; rm -f $L
rm -rf $WINEPREFIX; cd $W
WINEDEBUG=-all timeout 150 ./wine wineboot -i >>$L 2>&1
timeout 30 ./server/wineserver -w
(timeout 200 ./wine explorer.exe /desktop=Default,1024x768 /shell >>$L 2>&1 &)
sleep 15
kill_mine_matching 'C:.windows.system32.explorer.exe /desktop'
WINEPREFIX=$WINEPREFIX ./server/wineserver -k9 2>/dev/null
sleep 3
id=$(xwininfo -root -tree 2>/dev/null | grep '"Wine Desktop"' | head -1 | awk '{print $1}')
mark=$(xprop -id "$id" _WEX_RETAINED_DESKTOP 2>/dev/null | sed 's/.*= //')
echo "the retained desktop $id carries the mark $mark"
case "$mark" in *pid:*) ;; *) RC=1; echo "FAIL the mark has no pid namespace: $mark";; esac
xprop -id "$id" -f _WEX_RETAINED_DESKTOP 8s -set _WEX_RETAINED_DESKTOP "0:another-boot:pid:[1]"
(timeout 150 ./wine explorer.exe /desktop=Default,1024x768 /shell >>$L 2>&1 &)
sleep 15
# a window manager may have framed the old window (its title shows twice then): what counts is that it still exists
if xwininfo -id "$id" >/dev/null 2>&1; then echo "PASS the other namespace's desktop window $id is left alone"; else RC=1; echo "FAIL the desktop window $id of another pid namespace was destroyed"; fi
stop_mine; kill $TPID $XPID; rm -rf $WINEPREFIX
exit $RC
