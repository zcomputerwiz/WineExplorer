#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
LIBDIR=$(cd "$(dirname "$0")" && pwd)
# run dcomp test with traces in a plain prefix on Xvfb
cd /root/WE-prefetch/build/wow64
W=$PWD
export DISPLAY=:79 WINEPREFIX=/root/dc-pfx WINEDLLOVERRIDES="mscoree,mshtml="
. "$LIBDIR/lib-stop-mine.sh"
XVFB_DISPLAY=$DISPLAY
stop_mine; sleep 1
Xvfb :79 -screen 0 1024x768x24 >/dev/null 2>&1 &
sleep 2
[ -d $WINEPREFIX ] || timeout 150 ./wine wineboot -i >/dev/null 2>&1
WINEDEBUG=trace+dcomp,trace+d3d,trace+dxgi timeout 90 ./wine dlls/dcomp/tests/x86_64-windows/dcomp_test.exe dcomp >/root/dc1.log 2>&1
grep -aE "Test failed|tests executed" /root/dc1.log
grep -aiE "aux|target_scene|surface|frame|fixme|err:|warn" /root/dc1.log | grep -v "trace:dcomp:dcomp_visual_Set\|AddRef\|Release" | cut -c1-200 | head -40
stop_mine
