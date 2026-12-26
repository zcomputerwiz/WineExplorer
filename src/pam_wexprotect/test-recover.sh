#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test-recover.sh BUILT: a domain account's protected data with a real controller, winbind, wex-bkrp and the recovery service (docs/DPAPI_SECRETS.md 4.9.7,
# tests 2 to 5, 7, 10 and 11). Root, on a lab machine with the lab domain of scripts/lab/bxdom.sh, after src/wex-bkrp/test-lab.sh. BUILT: a folder with the
# programs of "make all test-keyring test-domain". With BXWIN=1 against the Windows Server of scripts/lab/bxwin.sh instead (the machine a controller, the
# member joined): the same but for the changed key of the domain, which that controller is not made to change. One throwaway user; its passwords are random, go through files of root and are never printed.
# The user manager and logind are not there: the service is started by hand, and /run/user/UID made by hand.
set -u
[ "$(id -u)" = 0 ] && [ -x "${1:-}/wex-protect-recover" ] || { echo "usage, as root: $0 BUILT"; exit 2; }
BUILT=$1; S=$(cd "$(dirname "$0")" && pwd); T=/root/recover; N=0; F=0; WIN=${BXWIN:-}
if [ -z "$WIN" ]; then
    D=${BXDOM:-/root/bxdom}; FLAT=BXLAB
    b() { bash "$D/bxdom.sh" "$@"; }
    pc() { b sh pc "$@"; }
    link() { b sh dc ip link set bx0 "$1"; }
    elsewhere() { b sh dc python3 /root/setpw.py < "$D/pw/recover$1" || bad "set_password_$1"; }
else
    D=/root/bxwin; FLAT=BXWIN
    b() { [ "$1" != up ] || { bash "$D/bxwin.sh" start bxwin1 && bash "$D/bxwin.sh" member up; }; }
    pc() { bash "$D/bxwin.sh" member sh "$@"; }
    link() { bash "$D/bxwin.sh" ns ip link set t-pc "$1"; }
    elsewhere() { bash "$D/bxwin.sh" user bxwin1 bxuser1 "$D/pw/recover$1" 2>/dev/null | grep -q bxuser1 || bad "set_password_$1"; }
fi
P=$D/pc; U="$FLAT\\bxuser1"
pass() { N=$((N+1)); echo "$1=PASS"; }
bad() { N=$((N+1)); F=$((F+1)); echo "$1=FAIL ${2:-}"; }
check() { local n=$1; shift; "$@" && pass "$n" || bad "$n"; }
CONF=$P/etc/samba/smb.conf
stop_winbind() { local p; for p in $(pgrep -x winbindd); do [ "$(readlink /proc/$p/root)" = "$P" ] && kill "$p"; done; sleep 2; }
finish() { rm -f "$P$T/open"; link up; [ ! -s "$P$T/smb.conf" ] || { stop_winbind; cat "$P$T/smb.conf" > "$CONF"; rm -f "$P$T/smb.conf"; }; rm -f "$D"/pw/recover[0-9]; }

b up || exit 1
M=/proc/$(cat "$D/pc.pid")/root    # the member as it sees itself: its /run is a mount of its own
mkdir -p "$P$T" "$P/etc/wineexplorer" "$P/usr/local/libexec/wineexplorer" "$D/pw"; chmod 755 "$P$T"; chmod 711 "$P/root"; chmod 700 "$D/pw"
trap finish EXIT
for f in pam_wexprotect.so wex-protect-recover wex-protect-revoke test-keyring test-domain; do install -m 755 "$BUILT/$f" "$P$T/$f"; done
tr -d '\r' < "$S/test-recover.py" > "$P$T/logon.py"
tr -d '\r' < "$S/../wex-bkrp/wex-bkrp.py" > "$P$T/wex-bkrp"; install -m 755 "$P$T/wex-bkrp" "$P/usr/local/libexec/wineexplorer/wex-bkrp"
for l in $(ldd "$BUILT/wex-protect-recover" | sed -n 's/.*=> \(.*libsodium[^ ]*\) .*/\1/p'); do [ -e "$P$l" ] || install -m 644 "$l" "$P$l"; done
[ -n "$WIN" ] || cat > "$D/dc/root/setpw.py" <<'E'
import sys
from samba.auth import system_session
from samba.param import LoadParm
from samba.samdb import SamDB
lp = LoadParm()
lp.load_default()
SamDB(session_info=system_session(), lp=lp).setpassword('(sAMAccountName=bxuser1)', sys.stdin.readline().rstrip('\n'), force_change_at_next_login=False)
E
for n in 1 2 3 4 5; do (umask 077; printf 'Bx%d-%s\n' $n "$(head -c 15 /dev/urandom | base64 | tr -d '/+=')" > "$D/pw/recover$n"); done

# winbind as the join sets it up, with cached logons; the module where the packages put it
cp "$CONF" "$P$T/smb.conf"; printf '    winbind offline logon = yes\n    winbind refresh tickets = yes\n' >> "$CONF"; stop_winbind; pc winbindd -D
online() { local _; for _ in $(seq 120); do pc wbinfo --ping-dc >/dev/null 2>&1 && return; sleep 0.5; done; bad winbind_is_online; }
online
printf '@include common-auth\nauth optional %s\n@include common-account\n@include common-session\nsession optional %s\n' "$T/pam_wexprotect.so" "$T/pam_wexprotect.so" > "$P/etc/pam.d/login"
elsewhere 1
ENTRY=$(pc getent passwd "$U"); ID=$(cut -d: -f3 <<<"$ENTRY"); GID=$(cut -d: -f4 <<<"$ENTRY"); H=$(cut -d: -f6 <<<"$ENTRY"); SID=$(pc wbinfo -n "$U" | cut -d' ' -f1)
[ -n "$ID" ] && [ "${SID#S-1-5-21-}" != "$SID" ] || { echo "no such user: $ENTRY"; exit 1; }
SUB=$(sed 's/^S-1-5-21-//; s/-/ /g' <<<"$SID")
printf 'WEXACCOUNTS 2 1 99999 1 2 3 %s %s\n%s %s 0123456789abcdef0123456789abcdef active domain 21 %s\n' "${SUB% *}" "$FLAT" "$U" "$ID" "$SUB" > "$P/etc/wineexplorer/accounts.map"
rm -rf "$P$H" "$M/run/user/$ID"; mkdir -p "$P$H" "$M/run/user/$ID"; chown "$ID:$GID" "$P$H" "$M/run/user/$ID"; chmod 700 "$P$H" "$M/run/user/$ID"
FOLDER=$H/.local/share/wineexplorer/protect; RUN=$M/run/user/$ID/wexprotect

as() { pc setpriv --reuid "$ID" --regid "$GID" --clear-groups "$@"; }
logon()   # NAME PASSWORD-NUMBER [ignore|closed]
{
    rm -f "$P$T/open"
    pc python3 -I $T/logon.py "$U" $T/open ${3:-} < "$D/pw/recover$2" >/dev/null 2>&1 &
    for _ in $(seq 600); do [ -s "$P$T/open" ] && break; sleep 0.1; done
    read -r LOGON < "$P$T/open"; [ "${LOGON%% *}" = open ] && pass "$1" || bad "$1" "[$LOGON]"
}
logoff() { rm -f "$P$T/open"; wait; as $T/wex-protect-revoke; rm -rf "$RUN"; }    # (/run/user/UID goes with the last session)
want() { local out; out=$(as $T/test-keyring "$SID" "$FOLDER/$SID" 2>&1); [ "$out" = "$2" ] && pass "$1" || bad "$1" "[$(tr '\n' '|' <<<"$out")]"; }
kept() { local out; out=$(as $T/test-domain "$SID" "$FOLDER" kept 2>&1); [ "$out" = "kept=$2" ] && pass "$1" || bad "$1" "[$out]"; }
service() { local t; t=$(date +%s%N); as $T/wex-protect-recover; echo "  the service took $((($(date +%s%N) - t) / 1000000)) ms"; }
flags() { ls "$RUN" 2>/dev/null | grep recover | tr '\n' ' '; }
flag() { local out; out=$(flags); [ "$out" = "$2" ] && pass "$1" || bad "$1" "[$out]"; }

# the domain's key is there: test-lab.sh has fetched it, on Windows it is fetched here
if [ -n "$WIN" ]; then tr -d '\r' < "$S/../wex-bkrp/wex-bkrp-key.py" > "$P$T/key.py"; pc python3 -I $T/key.py 2>/dev/null; fi
[ -L "$P/var/lib/wineexplorer/bkrp/${SID%-*}/preferred" ] && pass the_domains_key_is_there || bad the_domains_key_is_there

logon first_logon 1; echo "  $LOGON"
want first_logon_has_a_net $'records=1\nrecord=0 open=yes password file'
flag first_logon_asks_for_the_service 'recover '
check the_tickets_are_named grep -q "^FILE:/tmp/krb5cc_$ID" "$RUN/ccache"
service
want the_service_makes_a_copy $'records=1\nrecord=0 open=yes password file copy'
flag and_nothing_is_left ''
logoff; logon second_logon 1; want the_net_goes $'records=1\nrecord=0 open=yes password copy'; flag nothing_to_ask_for ''; logoff

# changed elsewhere, with a controller (4.9.7, 3 and 4)
elsewhere 2; logon changed_elsewhere 2 ignore; echo "  $LOGON"
want the_controller_gave_it_back_at_the_logon $'records=1\nrecord=0 open=yes password(pending) copy password'; kept the_kept_key_is_used no; flag no_flag_after_it ''
logoff; logon the_new_password 2; want the_new_password_opens_it $'records=1\nrecord=0 open=yes copy password'; logoff

# the laptop (4.9.7, 5 and 10): winbind learns the password while a controller is there, which does not get to the restore; then there is none
stand_in() { printf 'import os, struct, subprocess, sys\nsys.stdin.buffer.read()\n%s\n' "$1" > "$P/usr/local/libexec/wineexplorer/wex-bkrp"; }
answer() { echo "sys.stdout.buffer.write(b'WXBK' + struct.pack('<III', 1, $1, 0))"; }
# between the caller and the real helper: "refuse" refuses every restore and remembers it, "known" only those, "learn" remembers and passes on
between()
{
    cat > "$P/usr/local/libexec/wineexplorer/wex-bkrp" <<E
import hashlib, os, struct, subprocess, sys
data, mode, known = sys.stdin.buffer.read(), '$1', '/tmp/known'
op, name = struct.unpack_from('<I', data, 8)[0], hashlib.sha256(data).hexdigest() + '\\n'
seen = open(known).read() if os.path.exists(known) else ''
if op == 3 and mode != 'known':
    open(known, 'a').write(name)
if mode == 'refuse' or (mode == 'known' and op == 3 and name in seen):
    sys.stdout.buffer.write(b'WXBK' + struct.pack('<III', 1, 2, 0))
else:
    sys.stdout.buffer.write(subprocess.run(['/usr/bin/python3', '-I', '$T/wex-bkrp'], input=data, stdout=subprocess.PIPE).stdout)
E
}
real_helper() { install -m 755 "$P$T/wex-bkrp" "$P/usr/local/libexec/wineexplorer/wex-bkrp"; }
stand_in "$(answer 1)"; elsewhere 3; logon laptop_learns 3; logoff; link down; real_helper
logon laptop_cached 3; echo "  $LOGON"
[ "${LOGON##*ms=}" -lt 2000 ] && pass laptop_does_not_wait || bad laptop_does_not_wait "$LOGON"
want laptop_is_closed $'records=1\nrecord=0 open=no copy password'; kept laptop_keeps_the_key yes
service; flag laptop_the_flag_stays 'recover.busy '
ticket() { pc klist -s -c "FILE:/tmp/krb5cc_$ID"; }
ticket && bad laptop_has_no_ticket || pass laptop_has_no_ticket
grep -q '^refusals=0$' "$RUN/recover.busy" && pass laptop_unreachable_is_no_refusal || bad laptop_unreachable_is_no_refusal
[ ! -e "$P$FOLDER/$SID.refused" ] && pass laptop_no_note || bad laptop_no_note
link up; T0=$(date +%s)
for _ in $(seq 300); do ticket && break; sleep 0.5; done; echo "  winbind has a ticket $(($(date +%s) - T0)) s after the controller was back"
for _ in $(seq 60); do service; [ -n "$(flags)" ] || break; sleep 10; done
echo "  recovered $(($(date +%s) - T0)) s after the controller was back"
want laptop_recovered $'records=1\nrecord=0 open=yes copy password(pending) password'; kept laptop_the_key_is_used no
logoff; logon laptop_next_logon 3; want laptop_next_logon_opens $'records=1\nrecord=0 open=yes copy password'; logoff

# a controller that never answers (played in the helper's place): the logon goes on, nothing of ours stays behind, the service finishes it (4.9.7, 11)
online
stand_in 'subprocess.run(["sleep", "77"])'
for i in "" ignore; do
    elsewhere 4; logon "silent_logon_$i" 4 $i; W=${LOGON##*ms=}
    [ "$W" -gt 4500 ] && [ "$W" -lt 8500 ] && pass "silent_the_logon_goes_on_$i ($W ms)" || bad "silent_the_logon_goes_on_$i" "$W ms"
    sleep 0.3; pgrep -u "$ID" -f 'wex-bkrp|sleep 77' >/dev/null && bad "silent_nothing_stays_behind_$i" "$(pgrep -u "$ID" -a | tr '\n' '|')" || pass "silent_nothing_stays_behind_$i"
    want "silent_is_closed_$i" $'records=1\nrecord=0 open=no copy password'; kept "silent_keeps_the_key_$i" yes; flag "silent_asks_for_the_service_$i" 'recover '
    [ -n "$i" ] || logoff
done
real_helper
service; want silent_the_service_finishes $'records=1\nrecord=0 open=yes copy password(pending) password'; flag silent_nothing_left ''
logoff; logon silent_next_logon 4; want silent_next_logon_opens $'records=1\nrecord=0 open=yes copy password'; logoff

# a controller that refuses (played in the helper's place), S2 and C3
pc rm -f /tmp/known; between refuse
elsewhere 5; logon refused_logon 5
service
[ -s "$P$FOLDER/$SID.refused" ] && [ "$(cut -d' ' -f2 "$P$FOLDER/$SID.refused")" = "$(cut -d' ' -f3 "$P$FOLDER/$SID.refused")" ] && pass refused_is_noted || bad refused_is_noted
grep -q '^refusals=1$' "$RUN/recover.busy" && W=$(($(sed -n 's/^next=//p' "$RUN/recover.busy") - $(date +%s))) && [ "$W" -gt 3500 ] && [ "$W" -le 3600 ] && pass refused_waits_an_hour || bad refused_waits_an_hour
cp "$P$FOLDER/$SID.refused" "$P$T/note"; sleep 1; service; cmp -s "$P$FOLDER/$SID.refused" "$P$T/note" && pass refused_not_asked_in_between || bad refused_not_asked_in_between
sed -i "s/^next=.*/next=$(date +%s)/" "$RUN/recover.busy"; sleep 1; service
W=$(($(sed -n 's/^next=//p' "$RUN/recover.busy") - $(date +%s))); [ "$W" -gt 86000 ] && [ "$W" -le 86400 ] && pass refused_then_a_day || bad refused_then_a_day "$W"
want refused_nothing_is_lost $'records=1\nrecord=0 open=no copy password'
A= B=0 C=0; read -r A B C < "$P$FOLDER/$SID.refused"; printf '%s %s %s\n' "$A" $((B - 90000)) "$C" > "$P$T/note"; cat "$P$T/note" > "$P$FOLDER/$SID.refused"
logoff; logon refused_for_a_day 5; [ ! -e "$P$FOLDER/$SID.refused" ] && pass refused_the_note_goes || bad refused_the_note_goes; want refused_a_new_record $'records=2\nrecord=0 open=yes password file\nrecord=1 open=no copy password'
# it goes on refusing the older record only: the new one gets its copy, and the next logon asks for the older one again (C2)
between known; service; want refused_the_new_one_gets_its_copy $'records=2\nrecord=0 open=yes password file copy\nrecord=1 open=no copy password'; flag refused_the_older_one_is_left 'recover.busy '
logoff; logon refused_a_later_logon 5; want refused_the_older_one_is_still_closed $'records=2\nrecord=0 open=yes password copy\nrecord=1 open=no copy password'; flag refused_asks_again 'recover '
real_helper
# and the controller changes its mind: the older one is linked to the new one (S2 of the review)
service; want refused_the_older_one_comes_back $'records=2\nrecord=0 open=yes password copy\nrecord=1 open=yes copy password link'; flag refused_nothing_left ''
logoff; logon refused_next_logon 5; want refused_the_link_opens_it $'records=2\nrecord=0 open=yes password copy\nrecord=1 open=yes copy password link'; flag refused_nothing_to_ask_for ''; logoff

if [ -n "$WIN" ]; then
    # Several restores with one set of tickets, as the user. The helper says the domain's realm in a file of its own (wex-bkrp.py, say_the_realm): without it the first
    # connection works and a Windows controller refuses the later ones; Samba takes them all. The second helper, without that file, shows that this check can fail
    logon row_logon 5
    cat > "$P$T/row.py" <<'E'
import os, struct, subprocess, sys
def ask(op, data):
    r = subprocess.run(['/usr/bin/python3', '-I', sys.argv[2]], input=b'WXBK' + struct.pack('<III', 1, op, len(data)) + data, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return struct.unpack_from('<I', r.stdout, 8)[0], r.stdout[16:]
p = sys.argv[1].split('-'); sid = bytes([1, len(p) - 3]) + int(p[2]).to_bytes(6, 'big') + b''.join(struct.pack('<I', int(x)) for x in p[3:])
cert, secret = open(sys.argv[3], 'rb').read(), os.urandom(32)
record = ask(2, struct.pack('<II', 3, len(cert)) + cert + struct.pack('<I', len(sid)) + sid + secret)[1]
print(' '.join('ok' if ask(3, record) == (0, secret) else 'no' for _ in range(3)))
E
    sed "s#'/proc/self/fd/%d:%s' % (fd, '/etc/krb5.conf')#'/etc/krb5.conf'#" "$P$T/wex-bkrp" > "$P$T/wex-bkrp-without"; chmod 755 "$P$T/wex-bkrp-without"
    row() { as env KRB5CCNAME="FILE:$1" python3 -I $T/row.py "$SID" $T/$2 /var/lib/wineexplorer/bkrp/${SID%-*}/preferred; }
    out=$(row /tmp/krb5cc_$ID wex-bkrp); [ "$out" = 'ok ok ok' ] && pass row_three_restores_as_the_user || bad row_three_restores_as_the_user "[$out]"
    logoff; logon row_logon_again 5
    out=$(row /tmp/krb5cc_$ID wex-bkrp-without); [ "$out" = 'ok no no' ] && pass row_and_without_the_realm_only_the_first || bad row_and_without_the_realm_only_the_first "[$out]"
    logoff
    echo "recover (Windows Server): $N checks, $F failures"; [ $F = 0 ]; exit
fi
# another key of the domain (4.9.7, 7): the controller makes one when its preferred one is gone, and still has the old one
KEYS=/var/lib/wineexplorer/bkrp/${SID%-*}; OLD=$(pc readlink $KEYS/preferred); tr -d '\r' < "$S/../wex-bkrp/wex-bkrp-key.py" > "$P$T/key.py"
b sh dc ldbdel -H /var/lib/samba/private/sam.ldb --relax "CN=BCKUPKEY_PREFERRED Secret,CN=System,DC=bxlab,DC=test" >/dev/null 2>&1 || bad key_the_domain_forgets_it
pc python3 -I $T/key.py 2>/dev/null; [ "$(pc readlink $KEYS/preferred)" = "$OLD" ] && [ -s "$P$KEYS/candidate" ] && pass key_waits_a_day || bad key_waits_a_day
logon key_logon_before 5; flag key_nothing_to_ask_for_yet ''; logoff
read -r A B < "$P$KEYS/candidate"; echo "$A $((B - 90000))" > "$P$KEYS/candidate"
pc python3 -I $T/key.py 2>/dev/null; [ "$(pc readlink $KEYS/preferred)" != "$OLD" ] && pass key_is_adopted || bad key_is_adopted
logon key_logon_after 5; flag key_asks_for_a_copy 'recover '
pc rm -f /tmp/known; between learn; service; want key_a_second_copy $'records=2\nrecord=0 open=yes password copy copy\nrecord=1 open=yes copy password link'; flag key_nothing_left ''; logoff
elsewhere 1; between known; logon key_the_old_one_restores 1; want key_the_copy_for_the_old_key_opens_it $'records=2\nrecord=0 open=yes password(pending) copy copy password\nrecord=1 open=yes copy password link'; logoff
real_helper; elsewhere 2; logon key_the_new_one_restores 2 closed; want key_the_copy_for_the_new_key_opens_it $'records=2\nrecord=0 open=yes password(pending) copy copy password(pending) password\nrecord=1 open=yes copy password link'; logoff
echo "recover: $N checks, $F failures"
[ $F = 0 ]
