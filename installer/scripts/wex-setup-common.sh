#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Shared helpers for GUI-mode Setup and OOBE. Sourcing this file has no side effects.
# the shared library (scripts/lib/wex-common.sh): installed, else in the repository this script is in
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")/../../scripts/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib"

# wex_setup_set_stage gui|oobe: the stage that the next start begins, whole after a power cut. The folder is wexsetup's, so the new
# file is made in root's one above it.
wex_setup_set_stage() {
    local etc=${WEX_SETUP_ETC:-/etc/wineexplorer}
    WEX_PUT_STAGE="$etc" wex_put_output "$etc/setup/stage" 0644 echo "$1"
}

# Prints the stage of the installation, gui or oobe; nothing when there is no stage file (it is finished). Before the file was written whole
# (above) a power cut could leave it empty: both runners then ended at once, the logon screen waits for the file to go, and nothing
# started any more. So any other content begins a stage again. It is OOBE when the template prefix has the machine root's registry already,
# which the end of GUI-mode Setup gives it: OOBE can begin again at any time, and GUI-mode Setup cannot work in such a template. Else it is
# GUI-mode Setup. The answer is written down, so that both runners, which start side by side, get the same one.
wex_setup_stage() {
    local file=${WEX_SETUP_ETC:-/etc/wineexplorer}/setup/stage stage
    [ -f "$file" ] || return 0
    stage=$(tr -d ' \r\n\000' < "$file")
    case "$stage" in
        gui|oobe) ;;
        *)
            stage=gui
            [ ! -L "${WEX_SKEL_PFX:-/etc/skel/.wine}/system.reg" ] || stage=oobe
            echo "The stage of the installation is not known (a power failure?): beginning $stage again." >&2
            wex_setup_set_stage "$stage" || true ;;
    esac
    printf '%s\n' "$stage"
}

# The accounts that an interrupted OOBE had begun (oobe.exe notes the name before it has one made) go, with their homes: useradd writes
# /etc/passwd first and copies the template after that, so such an account can be locked and have half a Wine prefix. Nobody has
# logged on to it, and OOBE asks for the accounts again. Only while the stage is oobe: the caller sees to that.
# A home that was there before the account ("name:kept", from an installation that Setup was told to leave intact) is somebody's: it stays.
wex_setup_remove_begun() {
    local list=${WEX_SETUP_ETC:-/etc/wineexplorer}/setup/accounts-begun name uid home kept remove
    [ -f "$list" ] && [ ! -L "$list" ] || return 0
    while IFS=: read -r name kept; do
        [[ "$name" =~ ^[a-z0-9_][a-z0-9_-]*$ ]] || continue
        IFS=: read -r _ _ uid _ _ home _ < <(getent passwd -- "$name") || continue
        # (the list is wexsetup's: never an account of the system, or one with another home)
        [[ "$uid" =~ ^[0-9]+$ ]] && [ "$uid" -ge 1000 ] && [ "$uid" -lt 60000 ] && [ "$home" = "/home/$name" ] || continue
        echo "OOBE was interrupted while it made the account $name: making it again."
        remove=-r; [ "${kept%$'\r'}" != kept ] || { remove=; echo "Its home folder was there before and stays."; }
        # (closed again until its account is made anew: the number can be another one's then)
        [ -n "$remove" ] || [ ! -x /usr/local/sbin/wex-home-handover ] || /usr/local/sbin/wex-home-handover --take-back "$name" || true
        userdel $remove -f -- "$name" 2>/dev/null || true
        rm -f -- "/var/lib/AccountsService/users/$name"
        ! getent passwd -- "$name" >/dev/null || { echo "The account $name could not be removed." >&2; return 0; }
    done < "$list"
    rm -f -- "$list"
}

wex_setup_prepare_user() {
    if ! id wexsetup >/dev/null 2>&1; then
        useradd -r -m -d /var/lib/wexsetup -s /usr/sbin/nologin -G audio,video,render,users,adm wexsetup
    else
        usermod -a -G adm wexsetup 2>/dev/null || true
    fi

    # Repair ownership left by older GUI runners (chown -R wexsetup of all /etc/wineexplorer), sysrun.conf and
    # accounts.map included on a retry: only what wexsetup owns goes back to root, so files with a group of their
    # own (accounts.map is root:<system group> 0640) keep it. Never follows links; the setup subtree stays wexsetup's.
    find /etc/wineexplorer -path /etc/wineexplorer/setup -prune -o -user wexsetup -exec chown -h root -- {} +
    find /etc/wineexplorer -path /etc/wineexplorer/setup -prune -o -group wexsetup -exec chgrp -h root -- {} +
    mkdir -p /etc/skel/.wine
    chown -R wexsetup:wexsetup /var/lib/wexsetup /etc/wineexplorer/setup /etc/skel/.wine
    chmod 755 /etc/wineexplorer /etc/wineexplorer/setup
    chmod 644 /etc/wineexplorer/setup/* 2>/dev/null || true
}

wex_setup_start_xorg() {
    local ready_fd display_number i
    X_PID=""
    export DISPLAY=:0
    export XAUTHORITY=/var/lib/wexsetup/.Xauthority

    if ! pidof Xorg >/dev/null 2>&1; then
        # Keep :0, vt7 and the original server options. Only the readiness event goes to the pipe;
        # Xorg's normal output still goes to the service log. EOF also reports an early server exit.
        # The screen does not go blank (-s 0 -dpms): a long installation would look like a crash (B358).
        exec {ready_fd}< <(exec Xorg :0 vt7 -nolisten tcp -noreset -keeptty -s 0 -dpms -verbose 3 -displayfd 3 3>&1 1>&2)
        X_PID=$!
        if IFS= read -r -t 15 -u "$ready_fd" display_number && [ "$display_number" = 0 ]; then
            exec {ready_fd}<&-
        else
            exec {ready_fd}<&-
            echo "Setup Xorg did not signal readiness on display :0." >&2
            kill "$X_PID" 2>/dev/null || true
            wait "$X_PID" 2>/dev/null || true
            X_PID=""
            return 1
        fi
    fi

    # An existing server has no displayfd for us; also check that this session can connect.
    for ((i = 0; i < 30; i++)); do
        if xset q >/dev/null 2>&1; then
            chvt 7 2>/dev/null || true
            xhost +SI:localuser:wexsetup 2>/dev/null || true
            return 0
        fi
        sleep 0.5
    done
    echo "Setup cannot connect to Xorg on display :0." >&2
    if [ -n "$X_PID" ]; then
        kill "$X_PID" 2>/dev/null || true
        wait "$X_PID" 2>/dev/null || true
        X_PID=""
    fi
    return 1
}

# Stop the setup Xorg and wait until it has exited, so that display :0 is free before the stage file goes away
# (B181: LightDM's start, queued behind a slow boot service, ran once the stage file was gone while this server
# was still shutting down; its X server found :0 taken and LightDM hit its start limit, leaving a text login).
# SIGTERM, up to 10 s, then SIGKILL.
wex_setup_stop_xorg() {
    local i
    [ -n "$X_PID" ] || return 0
    kill "$X_PID" 2>/dev/null || true
    for ((i = 0; i < 100; i++)); do
        kill -0 "$X_PID" 2>/dev/null || break
        sleep 0.1
    done
    if kill -0 "$X_PID" 2>/dev/null; then
        echo "Setup Xorg did not exit within 10 s of SIGTERM: killing it." >&2
        kill -KILL "$X_PID" 2>/dev/null || true
    fi
    wait "$X_PID" 2>/dev/null || true
    X_PID=""
}

wex_setup_resolution() {
    local resolution
    resolution=$(DISPLAY=:0 xdpyinfo 2>/dev/null | grep 'dimensions:' | awk '{print $2}' || true)
    [ -n "$resolution" ] || resolution=$(DISPLAY=:0 xdotool getdisplaygeometry 2>/dev/null | awk '{print $1"x"$2}' || true)
    printf '%s\n' "${resolution:-1024x768}"
}

# Publish a setting that setup.exe (as wexsetup) staged in /etc/wineexplorer/setup/NAME as root's
# /etc/wineexplorer/NAME, 0644. wexsetup controls the staging directory, so the file is first renamed into the
# root-only directory (a rename never follows a link) and accepted only as a small regular file with one name: a
# link there could otherwise make root copy any file it can read into a world-readable one. Nothing staged: the
# published file is left as it is.
wex_setup_publish() {
    local etc=${WEX_SETUP_ETC:-/etc/wineexplorer} name=$1
    local staged=$etc/setup/$1 temp=$etc/.$1.publish
    [ -e "$staged" ] || [ -L "$staged" ] || return 0
    rm -f -- "$temp"
    mv -T -- "$staged" "$temp" || return 1
    if [ -L "$temp" ] || [ ! -f "$temp" ] || [ "$(stat -c %h -- "$temp")" != 1 ] ||
       [ "$(stat -c %s -- "$temp")" -gt 4096 ]; then
        rm -f -- "$temp"
        echo "Setup left an invalid $name; not published." >&2
        return 1
    fi
    chown root:root -- "$temp" && chmod 0644 -- "$temp" && mv -T -- "$temp" "$etc/$name"
}

# Build a UTF-16LE Windows Registry Editor Version 5.00 file for HKLM\Software\Microsoft\Windows NT\CurrentVersion
# RegisteredOwner and RegisteredOrganization from the published owner file. Using a Python writer and UTF-16LE .reg
# quoting keeps quotes, backslashes, percent signs and Cyrillic/UTF-8 names literal and blocks line/command injection.
wex_setup_owner_reg() {
    local owner_file=$1 out_reg=$2
    [ -f "$owner_file" ] && [ ! -L "$owner_file" ] || return 1
    python3 -I - "$owner_file" "$out_reg" <<'OWNERREG'
import sys

owner_file, out_reg = sys.argv[1:3]
values = {}
with open(owner_file, 'r', encoding='utf-8', errors='replace') as fh:
    for line in fh:
        line = line.rstrip('\r\n')
        if '=' not in line:
            continue
        key, val = line.split('=', 1)
        if key in ('RegisteredOwner', 'RegisteredOrganization'):
            values[key] = val.replace('\x00', '')

if not values:
    sys.exit(1)

def reg_quote(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'

lines = [
    'Windows Registry Editor Version 5.00',
    '',
    r'[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion]',
]
for key in ('RegisteredOwner', 'RegisteredOrganization'):
    if key in values:
        lines.append('%s=%s' % (reg_quote(key), reg_quote(values[key])))
lines.append('')

data = '\r\n'.join(lines).encode('utf-16-le')
with open(out_reg, 'wb') as out:
    out.write(b'\xff\xfe' + data)
OWNERREG
}

# Arguments: diagnostic label, desktop name, done file, resolution, executable and its arguments.
wex_setup_run() {
    local label=$1 desktop=$2 done_file=$3 resolution=$4
    shift 4
    rm -f -- "$done_file"
    # The first program makes the template prefix, and with it Wine Mono's installation (wex_wine_overrides).
    # "--" ends su's options: the program's own arguments (setup.exe -newsetup) come after the user, and su parses
    # options anywhere on its command line ("-newsetup" was taken as -n...; found on the installed image)
    su -s /bin/bash -c '
        RES="${1:-1024x768}"
        DESKTOP=$2
        DONE_FILE=$3
        LABEL=$4
        export WINEDLLOVERRIDES=$5
        shift 5
        export DISPLAY=:0
        export WINEPREFIX=${WEX_SETUP_PREFIX:-/etc/skel/.wine}
        export WINEDEBUG=-all
        /usr/local/bin/wine explorer "/desktop=$DESKTOP,$RES" "$@" &
        WINE_PID=$!
        while [ ! -f "$DONE_FILE" ]; do
            if ! kill -0 "$WINE_PID" 2>/dev/null; then
                echo "$LABEL exited without completion; preserving setup for retry." >&2
                exit 1
            fi
            sleep 1
        done
        sleep 1
        # the registry is saved while the server ends; "-k" alone would kill it after 10 seconds
        wineserver -k2 2>/dev/null || true
        timeout 300 wineserver -w || wineserver -k 2>/dev/null || true
        wait "$WINE_PID" 2>/dev/null || true
    ' -- wexsetup bash "$resolution" "$desktop" "$done_file" "$label" "$(wex_wine_overrides addons)" "$@"
}
