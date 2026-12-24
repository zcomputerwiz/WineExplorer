#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test-lab.sh: runs test-bkrp.py in the lab domain (scripts/lab/bxdom.sh, made and joined before). Two throwaway users; tickets come from key tables
# of the lab's own controller, so no password is typed or shown.
set -u
S=$(cd "$(dirname "$0")" && pwd); D=${BXDOM:-/root/bxdom}; B="bash $D/bxdom.sh"; R=BXLAB.TEST; W=/root/bkrp; BAD=
$B up || exit 1
SMBD=; trap '$B sh pc umount /usr/bin/wbinfo 2>/dev/null; [ -z "$SMBD" ] || $B sh dc kill -CONT $SMBD 2>/dev/null' EXIT   # also when it is interrupted
mkdir -p "$D/pc$W"; chmod 711 "$D/pc/root" "$D/pc$W"; for f in wex-bkrp.py test-bkrp.py wex-bkrp-key.py test-key.py; do tr -d '\r' < "$S/$f" > "$D/pc$W/$f"; done
$B sh pc sh -c 'grep -qs winbindd /proc/$(cat /run/samba/winbindd.pid 2>/dev/null || echo none)/cmdline || winbindd -D'
for _ in $(seq 40); do $B sh pc wbinfo --ping-dc >/dev/null 2>&1 && break; sleep 0.5; done
echo "winbind: $($B sh pc wbinfo --ping-dc 2>&1)"
for u in bxuser1 bxuser2; do
    $B sh dc samba-tool user show $u >/dev/null 2>&1 || $B sh dc samba-tool user create $u --random-password >/dev/null 2>&1
    # made anew each time: src/pam_wexprotect/test-recover.sh changes the password
    $B sh dc rm -f /root/$u.keytab; $B sh dc samba-tool domain exportkeytab /root/$u.keytab --principal=$u@$R >/dev/null 2>&1; install -m 600 "$D/dc/root/$u.keytab" "$D/pc$W/$u.keytab"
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
as bxuser1 $W/bxuser1.keytab certificates bxlab.test
as bxuser1 $W/bxuser1.keytab restore "$U1"
as bxuser1 $W/bxuser1.keytab foreign "$U2"
# a computer of the domain that is no controller (4.9.7, 8 (b)): winbind is made to name it, and the helper finds the real one. And its account cannot get a controller's name (8, C1)
cat > "$D/pc$W/wbinfo" <<'EOF'
#!/bin/sh
echo 'checking the NETLOGON for domain[BXLAB] dc connection to "pc.bxlab.test" succeeded'
EOF
chmod 755 "$D/pc$W/wbinfo"; $B sh pc mount --bind $W/wbinfo /usr/bin/wbinfo
as bxuser1 $W/bxuser1.keytab fake "$U1"
$B sh pc umount /usr/bin/wbinfo
cat > "$D/pc$W/spn.py" <<'EOF'
import sys, ldb
from samba import credentials, param
from samba.samdb import SamDB
lp = param.LoadParm(); lp.load_default()
c = credentials.Credentials(); c.guess(lp); c.set_kerberos_state(credentials.MUST_USE_KERBEROS)
db = SamDB(url='ldap://dc.bxlab.test', credentials=c, lp=lp)
bad = 0
for spn in ('ldap/pc.bxlab.test/bxlab.test', 'ldap/pc.bxlab.test/BXLAB'):
    m = ldb.Message(db.search(db.domain_dn(), expression='(sAMAccountName=pc$)', attrs=['dn'])[0].dn)
    m['a'] = ldb.MessageElement([spn], ldb.FLAG_MOD_ADD, 'servicePrincipalName')
    try: db.modify(m); bad = 1; print('%s: FAIL, registered' % spn)
    except ldb.LdbError as e: print('%s cannot be registered by a member: PASS (%d)' % (spn, e.args[0]))
sys.exit(bad)
EOF
echo "== a member's account"; $B sh pc env KRB5CCNAME=FILE:$W/cc sh -c "kinit -k 'PC\$@$R' && python3 -I $W/spn.py; s=\$?; kvno ldap/pc.bxlab.test/bxlab.test@$R >/dev/null 2>&1 && { echo 'the KDC has a ticket for it: FAIL'; s=1; } || echo 'the KDC has no ticket for it: PASS'; kdestroy; exit \$s" || BAD="$BAD spn"
# the controller's SMB server is stopped, so that a connection is taken by the kernel and never answered
SMBD=$($B sh dc pgrep -x smbd | tr '\n' ' '); $B sh dc kill -STOP $SMBD
as bxuser1 $W/bxuser1.keytab silent "$U1"
$B sh dc kill -CONT $SMBD; SMBD=
echo "== the service that keeps the key"; $B sh pc python3 -I $W/test-key.py $W/wex-bkrp-key.py || BAD="$BAD key"
$B sh pc sh -c "mkdir -p /usr/local/libexec/wineexplorer /var/lib/wineexplorer; install -m 755 $W/wex-bkrp.py /usr/local/libexec/wineexplorer/wex-bkrp; rm -rf /var/lib/wineexplorer/bkrp"
for i in 1 2; do $B sh pc python3 -I $W/wex-bkrp-key.py 2>&1 | grep -v '^$'; done
$B sh pc sh -c 'cd /var/lib/wineexplorer/bkrp/S-1-5-21-* && ls -l | tail -n +2 && [ "$(ls | wc -l)" = 2 ] && [ -s preferred ] && [ -z "$(ls /tmp | grep wex-bkrp)" ]' && echo "the key is kept, no ticket is left: PASS" || { echo "the key is kept: FAIL"; BAD="$BAD key-lab"; }
echo "== offline, without a ticket"; $B sh pc env KRB5CCNAME=FILE:$W/none python3 -I $W/test-bkrp.py $W/wex-bkrp.py offline $W/key.der "$U1" || BAD="$BAD offline"
[ -z "$BAD" ] && echo "test-lab: PASS" || { echo "test-lab: FAIL:$BAD"; exit 1; }
