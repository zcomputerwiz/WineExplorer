#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
LIBDIR=$(cd "$(dirname "$0")" && pwd)
# run the dxgi conformance test in a plain prefix on Xvfb (no shell)
cd /root/WE-prefetch/build/wow64
W=$PWD
export DISPLAY=:80 WINEPREFIX=/root/dxgi-pfx WINEDLLOVERRIDES="mscoree,mshtml="
. "$LIBDIR/lib-stop-mine.sh"
XVFB_DISPLAY=$DISPLAY
stop_mine; sleep 1
Xvfb :80 -screen 0 1024x768x24 >/dev/null 2>&1 &
sleep 2
[ -d $WINEPREFIX ] || timeout 150 ./wine wineboot -i >/dev/null 2>&1
timeout 180 ./wine dlls/dxgi/tests/x86_64-windows/dxgi_test.exe dxgi 2>&1 | grep -aE "Test failed|tests executed|todo_wine|fail\(|ok\(" | head -80
stop_mine
