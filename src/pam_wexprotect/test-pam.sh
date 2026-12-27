#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# pam_wexprotect through PAM (docs/DPAPI_SECRETS.md 4.10.6). Root, on a lab machine only; needs pamtester.
# It makes a throwaway account and deletes it with its home. The PAM files are changed in a mount namespace of the test's
# own, so the machine's logons never see the module. The passwords are random, and are never printed.
# WEXPT_WINE=DIR: with a Wine build, a program of the account also makes wexhost's call for it (WexPasswordProtectBlank).
set -u
[ "$(id -u)" = 0 ] || { echo "root only"; exit 2; }
command -v pamtester >/dev/null || { echo "SKIP: no pamtester"; exit 77; }
if [ "${WEXPT_NS:-}" != 1 ]; then exec env WEXPT_NS=1 unshare -m --propagation private bash "$0" "$@"; fi

HERE="$(cd "$(dirname "$0")" && pwd)"; W="$(mktemp -d)"; U=wexpt1; N=0; F=0
chmod 755 "$W"
pw() { head -c 18 /dev/urandom | base64; }
pass() { N=$((N+1)); echo "$1=PASS"; }
bad() { N=$((N+1)); F=$((F+1)); echo "$1=FAIL ${2:-}"; }
second_name_off() { [ -z "${LOCAL:-}" ] || { userdel "$U" 2>/dev/null; U="$LOCAL"; LOCAL=; }; }   # (without -r: the home is the first one's)
clean() { [ -z "${ETC:-}" ] || umount -l /etc; second_name_off; pkill -9 -u "$U" 2>/dev/null; userdel -r "$U" >/dev/null 2>&1; rm -rf "$W"; }
trap clean EXIT
clean 2>/dev/null; mkdir -p "$W"; chmod 755 "$W"

# lightdm's settings: automatic logon of NAME (or of nobody); the module runs it as nobody. $2: a line ahead of them
settings() { printf '#!/bin/sh\n[ "$1" = --show-config ] && [ "$(id -u)" = 65534 ] || exit 1\ncat <<E\n%s   [Seat:*]\nD  autologin-user=%s\n\nSources:\nD  /etc/lightdm/lightdm.conf\nE\n' "${2:-}" "$1" > "$W/lightdm.new"
    chmod 755 "$W/lightdm.new"; mv "$W/lightdm.new" "$W/lightdm"; }
settings ""

# the module, looking for its map and for lightdm here
cp "$HERE"/*.c "$HERE"/*.h "$HERE"/Makefile "$W/" && cd "$W" || exit 2
make -s WINE_INCLUDE="$HERE/../../wine/include" pam_wexprotect.so wex-protect-blank test-keyring test-domain LAB="-DACCOUNTS_MAP='\"$W/accounts.map\"' -DLIGHTDM='\"$W/lightdm\"'" || exit 2
chmod 755 test-keyring test-domain wex-protect-blank

useradd -m -s /bin/sh "$U" || exit 2
ID="$(id -u "$U")"; H="$(getent passwd "$U" | cut -d: -f6)"; SID="S-1-5-21-1-2-3-$ID"
printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 1 2 3 %s\n' "$U" "$ID" "$ID" > accounts.map
chmod 640 accounts.map
FILE="$H/.local/share/wineexplorer/protect/$SID"

# the stacks: the common files' own lines, with the module where 4.10.5 puts it, and no logind session here
cp -a /etc/pam.d "$W/pam.d"
M="$W/pam_wexprotect.so"
printf 'auth [success=1 default=ignore] pam_unix.so nullok\nauth requisite pam_deny.so\nauth optional %s\nauth required pam_permit.so\n' "$M" > pam.d/common-auth
# An administrator who resets the password between the two halves of a logon: after the module's place, and only when the file is there
cat > between.sh <<E
#!/bin/sh
[ -s "$W/between" ] || exit 0
chpasswd < "$W/between"; mv "$W/between" "$W/between.done"
# and the new password's logon is faster than the session of this one
[ ! -e "$W/faster" ] || { rm "$W/faster"; cut -d: -f2 "$W/between.done" | pamtester login "$U" authenticate open_session >/dev/null 2>&1; }
E
chmod 755 between.sh; printf 'auth optional pam_exec.so quiet seteuid %s\n' "$W/between.sh" >> pam.d/common-auth
printf 'session required pam_unix.so\nsession optional %s\nsession required pam_permit.so\n' "$M" > pam.d/common-session
printf 'password [success=1 default=ignore] pam_unix.so yescrypt\npassword requisite pam_deny.so\npassword optional %s\npassword required pam_permit.so\n' "$M" > pam.d/common-password
for s in login sshd sudo su lightdm; do
    printf '@include common-auth\naccount required pam_unix.so\n@include common-session\n@include common-password\n' > "pam.d/$s"
done
printf '@include common-password\n' > pam.d/passwd
printf 'auth required pam_permit.so\naccount required pam_permit.so\n@include common-session\n' > pam.d/lightdm-autologin
mount --bind "$W/pam.d" /etc/pam.d || exit 2

setpw() { printf '%s:%s\n' "$U" "$1" | chpasswd -c YESCRYPT 2>/dev/null || printf '%s:%s\n' "$U" "$1" | chpasswd; }
# service password: a logon; its success is PAM's
logon() { printf '%s\n' "$2" | pamtester "$1" "$U" authenticate open_session >"$W/out" 2>&1; }
# the server's view: the uid, no session keyring that has the user's
keys() { setpriv --reuid "$ID" --regid "$ID" --clear-groups "$W/test-keyring" "$SID" "$FILE" 2>&1; }
drop() { setpriv --reuid "$ID" --regid "$ID" --clear-groups "$W/revoke"; }
gcc -std=gnu11 -Wall -Wextra -O2 -D_GNU_SOURCE wex-protect-revoke.c keyring.c -o revoke && chmod 755 revoke || exit 2
want() { local out; out="$(keys)"; [ "$out" = "$2" ] && pass "$1" || bad "$1" "[$(tr '\n' '|' <<<"$out")]"; }

A="$(pw)"; B="$(pw)"; C="$(pw)"
setpw "$A"
logon login "$B" && bad wrong_password_refused "PAM took it" || pass wrong_password_refused
[ ! -e "$FILE" ] && pass wrong_password_makes_nothing || bad wrong_password_makes_nothing
for s in sudo su; do
    logon $s "$A" || bad "${s}_logon" "$(tail -1 "$W/out")"
    [ ! -e "$FILE" ] && pass "${s}_is_not_a_logon" || bad "${s}_is_not_a_logon"
done
logon login "$A" && pass first_logon || bad first_logon "$(tail -1 "$W/out")"
want first_logon_opens_the_key $'records=1\nrecord=0 open=yes password file'
[ "$(stat -c '%a %u' "$FILE")" = "600 $ID" ] && [ "$(stat -c '%a %u' "$(dirname "$FILE")")" = "700 $ID" ] && pass modes || bad modes
drop; want revoke_takes_the_key $'records=1\nrecord=0 open=no password file'
logon sshd "$A"; want second_logon_binds_to_the_password $'records=1\nrecord=0 open=yes password'
drop
# a key from another uid's process is out of reach
[ "$(setpriv --reuid 65534 --regid 65534 --clear-groups "$W/test-keyring" "$SID" "$FILE" >/dev/null 2>&1; echo $?)" = 2 ] && pass file_is_private || bad file_is_private

# the user's own change, both passwords given
printf '%s\n%s\n%s\n' "$A" "$C" "$C" > "$W/in"; chmod 600 "$W/in"
cat > chg.c <<'E'
/* the user's own passwd: the real uid is the user's, so pam_unix asks for the old password */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <security/pam_appl.h>
static char line[3][128]; static int n;
static int conv( int count, const struct pam_message **msg, struct pam_response **resp, void *p )
{
    int i; (void)p;
    *resp = calloc( count, sizeof(**resp) );
    for (i = 0; i < count; i++)
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
            (*resp)[i].resp = strdup( line[n < 2 ? n++ : 2] );
    return PAM_SUCCESS;
}
int main( int argc, char **argv )
{
    struct pam_conv c = { conv, NULL }; pam_handle_t *h; int i, ret;
    for (i = 0; i < 3; i++) { if (!fgets( line[i], sizeof(line[i]), stdin )) return 2; line[i][strcspn( line[i], "\n" )] = 0; }
    if (argc != 3 || setresuid( atoi( argv[2] ), 0, 0 )) return 2;
    if (pam_start( "passwd", argv[1], &c, &h )) return 2;
    ret = pam_chauthtok( h, 0 ); pam_end( h, ret );
    if (ret) printf( "%s\n", pam_strerror( NULL, ret ) );
    return ret != 0;
}
E
gcc -O2 -Wall -D_GNU_SOURCE chg.c -lpam -o chg || exit 2
./chg "$U" "$ID" < "$W/in" > "$W/out" && pass own_change || bad own_change "$(tail -1 "$W/out")"
want own_change_keeps_the_old_one_pending $'records=1\nrecord=0 open=no password(pending) password'
logon login "$C"; want logon_with_the_new_password $'records=1\nrecord=0 open=yes password'
drop

# root sets another one, on the same day
setpw "$B"; logon login "$B"; want reset_rotates $'records=2\nrecord=0 open=yes password\nrecord=1 open=no password'
drop
setpw "$C"; logon login "$C"; want old_password_back $'records=3\nrecord=0 open=yes password\nrecord=1 open=no password\nrecord=2 open=yes password link'
drop
logon login "$C"; want and_at_the_logon_after_it $'records=3\nrecord=0 open=yes password\nrecord=1 open=no password\nrecord=2 open=yes password link'
drop

# a reset between the two halves of a logon: that session has the old password and opens the record; the next logon has to see the reset all the same
rm -rf "$H/.local"; setpw "$A"; logon login "$A"; logon login "$A"; want between_before $'records=1\nrecord=0 open=yes password'
drop; ( umask 077; printf '%s:%s\n' "$U" "$B" > "$W/between" ); logon login "$A"
[ ! -e "$W/between" ] && pass between_the_password_was_reset || bad between_the_password_was_reset "$(tail -1 "$W/out")"
want between_that_session_is_open $'records=1\nrecord=0 open=yes password'
drop; logon login "$B"; want between_the_next_logon_sees_the_reset $'records=2\nrecord=0 open=yes password\nrecord=1 open=no password'
drop; logon login "$B"; want between_and_the_one_after_it $'records=2\nrecord=0 open=yes password\nrecord=1 open=no password'
drop
# the same, and somebody logs on with the new password before this session opens: the older logon is no reset of the newer record
rm -rf "$H/.local"; setpw "$A"; logon login "$A"; logon login "$A"; drop; ( umask 077; printf '%s:%s\n' "$U" "$B" > "$W/between" ); touch "$W/faster"; logon login "$A"
[ ! -e "$W/faster" ] && pass between_the_faster_logon_ran || bad between_the_faster_logon_ran
want between_an_older_logon_is_no_reset $'records=2\nrecord=0 open=yes password\nrecord=1 open=yes password'
drop; logon login "$B"; want between_and_the_new_password_goes_on $'records=2\nrecord=0 open=yes password\nrecord=1 open=no password'
drop

# The recovery service of domain accounts finds a file that it cannot use for once: its request stays for the next try
make -s WINE_INCLUDE="$HERE/../../wine/include" wex-protect-recover LAB="-DRUNTIME_DIR='\"$W/run-%u\"'" || exit 2
chmod 755 wex-protect-recover; RUN="$W/run-$ID/wexprotect"; install -d -m 700 -o "$U" "$W/run-$ID" "$RUN"
printf 'WEXRECOVER 1\nsid=%s\n' "$SID" > "$RUN/recover"; chown "$U" "$RUN/recover"; chmod 600 "$RUN/recover"
recover() { setpriv --reuid "$ID" --regid "$ID" --clear-groups "$W/wex-protect-recover"; }
chmod 640 "$FILE"; recover
[ -e "$RUN/recover.busy" ] && pass recovery_a_read_error_keeps_the_request || bad recovery_a_read_error_keeps_the_request "$(ls "$RUN")"
chmod 600 "$FILE"; rm -rf "$W/run-$ID"

# an account that must change its password at the first logon: the session opens with the new one (F2)
rm -rf "$H/.local"; setpw "$A"; chage -d 0 "$U"
cat > flow.c <<'E'
/* a greeter's order: authenticate, the forced change, the session; each prompt takes the next line */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <security/pam_appl.h>
static int conv( int count, const struct pam_message **msg, struct pam_response **resp, void *p )
{
    char line[128]; int i; (void)p;
    *resp = calloc( count, sizeof(**resp) );
    for (i = 0; i < count; i++)
    {
        if (msg[i]->msg_style != PAM_PROMPT_ECHO_OFF && msg[i]->msg_style != PAM_PROMPT_ECHO_ON) continue;
        if (!fgets( line, sizeof(line), stdin )) return PAM_CONV_ERR;
        line[strcspn( line, "\n" )] = 0;
        (*resp)[i].resp = strdup( line );
    }
    return PAM_SUCCESS;
}
int main( int argc, char **argv )
{
    struct pam_conv c = { conv, NULL }; pam_handle_t *h; int ret, expired;
    if (argc != 2 || pam_start( "login", argv[1], &c, &h )) return 2;
    if ((ret = pam_authenticate( h, 0 ))) return printf( "auth %s\n", pam_strerror( h, ret ) ), 1;
    expired = pam_acct_mgmt( h, 0 ) == PAM_NEW_AUTHTOK_REQD;
    if (expired && (ret = pam_chauthtok( h, PAM_CHANGE_EXPIRED_AUTHTOK ))) return printf( "change %s\n", pam_strerror( h, ret ) ), 1;
    ret = pam_open_session( h, 0 );
    printf( "expired=%d session=%d\n", expired, ret );
    return pam_end( h, ret );
}
E
gcc -O2 -Wall flow.c -lpam -o flow || exit 2
printf '%s\n%s\n%s\n%s\n' "$A" "$A" "$B" "$B" | ./flow "$U" > "$W/out" 2>&1; grep -q '^expired=1 session=0' "$W/out" && pass forced_change || bad forced_change "$(tail -2 "$W/out")"
want forced_change_makes_a_record $'records=1\nrecord=0 open=yes password file'
drop; logon login "$B"; want then_bound_to_the_new_password $'records=1\nrecord=0 open=yes password'
drop; setpw "$C"; logon login "$C"; drop

# a logon while the folder is locked by someone else: it waits, is stopped at the deadline, and is still a logon
( exec 9<"$(dirname "$FILE")"; flock 9; sleep 12 ) & sleep 0.3
setpw "$A"; T=$(date +%s%N); logon login "$A"; R=$?; T=$((($(date +%s%N) - T) / 1000000))
[ $R = 0 ] && [ $T -ge 7500 ] && [ $T -lt 10500 ] && pass "a_held_lock_never_fails_a_logon (${T} ms)" || bad a_held_lock_never_fails_a_logon "rc=$R ${T} ms"
wait; drop
logon login "$A"; keys | grep -q '^record=0 open=yes' && pass the_next_logon_catches_up || bad the_next_logon_catches_up "$(keys | tr '\n' '|')"
drop

# automatic logon (4.11): the second protector comes with the setting and goes with it, and with a reset
automatic() { pamtester lightdm-autologin "$U" authenticate open_session >"$W/out" 2>&1 || bad automatic_logon "$(tail -1 "$W/out")"; }
rm -rf "$H/.local"; setpw "$A"; settings "$U"
automatic; [ ! -e "$H/.local" ] && pass automatic_logon_makes_nothing || bad automatic_logon_makes_nothing
logon login "$A"; want automatic_first_logon $'records=1\nrecord=0 open=yes password file'
drop; logon login "$A"; want automatic_kept_beside_the_password $'records=1\nrecord=0 open=yes password file(kept)'
drop; automatic; want automatic_logon_gives_out_no_key $'records=1\nrecord=0 open=no password file(kept)'
usermod -L "$U"; automatic; want automatic_locked_is_no_reset $'records=1\nrecord=0 open=no password file(kept)'; usermod -U "$U"
settings "$U" $'Failed to load configuration from 98-x.conf: Permission denied\n'
logon login "$A"; want automatic_unknown_changes_nothing $'records=1\nrecord=0 open=yes password file(kept)'
drop; settings ""; logon login "$A"; want automatic_switched_off $'records=1\nrecord=0 open=yes password'
drop; settings "$U"; logon login "$A"; want automatic_switched_on_again $'records=1\nrecord=0 open=yes password file(kept)'
drop; setpw "$B"; automatic; want automatic_logon_after_a_reset_closes_it $'records=1\nrecord=0 open=no password'
logon login "$B"; want automatic_the_new_password $'records=2\nrecord=0 open=yes password file(kept)\nrecord=1 open=no password'
drop; rm "$W/lightdm"; logon login "$B"; want automatic_without_lightdm $'records=2\nrecord=0 open=yes password file(kept)\nrecord=1 open=no password'
# a program that does not answer costs a second, not the logon
printf '#!/bin/sh\nsleep 30\n' > "$W/lightdm"; chmod 755 "$W/lightdm"; drop
T=$(date +%s%N); logon login "$B"; R=$?; T=$((($(date +%s%N) - T) / 1000000)); [ $R = 0 ] && [ $T -lt 3500 ] && pass "automatic_a_late_lightdm (${T} ms)" || bad automatic_a_late_lightdm "rc=$R ${T} ms"
want automatic_and_the_keys_open_all_the_same $'records=2\nrecord=0 open=yes password file(kept)\nrecord=1 open=no password'
drop; settings ""
# an administrator's temporary password that the user has to change in the greeter: the old data stays closed
rm -rf "$H/.local"; setpw "$A"; settings "$U"; logon login "$A"; logon login "$A"; want automatic_before_the_temporary_password $'records=1\nrecord=0 open=yes password file(kept)'
drop; setpw "$B"; chage -d 0 "$U"
printf '%s\n%s\n%s\n%s\n' "$B" "$B" "$C" "$C" | ./flow "$U" > "$W/out" 2>&1; grep -q '^expired=1 session=0' "$W/out" && pass automatic_temporary_password_is_changed || bad automatic_temporary_password_is_changed "$(tail -2 "$W/out")"
want automatic_and_the_old_data_stays_closed $'records=2\nrecord=0 open=yes password file(kept)\nrecord=1 open=no password'
drop; logon login "$C"; want automatic_also_at_the_next_logon $'records=2\nrecord=0 open=yes password file(kept)\nrecord=1 open=no password'
drop; settings ""
# a blank account sets a password: pam_unix asks for no old one, so the module sees no change (4.11, 4)
passwd -d "$U" >/dev/null; printf '%s\n%s\n%s\n' "$C" "$C" "$C" > "$W/in"
"$W/chg" "$U" "$ID" < "$W/in" > "$W/out" 2>&1 && pass blank_account_is_asked_for_no_old_password || bad blank_account_is_asked_for_no_old_password "$(tail -1 "$W/out")"
rm -rf "$H/.local"; setpw "$A"

# the password taken away by an administrator, who does not give the old one (4.8.5): the next logon makes a record that opens without a password
blank() { pamtester lightdm "$U" authenticate open_session </dev/null >"$W/out" 2>&1 || bad blank_logon "$(tail -1 "$W/out")"; }
logon login "$A"; logon login "$A"; want blank_before $'records=1\nrecord=0 open=yes password'
usermod -L "$U"; blank_out="$(keys)"; automatic; [ "$(keys)" = "$blank_out" ] && pass blank_a_locked_account_is_not_one || bad blank_a_locked_account_is_not_one "$(keys | tr '\n' '|')"; usermod -U "$U"
passwd -d "$U" >/dev/null; blank; want blank_by_an_administrator $'records=2\nrecord=0 open=no file\nrecord=1 open=no password'
blank; want blank_again_changes_nothing $'records=2\nrecord=0 open=no file\nrecord=1 open=no password'
setpw "$C"; logon login "$C"; want blank_then_a_password $'records=2\nrecord=0 open=yes file password\nrecord=1 open=no password'
drop; setpw "$A"; logon login "$A"; keys | grep -q '^record=[0-9]* open=yes password link' && pass blank_the_old_password_back || bad blank_the_old_password_back "$(keys | tr '\n' '|')"
drop; rm -rf "$H/.local"; passwd -d "$U" >/dev/null; blank; [ ! -e "$H/.local" ] && pass blank_makes_nothing_for_an_account_without_a_record || bad blank_makes_nothing_for_an_account_without_a_record
# an automatic logon of such an account
setpw "$A"; logon login "$A"; logon login "$A"; drop; passwd -d "$U" >/dev/null; automatic; want blank_at_an_automatic_logon $'records=2\nrecord=0 open=no file\nrecord=1 open=no password'
# the same with a kept protector: the older data closes, and what is protected while the account is blank stays (review of 99f29d7bc)
for s in blank automatic; do
    rm -rf "$H/.local"; setpw "$A"; settings "$U"; logon login "$A"; logon login "$A"; want "blank_${s}_with_a_kept_one_before" $'records=1\nrecord=0 open=yes password file(kept)'
    drop; passwd -d "$U" >/dev/null; $s; want "blank_${s}_with_a_kept_one" $'records=2\nrecord=0 open=no file\nrecord=1 open=no password'
    setpw "$C"; logon login "$C"; logon login "$C"; want "blank_${s}_then_a_password" $'records=2\nrecord=0 open=yes file(kept) password\nrecord=1 open=no password'; drop
done
settings ""; rm -rf "$H/.local"; setpw "$A"

# the own password taken away in User Accounts (4.8.5): the helper with the old password, then an empty field from somebody who is not PAM
own() { printf '%s\n' "$1" | setpriv --reuid "$ID" --regid "$ID" --clear-groups "$W/wex-protect-blank" ${2:-} "$SID"; }
rm -rf "$H/.local"; setpw "$A"; own "$A"; [ $? = 2 ] && pass own_nothing_there || bad own_nothing_there
logon login "$A"; drop; logon login "$A"; drop; own "$B"; [ $? = 1 ] && pass own_wrong_password || bad own_wrong_password; want own_and_nothing_changed $'records=1\nrecord=0 open=no password'
own "$A" && pass own_taken_away || bad own_taken_away; passwd -d "$U" >/dev/null; blank; want own_the_data_stays_open $'records=1\nrecord=0 open=no password(pending) file'
setpw "$C"; logon login "$C"; want own_then_a_new_password $'records=1\nrecord=0 open=yes file password'; drop; logon login "$C"; want own_bound_again $'records=1\nrecord=0 open=yes password'; drop
own "$C" && own "$C" --undo && pass own_undone || bad own_undone; logon login "$C"; drop; want own_undone_and_a_logon $'records=1\nrecord=0 open=no password'
own "$C"; logon login "$C"; drop; logon login "$C"; drop; want own_nobody_undid_it $'records=1\nrecord=0 open=no password'
own "$C"; passwd -d "$U" >/dev/null; blank; setpw "$C"; logon login "$C"; drop; logon login "$C"; drop; want own_the_same_password_again $'records=1\nrecord=0 open=no password'
own "$C" "../$SID" 2>/dev/null; [ $? = 3 ] && pass own_no_other_arguments || bad own_no_other_arguments
rm -rf "$H/.local"; setpw "$A"

# the same through wexhost, by a Wine program of the account (what then opens real data: the suite's s0_dpapi_logon): the helper at its real place, a stand-in for AccountsService (the account's name)
if [ -n "${WEXPT_WINE:-}" ]; then
    LSID="$SID"; LFILE="$FILE"; cp accounts.map "$W/map"; SID=S-1-5-21-0-0-0-1000; FILE="$(dirname "$LFILE")/$SID"   # what Wine calls the user of a plain prefix
    printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 0 0 0 1000\n' "$U" "$ID" > accounts.map
    [ -d /usr/local/libexec ] && L=/usr/local/libexec || L=/usr/local
    mount -t tmpfs -o mode=755 tmpfs $L && mkdir -p /usr/local/libexec/wineexplorer && cp "$W/wex-protect-blank" /usr/local/libexec/wineexplorer/ && mkdir -m 777 "$W/wine" || exit 2
    x86_64-w64-mingw32-gcc -O2 -Wall -o "$W/wine/call.exe" "$HERE/test-blank-call.c" && chmod 755 "$W/wine/call.exe" || exit 2
    cp "$HERE/../../scripts/accountsd-fake-bus.py" "$W/wine/" && chmod 755 "$W/wine/accountsd-fake-bus.py"
    as() { runuser -u "$U" -- env -i HOME="$H" USER="$U" PATH=/usr/bin:/bin LANG=C.UTF-8 WINEPREFIX="$H/pfx" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' DBUS_SYSTEM_BUS_ADDRESS="${BUS:-}" "$@"; }
    as dbus-daemon --session --nofork --print-address=1 > "$W/wine/address" 2>/dev/null &
    for i in $(seq 50); do [ -s "$W/wine/address" ] && break; sleep 0.1; done; BUS="$(head -1 "$W/wine/address")"
    as env FAKE_EXTRA="$U:$ID:admin" FAKE_ONLY="$U" FAKE_GROUPFILE=/etc/group python3 "$W/wine/accountsd-fake-bus.py" "$BUS" "$W/wine/fake.log" > "$W/wine/ready" 2>"$W/wine/fake.err" &
    for i in $(seq 100); do grep -q READY "$W/wine/ready" 2>/dev/null && break; sleep 0.1; done
    grep -q READY "$W/wine/ready" || bad wine_accounts_stand_in "$(tail -1 "$W/wine/fake.err")"
    as timeout 300 "$WEXPT_WINE/wine" wineboot -i > /dev/null 2>&1
    call() { local out; out="$(printf '%s\n' "$1" | as timeout 60 "$WEXPT_WINE/wine" "$W/wine/call.exe" ${2:-} 2>/dev/null | tr -d '\r')"; echo "$out"; }
    is() { local out; out="$(call "$2" "${4:-}")"; [ "$out" = "err=$3" ] && pass "$1" || bad "$1" "[$out]"; }
    is wine_nothing_protected_yet "$A" 0
    logon login "$A"; drop; logon login "$A"; drop; want wine_bound $'records=1\nrecord=0 open=no password'
    is wine_a_wrong_password "$B" 86; want wine_and_nothing_changed $'records=1\nrecord=0 open=no password'
    is wine_prepared "$A" 0; is wine_taken_back "$A" 0 undo; logon login "$A"; drop; want wine_bound_again $'records=1\nrecord=0 open=no password'
    is wine_prepared_again "$A" 0; passwd -d "$U" >/dev/null; blank; want wine_the_data_stays_open $'records=1\nrecord=0 open=no password(pending) file'
    # not taken back although the password is still there: it goes back to the password by itself
    setpw "$A"; logon login "$A"; drop; logon login "$A"; drop; is wine_prepared_and_left "$A" 0
    logon login "$A"; drop; logon login "$A"; drop; want wine_left_and_bound_by_itself $'records=1\nrecord=0 open=no password'
    # what the order prevents: an undo although the empty password is there
    is wine_prepared_once_more "$A" 0; passwd -d "$U" >/dev/null; is wine_a_wrong_undo "$A" 0 undo; blank
    want wine_a_wrong_undo_does_harm $'records=2\nrecord=0 open=no file\nrecord=1 open=no password'   # the older data is closed, as after an administrator's reset
    # the account's real SID and an accounts map for the server, in a copy of /etc (no password is changed while it is there): the program has
    # the token of another account, as one that another administrator elevated, and its own token names a third one (a plain prefix' user)
    server_off() { as "$WEXPT_WINE/server/wineserver" -k; as "$WEXPT_WINE/server/wineserver" -w; }
    server_off; cat "$W/map" > accounts.map; SID="$LSID"; FILE="$LFILE"; rm -rf "$H/.local"; setpw "$A"
    logon login "$A"; drop; logon login "$A"; drop; bound=$'records=1\nrecord=0 open=no password'; open=$'records=1\nrecord=0 open=no password(pending) file'
    kept=$'records=1\nrecord=0 open=no password file(kept)'; want wine_bound_for_its_real_sid "$bound"
    cp -a /etc "$W/etc" && rm -rf "$W/etc/wineexplorer" && mkdir -m 755 "$W/etc/wineexplorer" && mount --bind "$W/etc" /etc && ETC=1 || exit 2
    printf 'admin_group=sudo\ngroup=users\n' > /etc/wineexplorer/sysrun.conf
    printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 1 2 3 %s\nwexpt2 59999 0123456789abcdef0123456789abcde0 active 21 1 2 3 59999\n' "$U" "$ID" "$ID" > /etc/wineexplorer/accounts.map
    chgrp users /etc/wineexplorer/accounts.map; chmod 644 /etc/wineexplorer/*; OTHER=S-1-5-21-1-2-3-59999
    is wine_plain_token "$A" 0; want wine_plain_token_prepared "$open"; is wine_plain_token_undo "$A" 0 undo; want wine_plain_token_taken_back "$kept"
    logon login "$A"; drop; want wine_plain_token_bound_again "$bound"
    is wine_other_token "$A" 0 "as $OTHER"; want wine_other_token_prepared "$open"; is wine_other_token_undo "$A" 0 "as $OTHER undo"; want wine_other_token_taken_back "$kept"
    logon login "$A"; drop; want wine_other_token_bound_again "$bound"
    is wine_other_token_wrong_password "$B" 86 "as $OTHER"
    # the server cannot read the map: nobody says whose the data is, so the call fails, and never says "nothing is protected"
    server_off; chmod 600 /etc/wineexplorer/accounts.map
    is wine_no_map "$A" 1317; is wine_no_map_other_token "$A" 1317 "as $OTHER"; want wine_no_map_and_nothing_changed "$bound"
    server_off; chmod 644 /etc/wineexplorer/accounts.map; rm -rf "$W/kept"; mv "$H/.local" "$W/kept"
    is wine_other_token_nothing_protected "$A" 0 "as $OTHER"; mv "$W/kept" "$H/.local"
    server_off; umount /etc; ETC=
    pkill -u "$U" dbus-daemon; pkill -u "$U" python3; umount $L; drop; rm -rf "$H/.local" "$H/pfx"; setpw "$A"
fi

# our line missing in the password stack (4.9.11, P1): the own change is not seen, and nothing is lost by it
cp pam.d/common-password "$W/cp"; rm -rf "$H/.local"; setpw "$A"
sed -i 's/^password optional .*pam_wexprotect.so/#&/' pam.d/common-password
logon login "$A"; drop; logon login "$A"; want unseen_the_net_stays $'records=1\nrecord=0 open=yes password file'; drop
printf '%s\n%s\n%s\n' "$A" "$C" "$C" > "$W/in"; ./chg "$U" "$ID" < "$W/in" > "$W/out" && pass unseen_own_change || bad unseen_own_change "$(tail -1 "$W/out")"
logon login "$C"; keys | grep -q '^record=0 open=yes' && [ "$(keys | head -1)" = records=1 ] && pass unseen_nothing_is_lost || bad unseen_nothing_is_lost "$(keys | tr '\n' '|')"
cat "$W/cp" > pam.d/common-password; drop; logon login "$C"; drop; logon login "$C"; want unseen_and_bound_again $'records=1\nrecord=0 open=yes password'; drop
rm -rf "$H/.local"; setpw "$A"

# not in the map: nothing is made, the logon works
rm -rf "$H/.local"; printf 'WEXACCOUNTS 1 1 99999 1 2 3\n' > accounts.map
logon login "$A" && [ ! -e "$FILE" ] && pass unknown_account_is_left_alone || bad unknown_account_is_left_alone
# a map that the server refuses (here: a line behind the account's own that is none) is none for the module either
printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 1 2 3 %s\nnobody\n' "$U" "$ID" "$ID" > accounts.map
said() { journalctl -q --no-pager -o cat --since "@$SINCE" 2>/dev/null | grep -c "pam_wexprotect: the accounts map is refused .* of $U "; }
SINCE=$(date +%s); logon login "$A" && [ ! -e "$FILE" ] && pass damaged_map_is_no_map || bad damaged_map_is_no_map
sleep 1; [ "$(said)" -ge 1 ] && pass damaged_map_is_in_the_log || bad damaged_map_is_in_the_log
printf 'WEXACCOUNTS 1 1 99999 1 2 3\n' > accounts.map; sleep 1; SINCE=$(date +%s); logon login "$A"; mv accounts.map "$W/away"; logon login "$A"; mv "$W/away" accounts.map
sleep 1; [ "$(said)" = 0 ] && pass unknown_account_and_no_map_are_not || bad unknown_account_and_no_map_are_not
# a domain account is called DOMAIN\user in the map and by Winbind: here a second name of the same uid
LOCAL="$U"; U="LAB\\$LOCAL"; useradd --badname -o -u "$ID" -g "$(id -g "$LOCAL")" -M -d "$H" -s /bin/sh "$U" || bad domain_second_name; setpw "$A"
printf 'WEXACCOUNTS 2 1 99999 1 2 3 4 5 6 LAB\n%s %s 0123456789abcdef0123456789abcdef active domain 21 4 5 6 1105\n' "$U" "$ID" > accounts.map
# a domain account (4.9.10), without a controller: its password is the local one here, and a password "changed elsewhere" is one that root sets
LSID="$SID"; LFILE="$FILE"; SID=S-1-5-21-4-5-6-1105; FILE="$(dirname "$LFILE")/$SID"
dom() { setpriv --reuid "$ID" --regid "$ID" --clear-groups "$W/test-domain" "$SID" "$(dirname "$FILE")" "$1" 2>&1; }
kept() { local out; out="$(dom kept)"; [ "$out" = "kept=$2" ] && pass "$1" || bad "$1" "[$out]"; }
logon login "$A" && pass domain_first_logon || bad domain_first_logon "$(tail -1 "$W/out")"
want domain_first_logon_has_a_net $'records=1\nrecord=0 open=yes password file'
drop; logon login "$A"; want domain_the_net_stays_without_a_copy $'records=1\nrecord=0 open=yes password file'
dom secret && dom copy && pass domain_a_copy_is_confirmed || bad domain_a_copy_is_confirmed
drop; logon login "$A"; want domain_the_net_goes_with_a_copy $'records=1\nrecord=0 open=yes password copy'
# changed elsewhere while a session is there: its key is enough
setpw "$B"; logon login "$B"; want domain_changed_with_a_session $'records=1\nrecord=0 open=yes password(pending) copy password'
kept domain_no_key_is_kept_then no
drop; logon login "$B"; want domain_and_the_next_logon $'records=1\nrecord=0 open=yes copy password'
# and without one: closed, nothing changed, the new password's key kept until the secret is back
drop; setpw "$C"; logon login "$C"; want domain_changed_elsewhere $'records=1\nrecord=0 open=no copy password'
kept domain_the_key_is_kept yes
dom finish && pass domain_the_secret_is_back || bad domain_the_secret_is_back
kept domain_the_kept_key_is_used no
logon login "$C"; want domain_the_new_password_opens_it $'records=1\nrecord=0 open=yes copy password'
# the last logoff takes a kept key too
drop; setpw "$A"; logon login "$A"; kept domain_kept_again yes; drop; kept domain_revoke_takes_the_kept_key no
rm -f "$(dirname "$FILE")/secret"; SID="$LSID"; FILE="$LFILE"
second_name_off; setpw "$A"
printf 'WEXACCOUNTS 1 1 99999 1 2 3\n%s %s 0123456789abcdef0123456789abcdef active 21 1 2 3 %s\n' "$U" "$ID" "$ID" > accounts.map
# a home that is not there yet
mv "$H" "$H.away"; logon login "$A" && [ ! -e "$H" ] && pass no_home_is_no_failure || bad no_home_is_no_failure; mv "$H.away" "$H"

T=$(date +%s%N); logon login "$A"; T=$((($(date +%s%N) - T) / 1000000)); echo "a logon takes $T ms with pam_unix"
echo "pam: $N checks, $F failures"
[ $F = 0 ]
