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
check "postinst puts the profile in" grep -q '^DEBIAN_FRONTEND=noninteractive pam-auth-update --package ||' "$R/installer/package-wine.sh"
check "prerm takes it out" grep -q 'pam-auth-update --package --remove wexprotect' "$R/installer/package-wine.sh"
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
else echo "note: not root on Debian: the PAM order is not checked"; fi
echo "protect_package: $N checks, $F failures"; [ $F = 0 ] && echo "protect_package=PASS" || { echo "protect_package=FAIL"; exit 1; }
