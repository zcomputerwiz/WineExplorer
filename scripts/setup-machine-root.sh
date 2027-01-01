#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Sets up or updates the shared machine root (/var/lib/wineexplorer/machine)
# and populates/links prefix templates and user prefixes according to the S2 model.
set -euo pipefail

# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
# (an installed copy older than this script lacks wex_drop_empty_programs: the repository's is taken then)
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do
    [ -r "$wex_lib" ] && . "$wex_lib" && declare -F wex_drop_empty_programs >/dev/null && break
done
declare -F wex_drop_empty_programs >/dev/null || { echo "Error: no wex-common.sh with wex_drop_empty_programs (WEX_LIB_DIR)" >&2; exit 1; }

# (WEX_MACHINE_ROOT, else the one of the last setup, which the package's update has to keep, else the default)
MACHINE_ROOT="$(wex_machine_root)"
SKEL_PFX="${WEX_SKEL_PFX:-/etc/skel/.wine}"

ACTION="${1:-apply}"

# Ownership model (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md): the machine root belongs to root:wexsys.
# wexsys is a system group that no desktop user is a member of, sudo members included. Only processes that the
# setgid wex-sysrun launcher starts have wexsys as their effective group, so a limited process cannot write the
# machine root, even with raw Linux syscalls. WEX_MACHINE_GROUP overrides the name (tests use a throw-away group).
MACHINE_GROUP="${WEX_MACHINE_GROUP:-wexsys}"

die()
{
    echo "Error: $*" >&2
    exit 1
}

# Disposable fixtures synchronize explicitly and must not install/start host
# account watchers. Ordinary setup retains automatic synchronization.
ACCOUNTS_AUTOSYNC=${WEX_ACCOUNTS_AUTOSYNC:-1}
case "$ACCOUNTS_AUTOSYNC" in 0|1) ;; *) die 'WEX_ACCOUNTS_AUTOSYNC must be 0 or 1' ;; esac

# System tier (session 0): dedicated wineserver for the machine registry. On for every installed system (the owner's
# decision 2 of docs/SESSION0_SPLIT_REVIEW.md, 2026-11-23): the launcher without session 0 is retired. An install
# from before 2026-11-18 is not migrated by a dedicated step (there are no such installs in use; owner, 2026-11-23):
# its next update simply applies the defaults, session 0 and enforced elevation, as for a new install.
# WEX_SESSION0=0 is for test fixtures only (a machine root without the launcher's session 0 lines): since R4c a
# launcher-started server does not start without session 0, so such a fixture sets session 0 up itself.
SESSION0_ENABLE=${WEX_SESSION0:-1}
case "$SESSION0_ENABLE" in 0|1) ;; *) die 'WEX_SESSION0 must be 0 or 1' ;; esac

# Enforced elevation (docs/SYSTEM_TIER_WORK_ORDERS.md, "Enforced elevation on an installed machine"): on for every
# installed system, with session 0 (2026-11-23). The consent helper's name in the machine hive is the switch; with
# it the servers give limited tokens and refuse a limited token's writes to machine state. Session 0 without it
# would make HKLM writable and shared for every user, so the two go together. WEX_ELEVATION=0 is for test fixtures
# only.
ELEVATION_ENABLE=${WEX_ELEVATION:-1}
case "$ELEVATION_ENABLE" in 0|1) ;; *) die 'WEX_ELEVATION must be 0 or 1' ;; esac

# Desktop composition for test runs only, off by default: the product default stays Composition=0 until the owner
# decides (docs/DWM_ARCHITECTURE.md). WEX_DWM_COMPOSITION=1 gives the template prefix, so every account made from it,
# Composition, DwmService and DwmAlpha in HKCU\Software\WineExplorer\Shell (a package with the marker
# dwm-composition.enable passes it; package-wine.sh). The suite's fixture accounts come from the same template.
DWM_COMPOSITION=${WEX_DWM_COMPOSITION:-0}
case "$DWM_COMPOSITION" in 0|1) ;; *) die 'WEX_DWM_COMPOSITION must be 0 or 1' ;; esac

UPDATING=0; [ "$ACTION" != --update ] || UPDATING=1
case "$ACTION" in
    apply|update|--update) ACTION=apply ;;  # the package postinst passes --update
    rollback|--rollback) ;;
    *) die "unknown action: $ACTION (use apply, --update or rollback)" ;;
esac

[ "$(id -u)" -eq 0 ] || die "must run as root"

# The system group must exist and must not be a group that desktop users belong to: wexsys members would write
# the machine root directly. No user is ever added to it here.
case "$MACHINE_GROUP" in
    sudo|wheel|admin|adm|staff|users|root)
        die "$MACHINE_GROUP is a desktop or administrative group; the machine root needs a dedicated system group (wexsys)" ;;
esac

# Validate the target before anything else. The path must already be canonical (no symlink
# components, no "..", no trailing slash) and must not be a system directory.
[ -n "$MACHINE_ROOT" ] || die "empty machine root"
case "$MACHINE_ROOT" in
    /*) ;;
    *) die "machine root must be an absolute path: $MACHINE_ROOT" ;;
esac
# sysrun.conf holds the path as a line of plain ASCII, and its readers refuse the whole file for any other character (wex_sysrun_conf.h):
# with a line end or a letter like \303\244 in it nobody could log on any more.
[ -z "$(printf '%s' "$MACHINE_ROOT" | LC_ALL=C tr -d '\040-\176' | od -An -tx1)" ] ||
    die "the machine root's path may have the characters of plain ASCII only, and no control characters: $(printf '%q' "$MACHINE_ROOT")"
[ "$(realpath -m -- "$MACHINE_ROOT")" = "$MACHINE_ROOT" ] ||
    die "machine root is not a canonical path: $MACHINE_ROOT"
case "$MACHINE_ROOT" in
    /|/bin|/boot|/dev|/etc|/home|/lib|/lib32|/lib64|/opt|/proc|/root|/run|/sbin|/srv|/sys|/tmp|/usr|/var|/var/lib)
        die "dangerous machine root path: $MACHINE_ROOT" ;;
esac

# Another machine root than the default one, before anything is changed. This is the machine's own setup only with the usual paths: a
# test's machine root is not the one of this machine's session 0.
UNIT_DROPINS=/etc/systemd/system
own_machine()
{
    [ "$SESSION0_ENABLE" = 1 ] && [ "${WEX_SYSRUN_ENABLE:-1}" != 0 ] && [ -d /run/systemd/system ] &&
        [ "${WEX_SYSRUN_DIR:-/usr/local/libexec/wineexplorer}" = /usr/local/libexec/wineexplorer ] &&
        [ "${WEX_SYSRUN_CONF:-/etc/wineexplorer/sysrun.conf}" = /etc/wineexplorer/sysrun.conf ]
}
# the machine root that session 0's unit has: that of setup's drop-in (machine_root_dropins, which wrote it), else the unit's own
unit_machine_root()
{
    local value
    value="$(sed -n 's/^Environment="WINEPREFIX=\(.*\)"$/\1/p' "$UNIT_DROPINS/wex-session0.service.d/machine-root.conf" 2>/dev/null | sed -e 's/\\\(.\)/\1/g' -e 's/%%/%/g')"
    printf '%s\n' "${value:-/var/lib/wineexplorer/machine}"
}
if own_machine; then
    # Nobody names a root (no sysrun.conf, or one that was cut off, has the key twice or can be written by others), and session 0 has
    # another one than the default: going on would leave the machine's files where they are and begin a new, empty machine.
    if ! wex_machine_root_named >/dev/null && [ "$(unit_machine_root)" != "$MACHINE_ROOT" ]; then
        die "/etc/wineexplorer/sysrun.conf does not say where the machine root is (it is missing, cut off or not protected). Session 0 has \
$(unit_machine_root), the default is $MACHINE_ROOT. Nothing was changed; run setup again with the right one, for example \
WEX_MACHINE_ROOT=$(unit_machine_root)"
    fi
    # A server that runs serves the old root's registry, and its clients are the sessions that are logged on.
    case "$(systemctl is-active wex-session0.service 2>/dev/null || true)" in
        active|activating|reloading|deactivating)
            served="$(systemctl show -p MainPID --value wex-session0.service 2>/dev/null || true)"
            served="$( { tr '\0' '\n' < "/proc/$served/environ" | sed -n 's/^WINEPREFIX=//p' | head -n 1; } 2>/dev/null || true)"
            served="${served:-$(unit_machine_root)}"
            [ "$served" = "$MACHINE_ROOT" ] || die "session 0 runs on the machine root $served, and this setup is for $MACHINE_ROOT. Nothing was \
changed; stop session 0 first (systemctl stop wex-session0.service) and run setup again" ;;
    esac
fi

# Metadata backups live outside the machine root: members of the machine group can write there,
# and rollback runs as root and trusts the backup.
BACKUP_ROOT="${WEX_BACKUP_DIR:-/var/lib/wineexplorer/backup}"
[ "$(realpath -m -- "$BACKUP_ROOT")" = "$BACKUP_ROOT" ] || die "backup directory is not a canonical path: $BACKUP_ROOT"
case "$BACKUP_ROOT/" in
    "$MACHINE_ROOT"/*) die "backup directory must be outside the machine root" ;;
esac
BACKUP_DIR="$BACKUP_ROOT/$(printf '%s' "$MACHINE_ROOT" | sha256sum | cut -c1-16)"
ACL_BACKUP="$BACKUP_DIR/acl"
STAT_BACKUP="$BACKUP_DIR/stat"

check_private_dir()
{
    [ -d "$1" ] && [ ! -L "$1" ] || die "not a plain directory: $1"
    [ "$(stat -c '%u' -- "$1")" = "0" ] || die "not owned by root: $1"
    [ $(( 0$(stat -c '%a' -- "$1") & 022 )) -eq 0 ] || die "group or other writable: $1"
}

if [ "$ACTION" = "apply" ] && ! getent group "$MACHINE_GROUP" >/dev/null 2>&1; then
    echo "Creating system group $MACHINE_GROUP..."
    groupadd --system "$MACHINE_GROUP"
fi
# The system group reads and writes the machine's hives, which hold what users may not read (SYSTEM's and the machine's
# keys and passwords, KNOWN_BUGS BXSRV-14), and everything else of the machine root. Session 0's account is the only one
# in it; a person in the group, as a member or as the primary group, would have all of that, so the setup stops.
if [ "$ACTION" = "apply" ]; then
    machine_gid="$(getent group "$MACHINE_GROUP" | cut -d: -f3)"
    group_others="$({ getent group | awk -F: -v gid="$machine_gid" '$3 == gid { print $4 }' | tr , '\n'
                      getent group "$MACHINE_GROUP" | cut -d: -f4 | tr , '\n'
                      getent passwd | awk -F: -v gid="$machine_gid" '$4 == gid { print $1 }'; } |
                    awk -v own="${WEX_SESSION0_USER:-wexsys}" '$0 != "" && $0 != own && !seen[$0]++' | tr '\n' ' ')"
    [ -z "$group_others" ] || die "only session 0's account may be in the group $MACHINE_GROUP, which can read the machine's \
secrets; take these accounts out of it first: ${group_others% }"
fi
if [ "$ACTION" = "apply" ]; then
    mkdir -p -- "$BACKUP_ROOT"
    install -d -m 0700 -o root -g root -- "$BACKUP_DIR"
fi
check_private_dir "$BACKUP_ROOT"
check_private_dir "$BACKUP_DIR"

# A path may only be touched when it is canonical and inside the machine root.
inside_machine_root()
{
    case "$1" in
        "$MACHINE_ROOT"|"$MACHINE_ROOT"/*) ;;
        *) return 1 ;;
    esac
    local parent
    parent="$(dirname -- "$1")"
    [ "$(realpath -e -- "$parent")" = "$parent" ]
}

if [ "$ACTION" = "rollback" ] || [ "$ACTION" = "--rollback" ]; then
    echo "=== Rolling back permissions and ACLs on machine root: $MACHINE_ROOT ==="
    [ -d "$MACHINE_ROOT" ] || die "machine root does not exist: $MACHINE_ROOT"
    [ -f "$STAT_BACKUP" ] || die "no metadata backup in $BACKUP_DIR; refusing to guess original ownership and modes"

    failed=0

    echo "Restoring ownership and mode bits from $STAT_BACKUP..."
    while read -r mode uid gid file; do
        [ -e "$file" ] || [ -L "$file" ] || continue
        if ! inside_machine_root "$file"; then
            echo "Error: backup entry outside the machine root: $file" >&2
            failed=1
            continue
        fi
        chown -h "$uid:$gid" "$file" || failed=1
        [ -L "$file" ] || chmod "$mode" "$file" || failed=1
    done < "$STAT_BACKUP"

    if [ -f "$ACL_BACKUP" ]; then
        command -v setfacl >/dev/null 2>&1 || die "setfacl is required to restore $ACL_BACKUP"
        echo "Restoring exact POSIX ACLs from $ACL_BACKUP..."
        block=""
        restore_acl_block()
        {
            [ -n "$block" ] || return 0
            local path="${block%%$'\n'*}"
            path="${path#\# file: }"
            if [ ! -e "$path" ]; then block=""; return 0; fi
            if [ "$(realpath -e -- "$path" 2>/dev/null)" != "$path" ] || ! inside_machine_root "$path"; then
                echo "Error: ACL backup entry outside the machine root or not canonical: $path" >&2
                failed=1
            else
                printf '%s' "$block" | setfacl --restore=- || failed=1
            fi
            block=""
        }
        while IFS= read -r line || [ -n "$line" ]; do
            if [ -z "$line" ]; then restore_acl_block; else block+="$line"$'\n'; fi
        done < "$ACL_BACKUP"
        restore_acl_block
    fi

    if [ "$failed" -ne 0 ]; then
        echo "=== Rollback FAILED; backups kept in $BACKUP_DIR ===" >&2
        exit 1
    fi
    rm -f -- "$ACL_BACKUP" "$STAT_BACKUP"
    echo "=== Rollback completed successfully ==="
    exit 0
fi

# Capture metadata before ANY change to the machine root (the first backup wins).
if [ -d "$MACHINE_ROOT" ] && [ ! -f "$STAT_BACKUP" ]; then
    echo "Capturing filesystem metadata before permission changes..."
    if [ -n "$(find "$MACHINE_ROOT" \( -name $'*\n*' -o -name '*\\*' \) -print -quit)" ]; then
        die "machine root contains file names with newline or backslash; cannot capture exact metadata"
    fi
    find "$MACHINE_ROOT" -exec stat -c "%a %u %g %n" {} + > "$STAT_BACKUP.tmp"
    wex_put_ready "$STAT_BACKUP.tmp" "$STAT_BACKUP"
    if command -v getfacl >/dev/null 2>&1; then
        echo "Capturing exact POSIX ACLs before permission changes..."
        getfacl -R -p "$MACHINE_ROOT" > "$ACL_BACKUP.tmp"
        wex_put_ready "$ACL_BACKUP.tmp" "$ACL_BACKUP"
    fi
fi
wex_put_clean "$BACKUP_DIR"
# (only for an update: in an installation there is nothing to go back to, and its failure screen shows the last line, which has to be the reason)
[ "$UPDATING" = 0 ] || trap 'echo "Setup failed; run \"$0 rollback\" to restore the captured metadata." >&2' ERR

echo "=== WineExplorer S2 Machine Root Setup ==="
echo "Machine root: $MACHINE_ROOT"
echo "Template prefix: $SKEL_PFX"
echo "Machine group: $MACHINE_GROUP"

ensure_machine_prefix_links()
{
    mkdir -p "$MACHINE_ROOT/dosdevices" "$MACHINE_ROOT/drive_c/users/root"
    ln -sfn ../drive_c "$MACHINE_ROOT/dosdevices/c:"
    ln -sfn / "$MACHINE_ROOT/dosdevices/z:"   # (replaces the link by a rename: there is always one)
    chown "root:$MACHINE_GROUP" "$MACHINE_ROOT"
}

# B313: a system installed from batch 1262 has folders in ProgramData that belong to wexsetup, the account the installation ran as,
# which is gone: a system number (below UID_MIN) that no account has. Everywhere else the permission pass below corrects that;
# in a folder open to users it leaves a strange owner alone, as a user's. No user can have made it: users' numbers begin at UID_MIN, and
# a deleted user's things keep theirs, so they still stop the setup below.
# Only what everybody may read and not everybody may write: for the pass root's things are setup's, with the tree's mode, so a private
# file would become readable and a folder opened to users closed. In closed folders the pass gives those to wexadmins with their mode.
# A file with a second name is left alone, since a user can move such a name about while this runs.
take_back_setup_files()
{
    local uid_min
    uid_min="$(awk '$1 == "UID_MIN" { print $2; exit }' /etc/login.defs 2>/dev/null)"
    [ -d "$MACHINE_ROOT/drive_c" ] || return 0
    find "$MACHINE_ROOT/drive_c" -xdev -uid "-${uid_min:-1000}" -nouser \
        \( -type l -o -perm -004 ! -perm -002 \( -type d -o -links 1 \) \) \
        -printf '  taken back from the installation (uid %U): %P\n' -exec chown -h "root:$MACHINE_GROUP" {} +
}

ensure_common_shell_dirs()
{
    take_back_setup_files
    # Every user may add to ProgramData (BWO-2). The folders in it that everybody trusts are made below, once; but an
    # administrator may have deleted one, and then the next user could take its name.
    local d
    for d in ProgramData ProgramData/Microsoft ProgramData/WineExplorer; do
        d="$MACHINE_ROOT/drive_c/$d"
        [ ! -L "$d" ] || die "$d is a symbolic link; every program trusts what is in it. Remove it and run the setup again"
        [ -d "$d" ] && [ -n "$(find "$MACHINE_ROOT/drive_c/ProgramData" -maxdepth 0 -perm -002)" ] || continue
        case "$(stat -c %U -- "$d")" in
            root|"${WEX_ADMINS_USER:-wexadmins}"|"$S0_WINE_ACCOUNT") ;;
            *) die "$d belongs to $(stat -c %U -- "$d"), and every program trusts what is in it. Look at it, move it away and run the setup again" ;;
        esac
    done
    mkdir -p "$MACHINE_ROOT/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/StartUp"
    mkdir -p "$MACHINE_ROOT/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Administrative Tools"
    mkdir -p "$MACHINE_ROOT/drive_c/ProgramData/Microsoft/Windows/Templates"
    # The machine's package folders (UWP): wexappx --all-users publishes there through session 0 but never makes them,
    # because made by session 0 they would belong to session 0's account, which could then change their permissions,
    # and wex-components refuses them ("Untrusted directory"). Made here, the permission pass below gives them to root.
    mkdir -p "$MACHINE_ROOT/drive_c/ProgramData/WineExplorer/appx-catalog"
    mkdir -p "$MACHINE_ROOT/drive_c/Program Files/WindowsApps"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Desktop"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Documents"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Favorites"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Music"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Pictures"
    mkdir -p "$MACHINE_ROOT/drive_c/users/Public/Videos"
    # The machine user.reg is the setup prefix's, so session 0's HKCU\Environment puts TEMP and TMP under the setup
    # account's profile. Without that directory no Wine program of the system group can make a temporary file:
    # ole32's StgCreateDocfile(NULL) fails with STG_E_INSUFFICIENTMEMORY, and msiexec (it opens a transacted copy of
    # the package) ends in its first action with 1627 and an empty log (KNOWN_BUGS B54).
    mkdir -p "$MACHINE_ROOT/drive_c/users/wexsetup/AppData/Local/Temp"
}

WINE_BIN="${WEX_WINE_BIN:-/usr/local/bin/wine}"
WINESERVER_BIN="${WEX_WINESERVER_BIN:-/usr/local/bin/wineserver}"

# KNOWN_BUGS B81: an update (the package postinst) changes the machine registry below (wineboot -u, the .reg imports, the
# elevation value). While session 0 runs, its server holds that hive: a second server of root's on the same root wrote
# the file behind it, session 0 merged the file once at most and then saved its own tree over the changes (measured:
# the update's EnablePrefetcher=3 was gone after session 0's next save). Root's own server also cannot open the
# machine keys at all once session 0 has given them their descriptors. So on a machine where session 0 runs, it is
# restarted first (it saves the hive when it stops, and runs the new Wine afterwards: an upgraded Wine client cannot
# talk to the old server) and every Wine step of the update runs as session 0's account, as a client of session 0,
# as component installs do (MachineWine in wex-components). Its changes are then in session 0's own tree, which saves
# them. Sessions that are logged in need a new logon after a Wine upgrade anyway.
S0_CLIENT=0
# B361: a machine whose session 0 does not run (its files were lost in a power cut) gets them back below, but its registry cannot be
# changed until then: setup runs once more at its end, through session 0
MACHINE_EXISTED=0
[ ! -d "$MACHINE_ROOT/drive_c/windows/system32" ] || MACHINE_EXISTED=1
S0_WINE_ACCOUNT="${WEX_SESSION0_USER:-wexsys}"
# BXSRV-28: updates before 2026-12-22 gave session 0's private files to root. Beside the hives and the two trees, a file or
# folder of root's that only its owner may use is session 0's: root keeps nothing private there, and the permission pass
# below leaves nobody else's thing private when it takes it. Done before session 0 starts again below, so that this start reads them.
give_back_session0_files()
{
    id "$S0_WINE_ACCOUNT" >/dev/null 2>&1 && [ -d "$MACHINE_ROOT" ] || return 0
    python3 -I - "$MACHINE_ROOT" "$S0_WINE_ACCOUNT" <<'GIVEBACK'
import os, pwd, stat, sys

root, uid = sys.argv[1], pwd.getpwnam(sys.argv[2]).pw_uid
rootfd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
for name in sorted(os.listdir(rootfd)):
    if name in ('system.reg', 'userdef.reg', 'user.reg', 'drive_c', 'pe_section_cache', 'dosdevices'):
        continue
    try:
        fd = os.open(name, os.O_PATH | os.O_NOFOLLOW, dir_fd=rootfd)   # what is looked at is what is changed
    except FileNotFoundError:   # session 0 may still run and rename its temporary files
        continue
    st = os.fstat(fd)
    private = not st.st_mode & 0o077 and (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode) and st.st_nlink == 1)
    if name == 'wexsd.key' and not (private and stat.S_ISREG(st.st_mode) and st.st_uid in (0, uid)):
        # the key of session 0's stored descriptors that somebody else made (a third account; a readable one; another
        # Wine's root server in a first wineboot) is no key of session 0's, which refuses it and would store nothing:
        # it goes, and session 0 makes its own at its next start
        if not stat.S_ISDIR(st.st_mode):
            os.unlink(name, dir_fd=rootfd)
            print('  removed (a key of stored descriptors that is not session 0\'s): %s' % ascii(name))
    elif st.st_uid == 0 and private:
        os.chown('/proc/self/fd/%d' % fd, uid, -1)
        print('  given back to %s: %s' % (sys.argv[2], ascii(name)))
    os.close(fd)
GIVEBACK
}
give_back_session0_files || die "session 0's private files could not be given back to $S0_WINE_ACCOUNT"
WEX_S0_RUN="${WEX_S0_RUN:-/usr/local/sbin/wex-s0-run}"

# The units that name the default machine root (a unit cannot ask wex_machine_root): session 0's server, and the path unit that waits for
# gpupdate's requests, which gpsvc writes in session 0's root. For another root each gets a drop-in; for the default one there is none.
machine_root_dropin()   # UNIT TEXT
{
    local file="$UNIT_DROPINS/$1.d/machine-root.conf"
    if [ "$MACHINE_ROOT" = /var/lib/wineexplorer/machine ]; then
        [ -e "$file" ] || return 0
        rm -f -- "$file"
    else
        [ ! -f "$file" ] || [ "$(cat -- "$file")" != "$2" ] || return 0
        install -d -m 0755 -- "${file%/*}"
        wex_put_output "$file" 0644 printf '%s\n' "$2" || die "$file was not written"
    fi
    systemctl daemon-reload
}
machine_root_dropins()
{
    # what is special in a unit: "%" everywhere, the backslash and the quote in a quoted value
    local root="${MACHINE_ROOT//%/%%}" quoted
    quoted="${root//\\/\\\\}"; quoted="${quoted//\"/\\\"}"
    machine_root_dropin wex-session0.service "[Unit]
RequiresMountsFor=\"$quoted\"
[Service]
Environment=\"WINEPREFIX=$quoted\""
    [ ! -f /lib/systemd/system/wex-gpupdate.path ] || machine_root_dropin wex-gpupdate.path "[Path]
PathChanged=
PathChanged=$root/drive_c/windows/system32/GroupPolicy/Refresh"
}
if own_machine; then machine_root_dropins; fi   # (before session 0 restarts below)

# Session 0 can be on its way up or down now: enabled by an installation that a power cut stopped, it starts beside the runner that goes on
# with it, and the start can take minutes. "Not active" would be read as "not there" below, and root's own server would open the registry that
# session 0 is about to hold (B81). So wait until it is one or the other. One that never gets there, starting again and again, is stopped:
# this setup can be the one that mends it, and starts it at its end.
session0_state() { systemctl is-active wex-session0.service 2>/dev/null || true; }
session0_settled()
{
    local tries=240
    if [ "$(session0_state)" = deactivating ]; then   # (first: a restart goes on to "activating")
        echo "Session 0 is stopping; waiting for it..."
        while [ "$(session0_state)" = deactivating ] && [ $((tries -= 1)) -gt 0 ]; do sleep 0.5; done
    fi
    case "$(session0_state)" in
        activating|reloading)
            echo "Session 0 is starting; waiting for it..."
            timeout 660 systemctl start wex-session0.service || true ;;   # (returns when that start is done, or has failed)
    esac
    case "$(session0_state)" in
        activating|reloading|deactivating)
            echo "Session 0 does not come up; it is stopped for this setup" >&2
            systemctl stop wex-session0.service || die "session 0 neither starts nor stops" ;;
    esac
}
if own_machine; then session0_settled; fi

# dpkg has put the new units in place, but systemd reads them again only at the end of this setup. The wineexplorer package is configured first,
# and its restart of session 0 would run the new server with the old unit's command, until the other package's run, or until the next start when
# the update is cut off between the two. So when systemd says that a unit has changed: one reload now.
session0_units_current()
{
    local unit
    for unit in wex-session0.service wex-session0-services.service; do
        [ "$(systemctl show -p NeedDaemonReload --value "$unit" 2>/dev/null)" = yes ] || continue
        systemctl daemon-reload
        return
    done
}

if [ -d "$MACHINE_ROOT/drive_c/windows/system32" ] && [ -d /run/systemd/system ] &&
   systemctl is-active --quiet wex-session0.service 2>/dev/null; then
    id "$S0_WINE_ACCOUNT" >/dev/null 2>&1 || die "session 0 runs, but its account $S0_WINE_ACCOUNT does not exist"
    session0_units_current
    echo "Restarting session 0 for the update; the machine registry is changed through it..."
    systemctl restart wex-session0.service || die "session 0 did not restart"
    systemctl start wex-session0-services.service || die "session 0's services did not start"
    S0_CLIENT=1
    # a home of its own for the account's Wine steps: caches (Mesa's shader cache, ...) must not land in the machine
    # root, whose owners the permission pass checks below
    S0_WINE_HOME="$(mktemp -d /tmp/wex-update-home.XXXXXX)"
    chown "$S0_WINE_ACCOUNT": "$S0_WINE_HOME"
    trap 'rm -rf "$S0_WINE_HOME"' EXIT
fi

# machine_wine [VAR=VALUE...] PROGRAM [ARGS...]: Wine on the machine root, through session 0 when it runs. Mono and Gecko are on, for the
# steps that install or use them, but never ask for a download (wex_wine_overrides)
MACHINE_OVERRIDES="$(wex_wine_overrides addons)"
machine_wine()
{
    local vars=()
    while [ $# -gt 0 ] && [[ "$1" == *=* ]]; do vars+=("$1"); shift; done
    if [ "$S0_CLIENT" = 1 ]; then
        # B241: through root's wex-s0-run (session 0 serves no program that connects to its master socket on its own);
        # the account is sysrun.conf's session0_user, the temporary home and the variables as before
        "$WEX_S0_RUN" --prefix "$MACHINE_ROOT" --home "$S0_WINE_HOME" --wine "$WINE_BIN" --path /usr/local/bin:/usr/bin:/bin \
            LANG=C.UTF-8 WINEDEBUG=-all "WINEDLLOVERRIDES=$MACHINE_OVERRIDES" "${vars[@]}" "$@"
    else
        env WINEPREFIX="$MACHINE_ROOT" "WINEDLLOVERRIDES=$MACHINE_OVERRIDES" "${vars[@]}" "$WINE_BIN" "$@"
    fi
}

# machine_wine_wait: until the Wine steps are done (root's own server ends; session 0's never does, its clients have)
machine_wine_wait()
{
    [ "$S0_CLIENT" = 1 ] || WINEPREFIX="$MACHINE_ROOT" "$WINESERVER_BIN" -w
}

# 1. Initialize or update machine root
if [ ! -d "$MACHINE_ROOT/drive_c/windows/system32" ]; then
    if [ -d "$SKEL_PFX/drive_c/windows" ] && [ ! -L "$SKEL_PFX/drive_c/windows" ]; then
        echo "Promoting existing prefix $SKEL_PFX into machine root $MACHINE_ROOT..."
        # The windows folder goes last: as long as it is not there this whole part is done again (a power cut, OS-138), and once it is
        # there the rest is too, the registry above all. What an earlier try has moved already is kept.
        # What is copied loses its source only after the copy is on the disk ("sync -f" below): the removal and the new names could reach it
        # seconds before the contents, and a power cut would leave empty files here and nothing there.
        copied=()
        same_disk() { [ "$(stat -c %d -- "$SKEL_PFX/drive_c")" = "$(stat -c %d -- "$MACHINE_ROOT/drive_c")" ]; }
        promote_dir()   # a folder of drive_c: renamed when it can be, else copied
        {
            local from="$SKEL_PFX/drive_c/$1" to="$MACHINE_ROOT/drive_c/$1"
            [ -d "$from" ] && [ ! -L "$from" ] || return 0
            if [ ! -e "$to" ] && same_disk; then
                mv -T "$from" "$to"
            else
                mkdir -p "$to"
                cp -a "$from"/. "$to/"
                copied+=("$from")
            fi
        }
        ensure_machine_prefix_links
        promote_dir "Program Files"
        promote_dir "Program Files (x86)"
        ensure_common_shell_dirs
        for dir in ProgramData users/Public; do
            promote_dir "$dir"
            # the template belongs to wexsetup, which goes when the installation ends; nobody else has been here yet (B313)
            chown -hR "root:$MACHINE_GROUP" "$MACHINE_ROOT/drive_c/$dir"
        done
        [ ! -f "$SKEL_PFX/system.reg" ] || cp "$SKEL_PFX/system.reg" "$MACHINE_ROOT/"
        [ ! -f "$SKEL_PFX/userdef.reg" ] || cp "$SKEL_PFX/userdef.reg" "$MACHINE_ROOT/"
        [ ! -f "$SKEL_PFX/user.reg" ] || cp "$SKEL_PFX/user.reg" "$MACHINE_ROOT/"
        [ ! -f "$SKEL_PFX/.update-timestamp" ] || cp "$SKEL_PFX/.update-timestamp" "$MACHINE_ROOT/"
        windows="$SKEL_PFX/drive_c/windows"
        if ! same_disk; then
            # (between two file systems mv copies: under another name first)
            rm -rf "$MACHINE_ROOT/drive_c/.wex-windows"
            cp -a "$windows" "$MACHINE_ROOT/drive_c/.wex-windows"
            windows="$MACHINE_ROOT/drive_c/.wex-windows"
        fi
        sync -f -- "$MACHINE_ROOT"
        # (before the windows folder is there: from then on this part is not done again, and the links below need these names)
        for dir in "${copied[@]}"; do rm -rf --one-file-system -- "$dir"; done
        mv -T "$windows" "$MACHINE_ROOT/drive_c/windows"
        rm -rf "${SKEL_PFX:?}/drive_c/windows"
    else
        echo "Bootstrapping machine root at $MACHINE_ROOT..."
        # never wipe an existing machine root: it holds the programs installed for all users
        if [ -e "$MACHINE_ROOT" ] && [ -n "$(ls -A "$MACHINE_ROOT" 2>/dev/null)" ]; then
            echo "$MACHINE_ROOT exists but has no drive_c/windows/system32; refusing to replace it" >&2
            exit 1
        fi

        if [ "${WEX_SKIP_WINEBOOT:-0}" != "1" ]; then
            WINELINKFAKEDLLS=1 WINEDLLOVERRIDES="$(wex_wine_overrides quiet)" WINEDEBUG=-all \
                WINEPREFIX="$MACHINE_ROOT" "$WINE_BIN" wineboot.exe -i
            WINEPREFIX="$MACHINE_ROOT" "$WINESERVER_BIN" -w
        fi
        ensure_common_shell_dirs
    fi
else
    echo "Updating existing machine root at $MACHINE_ROOT..."
    ensure_machine_prefix_links
    if [ "${WEX_SKIP_WINEBOOT:-0}" != "1" ]; then
        wex_drop_empty_programs "$MACHINE_ROOT/drive_c"
        machine_wine WINELINKFAKEDLLS=1 "WINEDLLOVERRIDES=$(wex_wine_overrides quiet)" WINEDEBUG=-all \
            wineboot.exe -u
        machine_wine_wait
    fi
    ensure_common_shell_dirs
fi

# Wine Gecko (KNOWN_BUGS B111). Wine installs Mono when the prefix is made, but Gecko only when mshtml is first used, from
# the MSI the package ships in /usr/local/share/wine/gecko. That first use is a standard user's (Internet Explorer), who
# cannot install a per-machine package ("This installation package could not be opened"). mshtml's DllInstall installs
# it here instead, both architectures; it does nothing when Gecko is already installed.
if [ "${WEX_SKIP_WINEBOOT:-0}" != "1" ]; then
    machine_wine regsvr32.exe /s /n /i mshtml.dll || echo "warning: Wine Gecko (64-bit) was not installed" >&2
    machine_wine 'C:\windows\syswow64\regsvr32.exe' /s /n /i mshtml.dll ||
        echo "warning: Wine Gecko (32-bit) was not installed" >&2
    machine_wine_wait
fi

# A file of the machine root, whole (B361), when it is not there yet or differs. The system group can write to the folders there: the
# new file is made in setup's own folder beside the machine root. It is root's, and nobody else can write it: a folder on the way can be
# a link to somewhere else. In the machine root the permission pass below gives it its owner and mode.
put_machine_file()   # SOURCE DEST
{
    # (only a plain file is compared: anything else that lies there is replaced, not opened)
    if [ -f "$2" ] && [ ! -L "$2" ] && cmp -s -- "$1" "$2"; then return 0; fi
    WEX_PUT_STAGE="$BACKUP_DIR" wex_put_file "$1" "$2" 0644 root:root ||
        echo "Warning: not written: $2" >&2
}

# Install themes into machine root
THEME_DATA_DIR="${WEX_THEME_DATA_DIR:-/usr/local/share/wineexplorer/themes}"
if [ -d "$THEME_DATA_DIR" ]; then
    mkdir -p "$MACHINE_ROOT/drive_c/windows/Resources/Themes"
    for theme_file in "$THEME_DATA_DIR/"*.theme; do
        [ -f "$theme_file" ] || continue
        put_machine_file "$theme_file" "$MACHINE_ROOT/drive_c/windows/Resources/Themes/${theme_file##*/}"
    done
    for theme_dir in "$THEME_DATA_DIR/"*/; do
        [ -d "$theme_dir" ] || continue
        tname="$(basename "$theme_dir")"
        tdest="$MACHINE_ROOT/drive_c/windows/Resources/Themes/$tname"
        while IFS= read -r -d '' theme_file; do
            mkdir -p "$tdest/$(dirname -- "$theme_file")"
            put_machine_file "$theme_dir$theme_file" "$tdest/$theme_file"
        done < <(cd "$theme_dir" && find . -type f -printf '%P\0')
        # remove the copy nested by earlier --update runs
        [ -e "$theme_dir$tname" ] || rm -rf "$tdest/$tname"
    done
fi

# On developer machines a local genuine Luna (WEX_LOCAL_LUNA, never shipped) overrides the open style
if [ -n "${WEX_LOCAL_LUNA:-}" ] && [ -f "$WEX_LOCAL_LUNA" ]; then
    mkdir -p "$MACHINE_ROOT/drive_c/windows/Resources/Themes/Luna"
    cp -f "$WEX_LOCAL_LUNA" "$MACHINE_ROOT/drive_c/windows/Resources/Themes/Luna/Luna.msstyles" 2>/dev/null || true
fi

# Reapply our own font mappings on every update, without changing Wine's Tahoma.
FONT_RES_DIR="${WEX_FONT_RES_DIR:-/usr/local/share/wineexplorer/fonts}"
if [ ! -d "$FONT_RES_DIR" ]; then
    FONT_RES_DIR="$(dirname "${BASH_SOURCE[0]}")/../src/resources/fonts"
fi
[ -f "$FONT_RES_DIR/font-substitutes.reg" ] && [ -f "$FONT_RES_DIR/font-links.txt" ] || {
    echo "Required open font resources missing: $FONT_RES_DIR" >&2
    exit 1
}
if [ "${WEX_SKIP_WINEBOOT:-0}" != "1" ]; then
    machine_wine regedit.exe /S "$FONT_RES_DIR/font-substitutes.reg"
    machine_wine_wait
fi
mkdir -p "$MACHINE_ROOT/drive_c/windows/Fonts"
while read -r font_name font_target; do
    [[ -n "$font_name" && "$font_name" != \#* ]] || continue
    [[ "$font_name" != */* && "$font_target" == /* ]] || { echo "Invalid font mapping" >&2; exit 1; }
    if [ -f "$font_target" ]; then
        if [ ! -f "$MACHINE_ROOT/drive_c/windows/Fonts/$font_name" ] || [ -L "$MACHINE_ROOT/drive_c/windows/Fonts/$font_name" ]; then
            ln -sfn "$font_target" "$MACHINE_ROOT/drive_c/windows/Fonts/$font_name"
        fi
    else
        echo "Missing open font target (skipped): $font_target" >&2
    fi
done < "$FONT_RES_DIR/font-links.txt"
# Linux's fonts have names in C:\windows\Fonts through these links (win32u, get_external_font_path()): sandboxes let a
# program read fonts only there. The names begin with a dot, so they are hidden.
for font_dir in share:/usr/share/fonts local:/usr/local/share/fonts texmf:/usr/share/texmf/fonts wine:/usr/local/share/wine/fonts; do
    ln -sfn "${font_dir#*:}" "$MACHINE_ROOT/drive_c/windows/Fonts/.${font_dir%%:*}"
done
# C:\Windows\Prefetch shows the .pf files wexprefetchd writes (read-only for users), and the XP value that says
# the prefetcher is on is set (3 = applications and boot).
PREFETCH_DIR="${WEX_PREFETCH_DIR:-/var/cache/wineexplorer/prefetch}"
mkdir -p "$PREFETCH_DIR" 2>/dev/null || true
if [ ! -e "$MACHINE_ROOT/drive_c/windows/Prefetch" ] || [ -L "$MACHINE_ROOT/drive_c/windows/Prefetch" ]; then
    ln -sfn "$PREFETCH_DIR" "$MACHINE_ROOT/drive_c/windows/Prefetch"
fi
if [ "${WEX_SKIP_WINEBOOT:-0}" != "1" ]; then
    MACHINE_DEFAULTS_REG="$(mktemp)"
    cat > "$MACHINE_DEFAULTS_REG" <<'MACHINEREG'
Windows Registry Editor Version 5.00

[HKEY_LOCAL_MACHINE\System\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters]
"EnablePrefetcher"=dword:00000003

[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\App Paths\wordpad.exe]
@="C:\\Program Files\\Windows NT\\Accessories\\wordpad.exe"

[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\App Paths\write.exe]
@="C:\\Program Files\\Windows NT\\Accessories\\wordpad.exe"
MACHINEREG
    chmod 644 "$MACHINE_DEFAULTS_REG"   # session 0's account reads it (it holds nothing secret)
    machine_wine regedit.exe /S "$MACHINE_DEFAULTS_REG"
    machine_wine_wait
    rm -f "$MACHINE_DEFAULTS_REG"
fi
for entry in "wex-components:Windows Components" "wex-pc-report:Computer Report"; do
    [ ! -f "/usr/share/applications/${entry%%:*}.desktop" ] || put_machine_file "/usr/share/applications/${entry%%:*}.desktop" \
        "$MACHINE_ROOT/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Administrative Tools/${entry#*:}.desktop"
done

# 2. Ensure ownership, permissions and POSIX default ACLs on machine root. This also migrates an existing
# root:sudo machine root (setup --update): everything below the root is made root:$MACHINE_GROUP, files that a
# desktop administrator created or owns included, and every extended ACL entry (g:sudo:rwX, user entries) is
# dropped before the entries for $MACHINE_GROUP are set. Running it again changes nothing.
# Result: root:$MACHINE_GROUP, setgid 2775 on dirs, 664 on regular files, 775 on .exe/.dll, 660 on the three hives
# (users may not read them: HKLM and session 0's HKCU hold keys and passwords, KNOWN_BUGS BXSRV-14; session 0 saves them
# with the same mode), and default ACL
# g:$MACHINE_GROUP:rwX so files created with the effective group $MACHINE_GROUP (wex-sysrun) stay group-writable
# regardless of the umask. No desktop user is in $MACHINE_GROUP, so desktop users cannot write the machine root.
OLD_GROUP="$(stat -c '%G' -- "$MACHINE_ROOT")"
if [ "$OLD_GROUP" != "$MACHINE_GROUP" ]; then
    echo "Migrating machine root from group $OLD_GROUP to $MACHINE_GROUP..."
fi
# The hives are edited below (sed, the elevation value) and their permissions set by root: a link in their place (a
# member of the system group can write the top of the machine root) is refused, so that root never writes or changes
# the file it points to.
for f in system.reg userdef.reg user.reg; do
    [ ! -L "$MACHINE_ROOT/$f" ] || die "$MACHINE_ROOT/$f is a symbolic link"
done
if [ -f "$MACHINE_ROOT/system.reg" ]; then
    # (an old migration of root's profile path: only while no server holds the hive, B81; session 0 machines are newer)
    [ "$S0_CLIENT" = 1 ] ||
        WEX_PUT_STAGE="$BACKUP_DIR" wex_put_output "$MACHINE_ROOT/system.reg" 0660 \
            sed 's/\\\\users\\\\root\\\\Favorites/\\\\users\\\\Public\\\\Favorites/g' "$MACHINE_ROOT/system.reg" ||
        die "$MACHINE_ROOT/system.reg was not written"
    # Enforced elevation: the helper's name in the machine hive is the switch (the servers and ntdll read
    # HKLM\Software\Wine\Elevation, value Helper). The hive file is written only while no server has it: at
    # the first setup none runs yet; later, session 0 holds it and the value is set through session 0 instead.
    if [ "$ELEVATION_ENABLE" = 1 ] && ! grep -q '^\[Software\\\\Wine\\\\Elevation\]' "$MACHINE_ROOT/system.reg"; then
        if [ "$S0_CLIENT" = 1 ]; then
            # B81: through session 0, which holds the hive
            machine_wine reg.exe add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ \
                /d 'C:\windows\system32\consent.exe' /f > /dev/null || die "the elevation value was not set through session 0"
            # B84, B115: session 0 reads the switch when it starts (a boot setting, as EnableLUA on Windows): it
            # restarts once more to enforce it; sessions take it at their next logon
            echo "Restarting session 0 so that elevation is enforced..."
            systemctl restart wex-session0.service || die "session 0 did not restart"
            systemctl start wex-session0-services.service || die "session 0's services did not start"
        elif pgrep -f 'wineserver --session0' >/dev/null 2>&1; then
            echo "NOTE: session 0 is running; set HKLM\\Software\\Wine\\Elevation\\Helper through it, then restart session 0, to enforce elevation" >&2
        else
            # (whole: a section without its value would count as done the next time)
            WEX_PUT_STAGE="$BACKUP_DIR" wex_put_output "$MACHINE_ROOT/system.reg" 0660 \
                cat -- "$MACHINE_ROOT/system.reg" - <<'ELEVATION_EOF' || die "$MACHINE_ROOT/system.reg was not written"

[Software\\Wine\\Elevation]
"Helper"="C:\\windows\\system32\\consent.exe"
ELEVATION_EOF
        fi
    fi
fi
# Root changes owner, mode and ACL of every file below. Users can write parts of the tree while this runs (the shared
# folders are world-writable, the rest is the system group's), so every change is made on a file descriptor opened
# without following links, in directories opened the same way (os.fwalk): a name swapped for a symbolic link between
# a check and a change cannot send root's change to the link's target (the earlier find/setfacl passes could), and
# names are taken as they are (spaces, newlines).
# chown, chmod and ACLs act on the inode, so a second name (hard link) of a file outside the machine root would hand
# that file to root:$MACHINE_GROUP: every name of a file that has a name outside goes (in drive_c and pe_section_cache;
# such a name anywhere else refuses the setup before anything is changed). Files whose names are all inside are left
# as they are. A name added while a file is changed undoes that file's change and stops the setup.
# fs.protected_hardlinks (Debian's default) keeps users from linking files they cannot write; with it off the setup
# only warns.
# The shared document folders (Shared Documents, Music, Video and Pictures of Windows XP) are every user's to
# write, and a user's files there are that user's to delete: world-writable with the sticky bit, like /tmp.
# C:\ProgramData is open in the same way, as on Windows (BWO-2): every user's programs may add files and folders, and
# only their maker or an elevated program removes them. The server makes an elevated program's folders in it alike, unless
# they get a descriptor. So what everybody trusts there lies in a folder that is made here, before any user can take
# its name, and that is closed: Microsoft and WineExplorer (ensure_common_shell_dirs).
# C:\users\Public itself and the common desktop and favourites stay machine state, as on XP, where only
# administrators change what every user sees. The folders' XP names are set here (desktop.ini, created only where none
# exists, never through a link), because a user's shell cannot be relied on to write them at first logon (they are
# shell32 strings; the shell looks for the same value and leaves an existing one alone).
# Below drive_c everything belongs to admins_user, the account of what elevated programs make (BXSRV-25): so an elevated
# program may set the times of what setup made, and clean the shared folders. What it made itself, or locked, keeps its
# mode; what a user made in a folder open to users stays that user's.
# user.reg is session 0's own HKCU (the system account's settings, such as its Windows version): session 0 runs as
# the system group and saves it like the machine hives. Read-only, the server dropped every change at the next
# save (B19).
# Beside the hives and the two trees, what session 0's account owns stays its own, a folder with all that is in it: its
# session ids, the key of its stored descriptors, and whatever it keeps there later. Given to root, it could not read
# them after its next start, gave out no session ids, and nobody could log on after a package update (BXSRV-28;
# give_back_session0_files above repairs a machine that has them as root's). A private file or folder there of anybody
# else becomes root's and readable: still private, it would look like one of session 0's at the next update, which would
# then trust what somebody else wrote and knows (the key of its stored descriptors; readable, it is refused).
[ "$(cat /proc/sys/fs/protected_hardlinks 2>/dev/null || echo 1)" = 1 ] ||
    echo "Warning: fs.protected_hardlinks is off; users can plant links to any file in the shared folders" >&2
ADMINS_USER=
if [ "${WEX_SYSRUN_ENABLE:-1}" != 0 ]; then
    # The account of what elevated programs make in the machine root. Nobody logs on as it and it is in no group
    # but its own; it must be in /etc/passwd itself (the launcher and the servers read no other source).
    ADMINS_USER="${WEX_ADMINS_USER:-wexadmins}"
    case "$ADMINS_USER" in ''|root|*[!A-Za-z0-9_.-]*|-*) die "invalid account name for elevated programs' files: $ADMINS_USER" ;; esac
    if ! grep -q "^${ADMINS_USER//./\\.}:" /etc/passwd; then
        echo "Creating system account $ADMINS_USER..."
        useradd --system --user-group --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin "$ADMINS_USER"
    fi
    admins_uid="$(awk -F: -v name="$ADMINS_USER" '$1 == name { print $3; exit }' /etc/passwd)"
    [ -n "$admins_uid" ] && [ "$admins_uid" != 0 ] || die "the account $ADMINS_USER is not usable"
    # an account of that name that was there before may be a person's
    case "$(awk -F: -v name="$ADMINS_USER" '$1 == name { print $7; exit }' /etc/passwd)" in
        */nologin|*/false) ;;
        *) die "the account $ADMINS_USER has a login shell: it is somebody's account, not the system's" ;;
    esac
    uid_min="$(awk '$1 == "UID_MIN" { print $2; exit }' /etc/login.defs 2>/dev/null)"
    [ "$admins_uid" -lt "${uid_min:-1000}" ] || die "the account $ADMINS_USER ($admins_uid) is not a system account"
    [ "$(awk -F: -v uid="$admins_uid" '$3 == uid' /etc/passwd | wc -l)" = 1 ] ||
        die "another account has the user id of $ADMINS_USER ($admins_uid)"
fi
echo "Applying permissions and default ACLs to machine root (root:$MACHINE_GROUP, mode 2775, default ACL g:$MACHINE_GROUP:rwX)..."
python3 -I - "$MACHINE_ROOT" "$MACHINE_GROUP" "${WEX_SESSION0_USER:-wexsys}" "$ADMINS_USER" <<'FIXPERMS' || die "the permissions of the machine root were not set"
import ctypes, errno, grp, os, pwd, stat, struct, sys

root, group, session0, admins = sys.argv[1:5]
GID = grp.getgrnam(group).gr_gid
try:
    S0UID = pwd.getpwnam(session0).pw_uid
except KeyError:
    S0UID = 0       # the first setup: the account comes later, and there are no such files yet
ADMINS = pwd.getpwnam(admins).pw_uid if admins else 0
HIVES = ('system.reg', 'userdef.reg', 'user.reg')
TREES = ('drive_c', 'pe_section_cache')
SHARED = {'drive_c/users/Public/' + name: rid for name, rid in
          (('Documents', 21785), ('Music', 29059), ('Videos', 29060), ('Pictures', 29061))}
OPEN = set(SHARED) | {'drive_c/ProgramData'}     # every user adds, only an entry's owner removes: 1777
ACCESS, DEFAULT = 'system.posix_acl_access', 'system.posix_acl_default'
UNDEFINED = 0xFFFFFFFF
acl_ok = True
inside = {}
outside = set()     # files that had a name outside before anything was changed: every name inside goes, not only the first
libc = ctypes.CDLL(None, use_errno=True)


def show(rel):
    path = os.path.join(root, rel) if rel != '.' else root
    return path if path.isprintable() and path == path.strip() else ascii(path)


def die(message):
    print('Error: ' + message, file=sys.stderr)
    sys.exit(1)


def acl(entries):
    # POSIX ACL xattr: version 2, then (tag, permissions, id) sorted by tag (USER_OBJ 1, GROUP_OBJ 4, GROUP 8, MASK 16,
    # OTHER 32)
    return struct.pack('<I', 2) + b''.join(struct.pack('<HHI', *entry) for entry in sorted(entries))


def access_acl(mode, named):
    group_bits = (mode >> 3) & 7
    return acl([(1, (mode >> 6) & 7, UNDEFINED), (4, group_bits, UNDEFINED), (8, named, GID),
                (16, group_bits | named, UNDEFINED), (32, mode & 7, UNDEFINED)])


DEFAULT_ACL = acl([(1, 7, UNDEFINED), (4, 7, UNDEFINED), (8, 7, GID), (16, 7, UNDEFINED), (32, 5, UNDEFINED)])


def drop_stored_descriptor(path):
    # B369 step 3 (docs/STORED_FILE_DESCRIPTORS.md): a stored descriptor is bound to the owner and the mode it was
    # written for. One planted for the owner or mode that this pass is about to give (somebody who could write the file
    # before) would become valid, and a user's server trusts session 0's files by ownership: the pass removes it wherever
    # it changes an owner, a mode or the access ACL
    try:
        os.removexattr(path, 'user.WINESD')
    except OSError as error:
        if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
            raise


def access_acl_of(path):
    # the access ACL (who may write the inode besides owner and group), None without one
    try:
        return os.getxattr(path, ACCESS)
    except OSError as error:
        if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
            raise
        return None


def strip(path, directory):
    for name in (ACCESS, DEFAULT) if directory else (ACCESS,):
        try:
            os.removexattr(path, name)
        except OSError as error:
            if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
                raise


def set_acl(path, data, name=ACCESS):
    global acl_ok
    if not acl_ok:
        return
    try:
        os.setxattr(path, name, data)
    except OSError as error:
        if error.errno != errno.EOPNOTSUPP:
            raise
        acl_ok = False
        print('Warning: the file system of the machine root has no POSIX ACLs', file=sys.stderr)


def in_tree(st, dirfd, name, rel):
    """What the pass does with a thing below drive_c (docs/ELEVATED_FILE_OWNERSHIP.md, C7): None: nothing, it stays its
    owner's; False: it gets the tree's owner and keeps its mode; True: the owner, and the mode and ACL of the tree."""
    private = not st.st_mode & 0o004
    if st.st_uid == ADMINS and ADMINS:
        return False                    # an elevated program's, or an earlier pass's: the mode is what somebody chose
    if S0UID and st.st_uid == S0UID and (private or (rel + '/').startswith('drive_c/windows/system32/config/')):
        return None                     # session 0's own, with its stored descriptor
    if S0UID and st.st_uid == S0UID and stat.S_ISDIR(st.st_mode) and st.st_mode & 0o002:
        return False                    # a folder that a service opened to users stays open
    if (st.st_uid == 0 and private and st.st_mode & 0o070 == 0o070 and rel.count('/') == 2 and
            rel.startswith('drive_c/users/') and rel != 'drive_c/users/Public'):
        return False                    # an account's folder stays closed to others (B304, wex-register-profiles.sh)
    if st.st_uid == 0:
        return True                     # setup's own, whatever root's umask was
    if st.st_uid not in (0, S0UID):     # a desktop user's
        parent = os.stat('..' if name == '.' else '.', dir_fd=dirfd)
        if parent.st_mode & 0o002:
            return None                 # in a folder open to users what somebody made stays theirs (BXSRV-27)
    return not private and not (stat.S_ISREG(st.st_mode) and st.st_mode & 0o002)


def fix(dirfd, name, rel, kind):
    """kind: root, hive, dir, file, private (owner, mode, ACL), chown (owner only) or top (the same, but not what is
    session 0's account's)."""
    fd = os.open(name, os.O_PATH | os.O_NOFOLLOW, dir_fd=dirfd)
    st = acl_before = None
    try:
        st = os.fstat(fd)
        if stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode):
            acl_before = access_acl_of('/proc/self/fd/%d' % fd)
        if stat.S_ISLNK(st.st_mode):
            # the link itself (as chown -h did; never its target): fchownat(fd, "", AT_EMPTY_PATH). In a folder open to
            # users a user's link stays its maker's, and one of ours belongs to the folder's owner: with
            # fs.protected_symlinks nobody else's is followed in a sticky folder
            link_owner = 0
            if ADMINS and rel.startswith('drive_c/') and os.stat('.', dir_fd=dirfd).st_mode & 0o002:
                if st.st_uid not in (0, ADMINS, S0UID):
                    return
                link_owner = ADMINS
            if kind != 'hive' and libc.fchownat(fd, b'', link_owner, GID, 0x1000) != 0:
                error = ctypes.get_errno()
                raise OSError(error, os.strerror(error), show(rel))
            return
        # The descriptor's magic link: chown, chmod and the xattr calls act on the opened inode, whatever the name is now.
        path = '/proc/self/fd/%d' % fd
        regular, directory = stat.S_ISREG(st.st_mode), stat.S_ISDIR(st.st_mode)
        if regular and kind == 'file' and rel not in OPEN and in_tree(st, dirfd, name, rel) is None:
            return                      # nothing is changed on it, so its other names do not matter
        key = (st.st_dev, st.st_ino)
        if regular and st.st_nlink > 1 and (key in outside or inside.get(key, 0) < st.st_nlink):
            if kind == 'hive' or rel.split('/')[0] not in TREES:
                die(show(rel) + ' has a name outside the machine root')
            os.unlink(name, dir_fd=dirfd)
            print('  removed (a second name of a file outside the machine root): ' + show(rel))
            return
        if kind == 'top' and S0UID and st.st_uid == S0UID:
            return
        if kind == 'top' and (regular or directory) and st.st_uid != 0 and not st.st_mode & 0o077:
            os.chown(path, 0, GID)
            os.chmod(path, stat.S_IMODE(st.st_mode) | (0o055 if directory else 0o044))
            print('  taken from uid %d and made readable (private, beside the hives): %s' % (st.st_uid, show(rel)))
            return
        if kind in ('chown', 'top') or not (regular or directory):
            os.chown(path, 0, GID)
            return
        owner = 0
        if kind in ('dir', 'file'):
            standard = True if rel in OPEN else in_tree(st, dirfd, name, rel)
            if standard is None:
                return
            owner = ADMINS
            if not standard:
                if st.st_uid != owner or st.st_gid != GID:
                    os.chown(path, owner, GID)
                if regular and st.st_mode & 0o6000:
                    os.chmod(path, stat.S_IMODE(st.st_mode) & 0o777)
                return
        elif kind == 'private' and S0UID and st.st_uid == S0UID:
            owner = S0UID
        if directory:
            mode = 0o1777 if rel in OPEN else 0o2775
            named = 7
        elif kind == 'hive':
            # no access for others: a user reads the machine's registry through the servers, which check it
            mode, named = 0o660, 6
        elif kind == 'private':
            # the event logs (docs/EVENTLOG_DESIGN.md, "Storage"): session 0's service writes them through the system
            # group; no desktop user reads them directly
            mode, named = 0o660, 6
        else:
            mode = 0o775 if name.lower().endswith(('.exe', '.dll')) else 0o664
            named = 7 if mode & 0o111 else 6
        strip(path, directory)
        os.chown(path, owner, GID)
        os.chmod(path, mode)
        set_acl(path, access_acl(mode, named))
        if directory:
            set_acl(path, DEFAULT_ACL, DEFAULT)
        if regular and os.fstat(fd).st_nlink > st.st_nlink:
            os.chown(path, st.st_uid, st.st_gid)
            os.chmod(path, stat.S_IMODE(st.st_mode))
            strip(path, False)
            die(show(rel) + ' got another name while its permissions were set; run the setup again')
    finally:
        try:
            if st is not None and (stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode)):
                now = os.fstat(fd)
                # an ACL that alone let somebody else write (strip, set_acl) counts as an owner or mode does
                if ((now.st_uid, now.st_gid, stat.S_IMODE(now.st_mode)) != (st.st_uid, st.st_gid, stat.S_IMODE(st.st_mode)) or
                        access_acl_of('/proc/self/fd/%d' % fd) != acl_before):
                    drop_stored_descriptor('/proc/self/fd/%d' % fd)
        finally:
            os.close(fd)


def desktop_ini(dirfd, rel):
    text = '[.ShellClassInfo]\r\nLocalizedResourceName=@%%SystemRoot%%\\system32\\shell32.dll,-%d\r\n' % SHARED[rel]
    try:
        fd = os.open('desktop.ini', os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o664, dir_fd=dirfd)
    except FileExistsError:
        return
    try:
        os.write(fd, text.encode('ascii'))
    finally:
        os.close(fd)
    fix(dirfd, 'desktop.ini', rel + '/desktop.ini', 'file')


rootfd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
# Pass 1, nothing changed: count the names inside of every file with more than one, refuse what cannot be removed.
multiple = []
for dirpath, dirnames, filenames, dirfd in os.fwalk('.', dir_fd=rootfd):
    if dirpath == '.' and 'shared' in dirnames:
        dirnames.remove('shared')       # what is in it is the users' own
    for name in filenames:
        st = os.stat(name, dir_fd=dirfd, follow_symlinks=False)
        if stat.S_ISREG(st.st_mode) and st.st_nlink > 1:
            key = (st.st_dev, st.st_ino)
            inside[key] = inside.get(key, 0) + 1
            multiple.append((os.path.normpath(os.path.join(dirpath, name)), key, st.st_nlink))
for rel, key, links in multiple:
    if inside[key] < links:
        outside.add(key)
    if inside[key] < links and (rel.split('/')[0] not in TREES or '/' not in rel):
        die(show(rel) + ' has a name outside the machine root')
for hive in HIVES:
    try:
        st = os.stat(hive, dir_fd=rootfd, follow_symlinks=False)
    except FileNotFoundError:
        continue
    if not stat.S_ISREG(st.st_mode):
        die(show(hive) + ' is not a regular file')
# Pass 2: the changes.
fix(rootfd, '.', '.', 'root')
for name in sorted(os.listdir(rootfd)):
    try:
        st = os.stat(name, dir_fd=rootfd, follow_symlinks=False)
    except FileNotFoundError:   # session 0 runs and renames its temporary files
        continue
    if stat.S_ISLNK(st.st_mode) or name == 'shared':    # (that one: shared_drive_c)
        continue
    if name in HIVES:
        fix(rootfd, name, name, 'hive')
    elif name in TREES and stat.S_ISDIR(st.st_mode):
        full = name == 'drive_c'
        for dirpath, dirnames, filenames, dirfd in os.fwalk(name, dir_fd=rootfd):
            rel = os.path.normpath(dirpath)
            fix(dirfd, '.', rel, 'dir' if full else 'chown')
            if full and rel not in OPEN and os.fstat(dirfd).st_uid not in (0, ADMINS, S0UID):
                dirnames[:] = []    # a user's own folder in an open one: not entered
                continue
            if full and rel in SHARED:
                desktop_ini(dirfd, rel)
            for entry in dirnames:
                # a link to a directory is listed with the directories and not entered: its owner only
                if stat.S_ISLNK(os.stat(entry, dir_fd=dirfd, follow_symlinks=False).st_mode):
                    fix(dirfd, entry, rel + '/' + entry, 'chown')
            for entry in filenames:
                private = rel.lower() == 'drive_c/windows/system32/config' and entry.lower().endswith('.evt')
                fix(dirfd, entry, rel + '/' + entry, 'private' if full and private else 'file' if full else 'chown')
    else:
        try:
            fix(rootfd, name, name, 'top')
        except FileNotFoundError:   # as above
            pass
# Nothing may remain that a desktop user owns (an owner can always write), but for what is in a folder open to users, and
# nothing else may have another group. Outside the two trees session 0's account may own things.
for dirpath, dirnames, filenames, dirfd in os.fwalk('.', dir_fd=rootfd):
    rel = os.path.normpath(dirpath)
    here = os.fstat(dirfd)
    if rel == '.' and 'shared' in dirnames:
        dirnames.remove('shared')
    for entry in list(dirnames) + filenames:
        path = os.path.normpath(os.path.join(rel, entry))
        try:
            st = os.stat(entry, dir_fd=dirfd, follow_symlinks=False)
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(st.st_mode):
            continue
        tree = path.split('/')[0]
        if tree == 'drive_c' and here.st_mode & 0o002 and st.st_uid not in (0, ADMINS, S0UID):
            if stat.S_ISDIR(st.st_mode):
                dirnames.remove(entry)
            continue
        allowed = (0, S0UID, ADMINS) if tree == 'drive_c' else (0,) if tree in TREES else (0, S0UID)
        if st.st_uid not in allowed or st.st_gid != GID:
            die('migration incomplete: %s belongs to %d:%d, not to root:%s' % (show(path), st.st_uid, st.st_gid, group))


def shared_drive_c():
    """shared/dosdevices/c:, the folders that users make in the root of drive C (Wine's ntdll, sysrun_init_other_prefix). On Windows they
    inherit "Authenticated Users: modify": every user makes some, the maker or an elevated program removes one, and what is in them is
    open to every user, by the default ACL. Only the folders on the way are set here."""
    global rootfd
    fd = rootfd
    for name, owner, mode in (('shared', 0, 0o755), ('dosdevices', 0, 0o755), ('c:', ADMINS, 0o1777)):
        try:
            os.mkdir(name, 0o755, dir_fd=fd)
        except FileExistsError:
            pass
        fd = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
        path = '/proc/self/fd/%d' % fd
        strip(path, True)
        os.chown(path, owner, GID)
        os.chmod(path, mode)
    set_acl(path, acl([(1, 7, UNDEFINED), (4, 7, UNDEFINED), (8, 7, GID), (16, 7, UNDEFINED), (32, 7, UNDEFINED)]), DEFAULT)


shared_drive_c()
FIXPERMS

# 2b. Install the launcher wex-sysrun (tools/wex-sysrun) root:$MACHINE_GROUP, mode 2755, with the file capability
# cap_setuid (it gives the user's server the account that owns what elevated programs make here,
# docs/ELEVATED_FILE_OWNERSHIP.md), in a root-owned
# directory, with its root-owned configuration of fixed paths. ON BY DEFAULT: the constraints of
# ELEVATION_SYSTEM_ROLE_WORKORDER.md (phase C) are met and validated (ELEVATION_LOCAL_VALIDATION_WORKORDER.md).
# WEX_SYSRUN_ENABLE=0 opts out. WEX_SYSRUN_BIN installs a prebuilt binary instead of building from the source next
# to this script; a packaged setup finds the binary wex-sysrun.bin next to itself.
if [ "${WEX_SYSRUN_ENABLE:-1}" != "0" ]; then
    SYSRUN_DIR="${WEX_SYSRUN_DIR:-/usr/local/libexec/wineexplorer}"
    SYSRUN_CONF="${WEX_SYSRUN_CONF:-/etc/wineexplorer/sysrun.conf}"
    SYSRUN_SRC="$(dirname -- "$(readlink -f -- "$0")")/../tools/wex-sysrun/wex-sysrun.c"
    SYSRUN_TMP="$(mktemp -d)"
    SYSRUN_PKG="$(dirname -- "$(readlink -f -- "$0")")/wex-sysrun.bin"
    [ -n "${WEX_SYSRUN_BIN:-}" ] || [ ! -f "$SYSRUN_PKG" ] || WEX_SYSRUN_BIN="$SYSRUN_PKG"
    if [ -n "${WEX_SYSRUN_BIN:-}" ]; then
        cp -- "$WEX_SYSRUN_BIN" "$SYSRUN_TMP/wex-sysrun"
    elif [ -f "$SYSRUN_SRC" ] && command -v cc >/dev/null 2>&1; then
        cc -O2 -Wall -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
            -DSYSRUN_CONF="\"$SYSRUN_CONF\"" -o "$SYSRUN_TMP/wex-sysrun" "$SYSRUN_SRC"
    else
        echo "Warning: no wex-sysrun source or compiler; the launcher is not installed" >&2
    fi
    if [ -f "$SYSRUN_TMP/wex-sysrun" ]; then
        echo "Installing wex-sysrun to $SYSRUN_DIR (root:$MACHINE_GROUP, mode 2755), configuration $SYSRUN_CONF..."
        command -v setcap >/dev/null 2>&1 || die "setcap (package libcap2-bin) is needed to install wex-sysrun"
        install -d -m 0755 -o root -g root -- "$SYSRUN_DIR" "$(dirname -- "$SYSRUN_CONF")"
        wex_put_clean "$SYSRUN_DIR" "$(dirname -- "$SYSRUN_CONF")"
        # what Wine wrote to the machine root above goes to the disk first: the files below say that it is there
        sync -f -- "$MACHINE_ROOT"
        # Install the unprivileged policy reader before preserving any old configuration.
        IS_ADMIN_SOURCE="$(dirname -- "$(readlink -f -- "$0")")/../tools/wex-is-admin/wex-is-admin.c"
        IS_ADMIN_PKG="$(dirname -- "$(readlink -f -- "$0")")/wex-is-admin.bin"
        if [ -f "$IS_ADMIN_PKG" ]; then
            wex_put_file "$IS_ADMIN_PKG" "$SYSRUN_DIR/wex-is-admin" 0755 root:root || die "wex-is-admin was not installed"
        elif [ -f "$IS_ADMIN_SOURCE" ] && command -v cc >/dev/null 2>&1; then
            cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
                -o "$SYSRUN_TMP/wex-is-admin" "$IS_ADMIN_SOURCE"
            wex_put_file "$SYSRUN_TMP/wex-is-admin" "$SYSRUN_DIR/wex-is-admin" 0755 root:root || die "wex-is-admin was not installed"
        fi
        # Preserve the existing protected administrator-group and built-in Administrator choices on update.
        # WEX_BUILTIN_ADMINISTRATOR=NAME names the account that wex-accounts maps with the reserved RID 500.
        ADMIN_GROUP="${WEX_ADMIN_GROUP:-sudo}"
        # Default: the package's account "administrator" (Safe Mode C4); WEX_BUILTIN_ADMINISTRATOR= (empty) names none.
        # A name that is not a local account maps nothing (docs/E1_S4_ACCOUNTS_MAP.md).
        BUILTIN_ADMIN="${WEX_BUILTIN_ADMINISTRATOR-administrator}"
        if [ -e "$SYSRUN_CONF" ] || [ -L "$SYSRUN_CONF" ]; then
            [ -x "$SYSRUN_DIR/wex-is-admin" ] || die "cannot preserve sysrun config without wex-is-admin"
            conf_state=$(wex_sysrun_conf_decide "$SYSRUN_DIR/wex-is-admin" "$SYSRUN_CONF") || die "invalid or unprotected sysrun config"
            if [ "$conf_state" != rebuild ]; then
                [ -n "${WEX_ADMIN_GROUP:-}" ] || ADMIN_GROUP="${conf_state#keep }"
                # The shared reader has validated every line and refused all duplicate keys. Session 0 is not taken from
                # the old file: it is on for every install (an old file without its lines gets them now, decision 2).
                while IFS= read -r config_line; do
                    case "$config_line" in
                        builtin_administrator=*) [ -n "${WEX_BUILTIN_ADMINISTRATOR:-}" ] || BUILTIN_ADMIN="${config_line#builtin_administrator=}" ;;
                    esac
                done < "$SYSRUN_CONF"
            else
                # B361: an earlier setup was cut off (power) while it wrote the file in place. It is made anew, with the two choices
                # that it held from what is left of it, else from the accounts helper's copy, else the defaults. A file that is
                # whole, or that others own or can write, is refused as before.
                rebuilt_from="the defaults"
                for config_file in "$(dirname -- "$SYSRUN_CONF")/accountsd.conf" "$SYSRUN_CONF"; do
                    [ -f "$config_file" ] && [ ! -L "$config_file" ] && [ "$(stat -c %u -- "$config_file")" = 0 ] &&
                        [ $(( 0$(stat -c %a -- "$config_file") & 022 )) -eq 0 ] || continue
                    # (read gives no line without its end: the last one, cut in the middle, does not count)
                    while IFS= read -r config_line; do
                        case "$config_line" in
                            admin_group=*)
                                config_line="${config_line#admin_group=}"
                                if [[ "$config_line" =~ ^[A-Za-z_][A-Za-z0-9_.-]*$ ]] && getent group "$config_line" >/dev/null; then
                                    [ -n "${WEX_ADMIN_GROUP:-}" ] || ADMIN_GROUP="$config_line"
                                    rebuilt_from="$config_file"
                                fi ;;
                            builtin_administrator=*)
                                [ -n "${WEX_BUILTIN_ADMINISTRATOR:-}" ] || BUILTIN_ADMIN="${config_line#builtin_administrator=}" ;;
                        esac
                    done < "$config_file"
                done
                echo "$SYSRUN_CONF was cut off while an earlier setup wrote it (power failure?): it is rebuilt; administrators' group $ADMIN_GROUP, from $rebuilt_from"
                logger -p authpriv.warning -t wex-setup-machine \
                    "$SYSRUN_CONF was cut off and has been rebuilt; administrators' group $ADMIN_GROUP, from $rebuilt_from" 2>/dev/null || true
            fi
        fi
        # First setup has no old configuration to read: use the defaults or explicit root choices above.
        # A coarse check here; wex-accounts and the server apply the exact account-name grammar.
        case "$BUILTIN_ADMIN" in *[!A-Za-z0-9_.\$-]*|-*) die "invalid built-in Administrator account name: $BUILTIN_ADMIN" ;; esac
        # (the capability after owner and mode: a chown takes it away)
        wex_put_file "$SYSRUN_TMP/wex-sysrun" "$SYSRUN_DIR/wex-sysrun" 2755 "root:$MACHINE_GROUP" cap_setuid=ep ||
            die "wex-sysrun was not installed with its rights and its capability"
        if [ "$SESSION0_ENABLE" = "1" ] && ! getent passwd wexsys >/dev/null 2>&1; then
            echo "Creating system account wexsys..."
            useradd --system --gid "$MACHINE_GROUP" --no-create-home --home-dir "$MACHINE_ROOT" --shell /usr/sbin/nologin wexsys
        fi
        # (a new key goes before session0_user, and into wex_sysrun_conf_cut_off as an optional one)
        cat > "$SYSRUN_TMP/sysrun.conf" <<EOF
# Written by setup-machine-root.sh. Read by wex-sysrun; it refuses a file that is not root-owned or that
# group or others can write.
group=$MACHINE_GROUP
loader=$WINE_BIN
ntdll=${WEX_NTDLL:-/usr/local/lib/wine/x86_64-unix/ntdll.so}
wineserver=$WINESERVER_BIN
machine_root=$MACHINE_ROOT
admin_group=$ADMIN_GROUP
admins_user=$ADMINS_USER
EOF
        [ -z "$BUILTIN_ADMIN" ] || printf 'builtin_administrator=%s\n' "$BUILTIN_ADMIN" >> "$SYSRUN_TMP/sysrun.conf"
        if [ "$SESSION0_ENABLE" = "1" ]; then
            cat >> "$SYSRUN_TMP/sysrun.conf" <<EOF
session0_socket=/run/wineexplorer-session0/session0
session0_user=wexsys
EOF
        fi
        wex_put_file "$SYSRUN_TMP/sysrun.conf" "$SYSRUN_CONF" 0644 root:root || die "$SYSRUN_CONF was not written"
    fi
    rm -rf -- "$SYSRUN_TMP"
fi

# 2b. The local Group Policy store (docs/GROUP_POLICY.md, "Local policy", "Writing the local files"). Session 0's account
# is its only writer: gpsvc checks the requests that an elevated administrator's process leaves in the spool and
# installs them. The tree is therefore session 0's own and not group-writable, where the machine root's default ACL
# would make it writable by the whole system group, who could then put links in the way of gpsvc. Only the spool is
# group-writable. Runs at every setup, so an upgrade sets an existing tree right: links and special files in it are
# removed (none is legitimate), ACLs dropped, owner and modes set, stale requests removed.
S0_ACCOUNT="${WEX_SESSION0_USER:-wexsys}"   # (the test of this part uses a throw-away account)
if [ "${SESSION0_ENABLE:-0}" = "1" ] && id "$S0_ACCOUNT" >/dev/null 2>&1; then
    echo "Setting the local Group Policy stores (GroupPolicy and GroupPolicyUsers) to session 0's account..."
    # Root changes owner, mode and ACL of everything below the two folders, which sit in system32, where the whole system
    # group can write. So no change is made by a path: the folders and every entry are opened without following links
    # (os.fwalk, O_NOFOLLOW) and changed through the descriptor, as the permission pass above does it. A name that is
    # swapped for a link, or for another tree, while this runs cannot send a change anywhere else: what was opened is what
    # is changed, a link or any other thing that is not a plain file or directory is removed, and so is a file with
    # more than one name (chown and chmod act on the inode, so a second name planted elsewhere would hand that file to
    # session 0's account and make it readable by all). GroupPolicy/Spool is the system group's: emptied, and given
    # its own owner, mode and default ACL.
python3 -I - "$MACHINE_ROOT" "$MACHINE_GROUP" "$S0_ACCOUNT" <<'STORETREE' || die "the local Group Policy stores were not set"
import errno, grp, os, pwd, stat, struct, sys

root, group, account = sys.argv[1:4]
GID = grp.getgrnam(group).gr_gid
UID = pwd.getpwnam(account).pw_uid
ACCESS, DEFAULT = 'system.posix_acl_access', 'system.posix_acl_default'
UNDEFINED = 0xFFFFFFFF
FLAGS = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC


def die(message):
    print('Error: ' + message, file=sys.stderr)
    sys.exit(1)


def acl(entries):
    # POSIX ACL xattr: version 2, then (tag, permissions, id) sorted by tag (USER_OBJ 1, GROUP_OBJ 4, GROUP 8, MASK 16,
    # OTHER 32)
    return struct.pack('<I', 2) + b''.join(struct.pack('<HHI', *entry) for entry in sorted(entries))


SPOOL_ACL = acl([(1, 7, UNDEFINED), (4, 7, UNDEFINED), (8, 7, GID), (16, 7, UNDEFINED), (32, 0, UNDEFINED)])


def strip(fd, directory):
    path = '/proc/self/fd/%d' % fd   # the descriptor's magic link: the call acts on the opened inode
    for name in (ACCESS, DEFAULT) if directory else (ACCESS,):
        try:
            os.removexattr(path, name)
        except OSError as error:
            if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
                raise


def permissions(fd):
    st = os.fstat(fd)
    try:
        access = os.getxattr('/proc/self/fd/%d' % fd, ACCESS)
    except OSError as error:
        if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
            raise
        access = None
    return st.st_uid, st.st_gid, stat.S_IMODE(st.st_mode), access


def drop_if_changed(fd, before):
    # B369 step 3: a stored descriptor planted for the owner, mode or ACL given here would become valid (as in the
    # permission pass, drop_stored_descriptor)
    if permissions(fd) == before:
        return
    try:
        os.removexattr('/proc/self/fd/%d' % fd, 'user.WINESD')
    except OSError as error:
        if error.errno not in (errno.ENODATA, errno.EOPNOTSUPP):
            raise


def open_dir(name, dirfd, create=False):
    try:
        return os.open(name, FLAGS, dir_fd=dirfd)
    except FileNotFoundError:
        if not create:
            raise
        os.mkdir(name, 0o700, dir_fd=dirfd)
        return os.open(name, FLAGS, dir_fd=dirfd)
    except OSError as error:
        if error.errno in (errno.ELOOP, errno.ENOTDIR):
            die(name + ' is a link or not a directory')
        raise


def set_dir(fd, mode):
    before = permissions(fd)
    os.fchown(fd, UID, GID)
    os.fchmod(fd, mode)
    strip(fd, True)
    drop_if_changed(fd, before)


def remove_all(dirfd):
    """everything below the directory goes, nothing is followed"""
    for dirpath, dirnames, filenames, fd in os.fwalk('.', dir_fd=dirfd, topdown=False, follow_symlinks=False):
        for name in filenames + dirnames:
            try:
                os.unlink(name, dir_fd=fd)
            except IsADirectoryError:
                os.rmdir(name, dir_fd=fd)
            except PermissionError:
                os.rmdir(name, dir_fd=fd)


def fix_files(dfd, names):
    for name in names:
        try:
            st = os.stat(name, dir_fd=dfd, follow_symlinks=False)
            if stat.S_ISDIR(st.st_mode):
                continue   # fwalk goes into it
            fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC, dir_fd=dfd)
        except FileNotFoundError:
            continue
        except OSError as error:
            if error.errno != errno.ELOOP:
                raise
            os.unlink(name, dir_fd=dfd)   # a link, which O_NOFOLLOW would not open
            print('  removed (not a file or directory, or a file with more than one name): ' + name)
            continue
        try:
            st = os.fstat(fd)
            if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1:
                os.unlink(name, dir_fd=dfd)
                print('  removed (not a file or directory, or a file with more than one name): ' + name)
                continue
            before = permissions(fd)
            os.fchown(fd, UID, GID)
            os.fchmod(fd, 0o644)
            strip(fd, False)
            drop_if_changed(fd, before)
        finally:
            os.close(fd)


system32 = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
for part in ('drive_c', 'windows', 'system32'):
    next_fd = open_dir(part, system32)
    os.close(system32)
    system32 = next_fd

for top in ('GroupPolicy', 'GroupPolicyUsers'):
    topfd = open_dir(top, system32, create=True)
    for dirpath, dirnames, filenames, dfd in os.fwalk('.', dir_fd=topfd, follow_symlinks=False):
        set_dir(dfd, 0o2755)
        fix_files(dfd, filenames + dirnames)
        if top == 'GroupPolicy' and dirpath == '.' and 'Spool' in dirnames:
            dirnames.remove('Spool')   # the system group's: below
    if top == 'GroupPolicy':
        spool = open_dir('Spool', topfd, create=True)
        remove_all(spool)
        before = permissions(spool)
        os.fchown(spool, UID, GID)
        os.fchmod(spool, 0o2770)
        strip(spool, True)
        for name, data in ((ACCESS, SPOOL_ACL), (DEFAULT, SPOOL_ACL)):
            try:
                os.setxattr('/proc/self/fd/%d' % spool, name, data)
            except OSError as error:
                if error.errno != errno.EOPNOTSUPP:
                    raise
                print('Warning: the file system of the machine root has no POSIX ACLs', file=sys.stderr)
                break
        drop_if_changed(spool, before)
        os.close(spool)
    os.close(topfd)
os.close(system32)
STORETREE
fi

# 2c. UWP frameworks installed before their records carried the classes of their in-process servers get the class
# lines added (a package that matches its receipt, a record in the old format; anything else is left alone and
# reported). It never stops the setup. The component tool only knows the default machine root.
COMPONENTS_BIN="${WEX_COMPONENTS_BIN:-/usr/local/bin/wex-components}"
if [ "$MACHINE_ROOT" = /var/lib/wineexplorer/machine ] && [ -x "$COMPONENTS_BIN" ]; then
    "$COMPONENTS_BIN" --refresh-uwp-frameworks || echo "Warning: the UWP frameworks records were not all refreshed" >&2
fi

# 2d. Once more after the Wine steps and the pass, also on a first installation, before session 0 first starts: what root's own
# server left private beside the hives in step 1 (a Wine from before the 1276 fix made wexsd.key there in the first wineboot)
# is session 0's, and a key that is not session 0's goes
give_back_session0_files || die "session 0's private files could not be given back to $S0_WINE_ACCOUNT"

# 3. Create or update template prefix in /etc/skel/.wine
echo "Configuring template prefix in $SKEL_PFX..."
mkdir -p "$SKEL_PFX/dosdevices" "$SKEL_PFX/drive_c/users"
ln -sfn ../drive_c "$SKEL_PFX/dosdevices/c:"
ln -sfn / "$SKEL_PFX/dosdevices/z:"
wex_put_clean "$SKEL_PFX"

# Link the machine folders and the shared hives (S3 shared HKLM/HKU.DEFAULT) into the template prefix
# (wex_machine_links): every folder, a hive only once the machine root has it
# (a windows folder of the template's own is what a power cut left of its move into the machine root on another file system)
[ -L "$SKEL_PFX/drive_c/windows" ] || rm -rf "${SKEL_PFX:?}/drive_c/windows"
MACHINE_LINKS="$(wex_machine_links)"   # a failure stops the setup here (set -e), not silently in the loop
while IFS= read -r rel; do
    case "$rel" in *.reg) [ -f "$MACHINE_ROOT/$rel" ] || continue ;; esac
    ln -sfn "$MACHINE_ROOT/$rel" "$SKEL_PFX/$rel"
done <<< "$MACHINE_LINKS"
if [ ! -f "$SKEL_PFX/user.reg" ] && [ -f "$MACHINE_ROOT/user.reg" ]; then
    SKEL_NEW="$(mktemp)"
    sed -e 's/\\\\users\\\\root\\\\/\\\\users\\\\wexsetup\\\\/g' \
        -e 's/\\\\users\\\\root"/\\\\users\\\\wexsetup"/g' "$MACHINE_ROOT/user.reg" > "$SKEL_NEW"
    wex_put_file "$SKEL_NEW" "$SKEL_PFX/user.reg" 0644 root:root || die "$SKEL_PFX/user.reg was not written"
    rm -f -- "$SKEL_NEW"
fi
if [ -f "$MACHINE_ROOT/.update-timestamp" ]; then
    # (its time counts, so a copy with the time)
    cp -a "$MACHINE_ROOT/.update-timestamp" "$SKEL_PFX/.wex-new.timestamp" &&
        wex_put_ready "$SKEL_PFX/.wex-new.timestamp" "$SKEL_PFX/.update-timestamp" || die "$SKEL_PFX/.update-timestamp was not written"
fi
# (B361) more text at the end of the template hive, whole
skel_hive_append()   # < TEXT
{
    local new
    new="$(mktemp)"
    cat -- "$SKEL_PFX/user.reg" - > "$new"
    wex_put_file "$new" "$SKEL_PFX/user.reg" 0644 root:root || die "$SKEL_PFX/user.reg was not written"
    rm -f -- "$new"
}
# the test switch WEX_DWM_COMPOSITION (above): a section of its own at the end of the hive, which Wine merges into the
# key when it loads the hive (later values win); written once
if [ "$DWM_COMPOSITION" = 1 ] && [ "$ACTION" = apply ]; then
    if [ ! -f "$SKEL_PFX/user.reg" ]; then
        echo "Warning: no $SKEL_PFX/user.reg, so no desktop composition for new accounts (WEX_DWM_COMPOSITION)" >&2
    elif ! grep -qF ';wex-dwm-composition-test' "$SKEL_PFX/user.reg"; then
        printf '\n[%s] 1700000000\n#time=1d9a0000000000\n;wex-dwm-composition-test\n%s\n%s\n%s\n' \
            'Software\\WineExplorer\\Shell' '"Composition"=dword:00000001' '"DwmAlpha"=dword:00000001' \
            '"DwmService"=dword:00000001' | skel_hive_append
        echo "Template prefix: desktop composition on (WEX_DWM_COMPOSITION=1, a test setting)"
    fi
fi
# XP shows a window's contents while it is dragged or resized ("Show window contents while dragging"); Wine's default
# is an outline. A default for new accounts only: a section of its own at the end of the template hive, written once.
# Accounts that exist keep their prefixes and their own value; a new account can change it like any other setting.
# (A hive Wine has saved since merges the section into the key and drops the marker: the value itself counts too.)
if [ "$ACTION" = apply ] && [ -f "$SKEL_PFX/user.reg" ] && ! grep -qF ';wex-default-drag-full-windows' "$SKEL_PFX/user.reg" &&
   ! grep -qF '"DragFullWindows"="1"' "$SKEL_PFX/user.reg"; then
    printf '\n[%s] 1700000000\n#time=1d9a0000000000\n;wex-default-drag-full-windows\n%s\n' \
        'Control Panel\\Desktop' '"DragFullWindows"="1"' | skel_hive_append
    echo "Template prefix: show window contents while dragging (DragFullWindows=1, as XP)"
fi

# The template must not name the setup runner's profile (B221): a new account's prefix would take TEMP, TMP and the
# shell folders of "wexsetup" until its first graphical logon. Wine builds them for each user.
# The machine root is left alone: its user.reg is session 0's own HKCU, not a template (the template is a copy of it,
# above), and session 0 reads its TEMP, shell folders and ProfileList entry. Stripping them (and then TEMP alone)
# made an elevated per-machine MSI return 1627 (suite section c7_msi, batch 1237 redo and dae53e05).
PERSONALIZE="$(dirname -- "$(readlink -f -- "$0")")/personalize-prefix.sh"
[ -x "$PERSONALIZE" ] || PERSONALIZE=/usr/local/bin/wex-personalize-prefix
if [ -x "$PERSONALIZE" ]; then
    "$PERSONALIZE" --strip "$SKEL_PFX" wexsetup root   # (it leaves hives that are links alone, and removes the key)
else
    echo "Warning: no personalize-prefix helper, the template may still name wexsetup (B221)" >&2
fi

# Clean up any leftover profile folders
rm -rf "$SKEL_PFX/drive_c/users/root" "$SKEL_PFX/drive_c/users/wexsetup"
chown -R root:root "$SKEL_PFX"
chmod 755 "$SKEL_PFX" "$SKEL_PFX/dosdevices" "$SKEL_PFX/drive_c" "$SKEL_PFX/drive_c/users"
chmod 644 "$SKEL_PFX/user.reg" "$SKEL_PFX/.update-timestamp" 2>/dev/null || true

# E1-S4: root-only identity authority, beside sysrun.conf. The machine root
# itself is group-writable and therefore cannot protect an authority file.
# This does not enable E1-S, advertise capabilities or change ordinary logon.
put_unit()   # UNIT: a unit of the source checkout, whole (B361)
{
    wex_put_file "$1" "/lib/systemd/system/${1##*/}" 0644 root:root || die "the unit ${1##*/} was not installed"
}
if [ "${WEX_SYSRUN_ENABLE:-1}" != "0" ]; then
    ACCOUNTS_SOURCE="$(dirname -- "$(readlink -f -- "$0")")/../tools/wex-accounts/wex-accounts.c"
    ACCOUNTS_PKG="$(dirname -- "$(readlink -f -- "$0")")/wex-accounts.bin"
    ACCOUNTS_TMP="$(mktemp -d)"
    if [ -n "${WEX_ACCOUNTS_BIN:-}" ]; then
        cp -- "$WEX_ACCOUNTS_BIN" "$ACCOUNTS_TMP/wex-accounts"
    elif [ -f "$ACCOUNTS_PKG" ]; then
        cp -- "$ACCOUNTS_PKG" "$ACCOUNTS_TMP/wex-accounts"
    elif [ -f "$ACCOUNTS_SOURCE" ] && command -v cc >/dev/null 2>&1; then
        cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
            -o "$ACCOUNTS_TMP/wex-accounts" "$ACCOUNTS_SOURCE"
    else
        die "E1-S4 requires a prebuilt wex-accounts binary or its source and cc"
    fi
    wex_put_file "$ACCOUNTS_TMP/wex-accounts" "$SYSRUN_DIR/wex-accounts" 0755 root:root || die "wex-accounts was not installed"
    ACCOUNTS_ARGS=(--directory "$(dirname -- "$SYSRUN_CONF")" sync --initialize)
    # Bind the fixed old local_user_sid only on an explicit provisioning choice.
    # Existing multi-user legacy prefixes need separate migration/review.
    if [ -n "${WEX_ACCOUNTS_LEGACY_USER:-}" ] && [ ! -e "$(dirname -- "$SYSRUN_CONF")/accounts.map" ] && [ ! -e "$(dirname -- "$SYSRUN_CONF")/.accounts.initialized" ]; then
        ACCOUNTS_ARGS+=(--legacy-user "$WEX_ACCOUNTS_LEGACY_USER")
    fi
    if ! "$SYSRUN_DIR/wex-accounts" "${ACCOUNTS_ARGS[@]}"; then
        rm -rf -- "$ACCOUNTS_TMP"
        die "E1-S4 account map sync failed"
    fi
    rm -rf -- "$ACCOUNTS_TMP"
    # systemd reads all its units again at a daemon-reload, and "systemctl enable" asks for one each time: about 7 s each on a slow
    # machine, 22 of them in one update. So every unit and drop-in is written and enabled first (--no-reload), one reload follows,
    # and only then units are started. Enabling after the reload works too, but systemd then warns at each start.
    ACCOUNTS_UNITS_ON=0; SESSION0_UNITS_ON=0
    UNITS_SOURCE="$(dirname -- "$(readlink -f -- "$0")")/../installer"
    if [ "$SYSRUN_DIR" = /usr/local/libexec/wineexplorer ] && [ "$SYSRUN_CONF" = /etc/wineexplorer/sysrun.conf ]; then
        [ "$ACCOUNTS_AUTOSYNC" != 1 ] || [ ! -d /run/systemd/system ] || ACCOUNTS_UNITS_ON=1
        [ "$SESSION0_ENABLE" != 1 ] || SESSION0_UNITS_ON=1
    fi
    # From a source checkout the units are installed from it; on an installed system the package has put
    # them in /lib/systemd/system already (this script is /usr/local/bin/wex-setup-machine.sh there).
    if [ "$ACCOUNTS_UNITS_ON" = 1 ] && [ -f "$UNITS_SOURCE/systemd/wex-accounts.path" ]; then
        for f in wex-accounts.service wex-accounts.path wex-accounts.timer; do put_unit "$UNITS_SOURCE/systemd/$f"; done
    fi
    if [ "$SESSION0_UNITS_ON" = 1 ]; then
        if [ -f "$UNITS_SOURCE/systemd/wex-session0.service" ]; then
            install -d -m 0755 /lib/systemd/system
            for f in wex-session0.service wex-session0-services.service wex-accounts-blank.service wex-accounts-blank.path; do
                [ ! -f "$UNITS_SOURCE/systemd/$f" ] || put_unit "$UNITS_SOURCE/systemd/$f"
            done
        fi
        if [ -f /lib/systemd/system/wex-session0.service ] && [ -d /run/systemd/system ]; then
            DROPIN_TMP="$(mktemp)"
            # gpupdate's requests for another machine root: machine_root_dropins has written that drop-in
            # the domain join engine's socket (docs/DOMAIN_JOIN.md): the system group may connect (the unit names wexsys)
            if [ -f /lib/systemd/system/wex-domain-join.socket ] && [ "$MACHINE_GROUP" != wexsys ]; then
                install -d -m 0755 /etc/systemd/system/wex-domain-join.socket.d
                printf '[Socket]\nSocketGroup=%s\n' "$MACHINE_GROUP" > "$DROPIN_TMP"
                wex_put_file "$DROPIN_TMP" /etc/systemd/system/wex-domain-join.socket.d/group.conf 0644 root:root
            fi
            rm -f -- "$DROPIN_TMP"
        else
            SESSION0_UNITS_ON=0
        fi
    fi
    # with session 0: its own services.exe (T5.3; the sessions forward the machine-wide services to it); domain Group Policy
    # (docs/GROUP_POLICY.md; the refresh does nothing on a machine that is not joined) and gpupdate's requests; the domain join
    # engine's socket (docs/DOMAIN_JOIN.md) and the one for its questions, which any user may ask
    SESSION0_MORE=()
    if [ "$SESSION0_UNITS_ON" = 1 ]; then
        for f in wex-session0-services.service wex-gpupdate.timer wex-gpupdate.path wex-domain-join.socket wex-domain-query.socket; do
            [ ! -f "/lib/systemd/system/$f" ] || SESSION0_MORE+=("$f")
        done
        systemctl enable --no-reload wex-session0.service
        for f in "${SESSION0_MORE[@]}"; do systemctl enable --no-reload "$f" || true; done
    fi
    [ "$ACCOUNTS_UNITS_ON" = 0 ] || systemctl enable --no-reload wex-accounts.path wex-accounts.timer
    [ "$ACCOUNTS_UNITS_ON$SESSION0_UNITS_ON" = 00 ] || systemctl daemon-reload
    unit_on() { systemctl enable --no-reload --now "$@"; }   # UNIT...: one that is known to be wanted only later
    if [ "$ACCOUNTS_UNITS_ON" = 1 ]; then systemctl start wex-accounts.path wex-accounts.timer; fi
    if [ "$SESSION0_UNITS_ON" = 1 ]; then
        systemctl start wex-session0.service
        for f in "${SESSION0_MORE[@]}"; do
            systemctl start "$f" || [ "$f" != wex-session0-services.service ] ||
                echo "WARNING: session 0's services did not start (wex-session0-services.service)" >&2
        done
        # the accounts helper (docs/LOCAL_USERS_DESIGN.md): its own account (wexaccounts, no other group), a group whose
        # only member is session 0's account (the socket's group), the configuration it reads (it cannot read
        # sysrun.conf), the binary and the socket. A failure here leaves Local Users and Groups unavailable, nothing else.
        ACCOUNTSD_PKG="$(dirname -- "$(readlink -f -- "$0")")/wex-accountsd.bin"
        ACCOUNTSD_SOURCE="$(dirname -- "$(readlink -f -- "$0")")/../tools/wex-accountsd/wex-accountsd.c"
        ACCOUNTSD_TMP="$(mktemp -d)"
        ACCOUNTSD_OK=0
        if [ -f /lib/systemd/system/wex-accountsd.socket ]; then
            if [ -n "${WEX_ACCOUNTSD_BIN:-}" ]; then
                cp -- "$WEX_ACCOUNTSD_BIN" "$ACCOUNTSD_TMP/wex-accountsd" && ACCOUNTSD_OK=1
            elif [ -f "$ACCOUNTSD_PKG" ]; then
                cp -- "$ACCOUNTSD_PKG" "$ACCOUNTSD_TMP/wex-accountsd" && ACCOUNTSD_OK=1
            elif [ -f "$ACCOUNTSD_SOURCE" ] && command -v cc >/dev/null 2>&1; then
                cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
                    -o "$ACCOUNTSD_TMP/wex-accountsd" "$ACCOUNTSD_SOURCE" -lsystemd && ACCOUNTSD_OK=1
            fi
        fi
        if [ "$ACCOUNTSD_OK" = 1 ]; then
            wex_put_file "$ACCOUNTSD_TMP/wex-accountsd" "$SYSRUN_DIR/wex-accountsd" 0755 root:root || die "wex-accountsd was not installed"
            id wexaccounts >/dev/null 2>&1 ||
                useradd --system --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin --user-group wexaccounts
            usermod -G '' wexaccounts
            getent group wexsession0 >/dev/null || groupadd --system wexsession0
            gpasswd -M "$S0_ACCOUNT" wexsession0 >/dev/null
            ACCOUNTSD_ADMIN_GROUP="$(wex_sysrun_value admin_group "$SYSRUN_CONF" "$SYSRUN_DIR/wex-is-admin")" || [ $? = 3 ] || die "invalid or unprotected sysrun config"
            ACCOUNTSD_BUILTIN="$(wex_sysrun_value builtin_administrator "$SYSRUN_CONF" "$SYSRUN_DIR/wex-is-admin")" || [ $? = 3 ] || die "invalid or unprotected sysrun config"
            {
                echo '# written by wex-setup-machine.sh: what the accounts helper needs from sysrun.conf, which it cannot read'
                echo "session0_user=$S0_ACCOUNT"
                echo 'session0_unit=wex-session0.service'
                echo "admin_group=${ACCOUNTSD_ADMIN_GROUP:-sudo}"
                echo "builtin_administrator=$ACCOUNTSD_BUILTIN"
                echo 'sync_unit=wex-accounts-sync.service'
                echo 'helper_user=wexaccounts'
            } > "$ACCOUNTSD_TMP/accountsd.conf"
            wex_put_file "$ACCOUNTSD_TMP/accountsd.conf" "$(dirname -- "$SYSRUN_CONF")/accountsd.conf" 0644 root:root || die "accountsd.conf was not written"
            unit_on wex-accountsd.socket ||
                echo "WARNING: the accounts helper's socket did not start (wex-accountsd.socket)" >&2
            # blank passwords at the logon screen only (docs/BLANK_PASSWORDS.md): the root-run reconcile of the group
            # nopasswdlogin (the helper asks for it, the path unit repeats it when the password file changes) and the PAM
            # change that drops nullok, so that only the greeter takes an empty password. From a source checkout the files
            # are installed from it; on an installed system the package has put them there already.
            for f in wex-accounts-blank-reconcile wex-blank-pam.sh wex-pam-update.sh; do
                [ ! -f "$UNITS_SOURCE/blank/$f" ] || wex_put_file "$UNITS_SOURCE/blank/$f" "$SYSRUN_DIR/$f" 0755 root:root || die "$f was not installed"
            done
            if [ -x "$SYSRUN_DIR/wex-accounts-blank-reconcile" ] && [ -f /lib/systemd/system/wex-accounts-blank.service ]; then
                unit_on wex-accounts-blank.path wex-accounts-blank.service ||
                    echo "WARNING: the blank-password reconcile did not start (wex-accounts-blank)" >&2
                [ ! -x "$SYSRUN_DIR/wex-blank-pam.sh" ] || "$SYSRUN_DIR/wex-blank-pam.sh" apply ||
                    echo "WARNING: PAM still accepts empty passwords for other stacks than the greeter (wex-blank-pam.sh)" >&2
            fi
        else
            echo "NOTE: no accounts helper binary: Local Users and Groups stays unavailable" >&2
        fi
        rm -rf -- "$ACCOUNTSD_TMP"
    fi
fi

# what others wrote for this setup (useradd, pam-auth-update, systemctl enable, Wine) reaches the disk before setup says it is done
sync -f -- /etc
sync -f -- "$MACHINE_ROOT"

if [ "$MACHINE_EXISTED" = 1 ] && [ "$S0_CLIENT" = 0 ] && [ "$SESSION0_ENABLE" = 1 ] && [ "${WEX_SKIP_WINEBOOT:-0}" != 1 ] &&
   [ "${WEX_SETUP_AGAIN:-0}" != 1 ] && [ -d /run/systemd/system ] && systemctl is-active --quiet wex-session0.service 2>/dev/null; then
    echo "Session 0 did not run when this setup began, and runs now: setup runs once more, so that the machine registry is changed through it"
    WEX_SETUP_AGAIN=1 exec bash "$0" --update
fi

echo "=== S3 Machine Root Setup Completed Successfully ==="
