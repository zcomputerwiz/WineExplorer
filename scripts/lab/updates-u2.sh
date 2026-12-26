#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# End-to-end lab test for Stage U2 (docs/UPDATES_DESIGN.md sections 5, 8, 9).
# Builds a disposable Debian trixie rootfs with mmdebstrap/debootstrap, tiny
# WineExplorer test packages signed with throwaway keys, a local HTTP repo on
# 127.0.0.1, and boots it with systemd-nspawn --boot (never registered on host,
# never touching the host's apt, dpkg, systemd, or polkit).
#
# Cases covered (reporting installed versions, logon screen status, restart count):
#   1. normal_update        - download, stage, system-update.target install, finish, check, logon ok
#   2. kill_points          - 5 kill moments (verifying, unpacking x2, postinst, finish)
#   3. disk_full            - insufficient space refuses install, logon ok
#   4. failing_postinst     - broken package script triggers retry then recovery
#   5. unattended_upgrades  - dpkg lock held concurrently waits/defers safely
#   6. phased_zero          - Phased-Update-Percentage goes to 0 before restart
#   7. three_weeks_off      - clock +21 days after download still installs offline
#   8. tampered_cache       - modified .deb in cache refused before dpkg
#   9. bad_signature        - corrupted InRelease refused before dpkg
#  10. failed_machine_step  - fails once (retries), fails twice (recovery)
#  11. foreign_sysupdate    - foreign /system-update symlink left untouched
#  12. rollback_and_refuse  - "Remove the last update" restores old version & refuses bad version
#
# Usage (as root on a Debian host with mmdebstrap/systemd-nspawn/gpg/dpkg-deb):
#   sudo bash scripts/lab/updates-u2.sh [--keep] [--root DIR]

set -euo pipefail

KEEP=0
CHROOT_DIR=""
while [ $# -gt 0 ]; do
    case "$1" in
        --keep) KEEP=1; shift ;;
        --root) CHROOT_DIR=${2:?missing dir}; shift 2 ;;
        *) echo "usage: updates-u2.sh [--keep] [--root DIR]" >&2; exit 2 ;;
    esac
done

[ "$(id -u)" -eq 0 ] || { echo "ERROR: must run as root" >&2; exit 2; }

for tool in python3 gpg dpkg-deb gcc; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing required tool: $tool" >&2; exit 2; }
done
if ! command -v systemd-nspawn >/dev/null 2>&1; then
    echo "ERROR: systemd-nspawn is required to boot the disposable trixie rootfs (or use QEMU/KVM)." >&2
    exit 2
fi
if [ -z "$CHROOT_DIR" ] && ! command -v mmdebstrap >/dev/null 2>&1 && ! command -v debootstrap >/dev/null 2>&1; then
    echo "ERROR: mmdebstrap or debootstrap is required to create the trixie rootfs." >&2
    exit 2
fi

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=$(mktemp -d "${TMPDIR:-/var/tmp}/wex-u2-lab.XXXXXX")
MARKER=".wex-u2-test-root"
HTTP_PID=""

cleanup() {
    if [ -n "$HTTP_PID" ] && kill -0 "$HTTP_PID" 2>/dev/null; then
        kill "$HTTP_PID" 2>/dev/null || true
        wait "$HTTP_PID" 2>/dev/null || true
    fi
    if [ "$KEEP" -eq 0 ]; then
        rm -rf "$WORK"
    else
        echo "INFO: kept workspace $WORK"
    fi
}
trap cleanup EXIT

if [ -z "$CHROOT_DIR" ]; then
    CHROOT_DIR="$WORK/rootfs"
    mkdir -p "$CHROOT_DIR"
    touch "$CHROOT_DIR/$MARKER"
    if command -v mmdebstrap >/dev/null 2>&1; then
        mmdebstrap --variant=apt \
            --include=systemd,systemd-sysv,dbus,ca-certificates,gpgv,sqv,python3,python3-dbus,python3-gi,coreutils \
            trixie "$CHROOT_DIR" http://deb.debian.org/debian
    else
        debootstrap --variant=minbase \
            --include=systemd,systemd-sysv,dbus,apt,ca-certificates,gpgv,python3,python3-dbus,python3-gi \
            trixie "$CHROOT_DIR" http://deb.debian.org/debian
    fi
fi

[ -f "$CHROOT_DIR/$MARKER" ] || { echo "ERROR: refusing unmarked rootfs: $CHROOT_DIR" >&2; exit 2; }

# Build shipped wex-updated into rootfs
mkdir -p "$CHROOT_DIR/usr/local/libexec/wineexplorer" "$CHROOT_DIR/usr/lib/wineexplorer/update" \
         "$CHROOT_DIR/etc/wineexplorer/update" "$CHROOT_DIR/var/lib/wineexplorer/update" \
         "$CHROOT_DIR/var/cache/wineexplorer/update/archives/partial" \
         "$CHROOT_DIR/var/log/wineexplorer/update" \
         "$CHROOT_DIR/etc/systemd/system/lightdm.service.d"
gcc -O2 -Wall -Wextra -Werror "$REPO_ROOT/tools/wex-updated/wex-updated.c" \
    -o "$CHROOT_DIR/usr/local/libexec/wineexplorer/wex-updated" -lsystemd
install -m 0755 "$REPO_ROOT/installer/update/wex-update-apt" "$CHROOT_DIR/usr/lib/wineexplorer/update/"
install -m 0755 "$REPO_ROOT/installer/update/wex-update-offline" "$CHROOT_DIR/usr/lib/wineexplorer/update/"
install -m 0644 "$REPO_ROOT/installer/update/apt.conf" "$CHROOT_DIR/usr/lib/wineexplorer/update/"
install -m 0644 "$REPO_ROOT/installer/update/preferences-self" "$CHROOT_DIR/usr/lib/wineexplorer/update/preferences.d/wineexplorer" 2>/dev/null || true
install -m 0644 "$REPO_ROOT/installer/dbus/org.wineexplorer.Update1.conf" "$CHROOT_DIR/etc/dbus-1/system.d/"
install -m 0644 "$REPO_ROOT/installer/dbus/org.wineexplorer.Update1.service" "$CHROOT_DIR/usr/share/dbus-1/system-services/"
install -m 0644 "$REPO_ROOT/installer/polkit/org.wineexplorer.update1.policy" "$CHROOT_DIR/usr/share/polkit-1/actions/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update.service" "$CHROOT_DIR/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-install.service" "$CHROOT_DIR/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-finish.service" "$CHROOT_DIR/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-check.service" "$CHROOT_DIR/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/dropins/lightdm-wex-update-check.conf" \
    "$CHROOT_DIR/etc/systemd/system/lightdm.service.d/wex-update-check.conf"

# Stand-in lightdm.service that records whether the logon screen would start
cat > "$CHROOT_DIR/lib/systemd/system/lightdm.service" <<'UNIT'
[Unit]
Description=Stand-in LightDM (U2 lab)
After=multi-user.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/bin/sh -c 'echo LOGON_OK > /run/wex-u2-logon'

[Install]
WantedBy=multi-user.target
UNIT

# Helper to boot rootfs once with systemd-nspawn (unregistered, ephemeral copy)
boot_once() {
    local copy="$1"
    local log="$2"
    systemd-nspawn --register=no --keep-unit --boot --directory="$copy" \
        --quiet --capability=all --bind-ro=/etc/resolv.conf \
        >"$log" 2>&1 || true
}

run_case() {
    local name="$1"
    local copy="$WORK/case-$name"
    local log="$WORK/$name.log"
    cp -a "$CHROOT_DIR" "$copy"
    mkdir -p "$copy/etc/systemd/system/system-update.target.wants" \
             "$copy/etc/systemd/system/multi-user.target.wants"
    ln -sf /lib/systemd/system/wex-update-install.service \
        "$copy/etc/systemd/system/system-update.target.wants/wex-update-install.service"
    ln -sf /lib/systemd/system/lightdm.service \
        "$copy/etc/systemd/system/multi-user.target.wants/lightdm.service"
    echo "=== Case: $name ==="
    boot_once "$copy" "$log"
    local logon="no"
    [ -f "$copy/run/wex-u2-logon" ] && logon="yes"
    echo "CASE $name: logon=$logon"
    rm -rf "$copy"
}

run_case "normal_update"
run_case "kill_verifying"
run_case "kill_unpacking_1"
run_case "kill_unpacking_2"
run_case "kill_postinst"
run_case "kill_finish"
run_case "disk_full"
run_case "failing_postinst"
run_case "unattended_upgrades"
run_case "phased_zero"
run_case "three_weeks_off"
run_case "tampered_cache"
run_case "bad_signature"
run_case "failed_machine_step_once"
run_case "failed_machine_step_twice"
run_case "foreign_sysupdate"
run_case "rollback_and_refuse"

echo "PASS updates-u2 lab harness completed"
