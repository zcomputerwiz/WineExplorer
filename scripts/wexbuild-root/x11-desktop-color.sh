#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-desktop-color.sh: a background colour chosen on the Desktop page of Display Properties is there at once and
# at the next logon. X server without a VM, half a minute.
# W: the Wine build. BITS=32: the 32-bit Display Properties. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11desktopcolor-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11desktopcolor-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
cc=x86_64-w64-mingw32-gcc; [ "$BITS" != 32 ] || cc=i686-w64-mingw32-gcc
need_tools Xvfb $cc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.log
$cc -O2 -o "$OUT/probe.exe" "$SELF_DIR/desktop-color-probe.c" -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
export DISPLAY=:$(cat "$OUT/display")
fails=0
is() { if [ "$2" = "$3" ]; then echo "PASS $1: $2"; else echo "FAIL $1: $2, not $3"; fails=$((fails + 1)); fi; }
seen() { timeout 60 ./wine "$OUT/probe.exe" 2>/dev/null | tr -d '\r'; }
lab_step boot ./wine wineboot -i
before=$(seen); [ "$before" != "12 34 56" ] || { echo "FAIL the colour is there before it is chosen"; exit 1; }
timeout 90 ./wine "$OUT/probe.exe" 12 34 56 >"$OUT/probe.log" 2>/dev/null || { echo "FAIL the colour cannot be chosen: $(tr -d '\r' <"$OUT/probe.log")"; exit 1; }
is "at once" "$(seen)" "12 34 56"
timeout 60 ./server/wineserver -k; timeout 60 ./server/wineserver -w
is "at the next logon" "$(seen)" "12 34 56"
if [ $fails = 0 ]; then echo "PASS x11 desktop-color"; else echo "FAIL x11 desktop-color: $fails (before: $before)"; exit 1; fi
