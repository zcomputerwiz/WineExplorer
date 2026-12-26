#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# pam_wexprotect in real sessions (docs/DPAPI_SECRETS.md 4.10.3, 4.10.6): ssh logons with logind, and the user manager's
# stop at the last logoff. Root, on a lab machine with systemd only; needs openssh-server (its service may be masked).
# It makes a throwaway account, runs an sshd of its own on 127.0.0.1 with PAM files of its own, and puts the logoff step
# into /run for that account only. Everything goes at the end. The password is random and never printed.
set -u
[ "$(id -u)" = 0 ] || { echo "root only"; exit 2; }
[ -d /run/systemd/system ] && [ -x /usr/sbin/sshd ] || { echo "SKIP: needs systemd and sshd"; exit 77; }
if [ "${WEXPT_NS:-}" != 1 ]; then exec env WEXPT_NS=1 unshare -m --propagation private bash "$0" "$@"; fi

HERE="$(cd "$(dirname "$0")" && pwd)"; W="$(mktemp -d)"; U=wexpt2; N=0; F=0; SSHD=; KEEP=
pass() { N=$((N+1)); echo "$1=PASS"; }
bad() { N=$((N+1)); F=$((F+1)); echo "$1=FAIL ${2:-}"; }
clean()
{
    [ -z "$SSHD" ] || kill "$SSHD" 2>/dev/null
    loginctl terminate-user "$U" 2>/dev/null; pkill -9 -u "$U" 2>/dev/null; sleep 1
    [ -z "${DROP:-}" ] || { rm -rf "$DROP"; systemctl daemon-reload; }
    userdel -r "$U" >/dev/null 2>&1; rm -rf "$W"
}
trap clean EXIT
chmod 755 "$W"
cp "$HERE"/*.c "$HERE"/*.h "$HERE"/Makefile "$W/" && cd "$W" || exit 2
make -s WINE_INCLUDE="$HERE/../../wine/include" pam_wexprotect.so wex-protect-revoke test-keyring LAB="-DACCOUNTS_MAP='\"$W/accounts.map\"'" || exit 2
chmod 755 test-keyring wex-protect-revoke

useradd -m -s /bin/bash "$U" || exit 2
ID="$(id -u "$U")"; H="$(getent passwd "$U" | cut -d: -f6)"; SID="S-1-5-21-1-2-3-$ID"
printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 1 2 3 %s\n' "$U" "$ID" "$ID" > accounts.map; chmod 640 accounts.map
FILE="$H/.local/share/wineexplorer/protect/$SID"
PASSWORD="$(head -c 18 /dev/urandom | base64)"; printf '%s:%s\n' "$U" "$PASSWORD" | chpasswd
printf '#!/bin/sh\ncat "%s/pw"\n' "$W" > askpass; chmod 700 askpass; (umask 077; printf '%s\n' "$PASSWORD" > pw)

# the machine's own common files, with the module after pam_unix and after pam_systemd
cp -a /etc/pam.d pam.d
sed -i "/pam_deny.so/a auth optional $W/pam_wexprotect.so" pam.d/common-auth
echo "session optional $W/pam_wexprotect.so" >> pam.d/common-session
# (without a line there the module keeps its net, 4.9.11, and a reset then closes nothing)
echo "password optional $W/pam_wexprotect.so" >> pam.d/common-password
mount --bind "$W/pam.d" /etc/pam.d || exit 2

ssh-keygen -q -t ed25519 -N '' -f hostkey; ssh-keygen -q -t ed25519 -N '' -f userkey
install -d -m 700 -o "$U" -g "$U" "$H/.ssh"; install -m 600 -o "$U" -g "$U" userkey.pub "$H/.ssh/authorized_keys"
PORT=$((20000 + RANDOM % 20000)); mkdir -p /run/sshd
cat > sshd.conf <<E
ListenAddress 127.0.0.1
Port $PORT
HostKey $W/hostkey
PidFile none
UsePAM yes
PasswordAuthentication yes
KbdInteractiveAuthentication no
AllowUsers $U
E
/usr/sbin/sshd -D -f sshd.conf -E sshd.log & SSHD=$!; sleep 1
O=(-p "$PORT" -o StrictHostKeyChecking=no -o "UserKnownHostsFile=$W/known" -o LogLevel=ERROR "$U@127.0.0.1")
by_password() { SSH_ASKPASS="$W/askpass" SSH_ASKPASS_REQUIRE=force setsid -w ssh -o PubkeyAuthentication=no "${O[@]}" "$@" </dev/null; }
by_key() { ssh -i "$W/userkey" -o PasswordAuthentication=no "${O[@]}" "$@" </dev/null; }
SEE="$W/test-keyring $SID $FILE"
outside() { setpriv --reuid "$ID" --regid "$ID" --clear-groups $SEE 2>&1; }
manager_gone() { local i; for i in $(seq 1 150); do [ "$(systemctl is-active "user@$ID.service")" = inactive ] && return 0; sleep 0.2; done; return 1; }
is_open() { grep -q '^record=0 open=yes' <<<"$1"; }
is_shut() { grep -q '^record=0 open=no' <<<"$1"; }

# a process of the account outside every session (cron's, say): the kernel keeps the user keyring as long as it lives, so
# only the logoff step can take the keys
setpriv --reuid "$ID" --regid "$ID" --clear-groups sleep 600 & KEEP=$!

OUT="$(by_password "$SEE")"; is_open "$OUT" && pass ssh_password_logon_opens_the_key || bad ssh_password_logon_opens_the_key "[$OUT] $(tail -2 sshd.log)"
manager_gone || echo "note: the user manager did not stop"
OUT="$(outside)"; is_open "$OUT" && pass without_the_step_the_key_outlives_the_logoff || bad without_the_step_the_key_outlives_the_logoff "[$OUT]"

DROP="/run/systemd/system/user@$ID.service.d"; mkdir -p "$DROP"
printf '[Service]\nExecStopPost=-+%s/wex-protect-revoke %%i\n' "$W" > "$DROP/wex-protect.conf"; systemctl daemon-reload

OUT="$(by_key "$SEE")"; echo "a key logon after that: $(grep '^record=0' <<<"$OUT")"
T=$(date +%s); manager_gone || echo "note: the user manager did not stop"; T=$(($(date +%s) - T))
[ $T -lt 15 ] && pass "the_step_does_not_hold_up_the_logoff" || bad the_step_does_not_hold_up_the_logoff "$T s"
OUT="$(outside)"; is_shut "$OUT" && pass the_last_logoff_takes_the_key || bad the_last_logoff_takes_the_key "[$OUT]"
OUT="$(by_key "$SEE")"; is_shut "$OUT" && pass ssh_key_logon_alone_opens_nothing || bad ssh_key_logon_alone_opens_nothing "[$OUT]"
manager_gone

# two sessions: the key logon sees what the password logon opened, and the first logoff takes nothing
by_password "sleep 8" & P=$!; sleep 3
OUT="$(by_key "$SEE")"; is_open "$OUT" && pass ssh_key_logon_beside_a_password_session || bad ssh_key_logon_beside_a_password_session "[$OUT]"
sleep 1; OUT="$(outside)"; is_open "$OUT" && pass the_first_logoff_takes_nothing || bad the_first_logoff_takes_nothing "[$OUT]"
wait $P; manager_gone; OUT="$(outside)"; is_shut "$OUT" && pass the_second_logoff_takes_the_key || bad the_second_logoff_takes_the_key "[$OUT]"

# off and on again at once, ten times, at different points of the user manager's stop
MISS=0
for D in 0 0.1 0.3 0.6 1 2 5 9.5 10 10.3; do
    by_password true; sleep "$D"
    OUT="$(by_password "sleep 1.5; $SEE")"
    is_open "$OUT" || { MISS=$((MISS+1)); echo "  after $D s: [$(tr '\n' '|' <<<"$OUT")]"; }
done
[ $MISS = 0 ] && pass off_and_on_again_keeps_the_key || bad off_and_on_again_keeps_the_key "$MISS of 10"

# an administrator's reset with the older key still in the keyring. record=0 is the newest one, record=1 the one from before it
reset() { (umask 077; head -c 18 /dev/urandom | base64 > pw); printf '%s:%s\n' "$U" "$(cat pw)" | chpasswd; }
new_only() { grep -q '^record=0 open=yes' <<<"$1" && grep -q '^record=1 open=no' <<<"$1"; }
by_password true; by_password true; manager_gone; by_password true; reset
OUT="$(by_password "$SEE")"; new_only "$OUT" && pass a_reset_right_after_the_logoff || bad a_reset_right_after_the_logoff "[$OUT]"
manager_gone; by_password true
by_password "sleep 9; $SEE" > running & P=$!; sleep 3; reset
OUT="$(by_password "$SEE")"; new_only "$OUT" && pass a_reset_beside_a_running_session || bad a_reset_beside_a_running_session "[$OUT]"
wait $P; OUT="$(cat running)"; new_only "$OUT" && pass the_running_session_has_only_the_new_key || bad the_running_session_has_only_the_new_key "[$OUT]"
loginctl enable-linger "$U"; manager_gone && echo "note: linger does not keep the manager"
OUT="$(outside)"; is_open "$OUT" && pass linger_keeps_the_key || bad linger_keeps_the_key "[$OUT]"
reset; OUT="$(by_password "$SEE")"; new_only "$OUT" && pass a_reset_with_linger || bad a_reset_with_linger "[$OUT]"
loginctl disable-linger "$U"
kill $KEEP
echo "session: $N checks, $F failures"
[ $F = 0 ]
