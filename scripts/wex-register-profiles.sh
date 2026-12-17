#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Registers the profiles of local accounts with session 0 (B221): HKLM\Software\Microsoft\Windows NT\CurrentVersion\
# ProfileList\<sid> gets ProfileImagePath (REG_EXPAND_SZ %SystemDrive%\users\<name>), Flags and State, as Windows has
# them once an account has a profile. A process that cannot name an account, such as the elevation broker (SYSTEM in
# session 0) building the environment of a requester's token, finds the profile there (userenv's CreateEnvironmentBlock
# reads it by SID), and the user's own expand-string TEMP (%USERPROFILE%\AppData\Local\Temp) follows it.
#
# Usage: wex-register-profiles.sh [NAME...]
#   No NAME: every active local account of the accounts map with a user's uid (1000 and up, not nobody).
#   Root only. The machine registry is changed through session 0 (root's wex-s0-run), as every machine-registry write
#   is. An account that has an entry is left alone, and no entry is removed at logoff (Windows keeps it). A failure is
#   said and ends with 1; the callers (the account sync unit, the logon step of PAM) go on without it.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

MAP=${WEX_ACCOUNTS_MAP:-/etc/wineexplorer/accounts.map}
MACHINE_ROOT=${WEX_MACHINE_ROOT:-/var/lib/wineexplorer/machine}
S0_USER=${WEX_SESSION0_USER:-wexsys}
WINE=${WINE:-/usr/local/bin/wine}
WEX_S0_RUN=${WEX_S0_RUN:-/usr/local/sbin/wex-s0-run}
PROFILE_KEY='Software\Microsoft\Windows NT\CurrentVersion\ProfileList'

[ -r "$MAP" ] || exit 0
[ "$(id -u)" = 0 ] || { echo "wex-register-profiles: root only" >&2; exit 1; }

# name and SID of the wanted accounts, one line each ("a domain account's folder is its plain name")
records()
{
    awk -v names="$*" '
        function plain(s) { sub(/^.*\\/, "", s); return s }
        BEGIN { n = split(names, w, " "); for (i = 1; i <= n; i++) want[tolower(plain(w[i]))] = 1 }
        NR == 1 { v = $2; next }
        $4 == "active" && $2 >= 1000 && $2 != 65534 && (n == 0 || (tolower(plain($1)) in want)) {
            o = (v == 2) ? 1 : 0
            print plain($1), "S-1-5-21-" $(6 + o) "-" $(7 + o) "-" $(8 + o) "-" $(9 + o) }' "$MAP"
}

# the entry is in session 0's saved registry (system.reg, as root reads it)
registered()
{
    grep -qiF "[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\ProfileList\\\\$1]" "$MACHINE_ROOT/system.reg" 2>/dev/null
}

s0_reg()
{
    (cd / && "$WEX_S0_RUN" --prefix "$MACHINE_ROOT" --home "$MACHINE_ROOT" --wine "$WINE" --path /usr/bin:/bin \
        WINEDEBUG=-all reg.exe "$@" </dev/null >/dev/null 2>&1)
}

rc=0
while read -r name sid; do
    [ -n "$name" ] && [ -n "$sid" ] || continue
    case $name in *[!A-Za-z0-9._\ \$@-]*|-*) echo "wex-register-profiles: skipping the account name $name" >&2; continue ;; esac
    registered "$sid" && continue
    key="HKLM\\$PROFILE_KEY\\$sid"
    if s0_reg add "$key" /v ProfileImagePath /t REG_EXPAND_SZ /d "%SystemDrive%\\users\\$name" /f &&
       s0_reg add "$key" /v Flags /t REG_DWORD /d 0 /f &&
       s0_reg add "$key" /v State /t REG_DWORD /d 0 /f; then
        logger -t wex-register-profiles "registered the profile of $name ($sid)" 2>/dev/null || true
    else
        echo "wex-register-profiles: session 0 did not take the profile of $name ($sid)" >&2
        rc=1
    fi
done < <(records "$@")
exit $rc
