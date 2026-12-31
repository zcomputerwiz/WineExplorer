#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Registers the profiles of local accounts with session 0 (B221): HKLM\Software\Microsoft\Windows NT\CurrentVersion\
# ProfileList\<sid> gets ProfileImagePath (REG_EXPAND_SZ %SystemDrive%\users\<folder>), Flags and State, as Windows has
# them once an account has a profile. A process that cannot name an account, such as the elevation broker (SYSTEM in
# session 0) building the environment of a requester's token, finds the profile there (userenv's CreateEnvironmentBlock
# reads it by SID), and the user's own expand-string TEMP (%USERPROFILE%\AppData\Local\Temp) follows it.
#
# Usage: wex-register-profiles.sh [NAME...]
#   No NAME: every active local account of the accounts map with a user's uid (1000 and up, not nobody). The map is
#   read again after each pass until nothing is missing (an account made meanwhile is served by this run).
#   Root only. The machine registry is changed through session 0 (root's wex-s0-run), as every machine-registry write
#   is. An account that has a folder in C:\users keeps it, also when it is renamed: shell32 and userenv take it from here, so
#   its files stay where they are (BXSRV-51). The folder of a new one has its name; when another account has that folder, for
#   example one that had the name before, .COMPUTER is added, or .DOMAIN, and then .000 and on, as on Windows. No
#   entry is removed at logoff (Windows keeps it). A failure is said and ends with 1; the callers (wex-register-profiles
#   .service, started by the account sync units; the logon step of PAM) go on without it.
#   Every account, registered already or not, also gets its temporary folder in the machine root (B304, make_temp below).
#   A folder that cannot be made is said and changes nothing else: elevated programs then use C:\windows\temp.
# Test hooks: WEX_ACCOUNTS_MAP, WEX_MACHINE_ROOT, WEX_S0_RUN (the tests use a fake), WEX_REGISTERED_STATE, WEX_ADMINS_USER.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib" || exit 1

MAP=${WEX_ACCOUNTS_MAP:-/etc/wineexplorer/accounts.map}
MACHINE_ROOT=$(wex_machine_root)
WINE=${WINE:-/usr/local/bin/wine}
WEX_S0_RUN=${WEX_S0_RUN:-/usr/local/sbin/wex-s0-run}
# what this boot registered already: session 0 saves its registry (system.reg) some time after a change, so the file
# alone would show an account as missing again
STATE=${WEX_REGISTERED_STATE:-/run/wineexplorer/profiles-registered}
PROFILE_KEY='Software\Microsoft\Windows NT\CurrentVersion\ProfileList'
# the account that everything below drive_c belongs to, as the servers read it: without the key setup's own default, and nobody
# when the file is refused
ADMINS=${WEX_ADMINS_USER:-}
[ -n "$ADMINS" ] || ADMINS=$(wex_sysrun_value admins_user 2>/dev/null) || { [ $? != 3 ] || ADMINS=wexadmins; }

[ -r "$MAP" ] || exit 0
if [ "${WEX_REGISTER_TEST:-}" != 1 ] && [ "$(id -u)" != 0 ]; then echo "wex-register-profiles: root only" >&2; exit 1; fi

# name, SID and the map's name of the wanted accounts, one line each (a domain account's folder is its plain name). The names go in
# through the environment: awk -v would turn a backslash in LAB\alice into an escape (\a is BEL)
records()
{
    wex_accounts_records "$MAP" | WEX_WANT="$*" awk '
        function plain(s) { sub(/^.*\\/, "", s); return s }
        BEGIN { n = split(ENVIRON["WEX_WANT"], w, " "); for (i = 1; i <= n; i++) want[tolower(plain(w[i]))] = 1 }
        n == 0 || (tolower(plain($1)) in want) { print plain($1), $3, $1 }'
}

# The folders in C:\users that the accounts have, by SID: from session 0's saved registry (system.reg, as root reads it; both forms: ours, and the plain one
# that wineboot writes for the account of its own process), and over that as this boot registered them. Read once per pass, however many accounts there are
declare -A folders
read_folders()
{
    local sid folder
    folders=()
    while read -r sid folder; do [ -z "$folder" ] || folders[$sid]=$folder; done < <(
        awk '
            BEGIN {
                list = "[software\\\\microsoft\\\\windows nt\\\\currentversion\\\\profilelist\\\\"
                form[1] = "\"profileimagepath\"=str(2):\"%systemdrive%\\\\users\\\\"
                form[2] = "\"profileimagepath\"=\"c:\\\\users\\\\"
            }
            /^\[/ {
                sid = ""
                if (index(tolower($0), list) == 1) { sid = substr($0, length(list) + 1); sub(/\].*$/, "", sid); if (sid !~ /^S-[0-9-]+$/) sid = "" }
                next
            }
            sid != "" {
                for (i in form) if (index(tolower($0), form[i]) == 1) {
                    path = substr($0, length(form[i]) + 1); sub(/"[ \t\r]*$/, "", path)
                    if (path !~ /[\\\/"]/) print sid, path
                }
            }' "$MACHINE_ROOT/system.reg" 2>/dev/null
        cat "$STATE" 2>/dev/null)
}
folder_of() { printf '%s\n' "${folders[$1]:-}"; }   # SID; nothing for none, or for a path that is not in C:\users

# what session 0 itself has for a SID that seems to have none: its saved registry may be older, or not readable. 1 when it does not answer, which is not "none".
# Only reg.exe's own 0 and 1 (no such key) are answers: wex-s0-run ends with 125 when session 0 cannot be reached, the clock with 124 or 137
ask_folder()   # KEY
{
    local answer
    answer=$(cd / && timeout -k 2 "${WEX_REGISTER_ASK:-20}" "$WEX_S0_RUN" --prefix "$MACHINE_ROOT" --home "$MACHINE_ROOT" --wine "$WINE" --path /usr/bin:/bin \
        WINEDEBUG=-all reg.exe query "$1" </dev/null 2>/dev/null 8>&-)
    case $? in 0|1) ;; *) return 1 ;; esac
    tr -d '\r' <<< "$answer" | awk '
        tolower($1) == "profileimagepath" && $2 ~ /^REG_/ {
            path = $0; sub(/^[ \t]*[^ \t]+[ \t]+REG_[A-Z_]+[ \t]+/, "", path); low = tolower(path)
            if (sub(/^(%systemdrive%|c:)\\users\\/, "", low)) { path = substr(path, length(path) - length(low) + 1); if (path !~ /[\\\/"]/) print path }
        }'
}

# the folder of an account that has none yet: its name, unless another account of the map has that one
new_folder()   # NAME, SID, the map's name
{
    local others suffix folder=$1 n=0 sid
    others=$(records | while read -r _ sid _; do [ "$sid" = "$2" ] || folder_of "$sid"; done)
    case $3 in *\\*) suffix=${3%%\\*} ;; *) suffix=$(uname -n); suffix=${suffix%%.*}; suffix=${suffix^^} ;; esac
    while grep -qixF -- "$folder" <<< "$others"; do
        [ "$n" = 0 ] && folder="$1.$suffix" || folder="$1.$suffix.$(printf '%03d' $((n - 1)))"
        n=$((n + 1))
    done
    printf '%s\n' "$folder"
}

s0_reg()
{
    (cd / && "$WEX_S0_RUN" --prefix "$MACHINE_ROOT" --home "$MACHINE_ROOT" --wine "$WINE" --path /usr/bin:/bin \
        WINEDEBUG=-all reg.exe "$@" </dev/null >/dev/null 2>&1 8>&-)   # (what it leaves running must not have the lock)
}

# B304: C:\users\<name>\AppData\Local\Temp in the machine root, where elevated programs run: the TEMP of the registered profile.
# Nobody else makes it (the broker must not, B303), and without it every elevated program shares C:\windows\temp.
# Whoever has the system group can write drive_c/users, and older versions left folders there that belong to users, so root
# trusts no name on the way: it goes down one folder at a time, each opened in the one before without following a link, and
# stops at what is not a folder of root's or of the account of elevated programs' files (admins_user, to which setup gives
# everything below drive_c, BXSRV-25), and at a folder that others may write. A missing folder is made as the owner and group of
# the folder it is in, so it has them, the mode and the default ACL of its neighbours from the start, and nothing is chowned.
# As on Windows the whole of C:\users\<name> is closed to other accounts, not Temp alone: nothing in it is for them (this copy of the
# profile is seen by elevated programs and services only, BXSRV-34), and what installers left beside Temp is covered too. The
# system group has all rights: elevated programs and session 0. The account itself, not elevated, may look in but not write, by
# its group, if that is its own; an entry for the account would come before the group's and take the elevated programs' rights
# from them. A folder of an older version is closed at the next run; one that is closed already stays as it is.
# An elevated program sees the user's own C:\users\<name> (Wine, get_drive_prefix), so this Temp has a second name for it:
# C:\windows\temp\<name>, a link that root makes. The broker gives that one.
# That entry must not outlive the account: the next new group may get the number of a deleted one. So every run looks at all folders
# in users/ (--entries, with all accounts of the map): the entry goes where the folder belongs to no active account and where the
# group is not the account's own any more, and an account that is there again gets it back. The mask stays as it is.
make_temp()   # name of the folder, of the account, and the account's in the map; or --entries and these three of every account
{
    python3 -I - "$MACHINE_ROOT" "$ADMINS" "$@" <<'MAKETEMP'
import errno, grp, os, pwd, stat, struct, sys

root, admins, account = sys.argv[1:4]
ACL = 'system.posix_acl_access'
USER_OBJ, GROUP_OBJ, GROUP, MASK, OTHER, NO_ID = 1, 4, 8, 16, 32, 0xFFFFFFFF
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


def own_group(folder, account, mapped):
    """the group that only this account is in, or None (a domain account, or one in a shared group). A renamed account's still has
    the first name, as its folder does"""
    try:
        user = pwd.getpwnam(account)
        group = grp.getgrgid(user.pw_gid)
    except KeyError:
        return None
    if mapped != account or group.gr_name not in (account, folder) or set(group.gr_mem) - {account}:
        return None
    return None if any(other.pw_gid == user.pw_gid and other.pw_name != account for other in pwd.getpwall()) else user.pw_gid


def read_acl(fd):
    return {(tag, number): rights for tag, rights, number in struct.iter_unpack('<HHI', os.getxattr(fd, ACL)[4:])}


def write_acl(fd, entries):
    os.setxattr(fd, ACL, struct.pack('<I', 2) + b''.join(struct.pack('<HHI', tag, rights, number)
                                                       for (tag, number), rights in sorted(entries.items())))


def close_to_others(fd):
    mode = os.fstat(fd).st_mode
    try:
        entries = read_acl(fd)
    except OSError as error:
        if error.errno == errno.EOPNOTSUPP:
            os.fchmod(fd, stat.S_IMODE(mode) & ~7)
            return
        if error.errno != errno.ENODATA:
            raise
        entries = {(USER_OBJ, NO_ID): mode >> 6 & 7, (GROUP_OBJ, NO_ID): mode >> 3 & 7}
    entries[OTHER, NO_ID] = 0
    group = own_group(account, sys.argv[4], sys.argv[5])
    if group is not None and entries.setdefault((MASK, NO_ID), entries[GROUP_OBJ, NO_ID] | 5) & 5 == 5:
        entries[GROUP, group] = 5
    write_acl(fd, entries)


def make(parent, name, mode):
    st = os.fstat(parent)
    umask = os.umask(0)
    try:
        if is_root:
            os.setegid(st.st_gid)
            os.seteuid(st.st_uid)
        os.mkdir(name, mode, dir_fd=parent)
    except FileExistsError:     # looked at like any other
        pass
    finally:
        if is_root:
            os.seteuid(0)
            os.setegid(0)
        os.umask(umask)


def enter(parent, name, path, create, closed=False):
    for made in (False, True):
        try:
            fd = os.open(name, FLAGS, dir_fd=parent)
            break
        except FileNotFoundError:
            if made or not create:
                raise Refused(path + ' does not exist')
            make(parent, name, 0o770 if closed else 0o775)
        except OSError as error:
            if error.errno in (errno.ELOOP, errno.ENOTDIR):
                raise Refused(path + ' is a link or not a folder')
            raise
    st = os.fstat(fd)
    if st.st_uid not in trusted:
        raise Refused('%s belongs to uid %d' % (path, st.st_uid))
    if st.st_mode & 0o002 or st.st_mode & 0o020 and parent is not None and st.st_gid != os.fstat(parent).st_gid:
        raise Refused('%s can be written by others (mode %o, group %d)' % (path, stat.S_IMODE(st.st_mode), st.st_gid))
    if closed and (made or st.st_mode & 7):
        close_to_others(fd)
    return fd


def link_temp(root, account):
    """windows/temp/<account> leads to the folder: a relative link of ours. What is there already and is not that link stays, and is said"""
    path, fd = root, enter(None, root, root, False)
    for name in ('drive_c', 'windows', 'temp'):
        path += '/' + name
        inner = enter(fd, name, path, False)
        os.close(fd)
        fd = inner
    target = '../../users/%s/AppData/Local/Temp' % account
    try:
        os.symlink(target, account, dir_fd=fd)
    except FileExistsError:
        st = os.lstat(account, dir_fd=fd)
        if not stat.S_ISLNK(st.st_mode) or st.st_uid not in trusted or os.readlink(account, dir_fd=fd) != target:
            raise Refused('%s/%s is not the link to the temporary folder' % (path, account))
    finally:
        os.close(fd)


def check_entries(users, accounts):
    """accounts: the account's name and the one in the map, by the folder's name"""
    system = os.fstat(users).st_gid
    for name in sorted(os.listdir(users)):
        if name.lower() == 'public':
            continue
        try:
            fd = enter(users, name, name, False)
        except (Refused, OSError):      # not a folder of ours: it has no entry of ours
            continue
        try:
            entries = read_acl(fd)
            if (MASK, NO_ID) not in entries:
                continue
            group = own_group(name, *accounts[name]) if name in accounts else None
            # the entry that this script makes: a group beside the system's that may read and enter
            wanted = {(tag, number): rights for (tag, number), rights in entries.items()
                      if tag != GROUP or rights != 5 or number in (system, group)}
            if group is not None and not entries[OTHER, NO_ID]:
                wanted.setdefault((GROUP, group), 5)
            if wanted != entries:
                write_acl(fd, wanted)
                print('%s in the machine root: the groups with rights beside the owner\'s were %s, are %s' % (ascii(name), *(
                    [number for tag, number in sorted(some) if tag == GROUP] for some in (entries, wanted))))
        except OSError as error:
            if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
                print('the rights on the folder %s in the machine root: %s' % (ascii(name), error))
        finally:
            os.close(fd)


if account == '--entries':
    accounts = {}
    for folder, name, mapped in zip(sys.argv[4::3], sys.argv[5::3], sys.argv[6::3]):
        accounts.setdefault(folder, (name, mapped))     # the first of two with one folder, as below
    try:
        fd = enter(None, root, root, False)
        for name in ('drive_c', 'users'):
            fd = enter(fd, name, name, False)
        check_entries(fd, accounts)
    except (Refused, OSError) as error:
        print('the rights on the folders of the accounts in the machine root were not looked at: %s' % error)
    sys.exit(0)

try:
    if account in ('', '.', '..') or '/' in account or account.lower() == 'public':
        raise Refused('no folder has the name ' + ascii(account))
    if is_root:
        os.setgroups([])
    path, fd = root, enter(None, root, root, False)
    for name, create, closed in (('drive_c', False, False), ('users', False, False), (account, True, True),
                                 ('AppData', True, False), ('Local', True, False), ('Temp', True, False)):
        path += '/' + name
        inner = enter(fd, name, path, create, closed)
        os.close(fd)
        fd = inner
    link_temp(root, account)
except (Refused, OSError) as error:
    print('no temporary folder for %s: %s' % (account, error))
    sys.exit(1)
MAKETEMP
}

mkdir -p "$(dirname "$STATE")" 2>/dev/null || true
# one run at a time (a logon's, the unit's after a sync): two accounts would find the same folder free. A run that cannot have the lock goes on without it: the
# logon waits for this
exec 8>>"$STATE.lock" && flock -w 10 8 || echo "wex-register-profiles: another run is still busy" >&2
read_folders
mapfile -t people < <(records | while read -r name sid mapped; do folder=$(folder_of "$sid"); printf '%s\n' "${folder:-$name}" "$name" "$mapped"; done)
said=$(make_temp --entries "${people[@]}" 2>&1)
[ -z "$said" ] || logger -t wex-register-profiles "$said" 2>/dev/null || true

declare -A temp_done
rc=0
for pass in 1 2 3 4 5; do
    did=0
    read_folders
    while read -r name sid mapped; do
        [ -n "$name" ] && [ -n "$sid" ] || continue
        case $name in *[!A-Za-z0-9._\ \$@-]*|-*) echo "wex-register-profiles: skipping the account name $name" >&2; continue ;; esac
        key="HKLM\\$PROFILE_KEY\\$sid"
        folder=${folders[$sid]:-}; new=
        if [ -z "$folder" ]; then
            if ! folder=$(ask_folder "$key"); then
                echo "wex-register-profiles: session 0 does not say whether $name ($sid) has a profile: left for the next run" >&2
                rc=1; continue
            fi
            if [ -n "$folder" ]; then echo "$sid $folder" >> "$STATE"; else folder=$(new_folder "$name" "$sid" "$mapped"); new=1; fi
            folders[$sid]=$folder
        fi
        if [ -z "${temp_done[$folder]:-}" ]; then
            temp_done[$folder]=1
            if ! said=$(make_temp "$folder" "$name" "$mapped" 2>&1); then
                echo "wex-register-profiles: $said" >&2
                logger -t wex-register-profiles "$said" 2>/dev/null || true
            fi
        fi
        [ -n "$new" ] || continue
        if s0_reg add "$key" /v ProfileImagePath /t REG_EXPAND_SZ /d "%SystemDrive%\\users\\$folder" /f &&
           s0_reg add "$key" /v Flags /t REG_DWORD /d 0 /f &&
           s0_reg add "$key" /v State /t REG_DWORD /d 0 /f; then
            echo "$sid $folder" >> "$STATE"
            logger -t wex-register-profiles "registered the profile of $name ($sid): $folder" 2>/dev/null || true
            did=1
        else
            echo "wex-register-profiles: session 0 did not take the profile of $name ($sid)" >&2
            rc=1
        fi
    done < <(records "$@")
    [ "$did" = 1 ] || break
done
exit $rc
