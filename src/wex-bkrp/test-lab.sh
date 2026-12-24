#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test-lab.sh: runs test-bkrp.py in the lab domain (scripts/lab/bxdom.sh, made and joined before). Two throwaway users; tickets come from key tables
# of the lab's own controller, so no password is typed or shown.
set -u
S=$(cd "$(dirname "$0")" && pwd); D=${BXDOM:-/root/bxdom}; B="bash $D/bxdom.sh"; R=BXLAB.TEST; W=/root/bkrp; BAD=
$B up || exit 1
mkdir -p "$D/pc$W"; for f in wex-bkrp.py test-bkrp.py; do tr -d '\r' < "$S/$f" > "$D/pc$W/$f"; done
$B sh pc sh -c 'grep -qs winbindd /proc/$(cat /run/samba/winbindd.pid 2>/dev/null || echo none)/cmdline || winbindd -D'
for _ in $(seq 40); do $B sh pc wbinfo --ping-dc >/dev/null 2>&1 && break; sleep 0.5; done
echo "winbind: $($B sh pc wbinfo --ping-dc 2>&1)"
for u in bxuser1 bxuser2; do
    $B sh dc samba-tool user show $u >/dev/null 2>&1 || $B sh dc samba-tool user create $u --random-password >/dev/null 2>&1
    [ -s "$D/pc$W/$u.keytab" ] || { $B sh dc rm -f /root/$u.keytab; $B sh dc samba-tool domain exportkeytab /root/$u.keytab --principal=$u@$R >/dev/null 2>&1; install -m 600 "$D/dc/root/$u.keytab" "$D/pc$W/$u.keytab"; }
done
sid() { $B sh dc samba-tool user show "$1" --attributes=objectSid | sed -n 's/^objectSid: //p'; }
U1=$(sid bxuser1); U2=$(sid bxuser2)
as()   # PRINCIPAL KEYTAB MODE [SID]
{
    echo "== $3, as $1"
    $B sh pc env KRB5CCNAME=FILE:$W/cc sh -c "kinit -k ${2:+-t $2} '$1@$R'" && $B sh pc env KRB5CCNAME=FILE:$W/cc python3 -I $W/test-bkrp.py $W/wex-bkrp.py "$3" $W/key.der ${4:+"$4"} || BAD="$BAD $3"
    $B sh pc env KRB5CCNAME=FILE:$W/cc kdestroy
}
as 'PC$' '' fetch
as bxuser1 $W/bxuser1.keytab restore "$U1"
as bxuser1 $W/bxuser1.keytab foreign "$U2"
echo "== offline, without a ticket"; $B sh pc env KRB5CCNAME=FILE:$W/none python3 -I $W/test-bkrp.py $W/wex-bkrp.py offline $W/key.der "$U1" || BAD="$BAD offline"
[ -z "$BAD" ] && echo "test-lab: PASS" || { echo "test-lab: FAIL:$BAD"; exit 1; }
