#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lib-stop-mine.sh: sourced by the headless Wayland and X11 test scripts of this directory. stop_mine stops only what the
# script started itself: the wineserver of its own prefix (and with it that prefix's Wine processes), its foot clients
# (app-id wex-*), and its own Xvfb (XVFB_DISPLAY, for example :97). It never kills every wineserver of the machine, as
# `pkill -9 -x wineserver` does: another session's suite on the same machine uses them too (docs/TOOLING.md). The caller
# sets W (the build) and WINEPREFIX before the first call.
stop_mine() {
    [ -n "$WINEPREFIX" ] && [ -x "$W/server/wineserver" ] && WINEPREFIX=$WINEPREFIX "$W/server/wineserver" -k 2>/dev/null
    pkill -9 -f 'app-id=wex-' 2>/dev/null
    [ -n "$XVFB_DISPLAY" ] && pkill -9 -f "Xvfb $XVFB_DISPLAY " 2>/dev/null
    return 0
}
