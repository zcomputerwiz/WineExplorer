#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Services start side by side, as on Windows: W=BUILD [OUT=DIR] bash scripts/service-start-order-check.sh. StartService waits for the
# service's own program only, until its dispatcher is there: not for another service, nor for the auto-start or the delayed list, and
# there is no error 1055. The case "windows" is service-start-order-probe's "run", held against its numbers from Windows 10 (19045).
# About two minutes, 64 and 32 bit and the cases side by side, each in a prefix of its own. Last line "PASS start order".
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

probe() { timeout 200 "$W/wine" "$dir/probe.exe" "$@" 2>> "$dir/log" | tr -d '\r'; }
# (only the signal: a plain -k kills a server that takes longer than 10 seconds to save the registry, on a busy disk)
end() { "$W/server/wineserver" -k2; "$W/server/wineserver" -w; }
control() { "$W/wine" reg add "HKLM\\System\\CurrentControlSet\\$1" /v "$2" /t "${4:-REG_DWORD}" /d "$3" /f >> "$dir/log" 2>&1; }
notes() { tr -d '\r' < "$dir/service-start-order.txt"; }

windows() { probe run; end; }
auto_list() {   # a program starts a service while two slow auto-start services are being started, which stay one after the other
    probe install Quick demand dispatcher 0
    probe install First auto launch 0 Quick; control Services\\First Tag 1
    probe install Slow1 auto named 6 Slow1; control Services\\Slow1 Tag 2
    probe install Slow2 auto named 6 Slow2; control Services\\Slow2 Tag 3
    end; probe wait 2; end; notes
}
delayed_list() {   # the same with the delayed list, 2 seconds after the start
    probe install Quick demand dispatcher 0
    probe install First delayed launch 0 Quick; control Services\\First Tag 1
    probe install Slow1 delayed named 6 Slow1; control Services\\Slow1 Tag 2
    probe install Slow2 delayed named 6 Slow2; control Services\\Slow2 Tag 3
    control Control AutoStartDelay 2000
    end; probe wait 90 &
    for _ in $(seq 160); do grep -qs "^Slow2 runs" "$dir/service-start-order.txt" && break; sleep 0.5; done
    end; wait; notes
}
shutdown_list() {   # the last program ends while the delayed list is at the first of three: the others are not started
    local start   # ("main": a service whose dispatcher has connected does not keep the system up)
    for n in 1 2 3; do probe install Slow$n delayed main 12; done
    control Control AutoStartDelay 2000
    end; probe wait 5; start=$(date +%s%N)
    "$W/server/wineserver" -w
    echo "shutdown: error 0 after $((($(date +%s%N) - start) / 1000000)) ms"
}
ten() {   # ten programs start ten services at once: each runs its own
    for n in 0 1 2 3 4 5 6 7 8 9; do probe install Many$n demand named 2 Many$n; done
    probe wait 40 &
    for n in 0 1 2 3 4 5 6 7 8 9; do probe start Many$n & done
    sleep 20; end; wait; notes
}
same() {   # the same service twice; it is disabled and deleted while it starts
    probe install Slow demand dispatcher 6; probe wait 20 &
    probe start Slow & sleep 1.5
    probe start Slow | sed 's/^Slow/Second/'
    probe disable Slow; probe start Slow | sed 's/^Slow/Disabled/'
    probe delete Slow; sleep 7
    probe state Slow; end; wait
}
never() {   # a program that never becomes a service: only its own caller waits, and gets 1053
    control Control ServicesPipeTimeout 6000
    probe install Never demand dispatcher 60; probe install Quick demand dispatcher 0
    end; probe wait 20 & probe notify Never & sleep 1.5
    probe start Never & sleep 1.5; probe start Quick; sleep 8
    probe state Never; end; wait
}
crash() {   # the service ends before it has reported anything: StartService was right, then the state is "stopped", error 1067
    probe install Gone demand exit 1; probe install Again restart exit 0; probe wait 20 &
    probe start Gone; sleep 3; probe state Gone
    rm -f "$dir/service-start-order.txt"; probe start Again; sleep 4; echo "Again: error 0 after $(grep -c exit "$dir/service-start-order.txt") ms"
    end; wait
}
wrapped() { probe install Wrapped demand wrapped 0; probe wait 10 & probe start Wrapped; sleep 2; probe state Wrapped; end; wait; }
refused() {   # (what services.exe says about it is on its standard error output, that of this prefix's first program)
    export WINEDEBUG=err+service
    # programs that connect to the pipe of a service that is starting, and are not its program
    probe install Parent demand child 3; probe install Slow demand named 6 Slow; probe wait 20 &
    probe start Parent; probe start Slow & sleep 1
    probe service thief 0 thief & probe service orphan 0 orphan & sleep 7
    probe state Slow; probe state Parent; end; wait; notes
}
net() {   # net start says that a service was started when it runs, not before; sc start shows the state as it is
    local start; probe install Late demand main 3; probe install Late2 demand main 3; probe install Gone demand exit 1; probe wait 20 &
    for n in Late Gone; do
        start=$(date +%s%N); "$W/wine" net start $n 2>> "$dir/log" | tr -d '\r'
        echo "$n: error 0 after $((($(date +%s%N) - start) / 1000000)) ms"; probe state $n
    done
    "$W/wine" sc start Late2 2>> "$dir/log" | tr -d '\r'; end; wait
}
drivers() {   # drivers of one group share a process, also when they are started at once; who starts one twice finds it loaded
    for d in http ndis; do control Services\\$d Group WexTest REG_SZ; done
    end; probe wait 25 &
    for d in http ndis; do for n in 1 2 3; do (probe start $d; probe state $d) & done; done
    sleep 12; end; wait
}
second() {   # a second services.exe stays until the first one has started its services, here after 40 seconds
    probe install First auto launch 0 second; control Services\\First Tag 1
    probe install Slow auto dispatcher 40; control Services\\Slow Tag 2
    control Control ServicesPipeTimeout 60000
    end; probe wait 2; end; notes
}

cases="windows auto_list delayed_list shutdown_list ten same never crash wrapped refused net drivers second"
for bits in 64 32; do
    for case in ${CASES:-$cases}; do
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
result() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2${3:+ ($3)}"; failed=1; fi; }
expect() {   # expect CASE NAME ERROR FROM TO: the error, after FROM to TO milliseconds
    local line error ms
    [ -e "$OUT/$1/out.txt" ] || return
    line=$(grep "^$2: .*error" "$OUT/$1/out.txt" | tail -n 1)
    error=$(echo "$line" | sed -n 's/.*error \([0-9]*\) .*/\1/p'); ms=$(echo "$line" | sed -n 's/.*after \([0-9]*\) ms/\1/p')
    [ "$error" = "$3" ] && [ "$ms" -ge "$4" ] && [ "$ms" -le "$5" ]
    result $? "$1: ${line:-$2: nothing}" "expected error $3 after $4 to $5 ms"
}
says() {   # says CASE TIMES TEXT: so many lines are like this
    [ -e "$OUT/$1/out.txt" ] || return
    [ "$(grep -c "$3" "$OUT/$1/out.txt")" = "$2" ]; result $? "$1: $2 times \"$3\""
}
for bits in 64 32; do
    if [ -e "$OUT/windows$bits/out.txt" ]; then
        # Windows: no error at all, everything runs, and only the program that is late for its dispatcher is waited for
        says windows$bits 23 ": error 0 after"; says windows$bits 14 "is in state 4"
        slow=$(grep "error 0 after" "$OUT/windows$bits/out.txt" | awk '$(NF-1) > 4000')
        [ "$(echo "$slow" | wc -l)" = 1 ] && grep -q "StartService(WexProbeA): error 0 after 1[01]...* ms" <<<"$slow"; result $? "windows$bits: one waits, for 10 s" "$slow"
    fi
    for list in auto_list delayed_list; do
        expect $list$bits Quick 0 0 4000
        [ -e "$OUT/$list$bits/out.txt" ] && { [ "$(grep ^Slow "$OUT/$list$bits/out.txt" | tr '\n' ' ')" = "Slow1 begins Slow1 runs Slow2 begins Slow2 runs " ]; result $? "$list$bits: one after the other"; }
    done
    expect shutdown_list$bits shutdown 0 0 5000
    for n in 0 1 2 3 4 5 6 7 8 9; do expect ten$bits Many$n 0 1900 9000; done
    says ten$bits 0 "another service"; says ten$bits 10 "^Many[0-9] runs$"
    expect same$bits Slow 0 5900 10000
    expect same$bits Second 1056 0 1500
    expect same$bits Disabled 1058 0 1500
    says same$bits 1 "^Slow: state 4"
    expect never$bits Never 1053 5900 10000
    expect never$bits Quick 0 0 3000
    says never$bits 1 "^Never: state 1 "
    expect never$bits NotifyNever 0 4000 12000   # (from its own start, 1.5 s before Never's; on a busy computer it is there later)
    expect crash$bits Gone 0 0 900
    says crash$bits 1 "^Gone: state 1 exit 1067 process 0 "
    expect crash$bits Again 0 3 6   # (the starts, in 4 seconds: the first restart at once, then a second between them)
    expect wrapped$bits Wrapped 0 0 5000; says wrapped$bits 1 "^Wrapped: state 4"
    for n in thief orphan child; do expect refused$bits $n 1063 0 3000; done
    expect refused$bits Slow 0 5900 10000
    says refused$bits 0 "another service"; says refused$bits 0 "name of a pipe"; says refused$bits 1 "^Slow runs$"
    says refused$bits 2 ": state 4"
    [ -e "$OUT/refused$bits/log" ] && { grep -q 'process 0*[1-9a-f][0-9a-f]* is not the program of service L"Slow", which is process 0*[1-9a-f]' "$OUT/refused$bits/log"; result $? "refused$bits: services.exe says so"; }
    expect net$bits Late 0 2900 9000; says net$bits 1 "^Late: state 4"; says net$bits 1 "The Late service was started successfully"
    expect net$bits Gone 0 900 6000; says net$bits 0 "The Gone service was started successfully"; says net$bits 1 "START_PENDING"
    says drivers$bits 6 "error \(0\|1056\) after"; says drivers$bits 6 "state 4 "
    [ -e "$OUT/drivers$bits/out.txt" ] && { [ "$(sed -n 's/.*process \([0-9]*\) .*/\1/p' "$OUT/drivers$bits/out.txt" | sort -u | wc -l)" = 1 ]; result $? "drivers$bits: one process"; }
    expect second$bits second 0 36000 48000
done
if [ $failed = 0 ]; then echo "PASS start order"; else echo "FAIL start order ($OUT)"; exit 1; fi
