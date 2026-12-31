#!/bin/bash
# A program that hangs must not stop the desktop (BGFX-72): hung-program-probe.c in a session with the shell running, X11 or Wayland.
#
#   hung-program.sh          about a minute; the last line is PASS or FAIL
#
# Environment: DISPLAY or WAYLAND_DISPLAY, WINEPREFIX, WINE (the wine program), RUN (how to run it as the prefix's user, "" when it is that
# already), OUT (a folder that user can write to). No other window with a taskbar button. Needs mingw-w64.
#
# Copyright 2026 WineExplorer Desktop Environment Project
#
# SPDX-License-Identifier: GPL-2.0-or-later
S=$(cd "$(dirname "$0")" && pwd); O=${OUT:?}
x86_64-w64-mingw32-gcc -municode -O2 -Wall -o "$O/hung-probe.exe" "$S/../hung-program-probe.c" || exit 2
$RUN timeout 120 ${WINE:-wine} "$O/hung-probe.exe" 2>/dev/null | stdbuf -oL tr -d '\r' | tee "$O/hung-probe.txt"
[ "$(tail -n 1 "$O/hung-probe.txt")" = end ] && ! grep -q '^FAIL' "$O/hung-probe.txt" && { echo "PASS hung program"; exit 0; }
echo "FAIL hung program"; exit 1
