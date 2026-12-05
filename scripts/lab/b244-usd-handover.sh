#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b244-usd-handover.sh BUILD - B244's R2 (the Session 0 reviewer): the server's first parentless process dies before
# it sets the user shared data's static fields; the next parentless process must become the sender, so that the page
# is not left zeroed (TickCountMultiplier 0: GetTickCount stuck at 0) for the server's life.
# A native connection to the server's socket is that first process, deterministically: the server makes a parentless
# process with a thread for every connection it accepts, and this one closes before sending anything. Then a Wine
# program (scripts/b244-usd-probe.c, 64- and 32-bit) must see the fields set and the ticks running, and the server's
# stderr must name the handover. Run as any user with a built WoW64 tree; uses a throwaway prefix.
BUILD=${1:?usage: b244-usd-handover.sh BUILD}
SRC=$(cd "$(dirname "$0")/../.." && pwd)
W=$(mktemp -d /var/tmp/b244-handover.XXXXXX)
export WINEPREFIX=$W/prefix WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR DISPLAY
fails=0
fail() { echo "FAIL $*"; fails=$((fails + 1)); }

for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$W/usdprobe$b.exe" "$SRC/scripts/b244-usd-probe.c" || { echo "cannot build the probe ($b)"; exit 2; }
done
"$BUILD/wine" wineboot -i >/dev/null 2>&1
"$BUILD/server/wineserver" -w

# the server's directory, as Wine names it: the prefix's device and inode in hex
SOCK=/tmp/.wine-$(id -u)/$(printf 'server-%x-%x' $(stat -c '%d %i' "$WINEPREFIX"))/socket
rm -f "$SOCK"   # a socket the earlier server left
"$BUILD/server/wineserver" -p -f 2> "$W/server.log" &
SERVER=$!
trap '"$BUILD/server/wineserver" -k 2>/dev/null; kill $SERVER 2>/dev/null' EXIT   # persistent: never left behind
for i in $(seq 1 100); do [ -S "$SOCK" ] && break; sleep 0.1; done
[ -S "$SOCK" ] && kill -0 $SERVER 2>/dev/null ||
    { cat "$W/server.log"; ls -la "$(dirname "$SOCK")"; echo "the server's socket $SOCK did not appear"; exit 2; }
python3 -I -c 'import socket, sys; s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.close()' "$SOCK" ||
    fail "native connection to $SOCK"
sleep 1

for b in 64 32; do
    # to a file: the services a persistent server keeps would hold a pipe open
    "$BUILD/wine" "$W/usdprobe$b.exe" > "$W/probe$b.out" 2>&1 < /dev/null
    OUT=$(tr -d '\r' < "$W/probe$b.out")
    echo "$OUT" | sed "s/^/  $b: /"
    grep -q '^usd=PASS' <<<"$OUT" || fail "the $b-bit program sees an unset or stopped user shared data after the handover"
done
"$BUILD/server/wineserver" -k
sleep 1
sed 's/^/  server: /' "$W/server.log"
grep -q 'exited before setting the user shared data; ' "$W/server.log" || fail "the server did not name the handover"
! grep -q 'not the first process' "$W/server.log" || fail "the server refused the new sender"
rm -rf "$W"
if [ $fails = 0 ]; then echo "b244-handover PASS"; else echo "b244-handover FAIL ($fails)"; exit 1; fi
