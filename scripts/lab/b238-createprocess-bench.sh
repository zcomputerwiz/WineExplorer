#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b238-createprocess-bench.sh: WO-0c. A 200-call CreateProcess burst (64- and 32-bit), 5 runs each under the
# exclusive timing lock, medians printed. WINE_BUILD_DIR selects the build; the prefix is $B238_WO0C_DIR/pfx.
# B238 WO-0c: the 200-call CreateProcess burst on today's direct-fork route (Wine ca2accdb, plain prefix), 64- and
# 32-bit, 5 runs each, every run under the exclusive timing lock and after the 1-minute load average is below 3.
set -u
SRC=$(cd "$(dirname "$0")/.." && pwd)    # scripts/
T=${B238_WO0C_DIR:-/root/b238-wo0c}
B=${WINE_BUILD_DIR:-$T/build/wow64}
export WINEPREFIX=$T/pfx WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR
cd "$T"
x86_64-w64-mingw32-gcc -O1 -o b238bench64.exe "$SRC/b238-createprocess-bench.c"
i686-w64-mingw32-gcc -O1 -o b238bench32.exe "$SRC/b238-createprocess-bench.c"
if [ ! -d "$WINEPREFIX" ]; then "$B/wine" wineboot -i > /dev/null 2>&1; "$B/server/wineserver" -w; fi
cp b238bench64.exe b238bench32.exe "$WINEPREFIX/drive_c/"
"$B/server/wineserver" -p 60    # keep one server for the runs (as session 0's server is long-lived)
echo "machine: $(hostname), $(nproc) threads; wine $(cd "$T/wine" 2>/dev/null; echo ca2accdb); build $B"
out=$T/bench-$(date +%Y%m%d-%H%M%S).txt
for arch in 64 32; do
    "$B/wine" "C:\\b238bench$arch.exe" 10 "C:\\b238bench$arch.exe" > /dev/null 2>&1    # warm-up
    for run in 1 2 3 4 5; do
        for i in $(seq 1 60); do
            l=$(cut -d' ' -f1 /proc/loadavg); awk -v l="$l" 'BEGIN{exit !(l < 3)}' && break; sleep 10
        done
        line=$(flock -o /mnt/wsl/wex-timing.lock "$B/wine" "C:\\b238bench$arch.exe" 200 "C:\\b238bench$arch.exe" 2>/dev/null | tr -d '\r')
        echo "arch=$arch run=$run load=$(cut -d' ' -f1 /proc/loadavg) $line" | tee -a "$out"
    done
done
for arch in 64 32; do
    grep "arch=$arch " "$out" | sed 's/.* ms=\([0-9.]*\).*/\1/' | sort -n | awk -v a=$arch '{v[NR]=$1} END{print "MEDIAN arch=" a " ms=" v[3] " (of " NR ")"}' | tee -a "$out"
done
"$B/server/wineserver" -k
echo "results: $out"
