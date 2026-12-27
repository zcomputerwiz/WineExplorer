#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# What the package gets of the protected data's parts (docs/DPAPI_SECRETS.md 4.9.11): stage-protect.sh into a temporary folder, the units' paths, the module
# itself, and as root on Debian what pam-auth-update makes of the profile, in a mount namespace of the test's own. Needs libpam0g-dev and libsodium-dev
set -u
R="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"; N=0; F=0
ok() { N=$((N+1)); echo "ok: $1"; }
bad() { N=$((N+1)); F=$((F+1)); echo "FAIL: $1 ${2:-}"; }
check() { local n=$1; shift; "$@" >/dev/null 2>&1 && ok "$n" || bad "$n"; }
if [ "${1:-}" != stage ] && [ "$(id -u)" = 0 ]; then exec unshare -m --propagation private bash "$0" stage; fi
[ -e /usr/include/sodium.h ] && [ -e /usr/include/security/pam_modules.h ] || { echo "SKIP: no libsodium-dev or libpam0g-dev"; exit 77; }
T=$(mktemp -d); trap 'rm -rf -- "$T"' EXIT; S=$T/stage; mkdir "$S"
LAB="-DACCOUNTS_MAP='\"/tmp/wrong\"'" bash "$R/installer/stage-protect.sh" "$S" || { echo "FAIL: stage-protect.sh"; exit 1; }
M=$(find "$S" -name pam_wexprotect.so); L=$S/usr/local/libexec/wineexplorer
want='lib/systemd/system/wex-bkrp-key.service 644
lib/systemd/system/wex-bkrp-key.timer 644
usr/lib/systemd/system/user@.service.d/50-wexprotect.conf 644
usr/lib/systemd/user/wex-protect-recover.path 644
usr/lib/systemd/user/wex-protect-recover.service 644
usr/lib/systemd/user/wex-protect-recover.timer 644
usr/lib/x86_64-linux-gnu/security/pam_wexprotect.so 644
usr/local/libexec/wineexplorer/wex-bkrp 755
usr/local/libexec/wineexplorer/wex-bkrp-key 755
usr/local/libexec/wineexplorer/wex-protect-blank 755
usr/local/libexec/wineexplorer/wex-protect-recover 755
usr/local/libexec/wineexplorer/wex-protect-revoke 755
usr/share/doc/wineexplorer-session/wex-bkrp-LICENSE 644
usr/share/pam-configs/wexprotect 644'
got=$(cd "$S" && find . -type f -printf '%P %m\n' | LC_ALL=C sort); [ "$got" = "$want" ] && ok "the files and their modes" || bad "the files and their modes" "$(diff <(echo "$want") <(echo "$got"))"
# every program a unit starts is in the package; every one of ours that a program starts, too
for f in $(grep -rhoE '/usr/local/libexec/wineexplorer/[a-z-]+' "$S/lib" "$S/usr/lib/systemd" "$L/wex-bkrp-key" | sort -u) $(strings "$M" "$L/wex-protect-recover" | grep -oE '^/usr/local/libexec/wineexplorer/[a-z-]+$' | sort -u); do
    check "$f is in the package" test -x "$S$f"
done
# no test build
for f in "$M" "$L/wex-protect-recover" "$L/wex-protect-revoke" "$L/wex-protect-blank"; do
    strings "$f" | grep -qE 'WEX_TEST_|/tmp/' && bad "no test hook in $(basename "$f")" "$(strings "$f" | grep -E 'WEX_TEST_|/tmp/' | head -2)" || ok "no test hook in $(basename "$f")"
done
check "the module reads the machine's accounts map" sh -c "strings '$M' | grep -qx /etc/wineexplorer/accounts.map"
[ "$(nm -D --defined-only "$M" | awk '{ print $3 }' | grep -v '^pam_sm_' | wc -l)" = 0 ] && ok "the module gives away nothing but its PAM functions" || bad "the module gives away nothing but its PAM functions"
[ "$(nm -D --defined-only "$M" | grep -c ' pam_sm_\(authenticate\|setcred\|open_session\|close_session\|chauthtok\)$')" = 5 ] && ok "all five of them" || bad "all five of them"
ldd "$M" "$L"/wex-protect-* | grep -q 'not found' && bad "their libraries" || ok "their libraries"
check "the greeter's module line" grep -qx "LINE3='-auth optional pam_wexprotect.so'" "$R/installer/blank/wex-blank-pam.sh"
check "postinst puts the profile in" grep -q '^/usr/local/libexec/wineexplorer/wex-pam-update.sh package ||' "$R/installer/package-wine.sh"
check "prerm takes it out" grep -q '^    /usr/local/libexec/wineexplorer/wex-pam-update.sh remove wexprotect ||' "$R/installer/package-wine.sh"
for p in libpam0g libpam-runtime libsodium23; do check "the package depends on $p" sh -c "grep '^Depends: wineexplorer,' '$R/installer/package-wine.sh' | grep -q ' $p,'"; done

if [ "$(id -u)" = 0 ] && command -v pam-auth-update >/dev/null; then
    # copies of the three places it reads and writes, over the machine's own, for this process only
    for d in /etc/pam.d /usr/share/pam-configs /var/lib/pam; do mkdir -p "$T/pam$d"; cp -a $d/. "$T/pam$d/"; mount --bind "$T/pam$d" $d || exit 1; done
    P=/usr/share/pam-configs; cp "$S$P/wexprotect" $P/
    [ -e $P/systemd ] || printf 'Name: systemd\nDefault: yes\nPriority: 0\nSession-Interactive-Only: yes\nSession-Type: Additional\nSession:\n\toptional\tpam_systemd.so\n' > $P/systemd
    [ -e $P/mkhomedir ] || printf 'Name: mkhomedir\nDefault: no\nPriority: 0\nSession-Interactive-Only: yes\nSession-Type: Additional\nSession:\n\toptional\tpam_mkhomedir.so\n' > $P/mkhomedir
    [ -e $P/winbind ] || cat > $P/winbind <<'E'
Name: Winbind NT/Active Directory authentication
Default: yes
Priority: 192
Auth-Type: Primary
Auth:
	[success=end default=ignore]	pam_winbind.so krb5_auth krb5_ccache_type=FILE cached_login try_first_pass
Auth-Initial:
	[success=end default=ignore]	pam_winbind.so krb5_auth krb5_ccache_type=FILE cached_login
Account-Type: Primary
Account:
	[success=end new_authtok_reqd=done default=ignore]	pam_winbind.so
Password-Type: Primary
Password:
	[success=end default=ignore]	pam_winbind.so try_authtok try_first_pass
Session-Type: Additional
Session:
	optional	pam_winbind.so
E
    up() { DEBIAN_FRONTEND=noninteractive LC_ALL=C pam-auth-update "$@" 2>&1; }
    line() { grep -v '^#' "/etc/pam.d/$1" | grep -n -m1 "$2" | cut -d: -f1; }
    after() { local a b; a=$(line "$1" "$2"); b=$(line "$1" pam_wexprotect); [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && ok "$3: $1, after $2" || bad "$3: $1, after $2" "(${a:-none}, ${b:-none})"; }
    up --package --force >/dev/null
    for w in local domain; do
        [ $w = local ] && up --remove winbind mkhomedir >/dev/null || up --enable winbind mkhomedir >/dev/null
        up --enable systemd wexprotect >/dev/null
        after common-auth pam_permit $w; after common-password pam_permit $w; after common-session pam_systemd $w; after common-session pam_unix $w
        [ $w = local ] || { after common-session pam_mkhomedir $w; after common-session pam_winbind $w; after common-auth pam_winbind $w; }
        [ "$(line common-session pam_wexprotect)" = "$(grep -v '^#' /etc/pam.d/common-session | grep -c '')" ] && ok "$w: the last line of common-session" || bad "$w: the last line of common-session"
        [ -z "$(line common-session-noninteractive pam_wexprotect)" ] && ok "$w: not in common-session-noninteractive" || bad "$w: not in common-session-noninteractive"
    done
    [ "$(cat /etc/pam.d/common-* | grep -c '^[a-z].*optional.*pam_wexprotect.so')" = "$(cat /etc/pam.d/common-* | grep -c '^[a-z].*pam_wexprotect')" ] && ok "never more than optional" || bad "never more than optional"
    up --package --remove wexprotect >/dev/null; ! grep -q '^[a-z].*pam_wexprotect' /etc/pam.d/common-* && ok "taken out again" || bad "taken out again"
    # Only one file changed by hand (a line of somebody's own between Debian's). What matters is that the three do not end up with a line in some and none in others
    # without anybody noticing: the module looks into common-password itself (src/pam_wexprotect, sees_changes), and the postinst names each file without a line
    up --package --force >/dev/null; up --package --remove wexprotect >/dev/null; sed -i '0,/^password/s//password requisite pam_deny.so\n&/' /etc/pam.d/common-password
    before=$(md5sum < /etc/pam.d/common-password); up --package >/dev/null
    lines=$(grep -l '^[^#]*pam_wexprotect' /etc/pam.d/common-* | sed 's#.*/common-##' | tr '\n' ' ')
    [ "$(md5sum < /etc/pam.d/common-password)" = "$before" ] && ok "a common-password changed by hand is left alone" || bad "a common-password changed by hand is left alone"
    [ -z "$lines" ] && ok "and then none of the files gets the line: pam-auth-update refuses as a whole" || { ok "and the module has a line in: $lines"; echo "note: pam-auth-update goes file by file"; }
    # changed by hand: left alone, and that is no error
    up --package --force >/dev/null; up --package --remove wexprotect >/dev/null; sed -i '0,/^auth/s//# by hand\nauth/' /etc/pam.d/common-auth; sed -i 's/pam_permit.so/pam_permit.so debug/' /etc/pam.d/common-auth
    before=$(md5sum < /etc/pam.d/common-auth); up --package >/dev/null; [ "$(md5sum < /etc/pam.d/common-auth)" = "$before" ] && ok "a file changed by hand is left alone" || bad "a file changed by hand is left alone"
    # A power cut in the middle (docs/UPDATE_POWER_CUT.md), here a kill at every rename: the next run of wex-pam-update.sh makes it good
    U=$R/installer/blank/wex-pam-update.sh; mkdir "$T/perl"
    cat > "$T/perl/WexCut.pm" <<'E'
package WexCut;
use strict; use warnings;
sub cut {
    my ($when, $to) = @_; my ($dir, $name) = $to =~ m{^(.*)/([^/]+)$} or return;
    $name = "record-$name" if $dir eq '/var/lib/pam';
    return unless "$when-$name" eq $ENV{WEX_CUT};
    open(my $f, '>', $ENV{WEX_CUT_SEEN}); close $f; kill 'KILL', $$;
}
BEGIN { no warnings 'once'; *CORE::GLOBAL::rename = sub ($$) { my ($from, $to) = @_; cut('before', $to); my $r = CORE::rename($from, $to); my $e = $!; cut('after', $to) if $r; $! = $e; return $r; }; }
1;
E
    ours() { for t in auth account password session session-noninteractive; do printf '%s%s ' "$(grep -c '^[^#]*pam_wexprotect' /etc/pam.d/common-$t)" "$(grep -c pam_wexprotect /var/lib/pam/$t)"; done; }
    rest() { ls -A /etc/pam.d /var/lib/pam | grep -E 'pam-new|\.new$|\.wex-' | tr '\n' ' '; }
    clean() { rm -f /var/lib/pam/*.new /var/lib/pam/.wex-* /etc/pam.d/*.pam-new; up --package --force >/dev/null; up --package --remove wexprotect >/dev/null; }
    sums() { md5sum /etc/pam.d/common-[a-z]* /var/lib/pam/* | grep -v pam-old; }
    cut_at() { rm -f "$T/cut"; WEX_CUT_SEEN=$T/cut WEX_CUT=$1 PERL5OPT="-I$T/perl -MWexCut" sh "$U" $2 >/dev/null 2>&1; CUT_STATUS=$?; [ -e "$T/cut" ] || bad "a cut $1, $2" "(it was not cut)"; }
    good='11 00 11 11 00 '
    clean; sh "$U" package >/dev/null 2>&1; [ "$(ours)$(rest)" = "$good" ] && ok "wex-pam-update.sh puts the profile in" || bad "wex-pam-update.sh puts the profile in" "$(ours)$(rest)"
    for t in auth account password session session-noninteractive; do for p in before-common after-common before-record after-record; do
        clean; cut_at $p-$t package; mid=$(ours)
        # (after the last of the three files there is nothing left that has to be done)
        [ $CUT_STATUS != 0 ] || [ "$(grep -l '^[^#]*pam_wexprotect' /etc/pam.d/common-* | grep -cv pam-old)" = 3 ] || bad "a cut $p-$t ($mid) is an error" "(status 0)"
        sh "$U" package >/dev/null 2>&1; r=$?; [ $r = 0 ] && [ "$(ours)$(rest)" = "$good" ] && ok "a cut $p-$t ($mid) is made good" || bad "a cut $p-$t ($mid) is made good" "(status $r, $(ours)$(rest))"
    done; done
    # After a power cut the new record is empty (ext4 writes its data later than that of the file, which was renamed): the file of before comes back first
    for t in auth account password session session-noninteractive; do
        clean; old=$(md5sum < /etc/pam.d/common-$t); cut_at before-record-$t package; : > /var/lib/pam/$t.new; mid=$(ours)
        sed "s/^out=.*/exit 77/" "$U" > "$T/only-repair.sh"; cp -a /etc/pam.d "$T/keep-pam.d"; cp -a /var/lib/pam "$T/keep-pam"
        sh "$T/only-repair.sh" package >/dev/null 2>&1; [ $? = 77 ] && [ "$(md5sum < /etc/pam.d/common-$t)" = "$old" ] && [ ! -e /var/lib/pam/$t.new ] && ok "common-$t with an empty record ($mid) is as before" || bad "common-$t with an empty record ($mid) is as before"
        cp -a "$T/keep-pam.d/." /etc/pam.d/; cp -a "$T/keep-pam/." /var/lib/pam/; rm -rf "$T/keep-pam.d" "$T/keep-pam"
        sh "$U" package >/dev/null 2>&1; r=$?; [ $r = 0 ] && [ "$(ours)$(rest)" = "$good" ] && ok "and the next run ends well" || bad "and the next run ends well" "(status $r, $(ours)$(rest))"
    done
    # a cut of somebody else's pam-auth-update (another package): there is no copy, but a full record is enough
    clean; WEX_CUT_SEEN=$T/cut WEX_CUT=after-common-password PERL5OPT="-I$T/perl -MWexCut" up --package --enable wexprotect >/dev/null; mid=$(ours)
    sh "$U" package > "$T/said" 2>&1; r=$?; [ "$r $(ours)$(rest)" = "0 $good" ] && grep -q 'finished an interrupted change of common-password' "$T/said" && ok "another program's cut ($mid) is made good" || bad "another program's cut ($mid) is made good" "($r $(ours)$(rest))"
    # the same, and an administrator changed the file before the next run: it stays theirs
    clean; cut_at before-record-password package; : > /var/lib/pam/password.new; touch -d '-1 minute' /var/lib/pam/password.new
    sed -i '0,/^password/s//password requisite pam_deny.so\n&/' /etc/pam.d/common-password; before=$(md5sum < /etc/pam.d/common-password); sh "$U" package > "$T/said" 2>&1; r=$?
    [ "$r $(rest)" = "0 " ] && [ "$(md5sum < /etc/pam.d/common-password)" = "$before" ] && grep -q 'changed since' "$T/said" && ok "a file that was changed after the cut is not taken back" || bad "a file that was changed after the cut is not taken back" "($r $(rest))"
    clean; before=$(sums); cut_at before-record-auth package; : > /var/lib/pam/auth.new; rm -f /var/lib/pam/.wex-before-auth; sh "$U" package > "$T/said" 2>&1; grep -q 'no copy from before' "$T/said" && ok "without a copy it says so" || bad "without a copy it says so"
    clean; sh "$U" package >/dev/null 2>&1
    before=$(sums); sh "$U" package >/dev/null 2>&1; [ "$(sums)" = "$before" ] && ok "one more run changes nothing" || bad "one more run changes nothing"
    # taking it out is cut as well: the package's removal runs its script again
    for p in after-common-auth after-record-auth after-common-password; do
        clean; sh "$U" package >/dev/null 2>&1; [ "$(ours)" = "$good" ] || bad "the profile is in before it is taken out" "$(ours)"; cut_at $p "remove wexprotect"; sh "$U" remove wexprotect >/dev/null 2>&1
        [ "$(ours)$(rest)" = '00 00 00 00 00 ' ] && ok "a cut $p while it is taken out is made good" || bad "a cut $p while it is taken out is made good" "$(ours)$(rest)"
    done
    # an error of pam-auth-update's own (here Perl does not start it): nothing is unfinished, so no copy stays; the mark does. The same between two files
    copies() { ls -A /var/lib/pam | grep -c '^\.wex-before'; }
    clean; PERL5OPT=-MNo::Such::Module sh "$U" package >/dev/null 2>&1; r=$?; [ $r != 0 ] && [ "$(copies)" = 0 ] && [ -e /var/lib/pam/.wex-first-wexprotect ] && ok "an error leaves the mark and no copies" || bad "an error leaves the mark and no copies" "($r $(rest))"
    clean; cut_at after-record-auth package; [ "$(copies)" = 0 ] && [ -e /var/lib/pam/.wex-first-wexprotect ] && ok "so does a stop between two files" || bad "so does a stop between two files" "$(rest)"
    clean; cut_at after-common-auth package; [ "$(copies)" = 5 ] && ok "a stop inside one keeps the copies" || bad "a stop inside one keeps the copies" "$(rest)"
    # other profiles by name, as the join and the leave do; ours stays what it is
    has() { grep -l "^[^#]*$1" /etc/pam.d/common-* | grep -v pam-old | sed 's#.*/common-##' | tr '\n' ' '; }
    clean; up --package --remove winbind mkhomedir >/dev/null; sh "$U" enable winbind mkhomedir >/dev/null 2>&1; r=$?; [ $r = 0 ] && [ "$(has pam_winbind)" = "account auth password session session-noninteractive " ] && [ "$(has pam_mkhomedir)" = "session " ] && [ "$(ours)$(rest)" = "$good" ] && ok "enable puts other profiles in" || bad "enable puts other profiles in" "($r $(has pam_winbind)/ $(ours)$(rest))"
    clean; sh "$U" package >/dev/null 2>&1; up --package --remove winbind mkhomedir >/dev/null
    WEX_CUT_SEEN=$T/cut WEX_CUT=before-record-auth PERL5OPT="-I$T/perl -MWexCut" sh "$U" enable winbind mkhomedir >/dev/null 2>&1; : > /var/lib/pam/auth.new; sh "$U" enable winbind mkhomedir >/dev/null 2>&1; r=$?
    [ $r = 0 ] && [ "$(has pam_winbind)" = "account auth password session session-noninteractive " ] && [ "$(ours)$(rest)" = "$good" ] && ok "a cut join can be repeated" || bad "a cut join can be repeated" "($r $(has pam_winbind)/ $(ours)$(rest))"
    sh "$U" remove winbind mkhomedir >/dev/null 2>&1; [ -z "$(has pam_winbind)$(has pam_mkhomedir)" ] && [ "$(ours)$(rest)" = "$good" ] && ok "remove takes them out, and only them" || bad "remove takes them out, and only them" "($(has pam_winbind)/ $(ours)$(rest))"
    sh "$U" enable --force >/dev/null 2>&1; [ $? = 2 ] && ok "an option is not a name" || bad "an option is not a name"
    # an administrator's own decisions stay: the profile switched off, a line changed by hand (also when the cut came before it)
    clean; sh "$U" package >/dev/null 2>&1; up --disable wexprotect >/dev/null; sh "$U" package >/dev/null 2>&1; [ "$(ours)" = '00 00 00 00 00 ' ] && ok "a profile that was switched off stays off" || bad "a profile that was switched off stays off" "$(ours)"
    clean; cut_at after-common-auth package; sed -i '0,/^password/s//password requisite pam_deny.so\n&/' /etc/pam.d/common-password
    before=$(md5sum < /etc/pam.d/common-password); sh "$U" package >/dev/null 2>&1; [ "$(md5sum < /etc/pam.d/common-password)" = "$before" ] && ok "a line added by hand after a cut is left alone" || bad "a line added by hand after a cut is left alone"
    # left alone at the first time, put right by the administrator, and then switched off: no mark from before brings it back
    clean; sed -i '0,/^password/s//password requisite pam_deny.so\n&/' /etc/pam.d/common-password; sh "$U" package >/dev/null 2>&1; r=$?; [ "$r $(rest)" = "0 " ] && ok "a refusal is no error, and leaves no mark" || bad "a refusal is no error, and leaves no mark" "($r $(rest))"
    # the same after a cut that left our profile offered and not put in: no error at every later update, and no mark
    clean; cut_at before-common-auth package; sed -i '0,/^password/s//password requisite pam_deny.so\n&/' /etc/pam.d/common-password; sh "$U" package >/dev/null 2>&1; r=$?; [ "$r $(rest)" = "0 " ] && ok "a refusal after a cut is no error either, and leaves no mark" || bad "a refusal after a cut is no error either, and leaves no mark" "($r $(rest))"
    up --package --force >/dev/null; up --disable wexprotect >/dev/null; sh "$U" package >/dev/null 2>&1; [ "$(ours)" = '00 00 00 00 00 ' ] && ok "and the profile stays off then too" || bad "and the profile stays off then too" "$(ours)"
else echo "note: not root on Debian: the PAM order is not checked"; fi
echo "protect_package: $N checks, $F failures"; [ $F = 0 ] && echo "protect_package=PASS" || { echo "protect_package=FAIL"; exit 1; }
