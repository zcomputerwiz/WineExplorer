#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# setup-wifi-check.sh: the page for the Internet connection of the first start (oobe.exe) joins wireless networks (OS-81), without a VM.
#   join:    the list; a password that is too short, a wrong one (said and asked again), the right one; "Skip" is "Next" then
#   open:    a network without a password, after a warning; networks that cannot be joined say why
#   hidden:  a network by its name; WPA3
#   skip:    the wizard goes on while a connection hangs
#   states:  no wireless adapter, one without a driver or firmware, turned off (and on again), off by a key; no NetworkManager
# Connections belong to all users, one with a wrong password is not kept, and neither password nor name is in a file of ours.
# In a mount namespace of its own (needs root); net-fake-bus.py stands in for NetworkManager. Not covered: a real radio, polkit's rule.
# W: the Wine build under test. OUT. BITS: "64 32" (default). The last line is PASS or FAIL. About three minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "$WEX_WIFICHECK_NS" ]; then
    [ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root for its own mount namespace"; exit 2; }
    WEX_WIFICHECK_NS=1 exec unshare --mount --pid --fork --kill-child --mount-proc --propagation private bash "$SELF_DIR/$(basename "$0")" "$@"
fi
OUT=${OUT:-/root/setup-wifi-out}
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import python3 dbus-daemon x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
rm -rf "${OUT:?}"; mkdir -p "$OUT/log" "$OUT/pci"
for bits in 64 32; do
    [ $bits = 64 ] && cc=x86_64-w64-mingw32-gcc || cc=i686-w64-mingw32-gcc
    $cc -municode -O2 -Wall -o "$OUT/probe$bits.exe" "$SELF_DIR/setup-slow-probe.c" -luser32 >"$OUT/build.log" 2>&1 || tool_failed setup-slow-probe.exe "$OUT/build.log"
done
cp -a /etc "$OUT/etc" && mount --bind "$OUT/etc" /etc && mount --bind "$OUT/log" /var/log && mount --bind "$OUT/pci" /sys/bus/pci/devices ||
    { echo "FAIL no private /etc, /var/log and /sys/bus/pci/devices"; exit 1; }
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" TZ=UTC LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_SESSION_ID XDG_RUNTIME_DIR

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; import -window root "$OUT/fail-$((++SHOT)).png"; }
is() { if eval "$2"; then pass "$1"; else bad "$1"; fi; }
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }

cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display") WINEPREFIX=$OUT/pfx
finish() { ./server/wineserver -k 2>/dev/null; kill $XPID $BUSPID $FAKEPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
timeout 300 ./wine wineboot -i >/dev/null 2>&1; ./server/wineserver -w

KEY=S3cret-w0rd WRONG=S3cret-wrong SETUP=/etc/wineexplorer/setup
begin() {   # begin CASE STATE [FILE]: a new stand-in for NetworkManager (STATE "": none), and oobe.exe on its third page
    CASE=$1; LOG=$OUT/$CASE$BIT.log
    ./server/wineserver -k; ./server/wineserver -w; kill $FAKEPID $BUSPID 2>/dev/null; FAKEPID=
    rm -rf /etc/wineexplorer "$OUT/address" "$OUT/ready" "${LOG:?}"*; mkdir -p $SETUP; echo oobe >$SETUP/stage
    [ -z "$3" ] || : >"$LOG.$3"
    dbus-daemon --session --nofork --print-address=1 >"$OUT/address" 2>/dev/null & BUSPID=$!
    till 40 '[ -s "$OUT/address" ]' || { echo "FAIL no bus"; exit 1; }
    export DBUS_SYSTEM_BUS_ADDRESS=$(head -n1 "$OUT/address")
    if [ -n "$2" ]; then
        FAKE_SETUP=$2 FAKE_WIFI_KEY=$KEY python3 "$SELF_DIR/net-fake-bus.py" "$DBUS_SYSTEM_BUS_ADDRESS" "$LOG" >"$OUT/ready" 2>"$OUT/fake.err" & FAKEPID=$!
        till 80 'grep -q READY "$OUT/ready"' || { echo "FAIL the bus stand-in does not start"; cat "$OUT/fake.err"; exit 1; }
    fi
    if [ "$BIT" = 64 ]; then ./wine 'C:\windows\system32\oobe.exe' >>"$OUT/log/out.txt" 2>&1 & else ./wine 'C:\windows\syswow64\oobe.exe' >>"$OUT/log/out.txt" 2>&1 & fi
    drive "the page" click:12324 click:12324 shows:"Checking your Internet"
}
drive() {   # drive WHAT STEP...
    local what=$1 got; shift
    got=$(timeout 300 ./wine "Z:$OUT/probe$BIT.exe" 15 "$@" 2>/dev/null | tr -d '\r'); [ -z "$got" ] && pass "$CASE$BIT: $what" || bad "$CASE$BIT: $what: $got"
}
shot() { import -window root "$OUT/$1$BIT.png"; }
joins() { python3 - "$LOG" "$1" <<'PY'
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1])]
print(eval(sys.argv[2], {'joins': [r for r in rows if r['op'] == 'AddAndActivateConnection'], 'rows': rows}))
PY
}
right() { [ "$(joins "$1")" = True ]; }
SKIP='12324=&Skip >' NEXT='12324=&Next >'
for BIT in ${BITS:-64 32}; do
    begin join ready
    drive "the networks and their strength" shows:"not connected to the Internet" cells:1021="HomeWifi|Excellent|WPA2-PSK" cells:1021="OpenCafe|Good|Not secured" \
        cells:1021="Büro|Low|WPA3" cells:1021="OldWep|Very low|WEP" value:"$SKIP" gray:1022
    shot list
    drive "a short password" row:1021=HomeWifi click:1022 shows:"needs a password" text:1093=short click:1 box:1="8 to 63 characters"
    drive "the characters can be shown" text:1093=$WRONG click:1094 value:1093=$WRONG; shot password
    drive "a wrong password is asked for again" click:1 shows:"did not accept the password. Check it"; shot again
    drive "the right one" text:1093=$KEY click:1 shows:'is connected to "HomeWifi"' cells:1021="HomeWifi|Excellent|Connected" value:"$NEXT" shows:'Connected to the wireless network "HomeWifi"'
    shot connected
    is "join$BIT: for all users, with its password, and only one is kept" 'right "len(joins) == 2 and all(j[\"permissions\"] == [] and j[\"psk_flags\"] == 0 and not j[\"hidden\"] and j[\"wifi_profiles\"] == 1 for j in joins)"'
    is "join$BIT: only the one that connects is put on the disk" 'right "all(j[\"persist\"] == \"volatile\" for j in joins) and [r[\"op\"] for r in rows if r[\"op\"] in (\"AddAndActivateConnection\", \"Save\", \"Delete\")] == [\"AddAndActivateConnection\", \"Delete\", \"AddAndActivateConnection\", \"Save\"]"'
    drive "back, and on: the button is right on each page" click:12323 value:"$NEXT" click:12324 value:"$NEXT" click:12324 shows:"Optional Windows"

    begin open ready
    drive "a warning first" row:1021=OpenCafe click:1022 box:7="not secured"
    is "open$BIT: No does not connect" 'right "not joins"'
    drive "connected" click:1022 box:6="not secured" shows:'is connected to "OpenCafe"' value:"$NEXT"
    drive "a network for a company" row:1021=CorpEAP click:1022 shows:"asks for a user name"
    drive "a network with WEP" row:1021=OldWep click:1022 shows:"uses WEP"
    is "open$BIT: only that one" 'right "[j[\"ssid\"] for j in joins] == [\"OpenCafe\"]"'

    begin hidden ready
    drive "by its name" click:1023 shows:"Type the name of the network" text:1091=Quiet text:1093=$KEY click:1 shows:'is connected to "Quiet"' value:"$NEXT"; shot hidden
    is "hidden$BIT: NetworkManager looks for it" 'right "len(joins) == 1 and joins[0][\"hidden\"] and joins[0][\"key_mgmt\"] == \"wpa-psk\""'
    drive "WPA3, any length" row:1021=Büro click:1022 text:1093=abc click:1 shows:"or the signal is too weak. Check the password" click:2 shows:'Could not connect to "Büro"'
    drive "WPA2 and WPA3, a wrong password" row:1021=Mixed click:1022 text:1093=S3cret-wrong click:1 shows:"or the signal is too weak. Check the password" click:2 shows:'Could not connect to "Mixed"'
    drive "WPA3, and the network is gone" row:1021=Gone click:1022 text:1093=S3cret-wrong click:1 shows:'Could not connect to "Gone"' shows:"The network was not found"
    drive "a name that is not there" click:1023 text:1091=Nowhere text:1093=S3cret-wrong click:1 shows:'Could not connect to "Nowhere"'
    drive "WPA3 by its name, as an open network" click:1023 text:1091=Büro pick:1092=None click:1 shows:"The network was not found"
    is "hidden$BIT: WPA3" 'right "joins[1][\"key_mgmt\"] == \"sae\" and rows[-1][\"op\"] != \"AddAndActivateConnection\""'

    begin skip ready hang_wifi
    drive "while it connects" row:1021=HomeWifi click:1022 text:1093=$KEY click:1 shows:'Connecting to "HomeWifi"' gray:1022 value:"$SKIP" click:12324 shows:"Optional Windows"

    begin none none;     drive "no adapter" shows:"no wireless adapter" gray:1022 gray:1023 value:"$SKIP"
    mkdir -p "$OUT/pci/0000:02:00.0"; echo 0x028000 >"$OUT/pci/0000:02:00.0/class"
    drive "a card without a driver" shows:"the driver or the firmware for it is not installed"; shot firmware
    rm -rf "${OUT:?}/pci/0000:02:00.0"
    begin firmware firmware; drive "no firmware" shows:"the driver or the firmware for it is not installed" value:"$SKIP" gray:1023
    begin switch switch; drive "off by a key" shows:"turned off by a switch or a key" gray:1023
    begin off off;       drive "off, and turned on" shows:"To use it, click Turn On" gray:1023 value:1024="&Turn On" click:1024 cells:1021="HomeWifi|Excellent|WPA2-PSK" value:1024="&Refresh"
    begin nothing "";    drive "no NetworkManager" shows:"could not look at the network" value:"$SKIP" click:12324 shows:"Optional Windows"
    is "$BIT: no password and no name in a file" '! grep -rqE "S3cret|HomeWifi|Quiet" "$OUT/log" /etc/wineexplorer && ! grep -rqF S3cret "$OUT"/*.log && [ -s "$OUT/log/wineexplorer-oobe.log" ]'
done
if [ $FAIL = 0 ]; then echo "PASS Setup's wireless networks"; else echo "FAIL Setup's wireless networks ($OUT)"; exit 1; fi
