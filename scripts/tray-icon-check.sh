#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# tray-icon-check.sh: the icons that the shell keeps in the notification area (src/include/wextray.h: volume, power, updates and
# network) with a taskbar that refuses the first add, loses an icon or starts again (tray-icon-test.c). 64- and 32-bit.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-/root/trayicon-out}
export WINEPREFIX=${WINEPREFIX:-/root/trayicon-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
rm -rf "$OUT"; mkdir -p "$OUT"
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -O2 -Wall -I"$SELF_DIR/../src/include" -o "$OUT/test${a#*:}.exe" "$SELF_DIR/tray-icon-test.c" -luser32 -lshell32 \
        >"$OUT/build.log" 2>&1 || tool_failed "tray-icon-test (${a#*:} bit)" "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for _ in $(seq 80); do [ -s "$OUT/display" ] && break; sleep 0.25; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i
FAIL=0
for b in 64 32; do
    timeout 120 ./wine "Z:$OUT/test$b.exe" 2>/dev/null | tr -d '\r' | tee "$OUT/$b.txt" | sed "s/^/$b: /"
    grep -qx 'tray-icon-test=PASS' "$OUT/$b.txt" || FAIL=1
done
[ $FAIL = 0 ] && echo "PASS tray-icon-check" || { echo "FAIL tray-icon-check"; exit 1; }
