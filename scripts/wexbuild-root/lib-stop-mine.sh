#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lib-stop-mine.sh: sourced by the headless Wayland and X11 test scripts of this directory. stop_mine stops only what the
# script started itself: the wineserver of its own prefix (and with it that prefix's Wine processes), its foot clients
# (app-id wex-*, with its WINEPREFIX in their environment), a compositor (COMP) left with that WINEPREFIX, and its own Xvfb (XVFB_DISPLAY, for example :97). It never kills every wineserver of the machine, as
# `pkill -9 -x wineserver` does: another session's suite on the same machine uses them too (docs/TOOLING.md). The caller
# sets W (the build) and WINEPREFIX before the first call.
stop_mine() {
    [ -n "$WINEPREFIX" ] && [ -x "$W/server/wineserver" ] && WINEPREFIX=$WINEPREFIX "$W/server/wineserver" -k 2>/dev/null
    kill_mine_matching 'app-id=wex-'
    # a compositor that a killed run of this prefix left; the script's own one (CPID) is ended by the script, and exits cleanly
    [ -n "$COMP" ] && [ -z "$CPID" ] && kill_mine_matching "^$COMP "
    [ -n "$XVFB_DISPLAY" ] && pkill -9 -f "Xvfb $XVFB_DISPLAY " 2>/dev/null
    return 0
}

# kill_mine_matching PATTERN: kills the processes whose command line matches PATTERN (as pkill -f) and whose environment has
# this script's WINEPREFIX, so it does not reach another session's processes of the same name (the shell, the DWM
# service of another prefix).
kill_mine_matching() {
    local pid
    [ -n "$WINEPREFIX" ] || return 0
    for pid in $(pgrep -f "$1" 2>/dev/null); do
        [ "$pid" = "$$" ] && continue
        if tr '\0' '\n' 2>/dev/null < /proc/$pid/environ | grep -qxF "WINEPREFIX=$WINEPREFIX"; then
            kill -9 $pid 2>/dev/null
        fi
    done
    return 0
}
