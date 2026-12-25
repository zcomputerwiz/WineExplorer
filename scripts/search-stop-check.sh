#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# search-stop-check.sh: builds scripts/search-stop-test.c (which includes src/dlls/wexsearch/search_engine.c with file
# functions that block on request) for 64 and 32 bit and runs it: search_stop returns at once while a read or a folder
# listing hangs, nothing is posted after it, nothing leaks, quick starts and stops leave no thread, results are right.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). ENGINE_DIR: a folder with another
# search_engine.c to test instead (to see the old one fail). Last line: PASS or FAIL search-stop-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/search-stop-out}
export WINEPREFIX=${WINEPREFIX:-/root/search-stop-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
SRC_DIR="$SELF_DIR/../src/dlls/wexsearch"
ENGINE_DIR=${ENGINE_DIR:-$SRC_DIR}
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "FAIL missing x86_64-w64-mingw32-gcc"; exit 1; }
command -v i686-w64-mingw32-gcc >/dev/null || { echo "FAIL missing i686-w64-mingw32-gcc"; exit 1; }
mkdir -p "$OUT"
for a in x86_64:64 i686:32; do
    cc=${a%:*}-w64-mingw32-gcc
    bits=${a#*:}
    nice -n 10 "$cc" -O2 -Wall -I"$ENGINE_DIR" -I"$SRC_DIR" -o "$OUT/search-stop-test$bits.exe" \
        "$SELF_DIR/search-stop-test.c" "$SRC_DIR/textmatch.c" -lshlwapi >"$OUT/build-$bits.log" 2>&1 || {
            echo "FAIL build $bits bit:"
            cat "$OUT/build-$bits.log"
            exit 1
        }
    if [ -s "$OUT/build-$bits.log" ]; then
        echo "WARN build $bits bit:"
        cat "$OUT/build-$bits.log"
    fi
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
finish() { "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
nice -n 10 "$W/wine" wineboot -i >/dev/null 2>&1; timeout 60 "$W/server/wineserver" -w
FAIL=0
for b in 64 32; do
    echo "=== $b bit ==="
    # the old search_stop waits for ever on a share that does not answer: the time limit ends such a run
    timeout 180 nice -n 10 "$W/wine" "$OUT/search-stop-test$b.exe" 2>/dev/null | tr -d '\r' | tee "$OUT/run-$b.log"
    grep -q "^PASS search-stop-test:" "$OUT/run-$b.log" || FAIL=1
done
[ $FAIL = 0 ] && { echo "PASS search-stop-check"; exit 0; }
echo "FAIL search-stop-check"; exit 1
