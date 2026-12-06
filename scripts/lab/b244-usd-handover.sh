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
# the version-field right's tool (scripts/b244-usd-version.c) speaks the protocol: the request's number and the request
# header's size from this tree's generated header
PROTO="$SRC/wine/include/wine/server_protocol.h"
REQN=$(awk '/^enum request$/ { on = 1; n = 0; next } on && /^ *REQ_/ { if ($1 ~ /^REQ_set_user_shared_data_version,?$/) { print n; exit } n++ }' "$PROTO")
REQPAD=$(sed -n '/^struct request_max_size/,/^}/s/.*int pad\[\([0-9]*\)\].*/\1/p' "$PROTO")
[ -n "$REQN" ] && [ -n "$REQPAD" ] || { echo "no set_user_shared_data_version in $PROTO"; exit 2; }
x86_64-w64-mingw32-gcc -O2 -Wall -DREQ_SET_USD_VERSION="$REQN" -DREQ_PAD="$REQPAD" -o "$W/usdversion64.exe" \
    "$SRC/scripts/b244-usd-version.c" -lntdll || { echo "cannot build the version tool"; exit 2; }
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
    grep -q '^version=PASS' <<<"$OUT" || fail "the $b-bit program sees no version in the user shared data after the handover"
done
"$BUILD/server/wineserver" -k
sleep 1
sed 's/^/  server: /' "$W/server.log"
grep -q 'exited before setting the user shared data; ' "$W/server.log" || fail "the server did not name the handover"
! grep -q 'not the first process' "$W/server.log" || fail "the server refused the new sender"

# a Windows 9x version (no product type, 0) is published as stock did: a fresh server whose wineboot.exe alone
# reports win98
"$BUILD/server/wineserver" -w
"$BUILD/wine" reg add 'HKCU\Software\Wine\AppDefaults\wineboot.exe' /v Version /d win98 /f >/dev/null 2>&1 ||
    fail "cannot set wineboot.exe's version"
"$BUILD/server/wineserver" -k 2>/dev/null; "$BUILD/server/wineserver" -w
rm -f "$SOCK"
"$BUILD/server/wineserver" -p -f 2> "$W/server98.log" &
SERVER=$!
for i in $(seq 1 100); do [ -S "$SOCK" ] && break; sleep 0.1; done
"$BUILD/wine" "$W/usdprobe64.exe" > "$W/probe98.out" 2>&1 < /dev/null
OUT=$(tr -d '\r' < "$W/probe98.out")
echo "$OUT" | grep -E 'version|NtMajor|ProductType|NtSystemRoot' | sed 's/^/  win98: /'
grep -q '^version=PASS' <<<"$OUT" || fail "a Windows 9x version is not published"
"$BUILD/server/wineserver" -k
sleep 1
! grep -q 'invalid version' "$W/server98.log" || { cat "$W/server98.log"; fail "the server refused the Windows 9x version"; }

# the version fields' right: a fresh server whose first process (the sender) is the tool; its wineboot --init reports
# an invalid version (the registry's CurrentMajorVersionNumber 11, no Version configured), so that its right is spent
# and the fields stay unset; then the tool's children try (scripts/b244-usd-version.c). A Unix script gives it a
# parentless process that is not the sender.
"$BUILD/server/wineserver" -w
{ "$BUILD/wine" reg delete 'HKCU\Software\Wine\AppDefaults\wineboot.exe' /v Version /f &&
  "$BUILD/wine" reg add 'HKLM\Software\Microsoft\Windows NT\CurrentVersion' /v CurrentMajorVersionNumber /t REG_DWORD /d 11 /f &&
  "$BUILD/wine" reg add 'HKLM\Software\Microsoft\Windows NT\CurrentVersion' /v CurrentMinorVersionNumber /t REG_DWORD /d 0 /f
} >/dev/null 2>&1 || fail "cannot set the registry's version"
"$BUILD/server/wineserver" -k 2>/dev/null; "$BUILD/server/wineserver" -w
winpath() { printf 'Z:%s' "$1" | tr / '\\'; }
cat > "$W/f-parent.sh" <<EOF
#!/bin/sh
exec "$BUILD/wine" "$W/usdversion64.exe" f-parent > "$W/f-parent.out" 2>/dev/null < /dev/null
EOF
chmod 755 "$W/f-parent.sh"
rm -f "$SOCK"
"$BUILD/server/wineserver" -p -f 2> "$W/server2.log" &
SERVER=$!
for i in $(seq 1 100); do [ -S "$SOCK" ] && break; sleep 0.1; done
"$BUILD/wine" "$W/usdversion64.exe" "$(winpath "$W/f-parent.sh")" "$(winpath "$W/f-parent.out")" \
    > "$W/version.out" 2>&1 < /dev/null
tr -d '\r' < "$W/version.out" | sed 's/^/  version: /'
"$BUILD/server/wineserver" -k
sleep 1
sed 's/^/  server: /' "$W/server2.log"
grep -q '^version-right=PASS' "$W/version.out" || fail "the version fields' right"
[ "$(grep -c "has no right to set the user shared data's version" "$W/server2.log")" -ge 8 ] ||
    fail "the server did not log the refused version writes"
[ "$(grep -c 'sent an invalid version for the user shared data; not published' "$W/server2.log")" -ge 2 ] ||
    fail "the server did not log the invalid versions (wineboot's and the bad call)"
rm -rf "$W"
if [ $fails = 0 ]; then echo "b244-handover PASS"; else echo "b244-handover FAIL ($fails)"; exit 1; fi
