#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Runner for Stage 2 GUI-mode Setup: the stages "gui" and "machine" (wex-setup-common.sh)
set -e

source "$(dirname -- "${BASH_SOURCE[0]}")/wex-setup-common.sh"

STAGE=$(wex_setup_stage)
case "$STAGE" in gui|machine) ;; *) exit 0 ;; esac

WEX_SETUP_LOG=/var/log/wineexplorer-setup.log X_PID=""
rm -f "$WEX_SETUP_LAST"
trap 'wex_setup_failed $? "$BASH_COMMAND"' EXIT
trap 'WEX_SETUP_STOPPED=1; exit 143' TERM HUP INT

echo "=== Starting WineExplorer GUI-mode Setup (stage $STAGE) ==="

# Dismiss plymouth immediately so boot doesn't hang
plymouth --quit 2>/dev/null || true
[ "$STAGE" != gui ] || systemctl --no-block start wex-setup-screen@starting.service 2>/dev/null || true

# Ensure permissions on setup directory and logs
mkdir -p /etc/wineexplorer/setup /var/lib/wexsetup /var/log
touch /var/log/wineexplorer-setup.log

[ "$STAGE" != gui ] || wex_setup_new_template
wex_setup_prepare_user
chown wexsetup:adm /var/log/wineexplorer-setup.log
chmod 660 /var/log/wineexplorer-setup.log

# ("machine" can do without Xorg: what it shows is the text screen below)
wex_setup_start_xorg || { [ "$STAGE" = machine ]; rm -f "$WEX_SETUP_LAST"; }

if [ "$STAGE" = gui ]; then
    # Query active X resolution dynamically
    RES=$(wex_setup_resolution)
    echo "Detected display resolution: $RES"

    # Run setup.exe inside dedicated wine prefix as wexsetup.
    # Do not remove staged keyboard/locale/location files so an interrupted Setup resumes from the user's choice.
    rm -f /etc/wineexplorer/setup/owner /etc/wineexplorer/setup/workgroup /etc/wineexplorer/setup/stage-oobe
    wex_setup_first_start
    wex_setup_run "GUI-mode Setup" Setup /etc/wineexplorer/setup/stage-gui-done "$RES" setup.exe -newsetup

    # The answers are given (setup.exe's files, the computer's name, the Administrator's password): from here on a start after a power
    # cut asks nothing again and goes on below. They reach the disk first.
    sync
    wex_setup_set_stage machine
fi

# From here on nothing is asked and nothing is shown for minutes, which looks like a computer that hangs, and somebody turns it off: Setup's text
# screen says what goes on, until the restart. (It takes the console from Xorg, which stays for Wine.)
systemctl --no-block start wex-setup-screen@working.service 2>/dev/null || true

# setup.exe stages these settings; publish them with root ownership for their consumers. (One that is no good is said and left out.)
for name in owner workgroup keyboard locale location; do wex_setup_publish "$name" || true; done
if [ -x /usr/local/sbin/wex-apply-regional ]; then
    /usr/local/sbin/wex-apply-regional \
        --keyboard-file /etc/wineexplorer/keyboard \
        --locale-file /etc/wineexplorer/locale || echo "Regional settings application failed"
fi

# Template prefix for new users (AccountsService copies /etc/skel into each new home): their first logon then
# does not build a prefix.  The runner's own profile folder is dropped; Wine creates each user's on first use.
# (After a power cut below the template can be the machine root's already: it has all this then, and no registry of its own.)
OWNER_REG=""
if wex_setup_template_done; then
    echo "The template prefix belongs to the machine root already: it is left as it is"
else
if [ -f /etc/wineexplorer/owner ]; then
    OWNER_TMP=$(mktemp /tmp/wex-owner.XXXXXX.reg)
    if wex_setup_owner_reg /etc/wineexplorer/owner "$OWNER_TMP" 2>/dev/null; then
        OWNER_REG=$OWNER_TMP
        chmod 644 "$OWNER_REG"
    else
        rm -f -- "$OWNER_TMP"
    fi
fi
wex_drop_empty_programs /etc/skel/.wine/drive_c   # (of a wineboot below that a power cut stopped)
# (Mono and Gecko come from the package's files, and the machine root takes them from here: wex_wine_overrides)
status=0
OWNER_REG="$OWNER_REG" WINEDLLOVERRIDES="$(wex_wine_overrides addons)" su -s /bin/bash wexsetup -c '
    export WINEPREFIX=/etc/skel/.wine WINELINKFAKEDLLS=1 WINEDLLOVERRIDES WINEDEBUG=-all
    /usr/local/bin/wine wineboot -u; status=$?
    if [ -n "$OWNER_REG" ] && [ -f "$OWNER_REG" ]; then
        /usr/local/bin/wine regedit.exe /S "$OWNER_REG" || echo "Owner registry import failed"
    fi
    /usr/local/bin/wineserver -w
    exit $status
' > >(wex_setup_tee) 2>&1 || status=$?
[ -z "$OWNER_REG" ] || rm -f -- "$OWNER_REG"
if [ "$status" != 0 ] || [ ! -s /etc/skel/.wine/system.reg ] || [ ! -s /etc/skel/.wine/drive_c/windows/system32/kernel32.dll ]; then
    wex_setup_say "Template prefix generation failed (status $status)."
    exit 1
fi
fi
rm -rf /etc/skel/.wine/drive_c/users/wexsetup /var/lib/wexsetup/.wine
# the hives still name the runner's profile here: wex-setup-machine.sh copies them into the machine root (session 0's
# own HKCU keeps that profile, B221) and then strips the template (setup-machine-root.sh)
find /etc/skel/.wine -name "*.tmp" -delete 2>/dev/null || true

# Split prefix into shared machine root (/var/lib/wineexplorer/machine) and per-user symlinks
if [ -x /usr/local/bin/wex-setup-machine.sh ]; then
    # the package's markers (present by default since 2026-11-18; package-wine.sh) turn the system tier's session 0 on
    # (docs/SYSTEM_TIER_WORK_ORDERS.md) and enforce elevation ("Enforced elevation on an installed machine")
    WEX_SETUP_ENV=()
    # setup turns session 0 on by itself (decision 2, 2026-11-23); since R4c a launcher-started server needs it, so
    # there is no machine without it any more, whatever the package's markers say
    WEX_SETUP_ENV+=(WEX_SESSION0=1)
    if [ -f /usr/local/share/wineexplorer/elevation.enable ]; then WEX_SETUP_ENV+=(WEX_ELEVATION=1); else WEX_SETUP_ENV+=(WEX_ELEVATION=0); fi
    # a test image (WEX_DWM_COMPOSITION=1 at packaging): new accounts get desktop composition on
    [ ! -f /usr/local/share/wineexplorer/dwm-composition.enable ] || WEX_SETUP_ENV+=(WEX_DWM_COMPOSITION=1)
    # When it fails the stage stays "machine": without the machine's files OOBE makes accounts that cannot log on.
    rm -f "$WEX_SETUP_LAST"; status=0
    env "${WEX_SETUP_ENV[@]}" /usr/local/bin/wex-setup-machine.sh > >(wex_setup_tee) 2>&1 || status=$?
    if [ "$status" != 0 ]; then echo "Machine root setup failed (status $status)" >&2; exit 1; fi
    rm -f "$WEX_SETUP_LAST"
fi

# The built-in Administrator account (docs/SAFE_MODE_WORKORDER.md C4; the package creates it locked) gets the
# Administrator password that setup.exe gave root, as a copy of root's hash. With no password both stay locked:
# an empty password would let every local user su to it.
if getent passwd administrator >/dev/null 2>&1; then
    root_hash=$(getent shadow root | cut -d: -f2)
    case "$root_hash" in
        ''|'*'|'!'*) echo "No Administrator password: the Administrator account stays locked" ;;
        *) printf 'administrator:%s\n' "$root_hash" | chpasswd -e && echo "Administrator account: password set" ;;
    esac
    unset root_hash
fi

chown root:adm /var/log/wineexplorer-setup.log 2>/dev/null || true
chmod 640 /var/log/wineexplorer-setup.log 2>/dev/null || true

wex_setup_stop_xorg

echo "=== GUI-mode Setup stage finished ==="

# The machine's files are complete, and on the disk before the stage says so
sync
wex_setup_set_stage oobe

# Reboot into Stage 3 OOBE
sleep 1
reboot
