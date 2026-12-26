#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# monitor-list-check.sh SRC BUILD [old]: scripts/monitor-list-probe.c against BUILD's Wine server, in a prefix and an Xvfb of its own
# (a build tree starts its own server, whatever $WINESERVER says). SRC is an assembled tree (wine/ and scripts/), BUILD its build
# directory. "old": only the case that ended a server from before the check.
SRC=${1:?SRC} BUILD=${2:?BUILD} MODE=${3:-}
PROBE=$(dirname "$(readlink -f "$0")")/../monitor-list-probe.c
W=$(mktemp -d /var/tmp/monlist.XXXXXX) || exit 2
trap 'WINEPREFIX=$W/pfx "$BUILD/server/wineserver" -k 2>/dev/null; rm -rf --one-file-system "$W"' EXIT
PROTO=$SRC/wine/include/wine/server_protocol.h
REQN=$(awk '/^enum request$/ { on = 1; n = 0; next } on && /^ *REQ_/ { if ($1 ~ /^REQ_set_winstation_monitors,?$/) { print n; exit } n++ }' "$PROTO")
REQPAD=$(sed -n '/^struct request_max_size/,/^}/s/.*int pad\[\([0-9]*\)\].*/\1/p' "$PROTO")
[ -n "$REQN" ] && [ -n "$REQPAD" ] || { echo "no set_winstation_monitors in $PROTO"; exit 2; }
x86_64-w64-mingw32-gcc -O2 -Wall -DREQ_SET_MONITORS="$REQN" -DREQ_PAD="$REQPAD" -o "$W/probe.exe" "$PROBE" -luser32 -lntdll || exit 2
cat > "$W/in.sh" <<'EOF'
"$BUILD/wine" wineboot -i > /dev/null 2>&1; "$BUILD/server/wineserver" -w
timeout -k 5 120 "$BUILD/wine" "$W/probe.exe" $MODE > "$W/out" 2> "$W/err"; echo "probe rc=$?"
EOF
export W BUILD MODE WINEPREFIX=$W/pfx WINEDEBUG=-all WINEDLLOVERRIDES=mscoree,mshtml=
unshare -n bash -c 'ip link set lo up; xvfb-run -a -s "-screen 0 1024x768x24" bash "$W/in.sh"'
tr -d '\r' < "$W/out"
grep -a -v -i fixme "$W/err" | tail -5
grep -q '^monitor-list=PASS' "$W/out"
