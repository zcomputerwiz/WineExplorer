#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# network-connections-check.sh: tests Network Connections (wexhost NetworkManager D-Bus calls,
# DNS flush, Wi-Fi join failure/success, hidden generated bridges, permission denial, no-NM
# fallback, and passphrase redaction) on a private D-Bus with scripts/net-fake-bus.py; then the dialogs, each in a process of its own,
# with the command line that the tray and the folder use (netcon_open in net_backend.c).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
[ -z "$W" ] || own_x11_dir "$@"
set -u
[ -n "${W:-}" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/tmp/net-check-out}
export WINEPREFIX=${WINEPREFIX:-/tmp/net-check-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
mkdir -p "$OUT"
rm -f "$OUT/bus.log" "$OUT/bus.log.deny" "$OUT/bus.log.bad" "$OUT/bus.log.no_reapply" "$OUT/bus.log.timeout_wifi" "$OUT/bus.log.deny_restore" "$OUT/bus.log.deny_restore_armed" "$OUT/probe.exe"

for tool in dbus-daemon python3 x86_64-w64-mingw32-gcc Xvfb xwininfo; do
    command -v "$tool" >/dev/null 2>&1 || { echo "missing tool: $tool"; exit 2; }
done

x86_64-w64-mingw32-gcc -Wall -Werror -I "$SELF_DIR/../src/include" \
    "$SELF_DIR/network-connections-probe.c" \
    -o "$OUT/probe.exe" -lgdi32 || { echo "FAIL compile probe"; exit 1; }

export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DBUS_SESSION_BUS_ADDRESS DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR

cd "$W" || exit 2
BPID=""
FPID=""
XPID=""
cleanup() {
    [ -n "$XPID" ] && kill "$XPID" 2>/dev/null || true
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
# W3: check GetSettings is called once per saved connection, not once per scanned AP
./wine "$OUT/probe.exe" scan-only >"$OUT/scan.txt" 2>"$OUT/scan.log"
cat "$OUT/scan.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/scan.txt" && pass "scan-only probe" || bad "scan-only probe"
python3 - "$OUT/bus.log" <<'PY' && pass "W3: GetSettings called once per connection per scan" || bad "W3: GetSettings called too many times per scan"
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
gs = [r for r in rows if r.get('op') == 'GetSettings']
# 9 initial connections in net-fake-bus.py; scan-only sees 7 APs.
assert len(gs) == 9, 'expected 9 GetSettings calls (1 per connection), got %d' % len(gs)
PY
./wine "$OUT/probe.exe" online >"$OUT/online.txt" 2>"$OUT/online.log"
cat "$OUT/online.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/online.txt" && pass "online probe" || bad "online probe"
grep -q '"op": "Delete"' "$OUT/bus.log" && pass "failed Wi-Fi profile deleted" || bad "failed Wi-Fi profile was not deleted"
python3 - "$OUT/bus.log" <<'PY' && pass "Wi-Fi W1/W5 assertions" || bad "Wi-Fi W1/W5 assertions failed"
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
wifi = [r for r in rows if r.get('ssid') == 'HomeWifi']
adds = [r for r in wifi if r.get('op') == 'AddAndActivateConnection']
acts = [r for r in wifi if r.get('op') == 'ActivateConnection']
assert len(adds) == 2, 'expected 2 AddAndActivateConnection calls, got %d' % len(adds)
assert len(acts) >= 4, 'expected >= 4 ActivateConnection calls, got %d' % len(acts)
counts = [r['wifi_profiles'] for r in wifi if 'wifi_profiles' in r]
assert counts and counts[-1] == 1, 'expected 1 HomeWifi profile, got %r' % counts

# W1: 802.1X profile CorpEAP never got Update2
eap_updates = [r for r in rows if r.get('op') == 'Update2' and r.get('ssid') == 'CorpEAP']
assert not eap_updates, 'CorpEAP should never be updated: %r' % eap_updates

# W1: mode=ap profile APSameName never got Update2 or ActivateConnection; a new client profile was added
ap_uuid = '55555555-5555-5555-5555-555555555555'
assert not any(r.get('op') in ('Update2', 'ActivateConnection') and r.get('uuid') == ap_uuid for r in rows), \
    'mode=ap profile should never be updated or activated'
assert any(r.get('op') == 'AddAndActivateConnection' and r.get('ssid') == 'APSameName' for r in rows), \
    'APSameName should have created a new client profile'

# W1 + W5: KeyringWifi got GetSecrets before Update2, first Update2 wrote psk-flags=0, restore wrote psk-flags=1 and old key
kr = [r for r in rows if r.get('ssid') == 'KeyringWifi' and r.get('op') in ('GetSecrets', 'Update2')]
assert len(kr) >= 3 and kr[0]['op'] == 'GetSecrets', 'expected GetSecrets before Update2 for KeyringWifi: %r' % kr
assert kr[1]['op'] == 'Update2' and kr[1].get('psk_flags') == 0 and kr[1].get('psk_matches_accepted') is False, \
    'expected first Update2 to set psk-flags=0 and new key: %r' % kr[1]
assert kr[2]['op'] == 'Update2' and kr[2].get('psk_flags') == 1 and kr[2].get('psk_matches_accepted') is True, \
    'expected restore Update2 to set psk-flags=1 and old key: %r' % kr[2]

# W5: NoKeyWifi (psk-flags missing) had GetSecrets empty and failed with WEX_NET_FAIL_KEY -> second Update2 without psk
nk = [r for r in rows if r.get('ssid') == 'NoKeyWifi' and r.get('op') in ('GetSecrets', 'Update2')]
# (two of them: psk-flags=2 drops the refused key, then the flags as they were)
assert [r['op'] for r in nk] == ['GetSecrets', 'Update2', 'Update2', 'Update2'], 'expected clear-psk Update2 for NoKeyWifi: %r' % nk
assert nk[1].get('has_psk_in_request') is True and not nk[2].get('has_psk_in_request') and not nk[3].get('has_psk_in_request'), nk
assert nk[2].get('psk_flags') == 2 and not nk[3].get('has_psk_flags'), nk

# W5: KeyringNoSecWifi (psk-flags=1, unreadable secret) -> second Update2 restores psk-flags=1 without psk
kns = [r for r in rows if r.get('ssid') == 'KeyringNoSecWifi' and r.get('op') in ('GetSecrets', 'Update2')]
assert [r['op'] for r in kns] == ['GetSecrets', 'Update2', 'Update2', 'Update2'], 'expected clear-psk Update2 for KeyringNoSecWifi: %r' % kns
assert kns[1].get('psk_flags') == 0 and kns[1].get('has_psk_in_request') is True, kns[1]
assert kns[2].get('psk_flags') == 2 and not kns[2].get('has_psk_in_request'), kns[2]   # drops the refused key
assert kns[3].get('psk_flags') == 1 and not kns[3].get('has_psk_in_request'), kns[3]

# a changed key is tried in memory (flags 2); the disk gets the profile when the network has accepted the key, and at no other time
wifi_rows = [r for r in rows if r.get('ssid') and r.get('op') in ('Update2', 'Save')]
assert all(r['flags'] == (2 if r['op'] == 'Update2' else 1) for r in wifi_rows), wifi_rows
for ssid in {r['ssid'] for r in wifi_rows}:
    tried = accepted = False
    last = ''   # a new key comes after GetSecrets; another Update2 with a key puts the old one back
    for r in (r for r in rows if r.get('ssid') == ssid):
        if r['op'] == 'Save':
            assert accepted, 'a key that %s has not accepted is on the disk' % ssid
            tried = False
        elif r['op'] == 'AddAndActivateConnection' or (r['op'] == 'Update2' and last == 'GetSecrets'):
            assert not (tried and accepted), 'the key that %s has accepted is not on the disk' % ssid
            tried, accepted = True, False
        elif r['op'] == 'Update2':
            tried = accepted = False
        elif r['op'] == 'Connected':
            accepted = True
        last = r['op']
    assert not (tried and accepted), 'the key that %s has accepted is not on the disk' % ssid
assert any(r['op'] == 'Save' for r in wifi_rows)
PY
grep -q 'wrongpass\|correctpass\|hotspotsecret' "$OUT/bus.log" "$OUT/online.log" "$OUT/scan.log" && bad "Wi-Fi passphrase appeared in a log" || pass "Wi-Fi passphrase absent from logs"
grep -q '"op": "Update2"' "$OUT/bus.log" && pass "Update2 called" || bad "Update2 not called"
grep -q '"op": "Reapply"' "$OUT/bus.log" && pass "Reapply called" || bad "Reapply not called"
grep -q '"op": "FlushCaches"' "$OUT/bus.log" && pass "FlushCaches called" || bad "FlushCaches not called"

# 1a. W5: timed-out Wi-Fi join restores old key and psk-flags=1
BEFORE_TO=$(wc -l <"$OUT/bus.log")
touch "$OUT/bus.log.timeout_wifi"
./wine "$OUT/probe.exe" timeout-wifi >"$OUT/timeout.txt" 2>"$OUT/timeout.log"
cat "$OUT/timeout.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/timeout.txt" && pass "timeout-wifi probe" || bad "timeout-wifi probe"
rm -f "$OUT/bus.log.timeout_wifi"
python3 - "$OUT/bus.log" "$BEFORE_TO" <<'PY' && pass "W5: timeout restore rules verified" || bad "W5: timeout restore rules failed"
import json, sys
rows = [json.loads(l) for i, l in enumerate(open(sys.argv[1])) if i >= int(sys.argv[2]) and l.strip()]
kr = [r for r in rows if r.get('ssid') == 'KeyringWifi' and r.get('op') in ('GetSecrets', 'Update2')]
assert [r['op'] for r in kr] == ['GetSecrets', 'Update2', 'Update2'], 'unexpected KeyringWifi sequence on timeout: %r' % kr
assert kr[1].get('psk_flags') == 0 and kr[1].get('psk_matches_accepted') is False, kr[1]
assert kr[2].get('psk_flags') == 1 and kr[2].get('psk_matches_accepted') is True, kr[2]

kns = [r for r in rows if r.get('ssid') == 'KeyringNoSecWifi' and r.get('op') in ('GetSecrets', 'Update2')]
assert [r['op'] for r in kns] == ['GetSecrets', 'Update2', 'Update2', 'Update2'], 'unexpected KeyringNoSecWifi sequence on timeout: %r' % kns
assert kns[1].get('psk_flags') == 0 and kns[1].get('has_psk_in_request') is True, kns[1]
assert kns[2].get('psk_flags') == 2 and not kns[2].get('has_psk_in_request'), kns[2]   # drops the refused key
assert kns[3].get('psk_flags') == 1 and not kns[3].get('has_psk_in_request'), kns[3]

nk = [r for r in rows if r.get('ssid') == 'NoKeyWifi' and r.get('op') in ('GetSecrets', 'Update2')]
assert [r['op'] for r in nk] == ['GetSecrets', 'Update2'], 'NoKeyWifi should keep new key on non-KEY failure: %r' % nk
PY

# 1a2. W6: refused restore Update2 reports WEX_NET_FAIL_RESTORE_FAILED
touch "$OUT/bus.log.deny_restore"
./wine "$OUT/probe.exe" deny-restore >"$OUT/denyrestore.txt" 2>"$OUT/denyrestore.log"
cat "$OUT/denyrestore.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/denyrestore.txt" && pass "deny-restore probe" || bad "deny-restore probe"
grep -q '"op": "Update2Denied"' "$OUT/bus.log" && pass "W6: restore Update2 was refused" || bad "W6: restore Update2 was not attempted/refused"
rm -f "$OUT/bus.log.deny_restore" "$OUT/bus.log.deny_restore_armed"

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

# 2a. A saved network with WPA3 stays one when its password is changed, whatever access point of that name comes first; with
# WPA2 a new password could be guessed from what is sent. Only a network that is seen with WPA2 alone is saved so
start_bus || { echo "FAIL start_bus (WPA3)"; exit 1; }
FAKE_SAE=1 start_fake || { cat "$OUT/fake.err"; echo "FAIL start_fake (WPA3)"; exit 1; }
BEFORE_SAE=$(wc -l <"$OUT/bus.log")
./wine "$OUT/probe.exe" sae >"$OUT/sae.txt" 2>"$OUT/sae.log"
cat "$OUT/sae.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/sae.txt" && pass "WPA3 probe" || bad "WPA3 probe"
python3 - "$OUT/bus.log" "$BEFORE_SAE" <<'PY' && pass "a new password keeps WPA3" || bad "a new password and WPA3"
import json, sys
rows = [json.loads(l) for i, l in enumerate(open(sys.argv[1])) if i >= int(sys.argv[2]) and l.strip()]
def saved(ssid):
    return [r['settings']['802-11-wireless-security'].get('key-mgmt') for r in rows if r['op'] == 'Update2' and r.get('ssid') == ssid]
assert saved('Guarded') == ['sae'], 'Guarded: %r' % saved('Guarded')
assert saved('Moved') == ['wpa-psk'], 'Moved: %r' % saved('Moved')
PY
stop_bus

# 3. Without NetworkManager
start_bus || { echo "FAIL start_bus (offline)"; exit 1; }
./wine "$OUT/probe.exe" offline >"$OUT/offline.txt" 2>"$OUT/offline.log"
cat "$OUT/offline.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/offline.txt" && pass "offline probe" || bad "offline probe"
stop_bus

# 4. The dialogs. rundll32 adds a W to the name itself; with a name that has one already nothing opened (2026-12-25)
entry=$(sed -n 's/.*L"\(netshell\.dll,[A-Za-z_]*\) %ls %ls".*/\1/p' "$SELF_DIR/../src/dlls/netshell/net_backend.c")
[ -n "$entry" ] && pass "the shell starts them with rundll32 $entry" || bad "no command line in net_backend.c"
start_bus || { echo "FAIL start_bus (dialogs)"; exit 1; }
start_fake || { echo "FAIL start_fake (dialogs)"; exit 1; }
rm -f "$OUT/display"
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
for _ in $(seq 80); do [ -s "$OUT/display" ] && break; sleep 0.25; done
export DISPLAY=:$(cat "$OUT/display")
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
dialog() {   # dialog VERB KEY TITLE
    local i
    timeout 60 ./wine rundll32.exe "$entry" "$1" $2 >/dev/null 2>&1 &
    for i in $(seq 120); do
        xwininfo -root -tree 2>/dev/null | grep -qF "\"$3\"" && { pass "$1 opens \"$3\""; ./server/wineserver -k; return; }
        sleep 0.25
    done
    bad "$1 does not open \"$3\""; ./server/wineserver -k
}
dialog status wlan0 "Wireless Network Connection Status"
dialog properties wlan0 "Wireless Network Connection Properties"
dialog repair wlan0 "Repair Wireless Network Connection"
dialog wireless "" "Connect to Wireless Network"
# its texts are not cut off. rundll32 is no DPI-aware program: at 120 and 144 dpi the same picture is enlarged
timeout 60 ./server/wineserver -w
timeout 60 ./wine rundll32.exe "$entry" wireless >/dev/null 2>&1 &
for _ in $(seq 120); do xwininfo -root -tree 2>/dev/null | grep -qF '"Connect to Wireless Network"' && break; sleep 0.25; done
sleep 2   # the networks come after the window
./wine "$OUT/probe.exe" fits "Connect to Wireless Network" >"$OUT/fits.txt" 2>/dev/null
grep FAIL "$OUT/fits.txt"
grep -q "^COMPLETE: 0 failures" "$OUT/fits.txt" && pass "no text of the wireless dialog is cut off" || bad "texts of the wireless dialog"
./server/wineserver -k
stop_bus

[ "$FAIL" = 0 ] && { echo "PASS network-connections-check"; exit 0; }
echo "FAIL network-connections-check"; exit 1
