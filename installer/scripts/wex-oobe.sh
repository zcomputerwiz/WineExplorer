#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Runner for Stage 3 OOBE: the stages "oobe" and "cleanup" (wex-setup-common.sh)
set -e

source "$(dirname -- "${BASH_SOURCE[0]}")/wex-setup-common.sh"

STAGE=$(wex_setup_stage)
case "$STAGE" in oobe|cleanup) ;; *) exit 0 ;; esac
SETUP_DIR=/etc/wineexplorer/setup
# oobe.exe was done, its accounts are made, and the power went before the runner could say so: it must not make them again
if [ "$STAGE" = oobe ] && [ -e "$SETUP_DIR/stage-oobe-done" ]; then
    STAGE=cleanup
    wex_setup_renew_homes || echo "warning: an account's files may be incomplete" >&2
fi

echo "=== Starting WineExplorer Out-of-Box Experience (OOBE; stage $STAGE) ==="

COORDINATOR_PID=""
X_PID=""
WEX_SETUP_LOG=/var/log/wineexplorer-oobe.log
rm -f "$WEX_SETUP_LAST"

cleanup() {
    echo "Cleaning up OOBE session..."
    rm -f /run/wex-oobe/stage
    if [ -n "$COORDINATOR_PID" ] && kill -0 "$COORDINATOR_PID" 2>/dev/null; then
        kill "$COORDINATOR_PID" 2>/dev/null || true
        wait "$COORDINATOR_PID" 2>/dev/null || true
    fi
    rm -rf /run/wex-oobe
    wex_setup_stop_xorg
}
trap 'status=$? command=$BASH_COMMAND; cleanup; wex_setup_failed "$status" "$command"' EXIT
trap 'WEX_SETUP_STOPPED=1; exit 130' INT
trap 'WEX_SETUP_STOPPED=1; exit 143' TERM HUP

# Dismiss plymouth immediately so boot doesn't hang
plymouth --quit 2>/dev/null || true

OOBE_IN_TEMPLATE=   # not known, when this start only cleans up
if [ "$STAGE" = oobe ]; then
# Ensure permissions on setup directory and logs
mkdir -p /etc/wineexplorer/setup /var/lib/wexsetup /var/log
touch /var/log/wineexplorer-oobe.log

wex_setup_prepare_user
wex_setup_mend_begun
chown wexsetup:adm /var/log/wineexplorer-oobe.log
chmod 660 /var/log/wineexplorer-oobe.log

wex_setup_start_xorg

# Ensure OOBE's bare Xorg uses the keyboard layout published by Setup before the first key press.
if [ -x /usr/local/sbin/wex-apply-regional ]; then
    DISPLAY=:0 /usr/local/sbin/wex-apply-regional --apply-x11 || echo "Warning: could not apply keyboard layout for OOBE" >&2
fi

# Query active X resolution dynamically
RES=$(wex_setup_resolution)
echo "Detected display resolution: $RES"

# Ensure root-owned component licenses directory
mkdir -p /etc/wineexplorer/component-licenses
chown root:root /etc/wineexplorer/component-licenses
chmod 755 /etc/wineexplorer/component-licenses

# Launch OOBE setup coordinator as root
mkdir -p /run/wex-oobe
chown root:root /run/wex-oobe
chmod 755 /run/wex-oobe
echo "oobe" > /run/wex-oobe/stage
chown root:root /run/wex-oobe/stage
chmod 644 /run/wex-oobe/stage
/usr/local/bin/wex-components --oobe-coordinator &
COORDINATOR_PID=$!

# Run oobe.exe inside dedicated wine prefix as wexsetup: a copy of the template, not the template itself. Wine writes
# the runner's profile into the hives it runs in (shell folders, volatile environment), and the template must name no
# profile (B221: wex-personalize-prefix --strip at install) for the accounts that OOBE and later Setup create from it.
export WEX_SETUP_PREFIX=/var/lib/wexsetup/.wine
rm -rf "$WEX_SETUP_PREFIX"
OOBE_IN_TEMPLATE=0
# without the copy, OOBE runs in the template itself, through this link: the prefix stays wexsetup's ~/.wine, the only
# one whose server the system role's launcher starts, and only it can read the machine's hives (BXSRV-14)
wex_copy_prefix /etc/skel/.wine "$WEX_SETUP_PREFIX" && chown -R wexsetup:wexsetup "$WEX_SETUP_PREFIX" ||
    { echo "Cannot copy the template prefix for OOBE; running in the template itself" >&2; OOBE_IN_TEMPLATE=1
      rm -rf "$WEX_SETUP_PREFIX"; ln -s /etc/skel/.wine "$WEX_SETUP_PREFIX"; }
wex_setup_run OOBE OOBE /etc/wineexplorer/setup/stage-oobe-done "$RES" oobe.exe
fi

# The accounts are made: a start after a power cut goes on here, and everything below can be done twice.
sync
wex_setup_set_stage cleanup
wex_setup_drop_unfinished || echo "warning: an account that was given up may still be there" >&2

rm -rf /var/lib/wexsetup/.wine   # the copy, or only the link
if [ "$OOBE_IN_TEMPLATE" != 0 ]; then
    # OOBE ran in the template (the copy failed), or may have: it names the runner's profile again, so strip it once more
    /usr/local/bin/wex-personalize-prefix --strip /etc/skel/.wine wexsetup root ||
        echo "warning: the template prefix may name wexsetup (B221)" >&2
fi

# Terminate coordinator and revoke authority
rm -f /run/wex-oobe/stage
if [ -n "$COORDINATOR_PID" ]; then
    kill "$COORDINATOR_PID" 2>/dev/null || true
    wait "$COORDINATOR_PID" 2>/dev/null || true
    COORDINATOR_PID=""
fi
rm -rf /run/wex-oobe

# Display :0 must be free before the stage file is removed at the end: LightDM may start as soon as it is gone (B181)
wex_setup_stop_xorg

# Apply automatic updates choice
UPDATES_CHOICE="on"
if [ -f /etc/wineexplorer/setup/automatic-updates ]; then
    UPDATES_CHOICE=$(tr -d ' \r\n' < /etc/wineexplorer/setup/automatic-updates | tr '[:upper:]' '[:lower:]')
fi
mkdir -p /etc/apt/apt.conf.d
if [ "$STAGE" = cleanup ] && [ ! -e "$SETUP_DIR/automatic-updates" ] && [ -e /etc/apt/apt.conf.d/20auto-upgrades ]; then
    UPDATES_CHOICE=   # applied before the power went: the choice's file was removed after that
elif [ "$UPDATES_CHOICE" = "off" ] || [ "$UPDATES_CHOICE" = "no" ] || [ "$UPDATES_CHOICE" = "0" ]; then
    echo "Disabling automatic updates (/etc/apt/apt.conf.d/20auto-upgrades)..."
    UPDATES_CHOICE=0
else
    echo "Enabling automatic updates (/etc/apt/apt.conf.d/20auto-upgrades)..."
    UPDATES_CHOICE=1
fi
[ -z "$UPDATES_CHOICE" ] || wex_put_output /etc/apt/apt.conf.d/20auto-upgrades 0644 \
    printf 'APT::Periodic::Update-Package-Lists "%s";\nAPT::Periodic::Unattended-Upgrade "%s";\n' "$UPDATES_CHOICE" "$UPDATES_CHOICE"

# Folders in /home from the system before this one (OS-146): useradd has given them to the new accounts, unless something went wrong
if [ -x /usr/local/sbin/wex-home-handover ]; then
    /usr/local/sbin/wex-home-handover --pending || echo "Warning: an old home folder could not be given to its account" >&2
fi

# Clean up temporary setup user and files
pkill -9 -u wexsetup 2>/dev/null || true
rm -rf "/var/cache/wineexplorer/prefetch/$(id -u wexsetup 2>/dev/null || echo none)"
userdel -r -f wexsetup 2>/dev/null || true
rm -rf /var/lib/wexsetup /etc/skel/.wine/drive_c/users/wexsetup
chown -R root:root /etc/skel/.wine 2>/dev/null || true
rm -f /etc/polkit-1/rules.d/49-wexsetup.rules
rm -f /etc/sudoers.d/wexsetup
mkdir -p /etc/wineexplorer
chmod 755 /etc/wineexplorer 2>/dev/null || true
chown root:adm /var/log/wineexplorer-*.log 2>/dev/null || true
chmod 640 /var/log/wineexplorer-*.log 2>/dev/null || true
# The rest of the installation's folder (an answer file has passwords), and the stage file last, when all of the above is on the disk: a
# start after a power cut cleans up again as long as it is there, and the logon screen comes once it is gone.
if [ -d "$SETUP_DIR" ]; then
    chown root:root "$SETUP_DIR"
    find "$SETUP_DIR" -mindepth 1 -maxdepth 1 ! -name stage -exec rm -rf -- {} +
fi
sync
rm -f "$SETUP_DIR/stage"
rm -rf "$SETUP_DIR"
sync -- /etc/wineexplorer
# (without the file their condition keeps them from starting; so not before it is gone)
systemctl disable wex-setup.service wex-oobe.service 2>/dev/null || true

# Start default display manager
systemctl restart display-manager.service || systemctl restart lightdm.service || true
echo "=== OOBE completed successfully ==="
