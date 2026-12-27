#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# How long the service manager waits for a service to answer: W=BUILD [OUT=DIR] bash scripts/service-slow-check.sh. As
# Windows 30 seconds, or what ServicesPipeTimeout (a REG_DWORD, in milliseconds) says. About a minute, 64 and 32 bit and
# the settings side by side, each in a prefix of its own. Last line "PASS slow services".
set -uo pipefail
S=$(cd "$(dirname "$0")" && pwd)
W=${W:?the Wine build (build/wow64)}
OUT=${OUT:-$(mktemp -d /tmp/service-slow.XXXXXX)}
mkdir -p "$OUT"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
x86_64-w64-mingw32-gcc -O2 "$S/service-slow-probe.c" -o "$OUT/probe64.exe" -ladvapi32 || exit 1
i686-w64-mingw32-gcc -O2 "$S/service-slow-probe.c" -o "$OUT/probe32.exe" -ladvapi32 || exit 1

run() {   # run NAME "TYPE DATA" SERVICE BITS SECONDS: the service, with this ServicesPipeTimeout ("" for none)
    local value
    export WINEPREFIX=$OUT/$1-$3$4
    cp -al "$OUT/prefix" "$WINEPREFIX"   # links: wineserver writes its registry files anew, and /tmp can be small
    if [ -n "$2" ]; then   # (services.exe reads it when it starts, as on Windows, where it takes a restart)
        read -r -a value <<< "$2"
        "$W/wine" reg add 'HKLM\System\CurrentControlSet\Control' /v ServicesPipeTimeout /t "${value[0]}" /d "${value[1]}" /f > "$WINEPREFIX.log" 2>&1
        "$W/server/wineserver" -k; "$W/server/wineserver" -w
    fi
    timeout 100 "$W/wine" "$OUT/probe$4.exe" start "$3$4" "$5" 2>> "$WINEPREFIX.log" | tr -d '\r' > "$WINEPREFIX.txt"
    "$W/server/wineserver" -k
}
# (a prefix for each: a service manager starts one service after the other)
WINEPREFIX=$OUT/prefix "$W/wine" wineboot.exe -i > "$OUT/prefix.log" 2>&1
WINEPREFIX=$OUT/prefix "$W/server/wineserver" -k; WINEPREFIX=$OUT/prefix "$W/server/wineserver" -w
for bits in 64 32; do
    run default "" answers $bits 20 &
    run default "" never $bits 600 &
    run dword "REG_DWORD 5000" answers $bits 1 &
    run dword "REG_DWORD 5000" late $bits 15 &
    run string "REG_SZ 5000" late $bits 15 &
done
wait

failed=0
expect() {   # expect PREFIX SERVICE ERROR FROM TO: the error, after FROM to TO milliseconds
    local line error ms
    line=$(grep "^$2: " "$OUT/$1-$2.txt")
    error=$(echo "$line" | sed -n 's/.*error \([0-9]*\) .*/\1/p'); ms=$(echo "$line" | sed -n 's/.*after \([0-9]*\) ms/\1/p')
    if [ "$error" = "$3" ] && [ "$ms" -ge "$4" ] && [ "$ms" -le "$5" ]; then echo "ok   $1: $line"
    else echo "FAIL $1: ${line:-$2: nothing} (expected error $3 after $4 to $5 ms)"; failed=1; fi
}
for bits in 64 32; do
    expect default answers$bits 0 19000 29000
    expect default never$bits 1053 29000 36000
    expect dword answers$bits 0 900 4900
    expect dword late$bits 1053 4900 9000
    expect string late$bits 1053 4900 9000   # (stock Wine's form)
done
[ $failed = 0 ] && echo "PASS slow services" || { echo "FAIL slow services ($OUT)"; exit 1; }
