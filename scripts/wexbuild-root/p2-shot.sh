#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
LIBDIR=$(cd "$(dirname "$0")" && pwd)
cd /root/WE-prefetch/build/wow64
W=$PWD
export WINEPREFIX=/root/dwm-pfx6 WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all DISPLAY=:0
. "$LIBDIR/lib-stop-mine.sh"
stop_mine; sleep 1
./wine reg add 'HKCU\Software\WineExplorer\Shell' /v DwmService /t REG_DWORD /d $1 /f >/dev/null 2>&1
(timeout 40 ./wine explorer.exe /desktop=dwmshot,800x600 notepad >/dev/null 2>&1 &)
sleep 15
ps -eo pid,cmd | grep -c "[d]wm.exe"
import -window root /root/shot-dwm$1.png
