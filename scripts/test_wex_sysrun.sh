#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Tests of the setgid launcher wex-sysrun (tools/wex-sysrun). Run as root: root builds a fixture under /opt (every
# directory up to / must be root-owned and not writable by others, so not /tmp), installs the launcher setgid
# for a throw-away group, and runs it as a throw-away desktop user. Needs gcc, python3, setpriv, runuser.
# Covers each refusal (unknown mode, extra argument, writable trusted file, writable directory, config not
# root-owned or writable, no_new_privs, setgid bit missing, user in the system group) and the success case
# (egid = system group, rgid = the user, not dumpable, AT_SECURE, clean environment, no inherited fds, ptrace by
# the user fails).
set -euo pipefail

[ "$(id -u)" -eq 0 ] || { echo "run as root" >&2; exit 2; }

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../tools/wex-sysrun" && pwd)"
FIX="/opt/wexsysrun-test-$$"
GRP="wexsrg$$"
USR="wexsru$$"
USR2="wexsrv$$"
ADMU="wexsra$$"   # admins_user: the account of what elevated programs make (docs/ELEVATED_FILE_OWNERSHIP.md)
SYSRUN="$FIX/libexec/wex-sysrun"
CONF="$FIX/etc/sysrun.conf"
OUTDIR="$FIX/out"
PASS=0

DOM_USERS=(); DOM_HOMES=()   # the throw-away domain-style accounts of case 6a

cleanup()
{
    local u
    for u in ${DOM_USERS[@]+"${DOM_USERS[@]}"}; do userdel "$u" 2>/dev/null || true; done
    [ ${#DOM_HOMES[@]} -eq 0 ] || rm -rf "${DOM_HOMES[@]}"
    [ -z "${FIFO_PID:-}" ] || kill "$FIFO_PID" 2>/dev/null || true
    [ -z "${SYS_PID:-}" ] || kill "$SYS_PID" 2>/dev/null || true
    [ -z "${FIFO2_PID:-}" ] || kill "$FIFO2_PID" 2>/dev/null || true
    [ -z "${SYS2_PID:-}" ] || kill "$SYS2_PID" 2>/dev/null || true
    exec 8>&- 2>/dev/null || true
    rm -rf "$FIX" "/home/$USR" "/home/$USR2" "/tmp/.wine-${USR_UID:-x}" "/tmp/.wine-${USR2_UID:-x}"
    userdel "$USR" 2>/dev/null || true
    userdel "$USR2" 2>/dev/null || true
    userdel "$ADMU" 2>/dev/null || true
    groupdel "$GRP" 2>/dev/null || true
}
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { echo "$1=PASS"; PASS=$((PASS + 1)); }

groupadd --system "$GRP"
useradd -M -N -s /bin/bash -d "/home/$USR" "$USR"
useradd -M -N -s /bin/bash -d "/home/$USR2" "$USR2"
useradd --system --user-group -M -s /usr/sbin/nologin "$ADMU"
ADM_UID="$(id -u "$ADMU")"
USR_GID="$(id -g "$USR")"
SYS_GID="$(getent group "$GRP" | cut -d: -f3)"
USR_UID="$(id -u "$USR")"
USR2_UID="$(id -u "$USR2")"
for u in "$USR" "$USR2"; do install -d -m 0755 -o "$u" "/home/$u" "/home/$u/.wine"; done

install -d -m 0755 "$FIX" "$FIX/bin" "$FIX/lib" "$FIX/etc" "$FIX/libexec"
install -d -m 0700 "$OUTDIR"
chown "$USR" "$OUTDIR"
gcc -O2 -Wall -o "$FIX/bin/wine" "$SRC_DIR/sysrun-probe.c"
cp "$FIX/bin/wine" "$FIX/bin/wineserver"
: > "$FIX/lib/ntdll.so"
M="$FIX/machine"
for d in "$M" "$M/drive_c" "$M/drive_c/windows" "$M/drive_c/windows/system32"; do
    install -d -m 2775 -o root -g "$GRP" "$d"
done
for f in wineboot.exe services.exe; do
    install -m 0775 -o root -g "$GRP" /dev/null "$M/drive_c/windows/system32/$f"
done
cat > "$CONF" <<EOF
group=$GRP
loader=$FIX/bin/wine
ntdll=$FIX/lib/ntdll.so
wineserver=$FIX/bin/wineserver
machine_root=$M
admins_user=$ADMU
EOF
chmod 0644 "$CONF"

# The program is built exactly as the setup script builds it, with the fixture's configuration path.
gcc -O2 -Wall -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -DSYSRUN_CONF="\"$CONF\"" -o "$FIX/wex-sysrun.build" "$SRC_DIR/wex-sysrun.c"
install -m 2755 -o root -g "$GRP" "$FIX/wex-sysrun.build" "$SYSRUN"
setcap cap_setuid=ep "$SYSRUN"
rm -f "$FIX/wex-sysrun.build"
[ "$(stat -c '%a %U:%G' "$SYSRUN")" = "2755 root:$GRP" ] || fail "launcher is not 2755 root:$GRP: $(stat -c '%a %U:%G' "$SYSRUN")"

# Run the launcher as the desktop user. Extra "VAR=value" words before the mode are put into its environment.
run_as()
{
    local user="$1"; shift
    runuser -u "$user" -- env "$@" 2>&1
}
sysrun() { run_as "$USR" "$@"; }

expect_refused()
{
    local name="$1" reason="$2"; shift 2
    local out rc=0
    out="$("$@")" || rc=$?
    [ "$rc" -eq 77 ] || fail "$name: expected exit 77, got $rc: $out"
    case "$out" in
        *"wex-sysrun: refused: "*"$reason"*) ok "$name" ;;
        *) fail "$name: wrong refusal, expected '$reason': $out" ;;
    esac
}

# Positive control: with a good fixture the launcher runs the loader, so every refusal below is the one tested.
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control: launcher failed on the good fixture: $OUT"
case "$OUT" in *"READY"*) ok "sysrun_control_runs" ;; *) fail "control output: $OUT" ;; esac

# 1. Mode table and arguments.
expect_refused sysrun_unknown_mode_refused "usage" sysrun "$SYSRUN" services
expect_refused sysrun_unknown_mode_path_refused "usage" sysrun "$SYSRUN" /bin/sh
expect_refused sysrun_no_mode_refused "usage" sysrun "$SYSRUN"
expect_refused sysrun_extra_argument_refused "usage" sysrun "$SYSRUN" wineserver -d
expect_refused sysrun_extra_argument_wineboot_refused "usage" sysrun "$SYSRUN" wineboot-init -u

# 2. A trusted file that is not safe: owned by the user, writable by others, writable by the user's group.
for f in "$FIX/bin/wineserver" "$FIX/bin/wine" "$FIX/lib/ntdll.so" "$M/drive_c/windows/system32/wineboot.exe" \
         "$M/drive_c/windows/system32/services.exe"; do
    b="$(basename "$f")"
    orig="$(stat -c '%a %u:%g' "$f")"
    chmod o+w "$f"
    expect_refused "sysrun_file_world_writable_$b" "writable by others" sysrun "$SYSRUN" wineserver
    chmod "${orig%% *}" "$f"
    chown "$USR_UID" "$f"
    expect_refused "sysrun_file_user_owned_$b" "not owned by root" sysrun "$SYSRUN" wineserver
    chown "${orig#* }" "$f"
    chmod g+w "$f"; chgrp "$USR_GID" "$f"
    expect_refused "sysrun_file_user_group_writable_$b" "writable by the invoking user" sysrun "$SYSRUN" wineserver
    chown "${orig#* }" "$f"; chmod "${orig%% *}" "$f"
done
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the file tests: $OUT"

# 2b. Group write by a group that is neither root's nor the system group (Debian's /usr/local is root:staff 2775).
groupadd --system "${GRP}o"
for d in "$FIX/bin" "$FIX/bin/wineserver" "$M/drive_c"; do
    orig="$(stat -c '%a %u:%g' "$d")"
    chgrp "${GRP}o" "$d"; chmod g+w "$d"
    expect_refused "sysrun_other_group_writable_$(basename "$d")" "writable by a group other than root" sysrun "$SYSRUN" wineserver
    chown "${orig#* }" "$d"; chmod "${orig%% *}" "$d"
done
groupdel "${GRP}o"
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the other-group tests: $OUT"

# 3. A directory on the way that is not safe, at each level that the test controls (fixture root, a machine root
#    directory, the directory of a symlink target).
for d in "$FIX" "$FIX/bin" "$M" "$M/drive_c/windows/system32"; do
    orig="$(stat -c '%a %u:%g' "$d")"
    chmod o+w "$d"
    expect_refused "sysrun_dir_world_writable_$(basename "$d")" "writable by others" sysrun "$SYSRUN" wineserver
    chmod "${orig%% *}" "$d"
    chgrp "$USR_GID" "$d"; chmod g+w "$d"
    expect_refused "sysrun_dir_user_group_writable_$(basename "$d")" "writable by the invoking user" sysrun "$SYSRUN" wineserver
    chown "${orig#* }" "$d"; chmod "${orig%% *}" "$d"
    chown "$USR_UID" "$d"
    expect_refused "sysrun_dir_user_owned_$(basename "$d")" "not owned by root" sysrun "$SYSRUN" wineserver
    chown "${orig#* }" "$d"; chmod "${orig%% *}" "$d"
done
# A symlink whose target sits in a user-writable directory is refused through its resolved path.
mkdir -p "$FIX/evil"; chown "$USR_UID" "$FIX/evil"
cp "$FIX/bin/wineserver" "$FIX/evil/ws"; chown root "$FIX/evil/ws"
ln -sf "$FIX/evil/ws" "$FIX/bin/ws-link"
sed -i "s|^wineserver=.*|wineserver=$FIX/bin/ws-link|" "$CONF"
expect_refused sysrun_symlink_into_user_dir_refused "not owned by root" sysrun "$SYSRUN" wineserver
sed -i "s|^wineserver=.*|wineserver=$FIX/bin/wineserver|" "$CONF"
rm -rf "$FIX/evil" "$FIX/bin/ws-link"
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the directory tests: $OUT"

# 4. The configuration file.
chown "$USR_UID" "$CONF"
expect_refused sysrun_config_user_owned_refused "not owned by root" sysrun "$SYSRUN" wineserver
chown root:root "$CONF"
chmod 664 "$CONF"
expect_refused sysrun_config_group_writable_refused "invalid or unprotected config" sysrun "$SYSRUN" wineserver
chmod 666 "$CONF"
expect_refused sysrun_config_world_writable_refused "writable by others" sysrun "$SYSRUN" wineserver
chmod 644 "$CONF"
cp "$CONF" "$CONF.good"
printf 'group=%s\n' "$GRP" >> "$CONF"
expect_refused sysrun_config_duplicate_refused "invalid or unprotected config" sysrun "$SYSRUN" wineserver
cp "$CONF.good" "$CONF"
truncate -s 4096 "$CONF"
expect_refused sysrun_config_oversize_refused "invalid or unprotected config" sysrun "$SYSRUN" wineserver
cp "$CONF.good" "$CONF"
printf 'malformed\n' >> "$CONF"
expect_refused sysrun_config_malformed_refused "invalid or unprotected config" sysrun "$SYSRUN" wineserver
cp "$CONF.good" "$CONF"
echo "bogus=1" >> "$CONF"
expect_refused sysrun_config_unknown_key_refused "unknown config key" sysrun "$SYSRUN" wineserver
cp "$CONF.good" "$CONF"
# Keys the launcher does not use but other readers of sysrun.conf do (accounts provider, wex-is-admin).
printf 'admin_group=sudo\nbuiltin_administrator=administrator\n' >> "$CONF"
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "sysrun_config_account_keys_accepted: $OUT"
case "$OUT" in *"READY"*) ok "sysrun_config_account_keys_accepted" ;; *) fail "account keys output: $OUT" ;; esac
cp "$CONF.good" "$CONF"; rm -f "$CONF.good"
mv "$CONF" "$CONF.real"; ln -s "$CONF.real" "$CONF"
expect_refused sysrun_config_symlink_refused "invalid or unprotected config" sysrun "$SYSRUN" wineserver
rm -f "$CONF"; mv "$CONF.real" "$CONF"
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the config tests: $OUT"

# 5. The setgid bit does not apply: no_new_privs, a copy without the bit, a user who is in the system group.
expect_refused sysrun_no_new_privs_refused "no_new_privs" run_as "$USR" setpriv --no-new-privs "$SYSRUN" wineserver
cp "$SYSRUN" "$FIX/libexec/no-setgid"; chmod 0755 "$FIX/libexec/no-setgid"
expect_refused sysrun_without_setgid_refused "effective group is not the system group" sysrun "$FIX/libexec/no-setgid" wineserver
rm -f "$FIX/libexec/no-setgid"
usermod -a -G "$GRP" "$USR"
expect_refused sysrun_user_in_system_group_refused "member of the system group" sysrun "$SYSRUN" wineserver
gpasswd -d "$USR" "$GRP" >/dev/null
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the group tests: $OUT"

# 5a. admins_user and the capability. Without either no server of the system role starts.
cp "$SYSRUN" "$FIX/libexec/no-cap"; chown "root:$GRP" "$FIX/libexec/no-cap"; chmod 2755 "$FIX/libexec/no-cap"
expect_refused sysrun_without_capability_refused "lacks its file capability" sysrun "$FIX/libexec/no-cap" wineserver
rm -f "$FIX/libexec/no-cap"
cp "$CONF" "$CONF.good"
for bad in "" "admins_user=nosuch$$" "admins_user=root" "admins_user=$USR"; do
    grep -v '^admins_user=' "$CONF.good" > "$CONF"; [ -z "$bad" ] || echo "$bad" >> "$CONF"
    why="names no account"; [ "$bad" != "admins_user=$USR" ] || why="the invoking user is the account"
    expect_refused "sysrun_admins_user_refused_[$bad]" "$why" sysrun "$SYSRUN" wineserver
done
cp "$CONF.good" "$CONF"; rm -f "$CONF.good"
# the user can neither change the launcher nor give a copy its rights
for c in "chmod 0777 $SYSRUN" "chown $USR $SYSRUN" "setcap cap_setuid=ep $SYSRUN"; do
    ! runuser -u "$USR" -- $c 2>/dev/null || fail "the user could run: $c"
done
! runuser -u "$USR" -- sh -c ": > '$SYSRUN'" 2>/dev/null || fail "the user could write the launcher"
[ "$(getcap "$SYSRUN")" = "$SYSRUN cap_setuid=ep" ] && [ "$(stat -c '%a %U:%G' "$SYSRUN")" = "2755 root:$GRP" ] ||
    fail "the launcher changed: $(getcap "$SYSRUN") $(stat -c '%a %U:%G' "$SYSRUN")"
ok sysrun_user_cannot_change_the_launcher
# An elevated program may have replaced a program of the machine root, or a folder there: then it is admins_user's.
# Everything outside the machine root, and the machine root itself, stays root's.
for f in "$M/drive_c/windows/system32/wineboot.exe" "$M/drive_c/windows/system32/services.exe" "$M/drive_c/windows/system32" "$M/drive_c"; do
    chown "$ADM_UID" "$f"
    OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "refused although $f is only admins_user's: $OUT"
    chmod o+w "$f"; expect_refused "sysrun_admins_world_writable_$(basename "$f")" "writable by others" sysrun "$SYSRUN" wineserver
    chmod o-w "$f"; chown root "$f"
done
ok sysrun_admins_files_below_the_machine_root_accepted
for f in "$FIX/bin/wineserver" "$FIX/bin/wine" "$FIX/lib/ntdll.so" "$M" "$FIX/bin"; do
    chown "$ADM_UID" "$f"
    expect_refused "sysrun_admins_owned_$(basename "$f")_refused" "not owned by root" sysrun "$SYSRUN" wineserver
    chown root "$f"
done
# a link in the machine root to a file outside it: what counts there is root
install -m 0755 -o "$ADM_UID" /dev/null "$FIX/outside.exe"
mv "$M/drive_c/windows/system32/services.exe" "$M/services.kept"; ln -s "$FIX/outside.exe" "$M/drive_c/windows/system32/services.exe"
expect_refused sysrun_admins_file_outside_through_a_link_refused "not owned by root" sysrun "$SYSRUN" wineserver
rm "$M/drive_c/windows/system32/services.exe" "$FIX/outside.exe"; mv "$M/services.kept" "$M/drive_c/windows/system32/services.exe"
# the machine root reached through a link of root's
ln -s "$M" "$FIX/mlink"; sed -i "s|^machine_root=.*|machine_root=$FIX/mlink|" "$CONF"; chown "$ADM_UID" "$M/drive_c/windows/system32/services.exe"
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "refused through a linked machine root: $OUT"
chown root "$M/drive_c/windows/system32/services.exe"; sed -i "s|^machine_root=.*|machine_root=$M|" "$CONF"; rm "$FIX/mlink"
ok sysrun_admins_files_below_a_linked_machine_root_accepted
OUT="$(sysrun "$SYSRUN" wineserver </dev/null)" || fail "control after the admins_user tests: $OUT"
# Root cannot use it either (every file is writable by root).
OUT="$("$SYSRUN" wineserver 2>&1 </dev/null)" && rc=0 || rc=$?
[ "$rc" -ne 0 ] || fail "root was allowed to run the launcher"
ok sysrun_root_refused

# 6. Success: identity, dumpability, environment, descriptors.
# A stand-in server (the launcher-started program, listening where the real server does) for the wineboot-init mode.
mkfifo "$FIX/hold"; chmod 0666 "$FIX/hold"
sleep 300 > "$FIX/hold" & FIFO_PID=$!   # keeps the fifo's write side open
runuser -u "$USR" -- "$SYSRUN" wineserver < "$FIX/hold" > "$OUTDIR/hold.txt" 2>&1 & SYS_PID=$!
for _ in $(seq 1 50); do grep -q '^READY' "$OUTDIR/hold.txt" 2>/dev/null && break; sleep 0.1; done
grep -q '^READY' "$OUTDIR/hold.txt" || fail "held process did not start: $(cat "$OUTDIR/hold.txt")"
TPID="$(sed -n 's/^PID //p' "$OUTDIR/hold.txt")"
exec 7</etc/hostname   # an inherited descriptor that must not reach the program
POISON=(WINEDLLPATH=/tmp/evil WINEDLLOVERRIDES=ntdll=n WINEDEBUG=+all WINELOADER=/tmp/evil/wine
        WINESERVER=/tmp/evil/wineserver WINESERVERSOCKET=7 WINEPREFIX=/tmp/evil-prefix WINEARCH=win32
        WINE_MACHINE_ROOT=/tmp/evil-machine LD_PRELOAD=/tmp/evil.so LD_LIBRARY_PATH=/tmp/evil
        LD_AUDIT=/tmp/evil.so HOME=/tmp/evil-home USER=evil LOGNAME=evil PATH=/tmp/evil:/usr/bin
        SHELL=/tmp/evil/sh BASH_ENV=/tmp/evil/env IFS=x LANG=de_DE.UTF-8 LC_ALL=C 'LC_TIME=bad;value'
        DISPLAY=:0 'WAYLAND_DISPLAY=wayland-0' XDG_RUNTIME_DIR=/run/user/1000 TZ=Evil/Zone)
# Control: the poison survives runuser (so the program's output below is the launcher's doing).
CONTROL="$(runuser -u "$USR" -- env "${POISON[@]}" printenv WINEDLLPATH LD_PRELOAD 2>/dev/null)"
[ "$CONTROL" = "$(printf '/tmp/evil\n/tmp/evil.so')" ] || fail "control: the poisoned variables do not reach the user's process: $CONTROL"

for mode in wineserver wineboot-init; do
    OUT="$(sysrun "${POISON[@]}" "$SYSRUN" $mode </dev/null 7</etc/hostname)" || fail "$mode failed: $OUT"
    echo "$OUT" > "$OUTDIR/$mode.txt"
    ENVS="$(grep '^ENV ' <<<"$OUT" | cut -c5-)"
    for bad in WINEDLLPATH WINEDLLOVERRIDES WINEDEBUG WINELOADER WINESERVER WINEARCH WINE_MACHINE_ROOT \
               LD_PRELOAD LD_LIBRARY_PATH LD_AUDIT SHELL BASH_ENV IFS TZ; do
        ! grep -q "^$bad=" <<<"$ENVS" || fail "$mode: $bad reached the program"
    done
    if [ "$mode" = wineboot-init ]; then
        grep -qx "WINEPREFIX=$M" <<<"$ENVS" || fail "$mode: WINEPREFIX is not the machine root: $ENVS"
        grep -qx "WINESERVERSOCKET=3" <<<"$ENVS" || fail "$mode: the server socket is not passed as descriptor 3"
    else
        grep -qx "WINEPREFIX=/home/$USR/.wine" <<<"$ENVS" || fail "$mode: WINEPREFIX is not the passwd home's prefix: $ENVS"
    fi
    grep -qx "HOME=/home/$USR" <<<"$ENVS" || fail "$mode: HOME is not the passwd home"
    grep -qx "USER=$USR" <<<"$ENVS" && grep -qx "LOGNAME=$USR" <<<"$ENVS" || fail "$mode: USER or LOGNAME wrong"
    grep -qx "PATH=/usr/bin:/bin" <<<"$ENVS" || fail "$mode: PATH is not fixed"
    grep -qx "LANG=de_DE.UTF-8" <<<"$ENVS" && grep -qx "LC_ALL=C" <<<"$ENVS" || fail "$mode: LANG or LC_ALL not passed"
    ! grep -q "^LC_TIME=" <<<"$ENVS" || fail "$mode: an LC_ value with unsafe characters was passed"
    if [ "$mode" = wineboot-init ]; then
        grep -qx "DISPLAY=:0" <<<"$ENVS" && grep -qx "WAYLAND_DISPLAY=wayland-0" <<<"$ENVS" &&
            grep -qx "XDG_RUNTIME_DIR=/run/user/1000" <<<"$ENVS" || fail "wineboot-init: display variables not passed"
    else
        ! grep -qE "^(DISPLAY|WAYLAND_DISPLAY|XDG_RUNTIME_DIR)=" <<<"$ENVS" || fail "wineserver: display variables passed"
    fi
    [ "$mode" = wineboot-init ] || ! grep -q "^WINESERVERSOCKET=" <<<"$ENVS" || fail "wineserver: WINESERVERSOCKET reached the program"
    [ "$(grep -c '^ENV ' <<<"$OUT")" -le 12 ] || fail "$mode: unexpected extra variables: $ENVS"
    ok "sysrun_${mode}_environment_clean"
    # only the server has admins_user, as its saved uid
    wantuid="$USR_UID"; [ "$mode" != wineserver ] || wantuid="$ADM_UID"
    grep -qx "UID $USR_UID $USR_UID $wantuid" <<<"$OUT" || fail "$mode: uids are not ($USR_UID $USR_UID $wantuid): $(grep '^UID' <<<"$OUT")"
    grep -qx "CAPS 0 0 0" <<<"$OUT" || fail "$mode: capabilities reached the program: $(grep '^CAPS' <<<"$OUT")"
    # the stand-in server drops the effective group as the real server does; the client keeps it
    wantgid="$USR_GID $SYS_GID $SYS_GID"; [ "$mode" != wineserver ] || wantgid="$USR_GID $USR_GID $SYS_GID"
    grep -qx "GID $wantgid" <<<"$OUT" || fail "$mode: gids are not ($wantgid): $(grep '^GID' <<<"$OUT")"
    grep -qx "DUMPABLE 0" <<<"$OUT" || fail "$mode: process is dumpable"
    grep -qx "AT_SECURE 1" <<<"$OUT" || fail "$mode: AT_SECURE is not set"
    grep -qx "CWD /" <<<"$OUT" || fail "$mode: cwd is not /"
    want="FD 0 FD 1 FD 2 "; [ "$mode" != wineboot-init ] || want="FD 0 FD 1 FD 2 FD 3 "
    [ "$(grep '^FD ' <<<"$OUT" | sort | tr '\n' ' ')" = "$want" ] || fail "$mode: inherited fds: $(grep '^FD ' <<<"$OUT" | tr '\n' ' ')"
    ok "sysrun_${mode}_identity_dumpable_fds"
done
grep -qx "ARG 0 wineserver" "$OUTDIR/wineserver.txt" && ! grep -q "^ARG 1" "$OUTDIR/wineserver.txt" ||
    fail "wineserver argument list is not fixed"
grep -qx "ARG 0 wine" "$OUTDIR/wineboot-init.txt" &&
    grep -qx "ARG 1 $M/drive_c/windows/system32/wineboot.exe" "$OUTDIR/wineboot-init.txt" &&
    grep -qx "ARG 2 --init" "$OUTDIR/wineboot-init.txt" && ! grep -q "^ARG 3" "$OUTDIR/wineboot-init.txt" ||
    fail "wineboot-init argument list is not fixed"
ok sysrun_fixed_argument_lists
exec 7<&-
# A user whose own prefix would be somewhere else still gets the prefix of the passwd home.
OUT="$(run_as "$USR2" "$SYSRUN" wineserver </dev/null)" && grep -qx "ENV WINEPREFIX=/home/$USR2/.wine" <<<"$OUT" ||
    fail "second user did not get the prefix of the passwd home: $OUT"
ok sysrun_prefix_from_passwd_home

# 6a. A domain account's name (Winbind with winbind use default domain = no, docs/DOMAIN_LOGON.md): "FLAT\user" is
#     accepted, and nothing else with a backslash: a second backslash, an empty or too long domain, an empty user, a
#     character the plain rule does not allow. (useradd --badname: shadow refuses a backslash otherwise.)
mkdom()   # mkdom NAME HOME: a throw-away account of this name and home
{
    useradd --badname -M -N -s /bin/bash -d "$2" "$1" || fail "useradd $1"
    DOM_USERS+=("$1"); DOM_HOMES+=("$2")
    install -d -m 0755 -o "$(id -u "$1")" "$2" "$2/.wine"
}
DOM_USERS=(); DOM_HOMES=()
FLAT="WSR$$"
mkdom "$FLAT\\wexu" "/home/wsrdom-$$-1"
OUT="$(run_as "$FLAT\\wexu" "$SYSRUN" wineserver </dev/null)" || fail "a domain account was refused: $OUT"
grep -qxF "ENV USER=$FLAT\\wexu" <<<"$OUT" && grep -qxF "ENV LOGNAME=$FLAT\\wexu" <<<"$OUT" &&
    grep -qx "ENV WINEPREFIX=/home/wsrdom-$$-1/.wine" <<<"$OUT" || fail "a domain account's environment is wrong: $OUT"
ok sysrun_domain_account_name_accepted
n=2
for bad in "$FLAT\\a\\b" '\a' "ABCDEFGHIJKLMNOP\\a" "$FLAT\\" "$FLAT\\a;b" "$FLAT\\a b"; do
    # an empty user part and a name starting with a backslash cannot be made by useradd either: skip those it refuses
    if ! useradd --badname -M -N -s /bin/bash -d "/home/wsrdom-$$-$n" "$bad" 2>/dev/null; then n=$((n + 1)); continue; fi
    DOM_USERS+=("$bad"); DOM_HOMES+=("/home/wsrdom-$$-$n")
    install -d -m 0755 -o "$(id -u "$bad")" "/home/wsrdom-$$-$n" "/home/wsrdom-$$-$n/.wine"
    OUT="$(run_as "$bad" "$SYSRUN" wineserver </dev/null 2>&1)" && rc=0 || rc=$?
    [ "$rc" -ne 0 ] && grep -q 'cannot use the passwd entry' <<<"$OUT" || fail "the account name [$bad] was not refused for its name: $OUT"
    n=$((n + 1))
done
[ "${#DOM_USERS[@]}" -ge 4 ] || fail "too few refused names could be tried (${#DOM_USERS[@]})"
ok sysrun_malformed_domain_account_names_refused
for u in "${DOM_USERS[@]}"; do userdel "$u" 2>/dev/null || true; done
rm -rf "${DOM_HOMES[@]}"
DOM_USERS=(); DOM_HOMES=()

# 6b. The server the launcher connects to: a replacement server that the user started without the launcher, a
#     missing server, and a server in another user's prefix are refused. The stand-in started above sits at the
#     real place; its process has the user's real and effective group and the system group as saved group.
HPID="$(sed -n 's/^PID //p' "$OUTDIR/hold.txt")"
ST="$(awk '/^Gid:/ { print $2, $3, $4 }' "/proc/$HPID/status")"
[ "$ST" = "$USR_GID $USR_GID $SYS_GID" ] || fail "stand-in server gids are not (user, user, $GRP): $ST"
ok sysrun_server_effective_group_dropped_saved_kept
[ "$(stat -c %U "/proc/$HPID/environ")" = root ] ||
    fail "the server after dropping the effective group is dumpable (its /proc/pid/environ is not root-owned)"
ok sysrun_server_non_dumpable_after_setegid
expect_refused sysrun_no_server_refused "no server socket of the user" run_as "$USR2" "$SYSRUN" wineboot-init </dev/null
# a replacement server of the second user, run directly (no launcher)
mkfifo "$FIX/hold2"; chmod 0666 "$FIX/hold2"
sleep 300 > "$FIX/hold2" & FIFO2_PID=$!
runuser -u "$USR2" -- env WINEPREFIX="/home/$USR2/.wine" "$FIX/bin/wineserver" < "$FIX/hold2" > "$OUTDIR/hold2.txt" 2>&1 & SYS2_PID=$!
for _ in $(seq 1 50); do grep -q '^READY' "$OUTDIR/hold2.txt" 2>/dev/null && break; sleep 0.1; done
grep -q '^SERVING' "$OUTDIR/hold2.txt" || fail "replacement server did not start: $(cat "$OUTDIR/hold2.txt")"
expect_refused sysrun_replacement_server_refused "the server was not started by this launcher" \
    run_as "$USR2" "$SYSRUN" wineboot-init </dev/null
kill "$FIFO2_PID" 2>/dev/null || true; wait "$SYS2_PID" 2>/dev/null || true
expect_refused sysrun_no_server_after_replacement_exits "no server socket of the user" \
    run_as "$USR2" "$SYSRUN" wineboot-init </dev/null
# a server with the system group as its saved group, but without admins_user as its saved user (BXSRV-25): the peer test
# is the one that session 0 and ntdll use, too (include/wine/wex_sysrun_peer.h)
gcc -O2 -Wall -o "$FIX/libexec/asgroup" "$SRC_DIR/../../scripts/sysrun_asgroup.c"
chown "root:$GRP" "$FIX/libexec/asgroup"; chmod 2755 "$FIX/libexec/asgroup"
sleep 300 > "$FIX/hold2" & FIFO2_PID=$!
runuser -u "$USR2" -- env WINEPREFIX="/home/$USR2/.wine" "$FIX/libexec/asgroup" "$FIX/bin/wineserver" < "$FIX/hold2" > "$OUTDIR/hold2.txt" 2>&1 & SYS2_PID=$!
for _ in $(seq 1 50); do grep -q '^READY' "$OUTDIR/hold2.txt" 2>/dev/null && break; sleep 0.1; done
grep -q '^SERVING' "$OUTDIR/hold2.txt" && grep -qx "GID $(id -g "$USR2") $(id -g "$USR2") $SYS_GID" "$OUTDIR/hold2.txt" &&
    grep -qx "UID $USR2_UID $USR2_UID $USR2_UID" "$OUTDIR/hold2.txt" || fail "the server with the group only did not start: $(cat "$OUTDIR/hold2.txt")"
expect_refused sysrun_server_with_the_group_only_refused "the server was not started by this launcher" \
    run_as "$USR2" "$SYSRUN" wineboot-init </dev/null
kill "$FIFO2_PID" 2>/dev/null || true; wait "$SYS2_PID" 2>/dev/null || true

# 7. ptrace and /proc/pid/mem by the user fail against the started process, and work against the user's own
#    process (control).
cat > "$FIX/ptrace_try.py" <<'EOF'
import ctypes, os, sys, signal
libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
def attach(pid):
    r = libc.ptrace(16, pid, None, None)   # PTRACE_ATTACH
    e = ctypes.get_errno()
    if r == 0:
        os.waitpid(pid, 0)
        libc.ptrace(17, pid, None, None)   # PTRACE_DETACH
    return r, e
def memopen(pid):
    try:
        os.close(os.open("/proc/%d/mem" % pid, os.O_RDONLY))
        return 0
    except OSError as ex:
        return ex.errno
target = int(sys.argv[1])
child = os.fork()
if child == 0:
    signal.pause()
    os._exit(0)
r, e = attach(child)
cm = memopen(child)
os.kill(child, signal.SIGKILL); os.waitpid(child, 0)
print("CONTROL_ATTACH", r, e, "CONTROL_MEM", cm)
r, e = attach(target)
print("TARGET_ATTACH", r, e, "TARGET_MEM", memopen(target))
EOF
PT="$(runuser -u "$USR" -- python3 -I "$FIX/ptrace_try.py" "$TPID" 2>&1)" || fail "ptrace helper failed: $PT"
echo "$PT"
case "$PT" in
    *"CONTROL_ATTACH 0 "*"CONTROL_MEM 0"*) ;;
    *) fail "positive control: the user cannot ptrace or read the memory of its own child (container policy?): $PT" ;;
esac
case "$PT" in
    *"TARGET_ATTACH -1 1 "*"TARGET_MEM 13"*|*"TARGET_ATTACH -1 13 "*"TARGET_MEM 13"*) ok sysrun_ptrace_and_mem_denied ;;
    *) fail "ptrace or /proc/pid/mem of the started process was not denied (EPERM=1, EACCES=13): $PT" ;;
esac
kill "$FIFO_PID" 2>/dev/null || true; FIFO_PID=""
wait "$SYS_PID" 2>/dev/null || true; SYS_PID=""

# 7b. winlogon-values (KNOWN_BUGS BXSRV-14): the two Winlogon values from the machine hive, which the user cannot read;
#     "absent" (3) and "could not be read" (77) are different statuses.
hive()   # hive LINE...: the machine hive with LINEs in the Winlogon key, between two keys that must not count
{
    { printf 'WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n'
      printf '[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogo] 1\n"Shell"="wrong.exe"\n\n'
      printf '[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon] 1700000000\n#time=1d9a0000000000\n'
      printf '"Userinit"="secret.exe"\n'
      [ $# = 0 ] || printf '%s\n' "$@"
      printf '\n[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon\\\\Notify] 1\n"Shell"="wrong2.exe"\n'; } > "$M/system.reg"
    chown "root:$GRP" "$M/system.reg"; chmod 0660 "$M/system.reg"
}
values()   # values WANT-STATUS WANT-STDOUT
{
    local out rc=0
    out="$(runuser -u "$USR" -- "$SYSRUN" winlogon-values 2>"$FIX/values.err")" || rc=$?
    [ "$rc" = "$1" ] && [ "$out" = "$2" ] || fail "winlogon-values: status $rc (want $1), output [$out] (want [$2]), $(cat "$FIX/values.err")"
}
hive '"Shell"="explorer.exe"' '"AutoRestartShell"=dword:00000001'
! runuser -u "$USR" -- cat "$M/system.reg" >/dev/null 2>&1 || fail "the user can read the fixture's hive"
values 0 $'Shell=explorer.exe\nAutoRestartShell=1'
ok sysrun_winlogon_values_both
hive '"AutoRestartShell"=dword:00000000'; values 0 'AutoRestartShell=0'
hive '"shell"="C:\\kiosk dir\\kiosk.exe \"a b\""'; values 0 'Shell=C:\kiosk dir\kiosk.exe "a b"'
hive '"Shell"="C:\\caf\xe9\\\x30ad\x30aa\xd83d\xdda5.exe"'; values 0 $'Shell=C:\\caf\xc3\xa9\\\xe3\x82\xad\xe3\x82\xaa\xf0\x9f\x96\xa5.exe'
hive '"Shell"=""'; values 0 'Shell='
ok sysrun_winlogon_values_one_and_escapes
hive '"Shell"="first.exe"'
printf '\n[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon] 1\n"Shell"="last.exe"\n' >> "$M/system.reg"; values 0 'Shell=last.exe'
ok sysrun_winlogon_values_last_section_counts_as_when_loaded
hive; values 3 ''
hive '"Shell"=str(2):"x.exe"'; values 3 ''   # not a plain string: as absent, as before
ok sysrun_winlogon_values_absent_is_status_3
# could not be read: a line break in the value (it would forge an output line), each check of the file, no file
hive '"Shell"="a.exe\nAutoRestartShell=0"'; values 77 ''
hive '"Shell"="not closed'; values 77 ''
hive '"Shell"="explorer.exe"'; mv "$M/system.reg" "$M/real.reg"; values 77 ''
ln -s "$M/real.reg" "$M/system.reg"; values 77 ''; rm "$M/system.reg"
mkfifo "$M/system.reg"; chown "root:$GRP" "$M/system.reg"; values 77 ''; rm "$M/system.reg"
mv "$M/real.reg" "$M/system.reg"; values 0 'Shell=explorer.exe'
chmod 0662 "$M/system.reg"; values 77 ''; chmod 0660 "$M/system.reg"
chgrp "$USR_GID" "$M/system.reg"; values 77 ''; chgrp "$GRP" "$M/system.reg"
chown "$USR2" "$M/system.reg"; chmod 0660 "$M/system.reg"; values 77 ''   # another account's file
cp "$CONF" "$CONF.good"; echo "session0_user=$USR2" >> "$CONF"
values 0 'Shell=explorer.exe'                                             # but session 0's is fine: it saves the hive
mv "$CONF.good" "$CONF"; chown root "$M/system.reg"; chmod 0660 "$M/system.reg"
printf 'MZ' > "$M/system.reg"; values 77 ''
ok sysrun_winlogon_values_unreadable_is_status_77
hive '"Shell"="explorer.exe"'
for a in -- "$M/user.reg" Userinit; do
    expect_refused "sysrun_winlogon_values_extra_argument_$(basename -- "$a")" "usage" sysrun "$SYSRUN" winlogon-values "$a"
done
# nothing of the caller's environment changes what is read
[ "$(runuser -u "$USR" -- env HOME=/tmp WINEPREFIX=/tmp WINE_MACHINE_ROOT=/tmp WEX_MACHINE_ROOT=/tmp "$SYSRUN" winlogon-values 2>&1)" = Shell=explorer.exe ] ||
    fail "the caller's environment changed winlogon-values"
# the process that has read the hive: stopped with its output blocked, a full pipe, and neither traced nor read
hive "\"Shell\"=\"$(head -c 200000 /dev/zero | tr '\0' a)\""
mkfifo "$FIX/values.pipe"; chmod 0666 "$FIX/values.pipe"
exec 6<>"$FIX/values.pipe"
runuser -u "$USR" -- "$SYSRUN" winlogon-values >&6 2>/dev/null & VAL_PID=$!
for _ in $(seq 1 50); do VPID="$(pgrep -u "$USR" -x wex-sysrun)" && break; sleep 0.1; done
sleep 0.5; [ -n "${VPID:-}" ] && kill -0 "$VPID" || fail "winlogon-values did not stay at its full pipe"
PT="$(runuser -u "$USR" -- python3 -I "$FIX/ptrace_try.py" "$VPID" 2>&1)" || fail "ptrace helper failed: $PT"
kill "$VPID" 2>/dev/null || true; wait "$VAL_PID" 2>/dev/null || true; exec 6>&-
grep -q '^CONTROL_ATTACH 0 .*CONTROL_MEM 0' <<<"$PT" && grep -qE '^TARGET_ATTACH -1 .*TARGET_MEM 13' <<<"$PT" ||
    fail "the user can trace or read the process that has read the hive: $PT"
ok sysrun_winlogon_values_fixed_input_and_not_traceable

# 7c. The logon with these values: the session script itself, as the user, with a Wine that only writes down what it is
#     asked to start. A kiosk Shell replaces Explorer, AutoRestartShell=0 ends the session with the shell, and a hive
#     that cannot be read is logged before the default is taken.
L="$FIX/logon"; install -d -m 0755 "$L"
cat > "$L/wine" <<'EOF'
#!/bin/bash
[ "$1" = explorer.exe ] && case "$2" in /desktop=*|/shell) printf '%s|' "$@" >> "$HOME/started"; echo >> "$HOME/started"; exit 5 ;; esac
exit 0
EOF
printf '#!/bin/bash\n[ "$1" != -k0 ]\n' > "$L/wineserver"   # -k0: no server is left
printf '#!/bin/bash\necho normal\n' > "$L/bootmode"
cp -r "$SRC_DIR/../../scripts/lib" "$SRC_DIR/../../scripts/wine-explorer-session.sh" "$SRC_DIR/../../scripts/wine-explorer-session-common.sh" "$L/"
chmod -R u=rwX,go=rX "$L"; chmod 0755 "$L/wine" "$L/wineserver" "$L/bootmode"
UPFX="/home/$USR/.wine"; mkdir -p "$UPFX/drive_c"; touch "$UPFX/user.reg" "$UPFX/.update-timestamp"; chown -R "$USR" "/home/$USR"
logon()   # logon [LAUNCHER]: the session; what it started is in /home/$USR/started, its log in .wine-session.log
{
    rm -f "/home/$USR/started"
    timeout 60 runuser -u "$USR" -- env -i HOME="/home/$USR" USER="$USR" PATH=/usr/bin:/bin WINE="$L/wine" WEX_WINESERVER="$L/wineserver" \
        WIDTH=800 HEIGHT=600 WEX_SYSRUN="${1:-$SYSRUN}" WEX_BOOTMODE_HELPER="$L/bootmode" WEX_LIB_DIR="$L/lib" \
        WEX_MACHINE_ROOT="$M" WEX_THEME_DATA_DIR=/nonexistent WEX_SHELL_PGREP=/bin/false WEX_SHELL_MARKER_WAIT=1 \
        WEX_SHELL_RESTART_DELAY=0 WEX_SHELL_RESTARTS=2 WEX_SHELL_WAIT=0.1 bash "$L/wine-explorer-session.sh" </dev/null || true
    pkill -u "$USR" || true   # the session's policy refresh, which waits for a shell in the background
}
started() { [ "$(cat "/home/$USR/started" 2>/dev/null)" = "$1" ] || fail "$2: the session started [$(cat "/home/$USR/started" 2>/dev/null)], want [$1]; $(cat "/home/$USR/.wine-session.log")"; }
for link in system.reg userdef.reg; do ln -sfn "$M/$link" "$UPFX/$link"; done
hive '"Shell"="C:\\kiosk\\kiosk.exe"' '"AutoRestartShell"=dword:00000000'
logon; started 'explorer.exe|/desktop=Default,800x600|C:\kiosk\kiosk.exe|' "kiosk shell"
grep -q 'AutoRestartShell is off' "/home/$USR/.wine-session.log" || fail "AutoRestartShell=0 was not seen: $(cat "/home/$USR/.wine-session.log")"
ok logon_kiosk_shell_and_no_restart_from_the_machine_hive
hive; logon
want='explorer.exe|/desktop=Default,800x600|/shell|'
started "$want"$'\n'"$want"$'\n'"$want" "no values"
! grep -q 'could not be read' "/home/$USR/.wine-session.log" || fail "absent values were logged as unreadable"
ok logon_defaults_when_the_values_are_absent
hive '"Shell"="kiosk.exe"' '"AutoRestartShell"=dword:00000000'; logon /nonexistent/wex-sysrun
started "$want"$'\n'"$want"$'\n'"$want" "no launcher"
grep -q "Winlogon's Shell could not be read" "/home/$USR/.wine-session.log" || fail "an unreadable hive was not logged: $(cat "/home/$USR/.wine-session.log")"
ok logon_unreadable_hive_is_logged_before_the_default
rm "$UPFX/system.reg"; install -m 0600 -o "$USR" "$M/system.reg" "$UPFX/system.reg"; logon /nonexistent/wex-sysrun
started 'explorer.exe|/desktop=Default,800x600|kiosk.exe|' "a prefix with its own hive"
ok logon_own_hive_is_read_as_before

# 8. The setup script installs the launcher by default; WEX_SYSRUN_ENABLE=0 opts out.
S="$FIX/setup"; mkdir -p "$S/m/drive_c/windows/system32"
setup_run()
{
    env -u WEX_SYSRUN_ENABLE WEX_MACHINE_ROOT="$S/m" WEX_SKEL_PFX="$S/skel" WEX_BACKUP_DIR="$S/bk" WEX_MACHINE_GROUP="$GRP" WEX_ADMINS_USER="$ADMU" \
        WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_DIR="$S/lib" WEX_SYSRUN_CONF="$S/etc/sysrun.conf" WEX_SESSION0=0 WEX_ELEVATION=0 "$@" \
        bash "$SRC_DIR/../../scripts/setup-machine-root.sh" --update >/dev/null 2>&1
}
setup_run || fail "setup failed"
[ "$(stat -c '%a %U:%G' "$S/lib/wex-sysrun")" = "2755 root:$GRP" ] || fail "default setup: wrong launcher mode"
[ "$(getcap "$S/lib/wex-sysrun")" = "$S/lib/wex-sysrun cap_setuid=ep" ] || fail "default setup: the launcher lacks its capability"
grep -qx "admins_user=$ADMU" "$S/etc/sysrun.conf" || fail "default setup: no admins_user in sysrun.conf"
[ -f "$S/etc/sysrun.conf" ] || fail "default setup: no sysrun.conf"
ok setup_installs_launcher_by_default
# the tree is the account's (docs/ELEVATED_FILE_OWNERSHIP.md, C7), the machine root's own folder and the hives root's; a
# later run leaves what an elevated program locked or opened, and what a user made in a folder open to users
C="$S/m/drive_c"; PUB="$C/users/Public/Documents"
own() { stat -c '%U:%G:%a' "$1"; }
is() { [ "$(own "$1")" = "$2" ] || fail "$3: $1 is $(own "$1"), want $2"; }
for d in "$C" "$C/windows" "$C/windows/system32"; do is "$d" "$ADMU:$GRP:2775" "first setup"; done
is "$S/m" "root:$GRP:2775" "first setup"; is "$PUB" "$ADMU:$GRP:1777" "first setup"
PRD="$C/ProgramData"; is "$PRD" "$ADMU:$GRP:1777" "first setup"      # open to users (BWO-2), our own folders in it closed
is "$PRD/Microsoft" "$ADMU:$GRP:2775" "first setup"; is "$PRD/WineExplorer/appx-catalog" "$ADMU:$GRP:2775" "first setup"
mkdir -p "$C/Program Files/App"
put() { install -m "$1" -o "$2" -g "$3" /dev/null "$4"; }
folder() { install -d -m "$1" -o "$2" -g "$3" "$4"; }
folder 2770 "$ADMU" "$GRP" "$C/Program Files/App/locked"; put 0600 "$ADMU" "$GRP" "$C/Program Files/App/locked/key"
put 0660 "$ADMU" "$GRP" "$C/Program Files/App/admins.dat"; put 4775 "$ADMU" "$GRP" "$C/Program Files/App/setuid.exe"
folder 2777 "$ADMU" "$GRP" "$C/Program Files/App/open"; put 0664 "$USR2" "$GRP" "$C/Program Files/App/open/users.txt"
folder 0700 "$USR2" "$GRP" "$C/Program Files/App/open/private"; put 0600 "$USR2" "$USR_GID" "$C/Program Files/App/open/private/note"
put 0644 "$USR2" "$USR_GID" "$PUB/letter.txt"; folder 0755 "$USR2" "$USR_GID" "$PUB/album"; put 0644 "$USR2" "$USR_GID" "$PUB/album/picture"
folder 1777 "$ADMU" "$GRP" "$PRD/App"; folder 0755 "$USR2" "$USR_GID" "$PRD/App/mine"; put 0644 "$USR2" "$USR_GID" "$PRD/App/mine/state"
put 0644 "$USR2" "$USR_GID" "$PRD/users.txt"
runuser -u "$USR2" -- ln -s users.txt "$PRD/users.link"; ln -s App "$PRD/ours.link"          # links: a user's, and root's
put 0644 "$USR2" "$USR_GID" "$FIX/outside"; chown "$USR2" "$FIX/outside"; ln "$FIX/outside" "$PRD/twonames.txt"   # a user's file with a name elsewhere
put 0664 "$USR2" "$GRP" "$C/Program Files/App/app.exe"     # installed before step 3: the user's, in a closed folder
put 0600 "$USR2" "$GRP" "$C/Program Files/App/old.key"     # the same, locked then
put 0644 root root "$C/windows/new.dll"                    # a package's
for i in 1 2; do
    setup_run || fail "setup run $i over an elevated program's files failed"
    is "$C/Program Files/App/locked" "$ADMU:$GRP:2770" "run $i"; is "$C/Program Files/App/locked/key" "$ADMU:$GRP:600" "run $i"
    is "$C/Program Files/App/admins.dat" "$ADMU:$GRP:660" "run $i"; is "$C/Program Files/App/setuid.exe" "$ADMU:$GRP:775" "run $i"
    is "$C/Program Files/App/open" "$ADMU:$GRP:2777" "run $i"; is "$C/Program Files/App/open/users.txt" "$USR2:$GRP:664" "run $i"
    is "$C/Program Files/App/open/private/note" "$USR2:$(getent group "$USR_GID" | cut -d: -f1):600" "run $i"
    [ "$(stat -c %U:%a "$PUB/letter.txt")" = "$USR2:644" ] && [ "$(stat -c %U:%a "$PUB/album/picture")" = "$USR2:644" ] ||
        fail "run $i took a user's shared documents: $(own "$PUB/letter.txt") $(own "$PUB/album/picture")"
    is "$PRD" "$ADMU:$GRP:1777" "run $i"; is "$PRD/App" "$ADMU:$GRP:1777" "run $i"; is "$PRD/Microsoft" "$ADMU:$GRP:2775" "run $i"
    [ "$(stat -c %U:%a "$PRD/users.txt" "$PRD/App/mine" "$PRD/App/mine/state" | tr '\n' ' ')" = "$USR2:644 $USR2:755 $USR2:644 " ] ||
        fail "run $i took what a user made in ProgramData"
    [ "$(stat -c %U "$PRD/users.link")" = "$USR2" ] && runuser -u "$USR2" -- cat "$PRD/users.link" >/dev/null || fail "run $i took a user's link"
    [ "$(stat -c %U "$PRD/ours.link")" = "$ADMU" ] && runuser -u "$USR2" -- ls "$PRD/ours.link/" >/dev/null || fail "run $i: a link of ours is not followed"
    [ "$(stat -c %U:%h "$PRD/twonames.txt" 2>&1)" = "$USR2:2" ] || fail "run $i removed a user's file with a second name"
    runuser -u "$USR2" -- sh -c "echo more >> '$PUB/letter.txt'" || fail "run $i: the user cannot change the own letter"
    is "$C/Program Files/App/app.exe" "$ADMU:$GRP:775" "run $i"; is "$C/Program Files/App/old.key" "$ADMU:$GRP:600" "run $i"
    is "$C/windows/new.dll" "$ADMU:$GRP:775" "run $i"; is "$PUB" "$ADMU:$GRP:1777" "run $i"
done
! runuser -u "$USR2" -- sh -c "echo x >> '$C/Program Files/App/app.exe'" 2>/dev/null || fail "the user who installed a program can still change it"
ok setup_tree_is_admins_users_and_keeps_owners_and_modes
# a folder that a service opened to users keeps its mode; the trusted folders in ProgramData are nobody's to plant
folder 0777 "$USR" "$GRP" "$PRD/service"
setup_run WEX_SESSION0_USER="$USR" || fail "setup with a service's folder failed"
is "$PRD/service" "$ADMU:$GRP:777" "a service's open folder"
mv "$PRD/Microsoft" "$S/ms"; folder 0755 "$USR2" "$USR_GID" "$PRD/Microsoft"
! setup_run || fail "setup took a user's folder as ProgramData's Microsoft"
[ "$(stat -c %U "$PRD/Microsoft")" = "$USR2" ] || fail "a refused setup changed the planted folder"
rmdir "$PRD/Microsoft"; runuser -u "$USR2" -- ln -s /tmp "$PRD/Microsoft"
! setup_run || fail "setup followed a link named Microsoft in ProgramData"
rm "$PRD/Microsoft"; mv "$S/ms" "$PRD/Microsoft"; setup_run || fail "setup failed after the folder was put back"
ok setup_keeps_open_folders_and_refuses_planted_ones
# an account that is a person's: a login shell, or a uid of the people's range
! setup_run WEX_ADMINS_USER="$USR2" || fail "setup took an account with a login shell"
usermod -s /usr/sbin/nologin "$USR2"
! setup_run WEX_ADMINS_USER="$USR2" || fail "setup took an account outside the system range"
usermod -s /bin/bash "$USR2"
grep -qx "admins_user=$ADMU" "$S/etc/sysrun.conf" || fail "a refused setup changed sysrun.conf"
ok setup_refuses_a_persons_account
rm -rf "$S/lib" "$S/etc"
setup_run WEX_SYSRUN_ENABLE=0 || fail "setup with WEX_SYSRUN_ENABLE=0 failed"
[ ! -e "$S/lib/wex-sysrun" ] && [ ! -e "$S/etc/sysrun.conf" ] || fail "WEX_SYSRUN_ENABLE=0 still installed the launcher"
ok setup_opt_out_with_enable_0

echo "=== wex-sysrun: $PASS checks passed ==="
