#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# textmatch-check.sh: standalone tests and 200 MB ASCII benchmark for src/dlls/wexsearch/textmatch.c (B349).
# Builds and runs textmatch-test.exe and the random test textmatch-fuzz.exe (always the same seed; ROUNDS, 20000) for 64 and 32 bit.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL textmatch-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/textmatch-out}
export WINEPREFIX=${WINEPREFIX:-/root/textmatch-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
SRC_DIR="$SELF_DIR/../src/dlls/wexsearch"
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "FAIL missing x86_64-w64-mingw32-gcc"; exit 1; }
command -v i686-w64-mingw32-gcc >/dev/null || { echo "FAIL missing i686-w64-mingw32-gcc"; exit 1; }
mkdir -p "$OUT"
for a in x86_64:64 i686:32; do
    cc=${a%:*}-w64-mingw32-gcc
    bits=${a#*:}
    nice -n 10 "$cc" -O2 -Wall -Wextra -I"$SRC_DIR" -o "$OUT/textmatch-test$bits.exe" \
        "$SELF_DIR/textmatch-test.c" "$SRC_DIR/textmatch.c" >"$OUT/build-$bits.log" 2>&1 || {
            echo "FAIL build $bits bit:"
            cat "$OUT/build-$bits.log"
            exit 1
        }
    nice -n 10 "$cc" -O2 -Wall -I"$SRC_DIR" -o "$OUT/textmatch-fuzz$bits.exe" \
        "$SELF_DIR/textmatch-fuzz.c" "$SRC_DIR/textmatch.c" >>"$OUT/build-$bits.log" 2>&1 || {
            echo "FAIL build of the random test, $bits bit:"
            cat "$OUT/build-$bits.log"
            exit 1
        }
    if [ -s "$OUT/build-$bits.log" ]; then
        echo "WARN build $bits bit:"
        cat "$OUT/build-$bits.log"
    fi
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
finish() { "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
nice -n 10 "$W/wine" wineboot -i >/dev/null 2>&1; timeout 60 "$W/server/wineserver" -w
FAIL=0
for b in 64 32; do
    echo "=== $b bit ==="
    nice -n 10 "$W/wine" "$OUT/textmatch-test$b.exe" 2>/dev/null | tr -d '\r' | tee "$OUT/run-$b.log"
    grep -q "^PASS textmatch-test:" "$OUT/run-$b.log" || FAIL=1
    nice -n 10 "$W/wine" "$OUT/textmatch-fuzz$b.exe" "${ROUNDS:-20000}" 7 2>/dev/null | tr -d '\r' | tee "$OUT/fuzz-$b.log"
    grep -q "^PASS textmatch-fuzz" "$OUT/fuzz-$b.log" || FAIL=1
done
[ $FAIL = 0 ] && { echo "PASS textmatch-check"; exit 0; }
echo "FAIL textmatch-check"; exit 1
