#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The shell's registration for password prompts (wexhost's WexAgentStart) with a polkit that answers late or not at all, as
# on a slow start, or that is restarted: W=BUILD [OUT=DIR] bash scripts/polkit-agent-check.sh. About a minute, 64 and 32 bit side by side; a
# private bus, no polkit, no display. Last line "PASS polkit agent".
set -uo pipefail
S=$(cd "$(dirname "$0")" && pwd)
W=${W:?the Wine build (build/wow64)}
OUT=${OUT:-$(mktemp -d /tmp/polkit-agent.XXXXXX)}
mkdir -p "$OUT"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY

x86_64-w64-mingw32-gcc -O2 "$S/polkit-agent-probe.c" -o "$OUT/probe64.exe" -I"$S/../src/include" -L"$W/dlls/wexhost/x86_64-windows" -lwexhost || exit 1
i686-w64-mingw32-gcc -O2 "$S/polkit-agent-probe.c" -o "$OUT/probe32.exe" -I"$S/../src/include" -L"$W/dlls/wexhost/i386-windows" -lwexhost || exit 1

start_bus() {   # start_bus DIR: sets bus
    rm -f "$1/bus"
    dbus-daemon --config-file="$1/bus.conf" --nofork --nopidfile >> "$1/bus.log" 2>&1 &
    bus=$!
    for _ in $(seq 100); do [ -S "$1/bus" ] && break; sleep 0.1; done
}
start_polkit() {   # start_polkit DIR FILE ANSWER...: sets fake
    local dir=$1 file=$2
    shift 2
    DBUS_SYSTEM_BUS_ADDRESS="unix:path=$dir/bus" python3 "$S/polkit-agent-fake-bus.py" "$@" > "$dir/$file" 2>&1 &
    fake=$!
    for _ in $(seq 100); do grep -q ready "$dir/$file" && break; sleep 0.1; done
}
run() {   # run NAME PROBE-ARGUMENTS -- ANSWER...: the probe against a stand-in with these answers
    local dir=$OUT/$1 bits=${1%%-*} case=${1#*-} args=() bus fake probe
    shift
    while [ "$1" != -- ]; do args+=("$1"); shift; done
    shift
    mkdir -p "$dir"
    cat > "$dir/bus.conf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path=$dir/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>
EOF
    start_bus "$dir"
    start_polkit "$dir" polkit.txt "$@"
    WINEPREFIX=$OUT/prefix DBUS_SYSTEM_BUS_ADDRESS="unix:path=$dir/bus" XDG_SESSION_ID=c9 timeout 60 "$W/wine" "$OUT/probe$bits.exe" "${args[@]}" \
        2> "$dir/err.txt" > "$dir/probe.txt" &
    probe=$!
    if [ "${args[0]}" = lost ] && [ "$case" != forged ]; then   # polkit, or the bus with it, is restarted while a request is open
        for _ in $(seq 200); do grep -q "^first request" "$dir/probe.txt" && break; sleep 0.1; done
        kill "$fake"
        mv "$dir/polkit.txt" "$dir/polkit-first.txt"
        if [ "$case" = bus ]; then kill "$bus"; wait "$bus"; sleep 2; start_bus "$dir"; fi
        start_polkit "$dir" polkit.txt "$@"
    fi
    wait "$probe"
    sed -i 's/\r$//' "$dir/probe.txt"
    kill "$fake" "$bus" 2>/dev/null
}

WINEPREFIX=$OUT/prefix "$W/wine" wineboot.exe -i > "$OUT/wineboot.txt" 2>&1
for bits in 64 32; do
    run $bits-late wait 40 -- hang fail ok &     # no answer to the first call (10 s), an error for the second
    run $bits-ready wait 20 -- ok &
    run $bits-withdrawn wait 20 -- ok:9 &       # (the agent keeps 8 requests at most)
    run $bits-restarted lost 15 -- ok &
    run $bits-bus lost 15 -- ok &
    run $bits-forged lost 8 -- ok:forged &     # another program says that polkit was restarted
    run $bits-stop stop -- hang &
done
wait
WINEPREFIX=$OUT/prefix "$W/server/wineserver" -k

failed=0
check() {   # check NAME WHAT COMMAND...
    local name=$1 what=$2
    shift 2
    if "$@"; then echo "ok   $name: $what"; else echo "FAIL $name: $what"; failed=1; fi
}
within() { local ms; ms=$(sed -n "s/^$2: .*after \([0-9]*\) ms\$/\1/p" "$OUT/$1/probe.txt"); [ -n "$ms" ] && [ "$ms" -lt "$3" ]; }
for bits in 64 32; do
    for name in $bits-late $bits-ready $bits-stop; do
        check "$name" "the start does not wait for polkit" within "$name" start 3000
    done
    for name in $bits-late $bits-ready $bits-withdrawn $bits-restarted $bits-bus; do
        check "$name" "a password request arrives" grep -q '^request: org.example.test for root' "$OUT/$name/probe.txt"
        check "$name" "the answer does not block the password window" within "$name" answer 2000
        check "$name" "polkit gets the answer" grep -q 'agent: cookie-0 org.freedesktop.PolicyKit1.Error.Cancelled' "$OUT/$name/polkit.txt"
    done
    check $bits-late "three tries" [ "$(grep -c ' register c9 ' "$OUT/$bits-late/polkit.txt")" = 3 ]
    check $bits-ready "one try" [ "$(grep -c ' register c9 ' "$OUT/$bits-ready/polkit.txt")" = 1 ]
    check $bits-withdrawn "an answer to a withdrawn request says so" grep -q '^withdrawn: error 1168' "$OUT/$bits-withdrawn/probe.txt"
    for name in $bits-restarted $bits-bus; do
        check "$name" "the window of a lost request closes" grep -q '^its window: closes' "$OUT/$name/probe.txt"
        check "$name" "registered anew, once" [ "$(grep -c ' register c9 ' "$OUT/$name/polkit.txt")" = 1 ]
    done
    check $bits-forged "another program sends the bus's signal" grep -q 'forged signal sent' "$OUT/$bits-forged/polkit.txt"
    check $bits-forged "the window stays" grep -q '^its window: stays' "$OUT/$bits-forged/probe.txt"
    check $bits-forged "nothing registers again" [ "$(grep -c ' register c9 ' "$OUT/$bits-forged/polkit.txt")" = 1 ]
    check $bits-stop "stopping does not hang" within $bits-stop stop 9000
done
if [ $failed = 0 ]; then echo "PASS polkit agent"
else tail -n 20 "$OUT"/*/probe.txt "$OUT"/*/polkit.txt; echo "FAIL polkit agent ($OUT)"; exit 1; fi
