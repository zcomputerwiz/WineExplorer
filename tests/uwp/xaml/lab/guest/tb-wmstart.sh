#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
c=/home/debian/uwp-u1-20261111/claude; export DISPLAY=:99
pkill -x lab-wm; sleep 0.3
[ "$1" = stop ] && { echo stopped; exit 0; }
# gone after a restart of the guest
pgrep -f "Xvfb :99" > /dev/null || { setsid nohup Xvfb :99 -screen 0 1280x800x24 > /dev/null 2>&1 < /dev/null & sleep 2; }
xdpyinfo > /dev/null 2>&1 || { echo "no screen :99"; exit 1; }
gcc -O1 -Wall -o $c/lab-wm $c/lab-wm.c -lX11 || exit 1
setsid nohup $c/lab-wm 40 > $c/lab-wm.log 2>&1 < /dev/null &
sleep 1; cat $c/lab-wm.log
