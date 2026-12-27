#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# evtlog-write-check.sh: the events that programs of session 0 write themselves (wine/wex_evtlog_write.h) get through to a busy
# EventLog service, and one that refuses, hangs or is missing is told to the caller (evtlog-write-test.c). 64- and 32-bit.
# W: the Wine build under test. WINE_INCLUDE: Wine's include folder with wine/wex_evtlog_write.h (default: this checkout's
# wine/include). OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
WINE_INCLUDE=${WINE_INCLUDE:-$SELF_DIR/../wine/include}
[ -f "$WINE_INCLUDE/wine/wex_evtlog_write.h" ] || { echo "refusing to run: no wine/wex_evtlog_write.h in $WINE_INCLUDE (set WINE_INCLUDE)"; exit 2; }
OUT=${OUT:-/root/evtwrite-out}
export WINEPREFIX=${WINEPREFIX:-/root/evtwrite-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
rm -rf "$OUT"; mkdir -p "$OUT"
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -O2 -Wall -idirafter "$WINE_INCLUDE" -o "$OUT/test${a#*:}.exe" "$SELF_DIR/evtlog-write-test.c" -ladvapi32 \
        >"$OUT/build.log" 2>&1 || tool_failed "evtlog-write-test (${a#*:} bit)" "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
cd "$W" || exit 2
finish() { ./server/wineserver -k; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
lab_step boot ./wine wineboot -i
FAIL=0
for b in 64 32; do
    timeout 120 ./wine "Z:$OUT/test$b.exe" 2>/dev/null | tr -d '\r' | tee "$OUT/$b.txt" | sed "s/^/$b: /"
    grep -qx 'evtlog-write-test=PASS' "$OUT/$b.txt" || FAIL=1
done
[ $FAIL = 0 ] && echo "PASS evtlog-write-check" || { echo "FAIL evtlog-write-check"; exit 1; }
