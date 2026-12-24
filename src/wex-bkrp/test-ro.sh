#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test-ro.sh: a read-only controller in the lab domain (docs/DPAPI_SECRETS.md 4.9.7, test 13), after test-lab.sh has made the users. The first run adds the
# machine "ro" to the domain. As in test-lab.sh the tickets come from key tables, and no password is typed or shown.
set -u
S=$(cd "$(dirname "$0")" && pwd); D=${BXDOM:-/root/bxdom}; B="bash $D/bxdom.sh"; R=BXLAB.TEST; W=/root/bkrp; BAD=
$B down; $B up ro || exit 1
trap '$B sh pc umount /usr/bin/wbinfo 2>/dev/null; $B down' EXIT
for f in wex-bkrp.py test-bkrp.py; do tr -d '\r' < "$S/$f" > "$D/pc$W/$f"; done
$B sh pc sh -c 'grep -qs winbindd /proc/$(cat /run/samba/winbindd.pid 2>/dev/null || echo none)/cmdline || winbindd -D'
U1=$($B sh dc samba-tool user show bxuser1 --attributes=objectSid | sed -n 's/^objectSid: //p')
$B sh dc rm -f /root/bxuser1.keytab; $B sh dc samba-tool domain exportkeytab /root/bxuser1.keytab --principal=bxuser1@$R >/dev/null 2>&1; install -m 600 "$D/dc/root/bxuser1.keytab" "$D/pc$W/bxuser1.keytab"
printf '#!/bin/sh\necho '"'"'checking the NETLOGON for domain[BXLAB] dc connection to "ro.bxlab.test" succeeded'"'"'\n' > "$D/pc$W/wbinfo"; chmod 755 "$D/pc$W/wbinfo"
as() { $B sh pc env KRB5CCNAME=FILE:$W/cc python3 -I $W/test-bkrp.py $W/wex-bkrp.py "$1" $W/key.der "$U1" || BAD="$BAD $1"; }
$B sh pc env KRB5CCNAME=FILE:$W/cc sh -c "kinit -k -t $W/bxuser1.keytab bxuser1@$R"
for _ in $(seq 40); do $B sh pc wbinfo --ping-dc >/dev/null 2>&1 && break; sleep 0.5; done
echo "== the domain's key now"; as fetch
echo "== winbind names the read-only controller"; $B sh pc mount --bind $W/wbinfo /usr/bin/wbinfo; as readonly
echo "== its own account cannot take the name that proves the others"
cat > "$D/ro/root/spn.py" <<'EOF'
import sys, uuid, ldb
from samba import credentials, param
from samba.samdb import SamDB
lp = param.LoadParm(); lp.load_default()
c = credentials.Credentials(); c.guess(lp); c.set_machine_account(lp); c.set_kerberos_state(credentials.MUST_USE_KERBEROS)
own = SamDB(url='/var/lib/samba/private/sam.ldb', lp=lp).get_ntds_GUID()
db = SamDB(url='ldap://dc.bxlab.test', credentials=c, lp=lp)
dn = db.search(db.domain_dn(), expression='(sAMAccountName=ro$)', attrs=['dn'])[0].dn
bad = 0
def change(spn, flag):
    m = ldb.Message(dn); m['servicePrincipalName'] = ldb.MessageElement([spn], flag, 'servicePrincipalName')
    try: db.modify(m); return True
    except ldb.LdbError as e: return e.args[0]
# (the third may be registered, and the helper never asks for it: a host name is no GUID)
for spn, may in (('TERMSRV/ro.bxlab.test', True), ('E3514235-4B06-11D1-AB04-00C04FC2DCD2/ro.bxlab.test/bxlab.test', None), ('E3514235-4B06-11D1-AB04-00C04FC2DCD2/%s/bxlab.test' % own, False)):
    change(spn, ldb.FLAG_MOD_DELETE)
    done = change(spn, ldb.FLAG_MOD_ADD)
    good = may is None or (done is True) == may
    bad |= not good
    print('%s: %s, %s' % (spn, 'registered' if done is True else 'refused, %d' % done, 'PASS' if good else 'FAIL'))
    change(spn, ldb.FLAG_MOD_DELETE)
sys.exit(bad)
EOF
$B sh ro python3 -I /root/spn.py || BAD="$BAD spn"
echo "== the writable one is out of reach"
$B sh dc ip link set bx0 down; $B sh dc ip addr flush dev bx0; $B sh dc ip link set bx0 up       # (the switch is in its machine: only its own address goes)
as readonly-alone
$B sh pc env KRB5CCNAME=FILE:$W/cc kdestroy
[ -z "$BAD" ] && echo "test-ro: PASS" || { echo "test-ro: FAIL:$BAD"; exit 1; }
