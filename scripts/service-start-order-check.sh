#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# StartService while other services start slowly: W=BUILD [OUT=DIR] bash scripts/service-start-order-check.sh. It waits for its
# turn, also between the services of the auto-start and the delayed list; nobody is refused because others are slow. About
# two minutes, 64 and 32 bit and the cases side by side, each in a prefix of its own. Last line "PASS start order".
set -uo pipefail
S=$(cd "$(dirname "$0")" && pwd)
W=${W:?the Wine build (build/wow64)}
OUT=${OUT:-$(mktemp -d /tmp/start-order.XXXXXX)}
mkdir -p "$OUT"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
x86_64-w64-mingw32-gcc -O2 "$S/service-start-order-probe.c" -o "$OUT/probe64.exe" -ladvapi32 || exit 1
i686-w64-mingw32-gcc -O2 "$S/service-start-order-probe.c" -o "$OUT/probe32.exe" -ladvapi32 || exit 1
WINEPREFIX=$OUT/prefix "$W/wine" wineboot.exe -i > "$OUT/prefix.log" 2>&1
WINEPREFIX=$OUT/prefix "$W/server/wineserver" -k2; WINEPREFIX=$OUT/prefix "$W/server/wineserver" -w

probe() { timeout 120 "$W/wine" "$dir/probe.exe" "$@" 2>> "$dir/log" | tr -d '\r'; }
# (only the signal: a plain -k kills a server that takes longer than 10 seconds to save the registry, on a busy disk)
end() { "$W/server/wineserver" -k2; "$W/server/wineserver" -w; }
control() { "$W/wine" reg add "HKLM\\System\\CurrentControlSet\\$1" /v "$2" /t REG_DWORD /d "$3" /f >> "$dir/log" 2>&1; }

auto_list() {   # a program starts a service while two slow auto-start services are ahead: its turn comes after the first
    probe install Quick demand dispatcher 0
    probe install First auto launch 0 Quick; control Services\\First Tag 1
    probe install Slow1 auto dispatcher 8; control Services\\Slow1 Tag 2
    probe install Slow2 auto dispatcher 8; control Services\\Slow2 Tag 3
    end; probe wait 2; end
    tr -d '\r' < "$dir/service-start-order.txt"
}
delayed_list() {   # the same with the delayed list, 2 seconds after the start
    probe install Quick demand dispatcher 0
    probe install First delayed launch 0 Quick; control Services\\First Tag 1
    probe install Slow1 delayed dispatcher 8; control Services\\Slow1 Tag 2
    probe install Slow2 delayed dispatcher 8; control Services\\Slow2 Tag 3
    control Control AutoStartDelay 2000
    end; probe wait 90 &
    for _ in $(seq 160); do grep -qs "^Quick: " "$dir/service-start-order.txt" && break; sleep 0.5; done
    end; wait
    tr -d '\r' < "$dir/service-start-order.txt"
}
shutdown_list() {   # the last program ends while the delayed list is at the first of three: the others are not started
    local start   # ("main": a service whose dispatcher has connected does not keep the system up)
    for n in 1 2 3; do probe install Slow$n delayed main 12; done
    control Control AutoStartDelay 2000
    end; probe wait 5; start=$(date +%s%N)
    "$W/server/wineserver" -w
    echo "shutdown: error 0 after $((($(date +%s%N) - start) / 1000000)) ms"
}
ten() {   # ten programs start ten services at once
    for n in 0 1 2 3 4 5 6 7 8 9; do probe install Many$n demand dispatcher 1; done
    probe wait 40 &
    for n in 0 1 2 3 4 5 6 7 8 9; do probe start Many$n & done
    sleep 25; end; wait
}
changed() {   # the service is disabled, or deleted, while StartService waits
    probe install Slow demand dispatcher 8; probe install Disabled demand dispatcher 0; probe install Deleted demand dispatcher 0
    probe wait 20 &
    probe start Slow & sleep 1
    probe start Disabled & probe start Deleted & sleep 1
    probe disable Disabled; probe remove Deleted
    sleep 9; end; wait
}
nested() {   # a service that starts another one in its own start, before it has reported anything: does not hang
    probe install Quick demand dispatcher 0; probe install Nested demand nested-main 0 Quick
    probe start Nested; sleep 1; tr -d '\r' < "$dir/service-start-order.txt"; end
}
second() {   # a second services.exe stays until the first one has started its services, here after 40 seconds
    probe install First auto launch 0 second; control Services\\First Tag 1
    probe install Slow auto dispatcher 40; control Services\\Slow Tag 2
    control Control ServicesPipeTimeout 60000
    end; probe wait 2; end
    tr -d '\r' < "$dir/service-start-order.txt"
}

cases="auto_list delayed_list shutdown_list ten changed nested second"
for bits in 64 32; do
    for case in $cases; do
        (
            dir=$OUT/$case$bits; mkdir -p "$dir"
            # links: wineserver writes its registry files anew, and nothing here writes into another file
            cp -al "$OUT/prefix" "$dir/prefix"; cp "$OUT/probe$bits.exe" "$dir/probe.exe"
            export WINEPREFIX=$dir/prefix
            $case > "$dir/out.txt" 2>> "$dir/log"
        ) &
    done
done
wait

failed=0
expect() {   # expect CASE NAME ERROR FROM TO: the error, after FROM to TO milliseconds
    local line error ms
    line=$(grep "^$2: .*error" "$OUT/$1/out.txt" | tail -n 1)
    error=$(echo "$line" | sed -n 's/.*error \([0-9]*\) .*/\1/p'); ms=$(echo "$line" | sed -n 's/.*after \([0-9]*\) ms/\1/p')
    if [ "$error" = "$3" ] && [ "$ms" -ge "$4" ] && [ "$ms" -le "$5" ]; then echo "ok   $1: $line"
    else echo "FAIL $1: ${line:-$2: nothing} (expected error $3 after $4 to $5 ms)"; failed=1; fi
}
for bits in 64 32; do
    expect auto_list$bits Quick 0 3000 11000
    expect delayed_list$bits Quick 0 3000 11000
    expect shutdown_list$bits shutdown 0 0 14000
    for n in 0 1 2 3 4 5 6 7 8 9; do expect ten$bits Many$n 0 900 20000; done
    expect changed$bits Slow 0 7900 12000
    expect changed$bits Disabled 1058 4000 12000
    expect changed$bits Deleted 1072 4000 12000
    expect nested$bits nested-main 1055 2900 5000   # (as in stock Wine)
    expect nested$bits Nested 0 2900 6000
    expect second$bits second 0 36000 48000
done
if [ $failed = 0 ]; then echo "PASS start order"; else echo "FAIL start order ($OUT)"; exit 1; fi
