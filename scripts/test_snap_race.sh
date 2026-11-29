#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test_snap_race.sh [N [SCRIPT]] - the forced race of B153: the section snapshot of the system tier suite
# (snap_take and snap_diffs of scripts/test_sysrun_server.sh) must survive the temporary files that wex-accounts writes in
# /etc/wineexplorer (.accounts-<32 hex>, created and removed within microseconds). A writer creates and removes such
# files in a tight loop in a stand-in tree of 300 files while N snapshots (default 60) are taken with the functions of
# SCRIPT (default: test_sysrun_server.sh next to this file; pass an older copy to see the failure: master before B153
# failed 27 of 60 with "cp: cannot stat '.accounts-...'"). Prints the counts; exit status 1 when a snapshot failed or
# differed, 0 when none did. Needs python3 and no root; works in a private directory under /var/tmp; changes nothing else.
set -u
N=${1:-60}
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SRC=${2:-$HERE/test_sysrun_server.sh}
[ -f "$SRC" ] || { echo "FAIL: no $SRC" >&2; exit 2; }
T="$(mktemp -d /var/tmp/snap-race-XXXXXXXX)"
WPID=""
cleanup() { [ -z "$WPID" ] || kill "$WPID" 2>/dev/null; wait 2>/dev/null; rm -rf -- "$T"; }
trap cleanup EXIT
mkdir -p "$T/etc" "$T/libexec" "$T/M/drive_c/windows/system32/GroupPolicy" "$T/M/drive_c/windows/system32/GroupPolicyUsers" \
    "$T/M/drive_c/windows/syswow64"
# the variables the snapshot functions read, pointed at the stand-in
ETC="$T/etc"; LIBEXEC="$T/libexec"; M="$T/M"; SNAP="$T/snap"; STD=nobody; ADM=nobody; CAR=nobody; SNAP_WATCH=''
for i in $(seq 1 300); do echo "$i" > "$ETC/file$i"; done
touch "$M/drive_c/windows/system32/a.dll" "$M/drive_c/windows/syswow64/a.dll"
# the functions as SCRIPT has them (snap_filedirs up to, not including, snap_restore), with the stand-in for /etc/wineexplorer
tr -d '\r' < "$SRC" | sed -n '/^snap_filedirs()/,/^snap_restore()/p' | sed '$d' | sed 's#/etc/wineexplorer#$ETC#g' > "$T/fns.sh"
grep -q '^snap_take()' "$T/fns.sh" || { echo "FAIL: no snap_take in $SRC" >&2; exit 2; }
# shellcheck disable=SC1091
. "$T/fns.sh"
cat > "$T/writer.py" <<'EOF'
import os
import secrets
import sys

d = sys.argv[1]
while True:
    p = os.path.join(d, '.accounts-' + secrets.token_hex(16))
    with open(p, 'w'):
        pass
    os.unlink(p)
EOF
python3 -I "$T/writer.py" "$ETC" & WPID=$!
fails=0; diffs=0; first=""
for _ in $(seq 1 "$N"); do
    if ! snap_take 2> "$T/err"; then
        fails=$((fails + 1)); [ -n "$first" ] || first="$(head -1 "$T/err" | cut -c1-140)"
        continue
    fi
    out="$(snap_diffs 2>/dev/null)"
    [ -z "$out" ] || { diffs=$((diffs + 1)); [ -n "$first" ] || first="snap_diffs: $out"; }
done
echo "$N snapshots with the writer running: snap_take failures $fails, snap_diffs reports $diffs${first:+; first: $first}"
[ "$fails" = 0 ] && [ "$diffs" = 0 ]
