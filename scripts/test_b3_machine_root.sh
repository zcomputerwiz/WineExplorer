#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Machine root metadata capture, apply, rollback and path/backup safety, in a disposable fixture.
# Run as root. Unix-tier only: group-write enforcement here is not Windows elevation (see
# docs/TOKEN_SECURITY_B_ACCEPTANCE.md). The throw-away group stands for wexsys: its member stands for a process
# that has wexsys as its effective group (started by wex-sysrun); no desktop user is a member of the real wexsys
# (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, phase A). DESKTOP_USER stands for a desktop administrator in sudo.
set -euo pipefail

[ "$(id -u)" -eq 0 ] || { echo "run as root" >&2; exit 2; }

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SETUP="$SCRIPT_DIR/setup-machine-root.sh"
FIXTURE="/tmp/disposable-machine-root-$$"
SKEL="/tmp/disposable-skel-$$"
BACKUPS="/tmp/disposable-backup-$$"
OUTSIDE="/tmp/disposable-outside-$$"
SHIM="/tmp/disposable-shim-$$"
GROUP="wextestgrp$$"
IN_USER="wextest$$"
OUT_USER="wexout$$"
DESKTOP_USER="wexdesk$$"
GROUP2="wextestgrpn$$"
FIX2="/tmp/disposable-migrate-$$"

cleanup()
{
    rm -rf "$FIXTURE" "$SKEL" "$BACKUPS" "$OUTSIDE" "$SHIM" "$FIX2" "$FIX2-backup" "$FIX2-themes" /tmp/disposable-first-$$*
    userdel "$IN_USER" 2>/dev/null || true
    userdel "$DESKTOP_USER" 2>/dev/null || true
    groupdel "$GROUP2" 2>/dev/null || true
    userdel "$OUT_USER" 2>/dev/null || true
    groupdel "$GROUP" 2>/dev/null || true
}
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

groupadd "$GROUP"
useradd -M -N -s /bin/bash -G "$GROUP" "$IN_USER"
useradd -M -N -s /bin/bash "$OUT_USER"
useradd -M -N -s /bin/bash -G sudo "$DESKTOP_USER"

run_setup()
{
    WEX_MACHINE_ROOT="$FIXTURE" WEX_SKEL_PFX="$SKEL" WEX_MACHINE_GROUP="$GROUP" \
        WEX_SESSION0_USER="$IN_USER" WEX_BACKUP_DIR="$BACKUPS" WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 WEX_SESSION0=0 WEX_ELEVATION=0 bash "$SETUP" "$@"
}

# Fixture with non-default owner, mode and ACL state on the root, a nested dir, files with an
# extended ACL and a space in the name, and a symlink.
mkdir -p "$FIXTURE/drive_c/windows/system32" "$FIXTURE/drive_c/Program Files" "$OUTSIDE"
touch "$FIXTURE/system.reg" "$FIXTURE/userdef.reg" "$OUTSIDE/file"
echo "custom content" > "$FIXTURE/drive_c/windows/test file.txt"
chmod 700 "$FIXTURE/drive_c/windows/test file.txt"
chown 0:0 "$FIXTURE"
chmod 750 "$FIXTURE"
chmod 700 "$FIXTURE/drive_c" "$FIXTURE/drive_c/Program Files"
chown "$IN_USER:$GROUP" "$FIXTURE/drive_c/Program Files"
ln -s "$OUTSIDE" "$FIXTURE/link-outside"
if command -v setfacl >/dev/null 2>&1; then
    setfacl -m "u:$OUT_USER:r-x" "$FIXTURE/drive_c/windows/test file.txt"
    setfacl -m "u:$OUT_USER:r-x" "$FIXTURE/drive_c/Program Files"
fi
chmod 600 "$OUTSIDE/file"
OUTSIDE_STAT="$(stat -c '%a %u %g' "$OUTSIDE/file")"

snapshot()
{
    find "$FIXTURE" -exec stat -c "%a %u %g %n" {} + | sort -k4
    if command -v getfacl >/dev/null 2>&1; then
        getfacl -R -p "$FIXTURE" 2>/dev/null
    fi
}
snapshot > /tmp/b3-before-$$.txt

# Compare only entries that existed before: apply may create new directories and links.
same_as_before()
{
    snapshot > /tmp/b3-after-$$.txt
    python3 -I - "/tmp/b3-before-$$.txt" "/tmp/b3-after-$$.txt" <<'PY'
import sys
def parse(path):
    stat, acl, block = {}, {}, []
    for line in open(path).read().split('\n'):
        parts = line.split(' ', 3)
        if len(parts) == 4 and parts[0].isdigit() and parts[1].isdigit() and parts[2].isdigit():
            stat[parts[3]] = ' '.join(parts[:3])
        elif line.startswith('# file: '):
            block = [line]
            acl[line[8:]] = block
        elif line and block:
            block.append(line)
    return stat, acl
bs, ba = parse(sys.argv[1])
as_, aa = parse(sys.argv[2])
bad = [p for p in bs if as_.get(p) != bs[p]]
bad += [p for p in ba if aa.get(p) != ba[p]]
if bad:
    print('restored state differs for:', *sorted(set(bad)), sep='\n  ')
    sys.exit(1)
PY
}

echo "Initial: $(stat -c '%a %u %g' "$FIXTURE")"

# B369 step 3: a stored descriptor planted for the mode the pass gives must not survive the change
python3 -c 'import os, sys; os.setxattr(sys.argv[1], "user.WINESD", b"WXSD-planted")' "$FIXTURE/drive_c/windows/test file.txt"

# 1. Apply, then check the Unix-tier write behaviour.
run_setup apply
[ "$(stat -c '%a' "$FIXTURE/drive_c/windows/test file.txt")" != "700" ] || fail "apply did not change the file mode"
python3 -c 'import os, sys; os.getxattr(sys.argv[1], "user.WINESD")' "$FIXTURE/drive_c/windows/test file.txt" 2>/dev/null &&
    fail "a stored descriptor survived the change of the mode"
echo "b3_stored_descriptor_removed=PASS"

write_as()
{
    runuser -u "$1" -- bash -c 'touch "$1" 2>&1' _ "$2"
}
SELF_TMP="$(mktemp -d /tmp/b3-selftmp-XXXXXX)"
chmod 1777 "$SELF_TMP"
write_as "$IN_USER" "$SELF_TMP/in" >/dev/null || fail "positive control: $IN_USER cannot write its own temp dir"
write_as "$OUT_USER" "$SELF_TMP/out" >/dev/null || fail "positive control: $OUT_USER cannot write its own temp dir"
rm -rf "$SELF_TMP"
write_as "$IN_USER" "$FIXTURE/drive_c/windows/in_group_write.txt" >/dev/null ||
    fail "a process with the machine group cannot write the machine root"
echo "b3_unix_group_write_allowed=PASS (Unix tier only: a process with the machine group writes without Windows elevation)"
# Phase A: a desktop administrator (member of sudo, not of the machine group) cannot write it directly.
OUT="$(write_as "$DESKTOP_USER" "$FIXTURE/drive_c/windows/desktop_write.txt" || true)"
case "$OUT" in
    *"Permission denied"*) echo "b3_desktop_admin_write_denied=PASS" ;;
    *) fail "desktop administrator (sudo, not in the machine group) was not denied: $OUT" ;;
esac
[ ! -e "$FIXTURE/drive_c/windows/desktop_write.txt" ] || fail "desktop administrator write succeeded"
OUT="$(write_as "$OUT_USER" "$FIXTURE/drive_c/windows/outsider_write.txt" || true)"
case "$OUT" in
    *"Permission denied"*) echo "b3_unix_outsider_write_denied=PASS" ;;
    *) fail "outsider write was not denied with Permission denied: $OUT" ;;
esac
[ ! -e "$FIXTURE/drive_c/windows/outsider_write.txt" ] || fail "outsider write succeeded"
OUT="$(write_as "$OUT_USER" "$BACKUPS/injected" || true)"
case "$OUT" in
    *"Permission denied"*) ;;
    *) fail "outsider could write to the backup directory: $OUT" ;;
esac
OUT="$(write_as "$IN_USER" "$BACKUPS/injected" || true)"
case "$OUT" in
    *"Permission denied"*) echo "b3_backup_dir_not_writable_by_group=PASS" ;;
    *) fail "machine group member could write to the backup directory: $OUT" ;;
esac
OUT="$(write_as "$DESKTOP_USER" "$BACKUPS/injected" || true)"
case "$OUT" in
    *"Permission denied"*) ;;
    *) fail "desktop administrator could write to the backup directory: $OUT" ;;
esac

# 2. Tampered backup entry pointing outside the machine root must be refused.
cp "$BACKUPS"/*/stat /tmp/b3-stat-genuine-$$
BDIR="$(echo "$BACKUPS"/*)"
printf '777 0 0 %s\n' "$OUTSIDE/file" >> "$BDIR/stat"
if run_setup rollback >/tmp/b3-tamper-$$.log 2>&1; then
    fail "rollback accepted a backup entry outside the machine root"
fi
grep -q "outside the machine root" /tmp/b3-tamper-$$.log || fail "tamper refusal has the wrong reason"
[ "$(stat -c '%a %u %g' "$OUTSIDE/file")" = "$OUTSIDE_STAT" ] || fail "outside file was modified by rollback"
echo "b3_tampered_backup_refused=PASS"
cp /tmp/b3-stat-genuine-$$ "$BDIR/stat"

# 3. A failing restore command must fail the rollback and keep the backups.
mkdir -p "$SHIM"
printf '#!/bin/sh\nexit 1\n' > "$SHIM/chmod"
chmod 755 "$SHIM/chmod"
if PATH="$SHIM:$PATH" run_setup rollback >/tmp/b3-shim-$$.log 2>&1; then
    fail "rollback reported success although chmod failed"
fi
grep -q "completed successfully" /tmp/b3-shim-$$.log && fail "rollback printed success after a failure"
[ -f "$BDIR/stat" ] || fail "backups were removed after a failed rollback"
echo "b3_failed_restore_fails_rollback=PASS"

# 4. Real rollback restores every pre-existing entry exactly, including the root directory.
run_setup rollback
if ! same_as_before; then fail "metadata after rollback differs from before apply"; fi
[ ! -e "$BDIR/stat" ] || fail "backups left after a successful rollback"
echo "b3_metadata_capture_and_rollback=PASS"

# 5. Rollback without a backup refuses to guess.
if run_setup rollback >/tmp/b3-nobackup-$$.log 2>&1; then fail "rollback without a backup succeeded"; fi
grep -q "refusing to guess" /tmp/b3-nobackup-$$.log || fail "no-backup refusal has the wrong reason"
echo "b3_rollback_without_backup_refused=PASS"

# 6. Dangerous or non-canonical roots are rejected before anything changes.
for bad in "/" "/home" "/var/" "/var/lib" "relative/path" "/tmp/../etc" "/tmp"; do
    if WEX_MACHINE_ROOT="$bad" WEX_BACKUP_DIR="$BACKUPS" WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 WEX_SESSION0=0 WEX_ELEVATION=0 \
        bash "$SETUP" apply >/tmp/b3-path-$$.log 2>&1; then
        fail "setup-machine-root accepted machine root: $bad"
    fi
    grep -q "^Error:" /tmp/b3-path-$$.log || fail "path '$bad' rejected for the wrong reason: $(cat /tmp/b3-path-$$.log)"
done
echo "b3_path_validation_and_safety=PASS"

# 7. Migration from root:sudo (--update) and creation of the system group. FIX2 is an old-style machine root:
# group sudo, default ACL g:sudo:rwX, files owned by a desktop administrator, wrong hive modes.
mkdir -p "$FIX2/drive_c/windows/system32" "$FIX2/drive_c/Program Files/OldApp" "$FIX2/dosdevices"
echo hive > "$FIX2/system.reg"; echo hive > "$FIX2/userdef.reg"
# session 0's own HKCU, read-only as the old setups left it (B19: the system account's settings were never saved)
echo hive > "$FIX2/user.reg"; chown root:sudo "$FIX2/user.reg"; chmod 644 "$FIX2/user.reg"
ln -s /usr/bin/true "$FIX2/drive_c/windows/system32/link.dll"
echo app > "$FIX2/drive_c/Program Files/OldApp/app.exe"
chown -R "$DESKTOP_USER:sudo" "$FIX2/drive_c/Program Files"
chown root:sudo "$FIX2" "$FIX2/drive_c" "$FIX2/drive_c/windows" "$FIX2/system.reg" "$FIX2/userdef.reg"
chmod 2775 "$FIX2" "$FIX2/drive_c" "$FIX2/drive_c/windows"
chmod 664 "$FIX2/system.reg" "$FIX2/userdef.reg"
setfacl -R -m g:sudo:rwX "$FIX2/drive_c"
setfacl -R -d -m g:sudo:rwX "$FIX2/drive_c"
setfacl -d -m g:sudo:rwX "$FIX2"
run_setup2()
{
    WEX_MACHINE_ROOT="$FIX2" WEX_SKEL_PFX="$SKEL" WEX_MACHINE_GROUP="$GROUP2" \
        WEX_BACKUP_DIR="$FIX2-backup" WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 WEX_SESSION0="${WEX_SESSION0:-0}" WEX_ELEVATION=0 bash "$SETUP" "$@"
}
! getent group "$GROUP2" >/dev/null || fail "test group $GROUP2 exists before the run"
run_setup2 --update >/tmp/b3-mig-$$.log 2>&1 || { cat /tmp/b3-mig-$$.log; fail "migration failed"; }
getent group "$GROUP2" >/dev/null || fail "setup did not create the system group"
[ "$(getent group "$GROUP2" | cut -d: -f4)" = "" ] || fail "setup added members to the system group"
[ "$(getent group "$GROUP2" | cut -d: -f3)" -lt 1000 ] || fail "the system group is not a system group (gid >= 1000)"
echo "b3_group_created_without_members=PASS"
BAD="$(find "$FIX2" ! -type l \( ! -user root -o ! -group "$GROUP2" \) -print)"
[ -z "$BAD" ] || fail "migration left entries not root:$GROUP2: $BAD"
ACLS="$(getfacl -R -p "$FIX2" 2>/dev/null)"
case "$ACLS" in *sudo*) fail "migration left g:sudo ACL entries" ;; esac
case "$ACLS" in *"default:group:$GROUP2:rwx"*) ;; *) fail "default ACL for $GROUP2 missing" ;; esac
TEMPDIR="$FIX2/drive_c/users/wexsetup/AppData/Local/Temp"
[ -d "$TEMPDIR" ] || fail "session 0's TEMP directory (users/wexsetup/AppData/Local/Temp) is missing"
case "$(getfacl -p "$TEMPDIR" 2>/dev/null)" in *"group:$GROUP2:rwx"*) ;; *) fail "session 0's TEMP directory has no g:$GROUP2:rwx ACL" ;; esac
echo "b3_session0_temp_directory=PASS"
# 660: session 0's account (the group) saves them, users may not read them (KNOWN_BUGS BXSRV-14)
for f in system.reg userdef.reg user.reg; do
    [ "$(stat -c '%a %U:%G' "$FIX2/$f")" = "660 root:$GROUP2" ] ||
        fail "$f is $(stat -c '%a %U:%G' "$FIX2/$f"), not 660 root:$GROUP2"
    ! runuser -u nobody -- cat "$FIX2/$f" >/dev/null 2>&1 || fail "a user can read $f"
done
# only session 0's account may be in the system group, as a member or with it as the primary group (BXSRV-14)
other="wexb3o$$"
for how in "-G $GROUP2" "-N -g $GROUP2"; do
    # shellcheck disable=SC2086
    useradd -M $how -s /usr/sbin/nologin "$other"
    out="$(run_setup2 --update 2>&1)" && rc=0 || rc=$?
    out2="$(WEX_SESSION0_USER="$other" run_setup2 --update 2>&1)" && rc2=0 || rc2=$?
    userdel "$other"
    [ "$rc" != 0 ] && grep -q "only session 0's account may be in the group $GROUP2," <<<"$out" && grep -q "first: $other\$" <<<"$out" ||
        fail "setup did not refuse an account in the system group (useradd $how, status $rc): $out"
    [ "$rc2" = 0 ] || fail "setup refused session 0's own account in the system group (useradd $how): $out2"
done
echo "b3_hives_660_and_no_other_account_in_the_group=PASS"
case "$(getfacl -p "$FIX2/user.reg" 2>/dev/null)" in *"group:$GROUP2:rw-"*) ;; *) fail "user.reg has no g:$GROUP2:rw ACL" ;; esac
OUT="$(runuser -u "$DESKTOP_USER" -- bash -c 'echo x >> "$1"' _ "$FIX2/user.reg" 2>&1 || true)"
case "$OUT" in *"Permission denied"*) ;; *) fail "after migration the desktop administrator can write user.reg: $OUT" ;; esac
echo "b3_session0_hkcu_writable_by_system_group=PASS"
[ "$(stat -c '%a' "$FIX2/drive_c/Program Files/OldApp/app.exe")" = "775" ] || fail "app.exe mode is not 775"
OUT="$(write_as "$DESKTOP_USER" "$FIX2/drive_c/Program Files/desktop_write.txt" || true)"
case "$OUT" in *"Permission denied"*) ;; *) fail "after migration the desktop administrator can still write: $OUT" ;; esac
OUT="$(runuser -u "$DESKTOP_USER" -- bash -c 'echo x >> "$1"' _ "$FIX2/system.reg" 2>&1 || true)"
case "$OUT" in *"Permission denied"*) ;; *) fail "after migration the desktop administrator can write system.reg: $OUT" ;; esac
OUT="$(runuser -u "$DESKTOP_USER" -- bash -c 'echo x >> "$1"' _ "$FIX2/drive_c/Program Files/OldApp/app.exe" 2>&1 || true)"
case "$OUT" in *"Permission denied"*) ;; *) fail "after migration the desktop administrator still owns app.exe: $OUT" ;; esac
write_as "$IN_USER" "$FIX2/probe" >/dev/null 2>&1 && fail "a user outside $GROUP2 wrote the machine root"
echo "b3_migration_from_sudo=PASS"
snapshot_of()
{
    find "$1" -exec stat -c "%a %u %g %n" {} + | sort -k4
    getfacl -R -p "$1" 2>/dev/null
}
snapshot_of "$FIX2" > /tmp/b3-mig1-$$.txt
run_setup2 --update >/tmp/b3-mig-$$.log 2>&1 || { cat /tmp/b3-mig-$$.log; fail "second migration run failed"; }
snapshot_of "$FIX2" > /tmp/b3-mig2-$$.txt
cmp -s /tmp/b3-mig1-$$.txt /tmp/b3-mig2-$$.txt || { diff /tmp/b3-mig1-$$.txt /tmp/b3-mig2-$$.txt || true; fail "migration is not idempotent"; }
echo "b3_migration_idempotent=PASS"
# what the installation's account (wexsetup, gone since) made in ProgramData has a system number that nobody has (B313): it is setup's; a
# user's folder there stays the user's, and one of a deleted user in a trusted name still stops the setup
gone=900; while getent passwd "$gone" >/dev/null; do gone=$((gone + 1)); done; [ "$gone" -lt 1000 ] || fail "no free system number"
PD="$FIX2/drive_c/ProgramData"; [ "$(stat -c '%a' "$PD")" = 1777 ] || fail "ProgramData is $(stat -c '%a' "$PD")"
mkdir -p "$PD/Microsoft/Windows/Templates" "$PD/OfTheUser"; echo x > "$PD/Microsoft/Windows/Templates/image.txt"
chown -R "$gone:$gone" "$PD/Microsoft"; chmod -R u=rwX,g=rwX,o=rX "$PD/Microsoft"; setfacl -R -b "$PD/Microsoft"; chown "$DESKTOP_USER" "$PD/OfTheUser"
# what is private or open keeps its mode: a file that a service locked in a closed folder, a folder opened to users in ProgramData
echo x > "$FIX2/drive_c/windows/locked.key"; chmod 600 "$FIX2/drive_c/windows/locked.key"; setfacl -b "$FIX2/drive_c/windows/locked.key"
mkdir "$PD/Open"; setfacl -b -k "$PD/Open"; chmod 1777 "$PD/Open"; chown "$gone:$gone" "$FIX2/drive_c/windows/locked.key" "$PD/Open"
for i in 1 2; do
    run_setup2 --update >/tmp/b3-img-$$.log 2>&1 || { cat /tmp/b3-img-$$.log; fail "update $i of a system with folders of the installation's account failed"; }
    for f in Microsoft Microsoft/Windows Microsoft/Windows/Templates Microsoft/Windows/Templates/image.txt; do
        [ "$(stat -c '%U:%G' "$PD/$f")" = "root:$GROUP2" ] || fail "after update $i the installation's $f belongs to $(stat -c '%u:%g' "$PD/$f")"
    done
    [ "$(stat -c '%a' "$PD/Microsoft")" = 2775 ] || fail "after update $i ProgramData/Microsoft is $(stat -c '%a' "$PD/Microsoft")"
    # (the first run only: without wexadmins, as in this fixture, the pass gives it to root, whose files are setup's at the next run)
    [ "$i" != 1 ] || [ "$(stat -c '%a' "$FIX2/drive_c/windows/locked.key")" = 600 ] || fail "after update $i a private file of the installation's account is $(stat -c '%a' "$FIX2/drive_c/windows/locked.key")"
    [ "$(stat -c '%a' "$PD/Open")" = 1777 ] || fail "after update $i an open folder of the installation's account is $(stat -c '%a' "$PD/Open")"
    [ "$(stat -c '%U' "$PD/OfTheUser")" = "$DESKTOP_USER" ] || fail "after update $i a user's folder in ProgramData belongs to $(stat -c '%U' "$PD/OfTheUser")"
done
gone=61000; while getent passwd "$gone" >/dev/null; do gone=$((gone + 1)); done
chown "$gone" "$PD/Microsoft"
if run_setup2 --update >/tmp/b3-img-$$.log 2>&1; then fail "a deleted user's ProgramData/Microsoft was accepted"; fi
grep -q "every program trusts what is in it" /tmp/b3-img-$$.log || fail "the refusal of a deleted user's folder has the wrong reason"
chown root "$PD/Microsoft"; rm -r "$PD/OfTheUser" "$PD/Open" "$FIX2/drive_c/windows/locked.key"
echo "b3_files_of_the_installations_account_are_taken_back=PASS"
# OS-228: the folders that users make in the root of drive C. An update leaves them alone, with a second name outside too; what it cannot
# trust on the way there stops it
SC="$FIX2/shared/dosdevices/c:"
[ "$(stat -c '%a %G' "$SC")" = "1777 $GROUP2" ] || fail "the shared drive C is $(stat -c '%a %G' "$SC")"
echo other > "$FIX2-outside"; chown "$OUT_USER" "$FIX2-outside"
runuser -u "$DESKTOP_USER" -- mkdir -p "$SC/OfTheUser/sub"; runuser -u "$DESKTOP_USER" -- sh -c "echo x > '$SC/OfTheUser/file'"
ln "$FIX2-outside" "$SC/OfTheUser/second"
runuser -u "$OUT_USER" -- sh -c "echo y >> '$SC/OfTheUser/file' && echo z > '$SC/OfTheUser/sub/new'" || fail "another account cannot write in a folder of C:"
runuser -u "$OUT_USER" -- rmdir "$SC/OfTheUser" 2>/dev/null && fail "another account removed a folder of C:"
runuser -u "$OUT_USER" -- mv "$SC/OfTheUser" "$SC/Mine" 2>/dev/null && fail "another account renamed a folder of C:"
BEFORE="$(find "$SC" -mindepth 1 -printf '%P %U %G %m %n\n' | sort)"
run_setup2 --update >/tmp/b3-sc-$$.log 2>&1 || { cat /tmp/b3-sc-$$.log; fail "an update with a user's folder in the root of C: failed"; }
[ "$(find "$SC" -mindepth 1 -printf '%P %U %G %m %n\n' | sort)" = "$BEFORE" ] || fail "an update changed a user's folder in the root of C:"
rm -rf "$SC/OfTheUser" "$FIX2-outside"
mv "$FIX2/shared" "$FIX2-shared"; ln -s "$FIX2-shared" "$FIX2/shared"
run_setup2 --update >/tmp/b3-sc-$$.log 2>&1 && fail "an update followed a link in the place of the shared drive C"
rm "$FIX2/shared"; mv "$FIX2-shared" "$FIX2/shared"; rm -f /tmp/b3-sc-$$.log
echo "b3_users_folders_in_the_root_of_drive_c=PASS"
# the cause: the first setup promotes the template prefix, which belongs to the account the installation runs as
FIX3="/tmp/disposable-promote-$$"; SK3="$FIX3-skel"
mkdir -p "$SK3/drive_c/windows/system32" "$SK3/drive_c/Program Files" "$SK3/drive_c/Program Files (x86)" \
    "$SK3/drive_c/ProgramData/Microsoft/Windows/Templates" "$SK3/drive_c/users/Public/Documents/Sub"
echo x > "$SK3/drive_c/ProgramData/Microsoft/Windows/Templates/t.txt"; touch "$SK3/system.reg" "$SK3/userdef.reg" "$SK3/user.reg"
chown -R "$DESKTOP_USER" "$SK3"
WEX_MACHINE_ROOT="$FIX3" WEX_SKEL_PFX="$SK3" WEX_MACHINE_GROUP="$GROUP2" WEX_BACKUP_DIR="$FIX3-backup" WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 \
    WEX_SESSION0=0 WEX_ELEVATION=0 bash "$SETUP" apply >/tmp/b3-pro-$$.log 2>&1 || { cat /tmp/b3-pro-$$.log; fail "the first setup from a template failed"; }
BAD="$(find "$FIX3/drive_c" -user "$DESKTOP_USER" -print)"; rm -rf "$FIX3" "$SK3" "$FIX3-backup"
[ -z "$BAD" ] || fail "after the first setup the installation's account still owns: $BAD"
echo "b3_the_template_leaves_nothing_of_its_owner=PASS"
# The system group may not be sudo (desktop users would write the machine root).
if WEX_MACHINE_ROOT="$FIX2" WEX_BACKUP_DIR="$FIX2-backup" WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 WEX_SESSION0=0 WEX_ELEVATION=0 WEX_MACHINE_GROUP=sudo \
    bash "$SETUP" --update >/tmp/b3-sudo-$$.log 2>&1; then
    fail "setup accepted sudo as the machine group"
fi
grep -q "dedicated system group" /tmp/b3-sudo-$$.log || fail "sudo refusal has the wrong reason"
echo "b3_sudo_group_refused=PASS"
# Root's whole-tree chown, chmod and setfacl act on inodes: a second name (hard link) of a file outside the machine root,
# planted in a closed folder, goes before anything is changed, and the outside file keeps its owner, mode and ACL; in a
# folder open to users a user's file stays theirs and is not changed, so it keeps all its names (BXSRV-25, C7a); two
# names of one file that are both inside stay; a symbolic link's target is not touched; such a name at the top (where
# the hives are) refuses the setup.
HLO=/tmp/b3-hlo-$$; HLS=/tmp/b3-hls-$$; HLP=/tmp/b3-hlp-$$; DINI=/tmp/b3-dini-$$
printf private > "$HLO"; printf private > "$HLS"; printf private > "$HLP"
chown "$OUT_USER:root" "$HLO" "$HLS" "$HLP"; chmod 600 "$HLO" "$HLS" "$HLP"
mkdir -p "$FIX2/drive_c/users/Public/Documents"; chmod 1777 "$FIX2/drive_c/users/Public/Documents"
ln "$HLO" "$FIX2/drive_c/users/Public/Documents/planted.txt"
# a name ending in a space (the earlier scan lost it and removed nothing), and a dangling link where the setup creates
# desktop.ini (root's write must not create the link's target)
ln "$HLP" "$FIX2/drive_c/windows/secret "; ln "$HLP" "$FIX2/drive_c/windows/planted.txt"
rm -f "$FIX2/drive_c/users/Public/Documents/desktop.ini"; ln -s "$DINI" "$FIX2/drive_c/users/Public/Documents/desktop.ini"
printf dll > "$FIX2/drive_c/windows/system32/a.dll"; ln "$FIX2/drive_c/windows/system32/a.dll" "$FIX2/drive_c/windows/b.dll"
ln -s "$HLS" "$FIX2/drive_c/windows/outside.txt"
run_setup2 --update >/tmp/b3-hl-$$.log 2>&1 || { cat /tmp/b3-hl-$$.log; fail "the run with planted links failed"; }
[ "$(stat -c '%h' "$FIX2/drive_c/users/Public/Documents/planted.txt" 2>&1)" = 2 ] || fail "a user's file in a shared folder lost a name"
rm -f "$FIX2/drive_c/users/Public/Documents/planted.txt"
[ ! -e "$FIX2/drive_c/windows/planted.txt" ] || fail "a second name of an outside file stayed"
grep -q "removed (a second name of a file outside the machine root): .*windows/planted.txt" /tmp/b3-hl-$$.log ||
    fail "the removal was not reported"
[ ! -e "$FIX2/drive_c/windows/secret " ] || fail "a second name ending in a space stayed"
for f in "$HLO" "$HLS" "$HLP"; do
    [ "$(stat -c '%U:%G:%a' "$f")" = "$OUT_USER:root:600" ] || fail "the outside file $f became $(stat -c '%U:%G:%a' "$f")"
    ! getfacl -p "$f" 2>/dev/null | grep "^group:$GROUP2" >/dev/null || fail "the outside file $f got an ACL entry"
done
[ ! -e "$DINI" ] && [ -L "$FIX2/drive_c/users/Public/Documents/desktop.ini" ] || fail "desktop.ini was written through a link"
rm -f "$FIX2/drive_c/users/Public/Documents/desktop.ini" "$DINI"
[ "$(stat -c '%h %U:%G' "$FIX2/drive_c/windows/b.dll")" = "2 root:$GROUP2" ] || fail "two names inside were not kept and set"
[ -L "$FIX2/drive_c/windows/outside.txt" ] || fail "the symbolic link went"
ln "$HLO" "$FIX2/hive-link.reg"
if run_setup2 --update >/tmp/b3-hl2-$$.log 2>&1; then fail "a top-level name of an outside file was accepted"; fi
grep -q "has a name outside the machine root" /tmp/b3-hl2-$$.log || fail "the top-level refusal has the wrong reason"
[ "$(stat -c '%U:%G:%a' "$HLO")" = "$OUT_USER:root:600" ] || fail "the refused run changed the outside file"
rm -f "$FIX2/hive-link.reg"
# a hive replaced by a symbolic link: refused, and the link's target keeps its owner, mode and ACL
[ ! -e "$FIX2/userdef.reg" ] || mv "$FIX2/userdef.reg" "$FIX2-userdef.reg"
ln -s "$HLO" "$FIX2/userdef.reg"
if run_setup2 --update >/tmp/b3-hl4-$$.log 2>&1; then fail "a hive that is a symbolic link was accepted"; fi
grep -q "userdef.reg is a symbolic link" /tmp/b3-hl4-$$.log || fail "the hive link refusal has the wrong reason"
[ "$(stat -c '%U:%G:%a' "$HLO")" = "$OUT_USER:root:600" ] || fail "the hive link's target became $(stat -c '%U:%G:%a' "$HLO")"
rm -f "$FIX2/userdef.reg"; [ ! -e "$FIX2-userdef.reg" ] || mv "$FIX2-userdef.reg" "$FIX2/userdef.reg"
rm -f "$FIX2/drive_c/windows/outside.txt" "$FIX2/drive_c/windows/b.dll" "$FIX2/drive_c/windows/system32/a.dll" "$HLO" "$HLS" "$HLP"
run_setup2 --update >/tmp/b3-hl3-$$.log 2>&1 || { cat /tmp/b3-hl3-$$.log; fail "the run after the refusal failed"; }
echo "b3_setup_ignores_planted_hard_links=PASS"
# --update must not nest the theme directories (S2 Test 6 compares the machine root before and after).
mkdir -p "$FIX2-themes/Luna"
echo style > "$FIX2-themes/Luna/Luna.msstyles"
echo theme > "$FIX2-themes/Luna.theme"
THEME_ROOT="$FIX2/drive_c/windows/Resources/Themes"
mkdir -p "$THEME_ROOT/Luna/Luna"   # the nesting left behind by an earlier --update
WEX_THEME_DATA_DIR="$FIX2-themes" run_setup2 --update >/tmp/b3-th1-$$.log 2>&1 || { cat /tmp/b3-th1-$$.log; fail "theme run 1 failed"; }
find "$THEME_ROOT" | sort > /tmp/b3-th1-$$.txt
WEX_THEME_DATA_DIR="$FIX2-themes" run_setup2 --update >/tmp/b3-th2-$$.log 2>&1 || { cat /tmp/b3-th2-$$.log; fail "theme run 2 failed"; }
find "$THEME_ROOT" | sort > /tmp/b3-th2-$$.txt
cmp -s /tmp/b3-th1-$$.txt /tmp/b3-th2-$$.txt || { diff /tmp/b3-th1-$$.txt /tmp/b3-th2-$$.txt || true; fail "--update changes the themes"; }
[ -f "$THEME_ROOT/Luna/Luna.msstyles" ] && [ ! -e "$THEME_ROOT/Luna/Luna" ] || fail "theme directory nested: $(cat /tmp/b3-th2-$$.txt)"
echo "b3_update_themes_not_nested=PASS"
# B361: a file of the machine root is put in place whole. The folders there are the system group's: when one is a link to somewhere else, what
# root leaves at its end must not be writable for that group. A link or a FIFO in the file's own place is replaced, not opened.
OUTSIDE="$(mktemp -d /tmp/b3-outside.XXXXXX)"; chmod 755 "$OUTSIDE"
rm -rf "$THEME_ROOT/Luna"; ln -s "$OUTSIDE" "$THEME_ROOT/Luna"
rm -f "$THEME_ROOT/Luna.theme"; mkfifo "$THEME_ROOT/Luna.theme"
WEX_THEME_DATA_DIR="$FIX2-themes" timeout 120 bash -c "$(declare -f run_setup2); $(declare -p FIX2 SKEL GROUP2 SETUP); run_setup2 --update" >/tmp/b3-th3-$$.log 2>&1 || true
[ -f "$OUTSIDE/Luna.msstyles" ] || fail "the theme did not go through the planted folder: the check tests nothing"
[ "$(stat -c '%a %u:%g' "$OUTSIDE/Luna.msstyles")" = "644 0:0" ] || fail "outside the machine root setup left $(stat -c '%a %U:%G' "$OUTSIDE/Luna.msstyles")"
[ -f "$THEME_ROOT/Luna.theme" ] && [ "$(cat "$THEME_ROOT/Luna.theme")" = theme ] || fail "a FIFO in the place of a file was not replaced"
rm -rf "$THEME_ROOT/Luna" "$OUTSIDE" /tmp/b3-th3-$$.log; mkdir "$THEME_ROOT/Luna"
echo "$OUTSIDE/x" > "$FIX2-themes/planted"; ln -s "$FIX2-themes/planted" "$THEME_ROOT/Luna/Luna.msstyles"
WEX_THEME_DATA_DIR="$FIX2-themes" run_setup2 --update >/tmp/b3-th4-$$.log 2>&1 || { cat /tmp/b3-th4-$$.log; fail "theme run 4 failed"; }
[ ! -L "$THEME_ROOT/Luna/Luna.msstyles" ] && [ "$(cat "$THEME_ROOT/Luna/Luna.msstyles")" = style ] && [ "$(cat "$FIX2-themes/planted")" = "$OUTSIDE/x" ] ||
    fail "a link in the place of a file was followed"
[ -z "$(find "$FIX2-backup" -name '.wex-new.*')" ] || fail "unfinished files are left in the backup folder"
rm -f "$FIX2-themes/planted" /tmp/b3-th4-$$.log
echo "b3_files_of_the_machine_root_are_put_in_place_whole=PASS"

# The local Group Policy store (docs/GROUP_POLICY.md, "Local policy"): session 0's account is its only writer. A tree
# that an earlier version left group-writable, with a link, a FIFO and a stale request in it, is set right: owned
# by session 0's account, not group-writable, no ACL entries, the link and the FIFO gone; only the spool is
# group-writable (2770, default ACL for the system group), and empty. A link in place of the directory is refused.
S0USER="wexs0t$$"
useradd --system -g "$GROUP2" -M -s /usr/sbin/nologin "$S0USER"
export WEX_SESSION0_USER="$S0USER"   # for every later run: the only account setup accepts in the system group
GPD="$FIX2/drive_c/windows/system32/GroupPolicy"
mkdir -p "$GPD/Machine/Microsoft/Windows NT/SecEdit" "$GPD/Archive" "$GPD/Spool"
printf 'x' > "$GPD/Machine/Registry.pol"; printf 'x' > "$GPD/Refresh"; printf 'stale' > "$GPD/Spool/Machine.Registry.pol"
ln -s /etc/passwd "$GPD/Machine/Registry.pol.new"; mkfifo "$GPD/Machine/pipe"
chown -R "root:$GROUP2" "$GPD"; chmod -R 2775 "$GPD"; chmod 664 "$GPD/Machine/Registry.pol"
setfacl -R -m "g:$GROUP2:rwX" "$GPD"; setfacl -R -d -m "g:$GROUP2:rwX" "$GPD"
# a second name for a file outside the store: chown and chmod act on the inode, so the name must go (the earlier whole-tree
# passes of the setup act on such an inode as well; fs.protected_hardlinks is what keeps a group member from making one)
HLT=/tmp/b3-hl-$$; printf private > "$HLT"; ln "$HLT" "$GPD/Machine/hardlink.pol"; HLT_CLEAN=1
# the local objects of the users (GroupPolicyUsers beside GroupPolicy): the same rules, and the directory is made when missing
GUD="$FIX2/drive_c/windows/system32/GroupPolicyUsers"
mkdir -p "$GUD/S-1-5-32-544/User"; printf 'x' > "$GUD/S-1-5-32-544/User/Registry.pol"; ln -s /etc/passwd "$GUD/S-1-5-32-544/User/Registry.pol.new"
chown -R "root:$GROUP2" "$GUD"; chmod -R 2775 "$GUD"; setfacl -R -m "g:$GROUP2:rwX" "$GUD"
# a link in the stores, to a file only root may touch (root changes the stores by descriptor, never by path): the link goes
# and the file it pointed to keeps its owner and mode; a link in the place of a store directory goes too
SECRET=/tmp/b3-secret-$$; printf secret > "$SECRET"; chmod 0600 "$SECRET"; chown root:root "$SECRET"
ln -s "$SECRET" "$GUD/S-1-5-32-544/User/Registry.pol.link"; ln -s "$SECRET" "$GPD/Machine/secret.pol"
ln -s /etc "$GUD/S-1-5-32-544/User/linkdir"
# session 0's private files beside the hives (BXSRV-28): its account's after an update, whatever they are called, and
# given back when an earlier update made them root's; so is a folder with what is in it (BXSRV-12's keys). Anybody
# else's file is taken by root, and a private one or a folder made readable, or session 0 would get it at the next update.
S0F="session0.ids session0.blocks session0.owners session0.elevation wexsd.key any.new.name wex/protect/machine/key wex2/key"
install -d -m 0700 -o "$S0USER" -g "$GROUP2" "$FIX2/wex" "$FIX2/wex/protect" "$FIX2/wex/protect/machine" "$FIX2/wex2"
for f in $S0F; do install -m 0600 -o "$S0USER" -g "$GROUP2" /dev/null "$FIX2/$f"; done
chmod 0644 "$FIX2/session0.elevation"; chown root "$FIX2/session0.owners" "$FIX2/wexsd.key" "$FIX2/wex2"
install -m 0644 -o "$DESKTOP_USER" -g "$GROUP2" /dev/null "$FIX2/users.file"
install -m 0600 -o "$DESKTOP_USER" -g "$GROUP2" /dev/null "$FIX2/session0.planted"; install -m 0644 -o root -g "$GROUP2" /dev/null "$FIX2/roots.file"
WEX_SESSION0=1 WEX_SESSION0_USER="$S0USER" run_setup2 --update >/tmp/b3-gp-$$.log 2>&1 || { cat /tmp/b3-gp-$$.log; fail "the store run failed"; }
for f in $S0F; do
    want=600; [ "$f" != session0.elevation ] || want=644
    [ "$(stat -c '%U:%G:%a' "$FIX2/$f")" = "$S0USER:$GROUP2:$want" ] || fail "after an update session 0's $f is $(stat -c '%U:%G:%a' "$FIX2/$f")"
    runuser -u "$S0USER" -- cat "$FIX2/$f" || fail "after an update session 0 cannot read its $f"
done
[ "$(stat -c '%U:%a' "$FIX2/users.file" "$FIX2/roots.file" | tr '\n' ' ')" = "root:644 root:644 " ] ||
    fail "other files beside the hives: $(stat -c '%n %U:%a' "$FIX2/users.file" "$FIX2/roots.file")"
rm "$FIX2/users.file" "$FIX2/roots.file"
[ "$(stat -c '%U:%a' "$FIX2/session0.planted")" = root:644 ] && grep -q 'taken from uid .*session0.planted' /tmp/b3-gp-$$.log ||
    fail "a user's private file beside the hives is $(stat -c '%U:%a' "$FIX2/session0.planted"), or nothing was said"
rm "$FIX2/session0.planted"
# the key itself and a folder of keys, planted by a third user: the key goes (session 0 makes its own), the folder becomes
# root's and readable, so refused, also after a second update
rm "$FIX2/wexsd.key"; install -m 0600 -o "$DESKTOP_USER" -g "$GROUP2" /dev/null "$FIX2/wexsd.key"
rm -r "$FIX2/wex"; install -d -m 0700 -o "$DESKTOP_USER" -g "$GROUP2" "$FIX2/wex"
for i in 1 2; do
    WEX_SESSION0=1 WEX_SESSION0_USER="$S0USER" run_setup2 --update >/tmp/b3-key-$$.log 2>&1 || { cat /tmp/b3-key-$$.log; fail "the run with a planted key failed"; }
    [ ! -e "$FIX2/wexsd.key" ] && [ "$(stat -c '%U:%a' "$FIX2/wex")" = "root:2755" ] ||
        fail "after update $i a user's planted key and folder are $(stat -c '%U:%a' "$FIX2/wexsd.key" "$FIX2/wex" 2>&1 | tr '\n' ' ')"
done
rm -f /tmp/b3-key-$$.log
echo b3_session0s_private_files_stay_its_own=PASS
# A first installation (1276: B292, B300): setup's first wineboot runs as root in the machine root before sysrun.conf is
# written. A Wine from before the fix left root's server's key of stored descriptors there (the stand-in makes one): before
# session 0 first starts it is session 0's, 0600; a third account's key is removed. With WEX_B3_BUILD (a Wine build tree)
# also the real thing: root's first wineboot -i in an empty machine root leaves no key at all.
for owner in root "$DESKTOP_USER"; do
    FIX4="/tmp/disposable-first-$$"; rm -rf "$FIX4" "$FIX4-skel" "$FIX4-backup"
    B3_KEY_OWNER="$owner" WEX_WINE_BIN="$SCRIPT_DIR/b3-oldwine-shim.sh" WEX_WINESERVER_BIN=/bin/true \
        WEX_MACHINE_ROOT="$FIX4" WEX_SKEL_PFX="$FIX4-skel" WEX_MACHINE_GROUP="$GROUP2" WEX_BACKUP_DIR="$FIX4-backup" \
        WEX_SYSRUN_ENABLE=0 WEX_SESSION0=0 WEX_ELEVATION=0 WEX_SESSION0_USER="$S0USER" \
        bash "$SETUP" >/tmp/b3-first-$$.log 2>&1 || { cat /tmp/b3-first-$$.log; rm -rf "$FIX4" "$FIX4-skel" "$FIX4-backup"; fail "the first installation with an old Wine's key failed"; }
    if [ "$owner" = root ]; then
        [ "$(stat -c '%U:%a' "$FIX4/wexsd.key" 2>&1)" = "$S0USER:600" ] ||
            { cat /tmp/b3-first-$$.log; fail "after a first installation root's key is $(stat -c '%U:%a' "$FIX4/wexsd.key" 2>&1), not session 0's 600"; }
    else
        [ ! -e "$FIX4/wexsd.key" ] || fail "after a first installation a third account's key is $(stat -c '%U:%a' "$FIX4/wexsd.key")"
    fi
    rm -rf "$FIX4" "$FIX4-skel" "$FIX4-backup" /tmp/b3-first-$$.log
done
if [ -n "${WEX_B3_BUILD:-}" ]; then
    FIX4="/tmp/disposable-first-$$"; rm -rf "$FIX4" "$FIX4-home"; install -d -m 0700 "$FIX4-home"
    env -i HOME="$FIX4-home" PATH=/usr/bin:/bin WINEPREFIX="$FIX4" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=' \
        "$WEX_B3_BUILD/wine" wineboot.exe -i >/tmp/b3-boot-$$.log 2>&1 || true
    env -i HOME="$FIX4-home" WINEPREFIX="$FIX4" "$WEX_B3_BUILD/server/wineserver" -w || true
    [ -d "$FIX4/drive_c/windows/system32" ] || { cat /tmp/b3-boot-$$.log; rm -rf "$FIX4" "$FIX4-home"; fail "root's wineboot -i made no prefix"; }
    [ ! -e "$FIX4/wexsd.key" ] || { rm -rf "$FIX4" "$FIX4-home"; fail "root's wineboot -i made a key of stored descriptors"; }
    rm -rf "$FIX4" "$FIX4-home" /tmp/b3-boot-$$.log
fi
echo b3_first_installation_leaves_session0_its_own_key=PASS
for d in "$GPD" "$GPD/Machine" "$GPD/Machine/Microsoft/Windows NT/SecEdit" "$GPD/Archive"; do
    [ "$(stat -c '%U:%G:%a' "$d")" = "$S0USER:$GROUP2:2755" ] || fail "store directory $d is $(stat -c '%U:%G:%a' "$d")"
done
[ "$(stat -c '%U:%G:%a' "$GPD/Machine/Registry.pol")" = "$S0USER:$GROUP2:644" ] || fail "store file is $(stat -c '%U:%G:%a' "$GPD/Machine/Registry.pol")"
[ ! -e "$GPD/Machine/Registry.pol.new" ] && [ ! -L "$GPD/Machine/Registry.pol.new" ] && [ ! -e "$GPD/Machine/pipe" ] || fail "a link or a FIFO stayed in the store"
[ ! -e "$GPD/Machine/hardlink.pol" ] || fail "a file with a second name stayed in the store" ; rm -f "$HLT"
! getfacl -R -p "$GPD/Machine" "$GPD/Archive" 2>/dev/null | grep '^\(default:\)\?group:[^:]' >/dev/null || fail "the store tree has ACL entries for groups"
[ "$(stat -c '%U:%G:%a' "$GPD/Spool")" = "$S0USER:$GROUP2:2770" ] || fail "the spool is $(stat -c '%U:%G:%a' "$GPD/Spool")"
for d in "$GUD" "$GUD/S-1-5-32-544" "$GUD/S-1-5-32-544/User"; do
    [ "$(stat -c '%U:%G:%a' "$d")" = "$S0USER:$GROUP2:2755" ] || fail "the users' store directory $d is $(stat -c '%U:%G:%a' "$d")"
done
[ ! -e "$GUD/S-1-5-32-544/User/Registry.pol.new" ] && [ ! -L "$GUD/S-1-5-32-544/User/Registry.pol.new" ] || fail "a link stayed in the users' store"
[ "$(stat -c '%U:%G:%a' "$GUD/S-1-5-32-544/User/Registry.pol")" = "$S0USER:$GROUP2:644" ] || fail "the users' store file is not session 0's"
[ "$(stat -c '%U:%a' "$SECRET")" = "root:600" ] || fail "a link in a store sent root's change to the file it pointed to: $(stat -c '%U:%a' "$SECRET")"
[ ! -e "$GUD/S-1-5-32-544/User/Registry.pol.link" ] && [ ! -L "$GUD/S-1-5-32-544/User/Registry.pol.link" ] && [ ! -L "$GPD/Machine/secret.pol" ] &&
    [ ! -L "$GUD/S-1-5-32-544/User/linkdir" ] || fail "a link stayed in a store"
[ "$(stat -c '%a' /etc)" = "755" ] || fail "a link to a directory sent root's change to /etc"
rm -f "$SECRET"
getfacl -p "$GPD/Spool" 2>/dev/null | grep "^default:group:$GROUP2:rwx" >/dev/null || fail "the spool has no default ACL for the system group"
[ -z "$(ls -A "$GPD/Spool")" ] || fail "a stale request stayed in the spool"
[ -z "$(find "$GPD" -type d -perm -g+w ! -path "$GPD/Spool" ! -path "$GPD/Spool/*")" ] ||
    fail "a directory of the store is group-writable: $(find "$GPD" -type d -perm -g+w ! -path "$GPD/Spool")"
rm -rf "$GUD"; ln -s /etc "$GUD"
if WEX_SESSION0=1 WEX_SESSION0_USER="$S0USER" run_setup2 --update >/tmp/b3-gu2-$$.log 2>&1; then fail "a link in place of the users' store directory was accepted"; fi
rm -f "$GUD"
rm -rf "$GPD"; ln -s /etc "$GPD"
if WEX_SESSION0=1 WEX_SESSION0_USER="$S0USER" run_setup2 --update >/tmp/b3-gp2-$$.log 2>&1; then fail "a link in place of the store directory was accepted"; fi
rm -f "$GPD"
userdel "$S0USER" 2>/dev/null || true
echo "b3_local_policy_store_is_session_0s_and_only_the_spool_is_group_writable=PASS"

# B369 step 3 review (S3): a file that already has the owner, group and mode the pass gives, and whose ACL alone let somebody
# else write, loses a planted stored descriptor when the pass takes that ACL entry away
if command -v setfacl >/dev/null 2>&1; then
    ACLF="$FIXTURE/drive_c/windows/acl only.txt"
    echo data > "$ACLF"
    chown "0:$GROUP" "$ACLF"
    chmod 664 "$ACLF"
    setfacl -m "u:$OUT_USER:rw-" "$ACLF"
    python3 -c 'import os, sys; os.setxattr(sys.argv[1], "user.WINESD", b"WXSD-planted")' "$ACLF"
    BEFORE="$(stat -c '%u %g %a' "$ACLF")"
    run_setup apply >/tmp/b3-acl-$$.log 2>&1 || { cat /tmp/b3-acl-$$.log; fail "apply for the ACL row failed"; }
    [ "$(stat -c '%u %g %a' "$ACLF")" = "$BEFORE" ] || fail "the ACL row's owner or mode changed: $(stat -c '%u %g %a' "$ACLF")"
    ! getfacl -p "$ACLF" 2>/dev/null | grep "^user:$OUT_USER:" >/dev/null || fail "the pass kept the named user's ACL entry"
    python3 -c 'import os, sys; os.getxattr(sys.argv[1], "user.WINESD")' "$ACLF" 2>/dev/null &&
        fail "a stored descriptor survived the change of the ACL alone"
    echo "b3_stored_descriptor_removed_on_acl_change=PASS"
fi

rm -f /tmp/b3-*-$$ /tmp/b3-*-$$.txt /tmp/b3-*-$$.log
