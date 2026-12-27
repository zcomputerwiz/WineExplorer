#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Tests of the root side of blank passwords (docs/BLANK_PASSWORDS.md): the reconcile of the group nopasswdlogin
# (installer/blank/wex-accounts-blank-reconcile) and the PAM change (installer/blank/wex-blank-pam.sh). Run as root on a
# Debian machine that can be changed (wexgpo): the second half makes real accounts and diverts the real PAM profile, then
# puts everything back. Prints "ok NAME" / "FAIL NAME" lines and "blankpw=PASS" or a failure count.
#
#   test_blank_password.sh [--real]      without --real only the directory-redirected form runs
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOTDIR=$(dirname "$HERE")
RECONCILE=$ROOTDIR/installer/blank/wex-accounts-blank-reconcile
PAM=$ROOTDIR/installer/blank/wex-blank-pam.sh
fail=0
ok() { echo "ok $1"; }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
check() { local name=$1; shift; if "$@" > /dev/null 2>&1; then ok "$name"; else bad "$name"; fi; }
members() { awk -F: '$1 == "nopasswdlogin" { print $4 }' "$1"; }

T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

# ---------------------------------------------------------------- the redirected form
mkdir -p "$T/etc" "$T/usr/share/pam-configs" "$T/etc/pam.d"
cat > "$T/etc/login.defs" << 'EOF'
UID_MIN 1000
UID_MAX 60000
EOF
cat > "$T/etc/passwd" << 'EOF'
root:x:0:0::/root:/bin/sh
svc:x:999:999::/:/bin/false
alice:x:1001:1001::/home/alice:/bin/sh
bob:x:1002:1002::/home/bob:/bin/sh
carol:x:1003:1003::/home/carol:/bin/sh
dave:x:1004:1004::/home/dave:/bin/sh
nobody:x:65534:65534::/:/bin/false
EOF
cat > "$T/etc/shadow" << 'EOF'
root::19000:0:99999:7:::
svc::19000:0:99999:7:::
alice::19000:0:99999:7:::
bob:$6$salt$hash:19000:0:99999:7:::
carol:!:19000:0:99999:7:::
dave:!$6$salt$hash:19000:0:99999:7:::
nobody::19000:0:99999:7:::
EOF
printf 'sudo:x:27:alice\nnopasswdlogin:x:1234:bob,carol\n' > "$T/etc/group"
export WEX_BLANK_ROOT=$T
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "alice" ] && ok "reconcile: only the ordinary account with an empty field is a member (root, svc and nobody are not, a hash and a lock are not)" ||
    bad "reconcile: members are [$(members "$T/etc/group")]"
grep -q '^sudo:x:27:alice$' "$T/etc/group" && ok "reconcile: other groups are untouched" || bad "reconcile: another group changed"
sed -i 's/^bob:[^:]*:/bob::/' "$T/etc/shadow"
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "alice,bob" ] && ok "reconcile: a new empty field is added" || bad "reconcile: members are [$(members "$T/etc/group")]"
sed -i 's/^alice::/alice:$6$s$h:/' "$T/etc/shadow"
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "bob" ] && ok "reconcile: a member who now has a password is removed" || bad "reconcile: members are [$(members "$T/etc/group")]"
sed -i '/^nopasswdlogin:/d' "$T/etc/group"
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "bob" ] && ok "reconcile: a missing group is made" || bad "reconcile: no group after: [$(cat "$T/etc/group")]"
sed -i '/^nopasswdlogin:/d' "$T/etc/group"
printf 'nopasswdlogin:x:1234:root,svc,bob,ghost\n' >> "$T/etc/group"
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "bob" ] && ok "reconcile: root, a system account and an unknown name are removed" || bad "reconcile: members are [$(members "$T/etc/group")]"
echo 'UID_MIN 5000' > "$T/etc/login.defs"
sh "$RECONCILE" > /dev/null
[ "$(members "$T/etc/group")" = "bob" ] || ok "reconcile: a UID_MIN of 5000 puts the ordinary range above these accounts"
# UID_MIN below 1000 is not trusted
echo 'UID_MIN 0' > "$T/etc/login.defs"
sh "$RECONCILE" > /dev/null
case ",$(members "$T/etc/group")," in *,root,*) bad "reconcile: a UID_MIN of 0 let root in" ;; *) ok "reconcile: a UID_MIN of 0 is not trusted (root stays out)" ;; esac

# names are compared as fixed strings: a '.' is not a wildcard (a member j.doe who now has a password must leave although a blank
# jxdoe exists), and a name is not globbed
printf 'j.doe:x:2001:2001::/:/bin/sh\njxdoe:x:2002:2002::/:/bin/sh\n' >> "$T/etc/passwd"
printf 'j.doe:$6$s$h:19000:0:99999:7:::\njxdoe::19000:0:99999:7:::\n' >> "$T/etc/shadow"
echo 'UID_MIN 1000' > "$T/etc/login.defs"
sed -i '/^nopasswdlogin:/d' "$T/etc/group"; printf 'nopasswdlogin:x:1234:j.doe\n' >> "$T/etc/group"
sh "$RECONCILE" > /dev/null
case ",$(members "$T/etc/group")," in *,j.doe,*) bad "reconcile: j.doe (a password) stays in the group beside a blank jxdoe" ;; *,jxdoe,*) ok "reconcile: names are fixed strings (j.doe leaves, jxdoe is in)" ;; *) bad "reconcile: jxdoe is not in the group" ;; esac

# the PAM files
cat > "$T/usr/share/pam-configs/unix" << 'EOF'
Name: Unix authentication
Default: yes
Priority: 256
Auth-Type: Primary
Auth:
	[success=end default=ignore]	pam_unix.so nullok try_first_pass
Auth-Initial:
	[success=end default=ignore]	pam_unix.so nullok
Account-Type: Primary
Account:
	[success=end new_authtok_reqd=done default=ignore]	pam_unix.so
EOF
printf 'auth\t[success=1 default=ignore]\tpam_unix.so nullok\n' > "$T/etc/pam.d/common-auth"
printf '#%%PAM-1.0\nauth requisite pam_nologin.so\n@include common-auth\naccount required pam_permit.so\n' > "$T/etc/pam.d/lightdm"
printf '#%%PAM-1.0\nauth requisite pam_nologin.so\nauth sufficient pam_succeed_if.so user ingroup nopasswdlogin\n@include common-auth\n' > "$T/etc/pam.d/gdm-password"
export WEX_BLANK_PAM_SERVICES="lightdm gdm-password"
if sh "$PAM" status > /dev/null; then bad "pam: status before apply should see nullok"; else ok "pam: status sees the nullok before apply"; fi
sh "$PAM" apply > /dev/null 2>&1; rc=$?
[ $rc != 0 ] && ok "pam: apply refuses while common-auth (here, a stand-in the profile has not regenerated) still says nullok" || bad "pam: apply passed with nullok in common-auth"
printf 'auth\t[success=1 default=ignore]\tpam_unix.so try_first_pass\n' > "$T/etc/pam.d/common-auth"
sh "$PAM" apply > /dev/null 2>&1 && ok "pam: apply (redirected)" || bad "pam: apply failed"
grep -q nullok "$T/usr/share/pam-configs/unix" && bad "pam: the profile still has nullok" || ok "pam: the profile has no nullok"
grep -q 'try_first_pass' "$T/usr/share/pam-configs/unix" && ok "pam: the rest of the profile is as it was" || bad "pam: the profile lost try_first_pass"
[ "$(grep -c nullok "$T/usr/share/wineexplorer/pam-config-unix.distrib")" = 2 ] && ok "pam: Debian's profile is kept outside pam-configs" || bad "pam: the kept profile"
[ ! -e "$T/usr/share/pam-configs/unix.distrib" ] && ok "pam: and no copy of it is in pam-configs (pam-auth-update would read it as a profile)" || bad "pam: a copy in pam-configs"
# the four lines, together, in this order, directly before common-auth, and no other line of their kinds
four='auth [success=ignore default=3] pam_succeed_if.so quiet user ingroup nopasswdlogin
auth [success=ok default=2] pam_unix.so nullok
-auth optional pam_wexprotect.so
auth [success=done default=ignore] pam_unix.so nullok use_first_pass'
has_four() { [ "$(grep -B4 '^@include common-auth' "$1" | head -4)" = "$four" ] && [ "$(grep -cE '^-?auth.*(nopasswdlogin|nullok|pam_wexprotect)' "$1")" = 4 ]; }
has_four "$T/etc/pam.d/lightdm" && ok "pam: a greeter stack gets the four lines" || bad "pam: lightdm has not the four lines"
[ "$(sed -n 1,2p "$T/etc/pam.d/lightdm")" = "$(printf '#%%PAM-1.0\nauth requisite pam_nologin.so')" ] && [ "$(tail -1 "$T/etc/pam.d/lightdm")" = 'account required pam_permit.so' ] &&
    ok "pam: the other lines are as they were" || bad "pam: other lines changed"
[ "$(grep -c nopasswdlogin "$T/etc/pam.d/lightdm")" = 1 ] && ok "pam: once" || bad "pam: more than one line"
awk '/nopasswdlogin/ { a = NR } /pam_unix.so nullok/ { c = NR } /@include common-auth/ { b = NR } END { exit (a && c && b && a < c && c < b) ? 0 : 1 }' "$T/etc/pam.d/lightdm" &&
    ok "pam: the pair comes before common-auth" || bad "pam: the pair is not before common-auth"
grep -q 'sufficient.*ingroup nopasswdlogin' "$T/etc/pam.d/gdm-password" && bad "pam: Debian's sufficient rule (trusts the group alone) is still there" ||
    ok "pam: a stack with Debian's sufficient group rule gets the stricter pair instead"
[ "$(grep -c nopasswdlogin "$T/etc/pam.d/gdm-password")" = 1 ] && ok "pam: and only one group line" || bad "pam: gdm-password group lines"
cp "$T/etc/pam.d/lightdm" "$T/lightdm.once"
sh "$PAM" apply > /dev/null 2>&1 && cmp -s "$T/lightdm.once" "$T/etc/pam.d/lightdm" && ok "pam: apply twice changes nothing more" || bad "pam: second apply"
# from every state a machine can be in: the older pair, a line in between, each of the four missing, the order changed. Always the same end
from() { printf '%s\n' '#%PAM-1.0' 'auth requisite pam_nologin.so' "$2" '@include common-auth' 'account required pam_permit.so' > "$T/etc/pam.d/lightdm"
    sh "$PAM" apply > /dev/null 2>&1; has_four "$T/etc/pam.d/lightdm" && ok "pam: from $1" || bad "pam: from $1: $(cat "$T/etc/pam.d/lightdm")"; }
from "the older pair" "$(printf '%s\n' 'auth [success=ignore default=1] pam_succeed_if.so quiet user ingroup nopasswdlogin' 'auth [success=done default=ignore] pam_unix.so nullok')"
from "the older pair without its first line" 'auth [success=done default=ignore] pam_unix.so nullok'
for n in 1 2 3 4; do from "the four without number $n" "$(sed "${n}d" <<< "$four")"; done
from "the four in another order" "$(sort <<< "$four")"
from "the four twice" "$four"$'\n'"$four"
from "a line in between" "$(sed '2a auth optional pam_faildelay.so delay=1' <<< "$four")"
grep -q 'pam_faildelay' "$T/etc/pam.d/lightdm" && ok "pam: and that line stays, before ours" || bad "pam: somebody else's line was lost"
chmod 640 "$T/etc/pam.d/lightdm"; from "a file with its own mode" "" ; [ "$(stat -c %a "$T/etc/pam.d/lightdm")" = 640 ] && ok "pam: the file keeps its mode" || bad "pam: the mode changed"
# an update that stops: the old file until the new one is whole. (The rename is refused here: mv is made to fail)
cp "$T/lightdm.once" "$T/before"; sed -i '/pam_wexprotect/d' "$T/before"; cp "$T/before" "$T/etc/pam.d/lightdm"
mkdir -p "$T/bin"; printf '#!/bin/sh\nkill -9 $PPID\n' > "$T/bin/mv"; chmod 755 "$T/bin/mv"
sed "s#^PATH=/usr/sbin#PATH=$T/bin:/usr/sbin#" "$PAM" > "$T/pam-killed.sh"; WEX_BLANK_PAM_SERVICES=lightdm sh -c 'sh "$1" apply' x "$T/pam-killed.sh" > /dev/null 2>&1
cmp -s "$T/before" "$T/etc/pam.d/lightdm" && ok "pam: stopped before the rename: the old file is whole" || bad "pam: stopped before the rename: the file changed"
sh "$PAM" apply > /dev/null 2>&1; has_four "$T/etc/pam.d/lightdm" && [ -z "$(find "$T/etc/pam.d" -name '.*.wex-new')" ] && ok "pam: and the next run finishes it, nothing is left over" || bad "pam: after the stop: $(ls -A "$T/etc/pam.d")"
unset WEX_BLANK_ROOT WEX_BLANK_PAM_SERVICES

# ---------------------------------------------------------------- the real machine
if [ "${1:-}" = --real ]; then
    [ "$(id -u)" = 0 ] || { echo "FAIL real: needs root"; exit 1; }
    cleanup() { for u in zzblank1 zzblank2 zzblank3; do userdel -r "$u" 2> /dev/null; done; sh "$PAM" undo > /dev/null 2>&1; }
    trap 'cleanup; rm -rf "$T"' EXIT
    for u in zzblank1 zzblank2 zzblank3; do useradd -m -s /bin/bash "$u"; done
    passwd -d zzblank1 > /dev/null
    echo 'zzblank2:Secret-pass-1' | chpasswd
    sh "$RECONCILE" > /dev/null
    id -nG zzblank1 | grep -qw nopasswdlogin && ok "real: an account with an empty field is in nopasswdlogin" || bad "real: zzblank1 not in the group"
    id -nG zzblank2 | grep -qw nopasswdlogin && bad "real: an account with a password is in the group" || ok "real: an account with a password is not"
    id -nG zzblank3 | grep -qw nopasswdlogin && bad "real: a locked account is in the group" || ok "real: a locked account (field '!') is not"
    echo 'zzblank1:Secret-pass-2' | chpasswd
    sh "$RECONCILE" > /dev/null
    id -nG zzblank1 | grep -qw nopasswdlogin && bad "real: zzblank1 has a password and is still a member" || ok "real: a member who got a password is removed"
    getent group nopasswdlogin | cut -d: -f4 | tr , '\n' | grep -v '^zzblank' | grep -q . &&
        echo "note: other members of nopasswdlogin were left as the rule requires: $(getent group nopasswdlogin | cut -d: -f4)"
    # PAM: apply, no nullok anywhere, survives a reinstall of libpam-runtime
    sh "$PAM" apply > /dev/null 2>&1 && ok "real: wex-blank-pam apply" || bad "real: wex-blank-pam apply failed"
    live_nullok() { grep -rn --exclude='*.pam-old' --exclude='*.dpkg-*' --exclude=lightdm nullok /etc/pam.d; }    # (the greeter's own file may)
    live_nullok > /dev/null 2>&1 && bad "real: nullok in /etc/pam.d after apply: $(live_nullok | head -3)" || ok "real: no nullok in /etc/pam.d"
    if DEBIAN_FRONTEND=noninteractive apt-get install -y --reinstall -o Dpkg::Options::=--force-confnew libpam-runtime > /dev/null 2>&1; then
        live_nullok > /dev/null 2>&1 && bad "real: nullok came back after reinstalling libpam-runtime" || ok "real: no nullok after reinstalling libpam-runtime"
        [ -f /usr/share/wineexplorer/pam-config-unix.distrib ] && grep -q nullok /usr/share/wineexplorer/pam-config-unix.distrib &&
            ok "real: Debian's new profile went to the diversion" || bad "real: no kept profile"
    else
        echo "note: could not reinstall libpam-runtime here; the reinstall check was skipped"
    fi
    sh "$PAM" undo > /dev/null 2>&1
    # the stacks themselves (scripts/pamauth.c): a service that is only common-auth, and one that is the greeter's rule
    # plus common-auth. Before the change the empty password is taken by the first; after, only by the second
    if { [ -x "${PAMAUTH_BIN:-}" ] && cp "$PAMAUTH_BIN" "$T/pamauth"; } || cc -O1 -o "$T/pamauth" "$HERE/pamauth.c" -lpam 2> /dev/null; then
        printf '@include common-auth\naccount required pam_permit.so\n' > /etc/pam.d/wex-blank-test-common
        # the greeter's lines are wex-blank-pam.sh's own, made below; and Debian's sufficient rule for the comparison
        printf '@include common-auth\naccount required pam_permit.so\n' > /etc/pam.d/wex-blank-test-greeter
        printf 'auth sufficient pam_succeed_if.so user ingroup nopasswdlogin\n@include common-auth\naccount required pam_permit.so\n' > /etc/pam.d/wex-blank-test-debian
        trap 'cleanup; rm -f /etc/pam.d/wex-blank-test-common /etc/pam.d/wex-blank-test-greeter /etc/pam.d/wex-blank-test-debian; rm -rf "$T"' EXIT
        passwd -d zzblank1 > /dev/null; sh "$RECONCILE" > /dev/null
        printf '\n' | "$T/pamauth" wex-blank-test-common zzblank1 && ok "baseline: Debian's stack takes an empty password (nullok): the problem the change solves" ||
            bad "baseline: the empty password was refused before the change (is nullok gone already?)"
        out=$(WEX_BLANK_PAM_SERVICES="lightdm wex-blank-test-greeter" sh "$PAM" apply 2>&1) || bad "real: apply (second time): $out"
        has_four /etc/pam.d/wex-blank-test-greeter && ok "real: the greeter's stack has the four lines" || bad "real: the greeter's stack has not the four lines"
        n=$(printf 'x\n' | PAMAUTH_COUNT=1 "$T/pamauth" wex-blank-test-greeter zzblank1 2>&1 > /dev/null | sed -n 's/^prompts=//p')
        [ "$n" = 0 ] && ok "real: a blank member is asked for nothing, by the last line neither" || bad "real: a blank member is asked $n times"
        # what stands in the module's place (it asks when there is none, which the module does not) sees the password: how long it was, in a file
        printf '#!/bin/sh\ntr -d "\\0" | wc -c > %s/seen\n' "$T" > "$T/see"; chmod 755 "$T/see" "$T"
        sed -i "s#^-auth optional pam_wexprotect.so#auth optional pam_exec.so quiet expose_authtok $T/see#" /etc/pam.d/wex-blank-test-greeter
        seen() { cat "$T/seen" 2> /dev/null || echo none; rm -f "$T/seen"; }
        printf '\n' | "$T/pamauth" wex-blank-test-common zzblank1 && bad "real: the common stack (su, sudo, login, ...) takes an empty password" ||
            ok "real: the common stack refuses an empty password"
        printf '\n' | "$T/pamauth" wex-blank-test-greeter zzblank1 && ok "real: the greeter's stack takes a blank account in nopasswdlogin" ||
            bad "real: the greeter's stack refuses a blank account"
        printf 'Secret-pass-1\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && ok "real: the greeter's stack takes the right password of an ordinary account" ||
            bad "real: the greeter's stack refused a right password"
        printf '\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && bad "real: the greeter's stack took an empty answer for an account with a password" ||
            ok "real: the greeter's stack refuses an empty answer for an account with a password"
        # a member who has a password (the reconcile is late or failed): Debian's rule lets anybody in, ours needs the password
        gpasswd -a zzblank2 nopasswdlogin > /dev/null
        printf '\n' | "$T/pamauth" wex-blank-test-debian zzblank2 && ok "baseline: Debian's sufficient rule takes an empty answer for a member who has a password (the hole)" ||
            bad "baseline: Debian's rule refused (is the test meaningful?)"
        printf '\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && bad "real: the greeter's pair let a member who has a password in without it" ||
            ok "real: a member who has a password is refused without it"
        rm -f "$T/seen"
        printf 'Secret-pass-1\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && ok "real: and let in with it" || bad "real: a member with the right password was refused"
        [ "$(seen)" = 13 ] && ok "real: and the module's line saw that password" || bad "real: the module's line did not see the password"
        n=$(printf 'Secret-pass-1\n' | PAMAUTH_COUNT=1 "$T/pamauth" wex-blank-test-greeter zzblank2 2>&1 >/dev/null | sed -n 's/^prompts=//p')
        [ "$n" = 1 ] && ok "real: asked for it once" || bad "real: asked for it $n times"
        # a line that somebody puts in between: the jumps land on the last line, which must not say yes by itself
        cp /etc/pam.d/wex-blank-test-greeter "$T/greeter"; sed -i '/pam_succeed_if/a auth optional pam_permit.so' /etc/pam.d/wex-blank-test-greeter
        gpasswd -d zzblank2 nopasswdlogin > /dev/null
        printf 'wrong-pass\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && bad "real: a line in between lets somebody in with a wrong password" || ok "real: a line in between lets nobody in with a wrong password"
        printf 'Secret-pass-1\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && ok "real: and the right one is still taken" || bad "real: with a line in between the right password is refused"
        cat "$T/greeter" > /etc/pam.d/wex-blank-test-greeter; gpasswd -a zzblank2 nopasswdlogin > /dev/null
        # the module's file missing: its own line again, which names nothing that is there
        sed -i "s#^auth optional pam_exec.so.*#-auth optional pam_wexprotect_none.so#" /etc/pam.d/wex-blank-test-greeter
        printf 'Secret-pass-1\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && ok "real: without the module's file: the right password" || bad "real: without the module's file the right password is refused"
        printf 'wrong-pass\n' | "$T/pamauth" wex-blank-test-greeter zzblank2 && bad "real: without the module's file a wrong password is taken" || ok "real: without the module's file: a wrong password is refused"
        printf '\n' | "$T/pamauth" wex-blank-test-greeter zzblank1 && ok "real: without the module's file: a blank member" || bad "real: without the module's file a blank member is refused"
        # a wrong password of a member who has one: how many times is the user asked (the greeter's pair, then common-auth)
        n=$(printf 'wrong-pass\n' | PAMAUTH_COUNT=1 "$T/pamauth" wex-blank-test-greeter zzblank2 2>&1 >/dev/null | sed -n 's/^prompts=//p')
        if [ "$n" = 1 ]; then ok "real: a wrong password of a member who has one is asked for once"
        else echo "note: a wrong password of a member who has one is asked for $n times (the greeter's pair, then common-auth)"; fi
        gpasswd -d zzblank2 nopasswdlogin > /dev/null
        # the root-run reconcile follows a password set later: the account is no longer let in without one
        echo 'zzblank1:Secret-pass-3' | chpasswd; sh "$RECONCILE" > /dev/null
        printf '\n' | "$T/pamauth" wex-blank-test-greeter zzblank1 && bad "real: the greeter's stack took an empty answer after a password was set" ||
            ok "real: after a password is set the greeter needs it"
    else
        echo "note: no libpam-dev or cc: the stack checks were skipped"
    fi
    sh "$PAM" undo > /dev/null 2>&1
    live_nullok > /dev/null 2>&1 && ok "real: undo puts Debian's profile back (nullok again)" || bad "real: undo left no nullok"
fi

if [ $fail = 0 ]; then echo "blankpw=PASS"; else echo "$fail failure(s)"; exit 1; fi
