#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Runner for Stage 3 OOBE
set -e

source "$(dirname -- "${BASH_SOURCE[0]}")/wex-setup-common.sh"

[ "$(wex_setup_stage)" = "oobe" ] || exit 0

echo "=== Starting WineExplorer Out-of-Box Experience (OOBE) ==="

COORDINATOR_PID=""
X_PID=""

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
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP

# Dismiss plymouth immediately so boot doesn't hang
plymouth --quit 2>/dev/null || true

# Ensure permissions on setup directory and logs
mkdir -p /etc/wineexplorer/setup /var/lib/wexsetup /var/log
touch /var/log/wineexplorer-oobe.log

wex_setup_prepare_user
wex_setup_remove_begun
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
cp -a /etc/skel/.wine "$WEX_SETUP_PREFIX" && chown -R wexsetup:wexsetup "$WEX_SETUP_PREFIX" ||
    { echo "Cannot copy the template prefix for OOBE; running in the template itself" >&2; OOBE_IN_TEMPLATE=1
      rm -rf "$WEX_SETUP_PREFIX"; ln -s /etc/skel/.wine "$WEX_SETUP_PREFIX"; }
wex_setup_run OOBE OOBE /etc/wineexplorer/setup/stage-oobe-done "$RES" oobe.exe
rm -rf "$WEX_SETUP_PREFIX"   # the copy, or only the link
if [ "$OOBE_IN_TEMPLATE" = 1 ]; then
    # the copy failed and OOBE ran in the template: it names the runner's profile again, so strip it once more
    [ -L /etc/skel/.wine/user.reg ] || /usr/local/bin/wex-personalize-prefix --strip /etc/skel/.wine wexsetup root ||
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

# Display :0 must be free before the stage file is removed below: LightDM may start as soon as it is gone (B181)
wex_setup_stop_xorg

# Apply automatic updates choice
UPDATES_CHOICE="on"
if [ -f /etc/wineexplorer/setup/automatic-updates ]; then
    UPDATES_CHOICE=$(tr -d ' \r\n' < /etc/wineexplorer/setup/automatic-updates | tr '[:upper:]' '[:lower:]')
fi
mkdir -p /etc/apt/apt.conf.d
if [ "$UPDATES_CHOICE" = "off" ] || [ "$UPDATES_CHOICE" = "no" ] || [ "$UPDATES_CHOICE" = "0" ]; then
    echo "Disabling automatic updates (/etc/apt/apt.conf.d/20auto-upgrades)..."
    cat <<'EOF' > /etc/apt/apt.conf.d/20auto-upgrades
APT::Periodic::Update-Package-Lists "0";
APT::Periodic::Unattended-Upgrade "0";
EOF
else
    echo "Enabling automatic updates (/etc/apt/apt.conf.d/20auto-upgrades)..."
    cat <<'EOF' > /etc/apt/apt.conf.d/20auto-upgrades
APT::Periodic::Update-Package-Lists "1";
APT::Periodic::Unattended-Upgrade "1";
EOF
fi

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
rm -rf /etc/wineexplorer/setup
rm -f /etc/polkit-1/rules.d/49-wexsetup.rules
rm -f /etc/sudoers.d/wexsetup
mkdir -p /etc/wineexplorer
chmod 755 /etc/wineexplorer 2>/dev/null || true
chown root:adm /var/log/wineexplorer-*.log 2>/dev/null || true
chmod 640 /var/log/wineexplorer-*.log 2>/dev/null || true
systemctl disable wex-setup.service wex-oobe.service 2>/dev/null || true

# Start default display manager
systemctl restart display-manager.service || systemctl restart lightdm.service || true
echo "=== OOBE completed successfully ==="
