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
#   No NAME: every active local account of the accounts map with a user's uid (1000 and up, not nobody). The map is
#   read again after each pass until nothing is missing (an account made meanwhile is served by this run).
#   Root only. The machine registry is changed through session 0 (root's wex-s0-run), as every machine-registry write
#   is. An account whose entry has the right ProfileImagePath is left alone (a renamed account's is corrected), and no
#   entry is removed at logoff (Windows keeps it). A failure is said and ends with 1; the callers (wex-register-profiles
#   .service, started by the account sync units; the logon step of PAM) go on without it.
#   Every account, registered already or not, also gets its temporary folder in the machine root (B304, make_temp below).
#   A folder that cannot be made is said and changes nothing else: elevated programs then use C:\windows\temp.
# Test hooks: WEX_ACCOUNTS_MAP, WEX_MACHINE_ROOT, WEX_S0_RUN (the tests use a fake), WEX_REGISTERED_STATE, WEX_ADMINS_USER.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

MAP=${WEX_ACCOUNTS_MAP:-/etc/wineexplorer/accounts.map}
MACHINE_ROOT=${WEX_MACHINE_ROOT:-/var/lib/wineexplorer/machine}
WINE=${WINE:-/usr/local/bin/wine}
WEX_S0_RUN=${WEX_S0_RUN:-/usr/local/sbin/wex-s0-run}
# what this boot registered already: session 0 saves its registry (system.reg) some time after a change, so the file
# alone would show an account as missing again
STATE=${WEX_REGISTERED_STATE:-/run/wineexplorer/profiles-registered}
PROFILE_KEY='Software\Microsoft\Windows NT\CurrentVersion\ProfileList'

[ -r "$MAP" ] || exit 0
if [ "${WEX_REGISTER_TEST:-}" != 1 ] && [ "$(id -u)" != 0 ]; then echo "wex-register-profiles: root only" >&2; exit 1; fi

# name and SID of the wanted accounts, one line each (a domain account's folder is its plain name). The names go in
# through the environment: awk -v would turn a backslash in LAB\alice into an escape (\a is BEL)
records()
{
    WEX_WANT="$*" awk '
        function plain(s) { sub(/^.*\\/, "", s); return s }
        BEGIN { n = split(ENVIRON["WEX_WANT"], w, " "); for (i = 1; i <= n; i++) want[tolower(plain(w[i]))] = 1 }
        NR == 1 { v = $2; next }
        $4 == "active" && $2 >= 1000 && $2 != 65534 && (n == 0 || (tolower(plain($1)) in want)) {
            o = (v == 2) ? 1 : 0
            print plain($1), "S-1-5-21-" $(6 + o) "-" $(7 + o) "-" $(8 + o) "-" $(9 + o) }' "$MAP"
}

# the entry, with this ProfileImagePath, is in session 0's saved registry (system.reg, as root reads it) or was
# registered by this boot with it
registered()
{
    local name=$1 sid=$2 want="%SystemDrive%\\\\users\\\\$1"
    grep -qxF "$sid $name" "$STATE" 2>/dev/null && return 0
    WEX_SID=$sid WEX_PATH="$want" awk '
        BEGIN { head = tolower("[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\ProfileList\\\\" ENVIRON["WEX_SID"] "]")
                want = tolower("\"ProfileImagePath\"=str(2):\"" ENVIRON["WEX_PATH"] "\"") }
        { l = tolower($0) }
        index(l, head) == 1 { inside = 1; next }
        substr(l, 1, 1) == "[" { inside = 0 }
        inside && l == want { found = 1 }
        END { exit found ? 0 : 1 }' "$MACHINE_ROOT/system.reg" 2>/dev/null
}

s0_reg()
{
    (cd / && "$WEX_S0_RUN" --prefix "$MACHINE_ROOT" --home "$MACHINE_ROOT" --wine "$WINE" --path /usr/bin:/bin \
        WINEDEBUG=-all reg.exe "$@" </dev/null >/dev/null 2>&1)
}

# B304: C:\users\<name>\AppData\Local\Temp in the machine root, where elevated programs run: the TEMP of the registered profile.
# Nobody else makes it (the broker must not, B303), and without it every elevated program shares C:\windows\temp.
# Whoever has the system group can write drive_c/users, and older versions left folders there that belong to users, so root
# trusts no name on the way: it goes down one folder at a time, each opened in the one before without following a link, and
# stops at what is not a folder of root's or of the account of elevated programs' files (WEX_ADMINS_USER, to which setup gives
# everything below drive_c, BXSRV-25), and at a folder that others may write. A missing folder is made as the owner and group of
# the folder it is in, so it has them, the mode and the default ACL of its neighbours from the start: no chown or chmod is needed,
# and none is made, on anything.
make_temp()
{
    python3 -I - "$MACHINE_ROOT" "${WEX_ADMINS_USER:-wexadmins}" "$1" <<'MAKETEMP'
import errno, os, pwd, stat, sys

root, admins, account = sys.argv[1:4]
FLAGS = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC
is_root = os.geteuid() == 0
trusted = {os.geteuid()}        # root; the self-test may run as somebody else
try:
    uid = pwd.getpwnam(admins).pw_uid
    if 0 < uid < 1000:          # a system account, never a person's
        trusted.add(uid)
except KeyError:
    pass


class Refused(Exception):
    pass


def make(parent, name):
    st = os.fstat(parent)
    umask = os.umask(0)
    try:
        if is_root:
            os.setegid(st.st_gid)
            os.seteuid(st.st_uid)
        os.mkdir(name, 0o775, dir_fd=parent)
    except FileExistsError:     # looked at like any other
        pass
    finally:
        if is_root:
            os.seteuid(0)
            os.setegid(0)
        os.umask(umask)


def enter(parent, name, path, create):
    for made in (False, True):
        try:
            fd = os.open(name, FLAGS, dir_fd=parent)
            break
        except FileNotFoundError:
            if made or not create:
                raise Refused(path + ' does not exist')
            make(parent, name)
        except OSError as error:
            if error.errno in (errno.ELOOP, errno.ENOTDIR):
                raise Refused(path + ' is a link or not a folder')
            raise
    st = os.fstat(fd)
    if st.st_uid not in trusted:
        raise Refused('%s belongs to uid %d' % (path, st.st_uid))
    if st.st_mode & 0o002 or st.st_mode & 0o020 and parent is not None and st.st_gid != os.fstat(parent).st_gid:
        raise Refused('%s can be written by others (mode %o, group %d)' % (path, stat.S_IMODE(st.st_mode), st.st_gid))
    return fd


try:
    if account in ('', '.', '..') or '/' in account:
        raise Refused('no folder has the name ' + ascii(account))
    if is_root:
        os.setgroups([])
    path, fd = root, enter(None, root, root, False)
    for name, create in (('drive_c', False), ('users', False), (account, True), ('AppData', True), ('Local', True), ('Temp', True)):
        path += '/' + name
        inner = enter(fd, name, path, create)
        os.close(fd)
        fd = inner
except (Refused, OSError) as error:
    print('no temporary folder for %s: %s' % (account, error))
    sys.exit(1)
MAKETEMP
}

declare -A temp_done
rc=0
mkdir -p "$(dirname "$STATE")" 2>/dev/null || true
for pass in 1 2 3 4 5; do
    did=0
    while read -r name sid; do
        [ -n "$name" ] && [ -n "$sid" ] || continue
        case $name in *[!A-Za-z0-9._\ \$@-]*|-*) echo "wex-register-profiles: skipping the account name $name" >&2; continue ;; esac
        if [ -z "${temp_done[$name]:-}" ]; then
            temp_done[$name]=1
            if ! said=$(make_temp "$name" 2>&1); then
                echo "wex-register-profiles: $said" >&2
                logger -t wex-register-profiles "$said" 2>/dev/null || true
            fi
        fi
        registered "$name" "$sid" && continue
        key="HKLM\\$PROFILE_KEY\\$sid"
        if s0_reg add "$key" /v ProfileImagePath /t REG_EXPAND_SZ /d "%SystemDrive%\\users\\$name" /f &&
           s0_reg add "$key" /v Flags /t REG_DWORD /d 0 /f &&
           s0_reg add "$key" /v State /t REG_DWORD /d 0 /f; then
            echo "$sid $name" >> "$STATE"
            logger -t wex-register-profiles "registered the profile of $name ($sid)" 2>/dev/null || true
            did=1
        else
            echo "wex-register-profiles: session 0 did not take the profile of $name ($sid)" >&2
            rc=1
        fi
    done < <(records "$@")
    [ "$did" = 1 ] || break
done
exit $rc
