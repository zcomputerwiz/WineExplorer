#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# network-connections-check.sh: tests Network Connections (wexhost NetworkManager D-Bus calls,
# DNS flush, Wi-Fi join failure/success, hidden generated bridges, permission denial, no-NM
# fallback, and passphrase redaction) on a private D-Bus with scripts/net-fake-bus.py.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
set -u
[ -n "${W:-}" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/tmp/net-check-out}
export WINEPREFIX=${WINEPREFIX:-/tmp/net-check-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
rm -f "$OUT/bus.log" "$OUT/bus.log.deny" "$OUT/bus.log.bad" "$OUT/bus.log.no_reapply" "$OUT/probe.exe"

for tool in dbus-daemon python3 x86_64-w64-mingw32-gcc; do
    command -v "$tool" >/dev/null 2>&1 || { echo "missing tool: $tool"; exit 2; }
done

x86_64-w64-mingw32-gcc -Wall -Werror -I "$SELF_DIR/../src/include" \
    "$SELF_DIR/network-connections-probe.c" \
    -o "$OUT/probe.exe" || { echo "FAIL compile probe"; exit 1; }

export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DBUS_SESSION_BUS_ADDRESS

cd "$W" || exit 2
BPID=""
FPID=""
cleanup() {
    [ -n "$FPID" ] && kill "$FPID" 2>/dev/null || true
    [ -n "$BPID" ] && kill "$BPID" 2>/dev/null || true
    ./server/wineserver -k >/dev/null 2>&1 || true
    rm -rf "${WINEPREFIX:?}"
}
trap cleanup EXIT

start_bus() {
    local addr_file="$OUT/bus.addr"
    rm -f "$addr_file"
    dbus-daemon --session --fork --print-address=3 --print-pid=4 3>"$addr_file" 4>"$OUT/bus.pid" || return 1
    BPID=$(cat "$OUT/bus.pid")
    DBUS_SYSTEM_BUS_ADDRESS=$(cat "$addr_file")
    export DBUS_SYSTEM_BUS_ADDRESS
}

stop_bus() {
    [ -n "$FPID" ] && { kill "$FPID" 2>/dev/null || true; wait "$FPID" 2>/dev/null || true; FPID=""; }
    [ -n "$BPID" ] && { kill "$BPID" 2>/dev/null || true; wait "$BPID" 2>/dev/null || true; BPID=""; }
}

start_fake() {
    python3 "$SELF_DIR/net-fake-bus.py" "$DBUS_SYSTEM_BUS_ADDRESS" "$OUT/bus.log" >"$OUT/fake.out" 2>"$OUT/fake.err" &
    FPID=$!
    for _ in $(seq 1 40); do
        grep -q "^READY" "$OUT/fake.out" 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; }

./wine wineboot -i >/dev/null 2>&1
timeout 60 ./server/wineserver -w

# 1. Online with fake NetworkManager + systemd-resolved
start_bus || { echo "FAIL start_bus"; exit 1; }
start_fake || { cat "$OUT/fake.err"; echo "FAIL start_fake"; exit 1; }
./wine "$OUT/probe.exe" online >"$OUT/online.txt" 2>"$OUT/online.log"
cat "$OUT/online.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/online.txt" && pass "online probe" || bad "online probe"
grep -q '"op": "Delete"' "$OUT/bus.log" && pass "failed Wi-Fi profile deleted" || bad "failed Wi-Fi profile was not deleted"
python3 - "$OUT/bus.log" <<'PY' && pass "Wi-Fi joins leave one profile" || bad "Wi-Fi joins did not leave one profile"
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
wifi = [r for r in rows if r.get('ssid') == 'HomeWifi']
adds = [r for r in wifi if r.get('op') == 'AddAndActivateConnection']
acts = [r for r in wifi if r.get('op') == 'ActivateConnection']
assert len(adds) == 2, 'expected 2 AddAndActivateConnection calls, got %d' % len(adds)
assert len(acts) >= 3, 'expected >= 3 ActivateConnection calls, got %d' % len(acts)
assert wifi and wifi[-1].get('wifi_profiles') == 1, 'expected 1 HomeWifi profile, got %r' % (wifi[-1] if wifi else None)
PY
grep -q 'wrongpass\|correctpass' "$OUT/bus.log" "$OUT/online.log" && bad "Wi-Fi passphrase appeared in a log" || pass "Wi-Fi passphrase absent from logs"
grep -q '"op": "Update2"' "$OUT/bus.log" && pass "Update2 called" || bad "Update2 not called"
grep -q '"op": "Reapply"' "$OUT/bus.log" && pass "Reapply called" || bad "Reapply not called"
grep -q '"op": "FlushCaches"' "$OUT/bus.log" && pass "FlushCaches called" || bad "FlushCaches not called"

# 1b. PermissionDenied, InvalidProperty, and Reapply fallback
touch "$OUT/bus.log.deny"
./wine "$OUT/probe.exe" deny >"$OUT/deny.txt" 2>"$OUT/deny.log"
cat "$OUT/deny.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/deny.txt" && pass "deny probe" || bad "deny probe"
rm -f "$OUT/bus.log.deny"

touch "$OUT/bus.log.bad"
./wine "$OUT/probe.exe" bad >"$OUT/bad.txt" 2>"$OUT/bad.log"
cat "$OUT/bad.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/bad.txt" && pass "bad probe" || bad "bad probe"
rm -f "$OUT/bus.log.bad"

touch "$OUT/bus.log.no_reapply"
./wine "$OUT/probe.exe" no-reapply >"$OUT/noreapply.txt" 2>"$OUT/noreapply.log"
cat "$OUT/noreapply.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/noreapply.txt" && pass "no-reapply probe" || bad "no-reapply probe"
rm -f "$OUT/bus.log.no_reapply"
stop_bus

# 2. Without systemd-resolved
start_bus || { echo "FAIL start_bus (no-resolved)"; exit 1; }
FAKE_NO_RESOLVED=1 start_fake || { echo "FAIL start_fake (no-resolved)"; exit 1; }
./wine "$OUT/probe.exe" no-resolved >"$OUT/nores.txt" 2>"$OUT/nores.log"
cat "$OUT/nores.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/nores.txt" && pass "no-resolved probe" || bad "no-resolved probe"
stop_bus

# 3. Without NetworkManager
start_bus || { echo "FAIL start_bus (offline)"; exit 1; }
./wine "$OUT/probe.exe" offline >"$OUT/offline.txt" 2>"$OUT/offline.log"
cat "$OUT/offline.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/offline.txt" && pass "offline probe" || bad "offline probe"
stop_bus

[ "$FAIL" = 0 ] && { echo "PASS network-connections-check"; exit 0; }
echo "FAIL network-connections-check"; exit 1
