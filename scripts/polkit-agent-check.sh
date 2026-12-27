#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The shell's registration for password prompts (wexhost's WexAgentStart) with a polkit that answers late or not at all, as
# on a slow start: W=BUILD [OUT=DIR] bash scripts/polkit-agent-check.sh. About a minute, 64 and 32 bit side by side; a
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

run() {   # run NAME PROBE-ARGUMENTS -- ANSWER...: the probe against a stand-in with these answers
    local dir=$OUT/$1 bits=${1%%-*} args=() bus fake
    shift
    while [ "$1" != -- ]; do args+=("$1"); shift; done
    shift
    mkdir -p "$dir"
    cat > "$dir/bus.conf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path=$dir/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>
EOF
    dbus-daemon --config-file="$dir/bus.conf" --nofork --nopidfile > "$dir/bus.log" 2>&1 &
    bus=$!
    for _ in $(seq 100); do [ -S "$dir/bus" ] && break; sleep 0.1; done
    DBUS_SYSTEM_BUS_ADDRESS="unix:path=$dir/bus" python3 "$S/polkit-agent-fake-bus.py" "$@" > "$dir/polkit.txt" 2>&1 &
    fake=$!
    for _ in $(seq 100); do grep -q ready "$dir/polkit.txt" && break; sleep 0.1; done
    WINEPREFIX=$OUT/prefix DBUS_SYSTEM_BUS_ADDRESS="unix:path=$dir/bus" XDG_SESSION_ID=c9 timeout 60 "$W/wine" "$OUT/probe$bits.exe" "${args[@]}" \
        2> "$dir/err.txt" | tr -d '\r' > "$dir/probe.txt"
    kill "$fake" "$bus" 2>/dev/null
}

WINEPREFIX=$OUT/prefix "$W/wine" wineboot.exe -i > "$OUT/wineboot.txt" 2>&1
for bits in 64 32; do
    run $bits-late wait 40 -- hang fail ok &     # no answer to the first call (10 s), an error for the second
    run $bits-ready wait 20 -- ok &
    run $bits-withdrawn wait 20 -- ok:9 &       # (the agent keeps 8 requests at most)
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
    for name in $bits-late $bits-ready $bits-withdrawn; do
        check "$name" "a password request arrives" grep -q '^request: org.example.test for root' "$OUT/$name/probe.txt"
        check "$name" "the answer does not block the password window" within "$name" answer 2000
        check "$name" "polkit gets the answer" grep -q 'agent: cookie-0 org.freedesktop.PolicyKit1.Error.Cancelled' "$OUT/$name/polkit.txt"
    done
    check $bits-late "three tries" [ "$(grep -c ' register c9 ' "$OUT/$bits-late/polkit.txt")" = 3 ]
    check $bits-ready "one try" [ "$(grep -c ' register c9 ' "$OUT/$bits-ready/polkit.txt")" = 1 ]
    check $bits-withdrawn "an answer to a withdrawn request says so" grep -q '^withdrawn: error 1168' "$OUT/$bits-withdrawn/probe.txt"
    check $bits-stop "stopping does not hang" within $bits-stop stop 9000
done
[ $failed = 0 ] && echo "PASS polkit agent" || { tail -n 20 "$OUT"/*/probe.txt "$OUT"/*/polkit.txt; echo "FAIL polkit agent ($OUT)"; exit 1; }
