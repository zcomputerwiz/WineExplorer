#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Shared helpers for GUI-mode Setup and OOBE. Sourcing this file has no side effects.
# the shared library (scripts/lib/wex-common.sh): installed, else in the repository this script is in
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")/../../scripts/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib"

# The stages of an installation after the text mode (/etc/wineexplorer/setup/stage). The logon screen waits until the file is gone; a start
# after a power cut begins the stage in it again. Only the runners write it (the text mode writes the first one), never setup.exe or oobe.exe:
#   gui      wex-gui-setup.sh: setup.exe asks its questions
#   machine  wex-gui-setup.sh: setup.exe is done; its settings are published, the template prefix and the machine root are made. No question
#            comes again, and everything in it can be done twice
#   oobe     wex-oobe.sh: oobe.exe, which makes the accounts
#   cleanup  wex-oobe.sh: oobe.exe is done; what the installation needed goes, this file last
# "oobe" is written after the file stage-oobe beside it. Without that one it is from a setup.exe before batch 1276, which wrote "oobe" itself,
# before the machine root was made, and means "machine".

# wex_setup_set_stage STAGE: the stage that the next start begins, whole after a power cut. The folder is wexsetup's, so the new files
# are made in root's one above it.
wex_setup_set_stage() {
    local etc=${WEX_SETUP_ETC:-/etc/wineexplorer}
    [ "$1" != oobe ] || WEX_PUT_STAGE="$etc" wex_put_output "$etc/setup/stage-oobe" 0644 echo done || return 1
    WEX_PUT_STAGE="$etc" wex_put_output "$etc/setup/stage" 0644 echo "$1"
}

# Is the template prefix the machine root's already? Its windows folder has moved there, or its registry is a link to the one there. setup.exe
# and the template's wineboot need a prefix of their own and cannot run in it any more.
wex_setup_template_done() {
    [ -L "${WEX_SKEL_PFX:-/etc/skel/.wine}/system.reg" ] || [ -d "$(wex_machine_root)/drive_c/windows/system32" ]
}

# The stage "gui" begins with a template prefix of its own making: setup.exe's first start makes it, and a power cut in that leaves empty
# program files, which Wine keeps and which would go into the machine root. Nothing else puts anything there (not the package, not the
# image, not the text mode). Only that path goes, itself when it is a link, and nothing of another file system.
wex_setup_new_template() {
    local template=${WEX_SKEL_PFX:-/etc/skel/.wine}
    if wex_setup_template_done || [ -L "$(dirname -- "$template")" ]; then return 0; fi
    rm -rf --one-file-system -- "$template"
}

# Prints the stage; nothing when there is no stage file (the installation is finished). An older version could leave the file empty
# (a power cut while it was written in place): both runners then ended at once and nothing started any more. So any other content begins a
# stage again: "machine" when the template is the machine root's already, else "gui". The answer is written down, so that both runners,
# which start side by side, get the same one.
wex_setup_stage() {
    local file=${WEX_SETUP_ETC:-/etc/wineexplorer}/setup/stage stage
    [ -f "$file" ] || return 0
    stage=$(tr -d ' \r\n\000' < "$file")
    case "$stage" in
        gui|machine|cleanup) ;;
        oobe)
            if [ ! -e "${file%/*}/stage-oobe" ]; then
                stage=machine
                echo "Setup's questions are answered, but the machine's files are not known to be complete: making them again." >&2
                wex_setup_set_stage "$stage" || true
            fi ;;
        *)
            stage=gui
            ! wex_setup_template_done || stage=machine
            echo "The stage of the installation is not known (a power failure?): beginning $stage again." >&2
            wex_setup_set_stage "$stage" || true ;;
    esac
    printf '%s\n' "$stage"
}

# When a runner cannot go on. It says what went wrong in the journal, in its log ($WEX_SETUP_LOG) and in WEX_SETUP_LAST, which is in memory: the
# disk can be full. The last line there is shown. The stage stays as it is, so the next start begins with the step that failed; there is no
# restart by itself, which with a full disk would go on for ever.
WEX_SETUP_LAST=${WEX_SETUP_LAST:-/run/wex-setup-last}
wex_setup_say() {
    echo "$*" >&2
    { printf '%s\n' "$*" | tee -a -- "$WEX_SETUP_LOG" >> "$WEX_SETUP_LAST"; } 2>/dev/null || true
}

# The output of a step, for the journal, the log and WEX_SETUP_LAST: STEP > >(wex_setup_tee) 2>&1. (Not a pipe: what the step leaves
# running would keep that open, and the runner would wait for it.)
wex_setup_tee() { tee -a -- "$WEX_SETUP_LOG" "$WEX_SETUP_LAST" 2>/dev/null; }

# wex_setup_failed STATUS COMMAND, from the runner's EXIT trap: unless it is done, or the computer goes down, Setup's text screen says that the
# installation stopped, and why; ENTER restarts (wex-setup-screen@.service). An unattended installation has it in the journal and on
# the serial port at once.
wex_setup_failed() {
    set +e
    if [ "$1" = 0 ] || [ -n "${WEX_SETUP_STOPPED:-}" ] || [ "$(systemctl is-system-running 2>/dev/null)" = stopping ]; then return 0; fi
    local line port=${WEX_DEBUG_SERIAL:-/dev/ttyS0}
    sleep 0.5   # (wex_setup_tee has the last lines)
    line=$(tr -d '\000-\010\013-\037' < "$WEX_SETUP_LAST" 2>/dev/null | grep -v '^[[:space:]]*$' | tail -n 1)
    [ -n "$line" ] || line="\"$2\" ended with status $1."
    wex_setup_stop_xorg
    echo "Setup could not complete the installation: $line (log: $WEX_SETUP_LOG)" >&2
    [ ! -e "$port" ] || timeout 2 sh -c 'printf "\r\n%s\r\n" "$1" > "$2"' sh "Setup could not complete the installation: $line" "$port" 2>/dev/null
    printf '%s\n' "$line" "$WEX_SETUP_LOG" > /run/wex-setup-failure
    systemctl stop wex-setup-screen@starting.service wex-setup-screen@working.service 2>/dev/null
    systemctl --no-block start wex-setup-screen@failed.service
}

wex_setup_prepare_user() {
    # Not in the group "video": while the text screen has the console, Xorg does not hold the graphics card, and the kernel gives it to
    # the next program that opens /dev/dri/card*. One of Wine's kept it, and Setup's window came on a black screen (BGFX-69).
    # Drawing needs "render" only.
    if ! id wexsetup >/dev/null 2>&1; then
        useradd -r -m -d /var/lib/wexsetup -s /usr/sbin/nologin -G audio,render,users,adm wexsetup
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

# OOBE was done and the power went before the runner's sync: the accounts and the names of their files are on the disk, the contents may not
# be, and an empty user.reg is an account without settings. So the prefix is put aside, and the first logon copies the template, whole
# (wex_init_prefix). It is never removed: mostly it is only the template's copy, but when the text mode left the file system intact, the home
# folder and the prefix in it can be those of the old system, with the user's programs and files. The template's other files are filled
# again where they are empty.
# The user does all of it, not root: something of the old system's can run already (a crontab's @reboot) and put a link in the place of a
# file or folder between two steps. Root only opens the template's file.
wex_setup_renew_homes() {
    local name uid home
    while IFS=: read -r name _ uid _ _ home _; do
        [ "$uid" -ge 1000 ] && [ "$uid" -lt 60000 ] && [ -d "$home/.wine" ] && [ ! -L "$home/.wine" ] && [ ! -L "$home" ] || continue
        wex_setup_renew_home "$name" "$home" || true
    done < <(getent passwd)
}

# NAME HOME: the template's files where they are empty or missing, and the prefix aside; 1 when it could not be put aside
wex_setup_renew_home() {
    local name=$1 home=$2 file own backup skel=${WEX_SKEL:-/etc/skel}
    for file in "$skel"/.[!.]*; do
        own=$home/${file##*/}
        if [ -f "$file" ] && [ -s "$file" ] && [ ! -L "$own" ] && { [ ! -e "$own" ] || { [ -f "$own" ] && [ ! -s "$own" ]; }; }; then
            runuser -u "$name" -- sh -c 'cat > "$1"' sh "$own" < "$file" || echo "warning: $own is empty, and could not be filled" >&2
        fi
    done
    [ -d "$home/.wine" ] && [ ! -L "$home/.wine" ] || return 0
    if backup=$(runuser -u "$name" -- bash -c "$(declare -f wex_prefix_aside)"'; wex_prefix_aside "$1"' bash "$home/.wine" < /dev/null); then
        echo "The files of $name may be incomplete (a power failure?): the first logon makes the prefix again; this one is in $backup"
    else
        echo "warning: the prefix of $name may be incomplete, and could not be put aside: it is still $home/.wine" >&2
        return 1
    fi
}

# OOBE was interrupted while it made the accounts. oobe.exe notes each name before it has the account made (setup/accounts-begun): useradd
# writes /etc/passwd first and the home folder after that, so such an account can be locked, without a home, or with half a Wine prefix.
# What is missing is made here, and oobe.exe, which asks for the accounts again, completes the same account (its names, its kind, its
# password). Nothing is removed: when the text mode left the file system intact, the home folder can be the one of the old system, with
# the files of a person who takes the same name again. What cannot be mended stops the installation: with half a prefix the account
# would count as whole.
wex_setup_mend_begun() {
    local list=${WEX_SETUP_ETC:-/etc/wineexplorer}/setup/accounts-begun name uid gid home
    [ -f "$list" ] && [ ! -L "$list" ] || return 0
    pwconv 2>/dev/null || true      # (an account without its line in the shadow file)
    while IFS=: read -r name _; do
        [[ "$name" =~ ^[a-z0-9_][a-z0-9_-]*$ ]] || continue
        IFS=: read -r _ _ uid gid _ home _ < <(getent passwd "$name") || continue
        # (the list is wexsetup's: never an account of the system, or one with another home)
        [[ "$uid" =~ ^[0-9]+$ ]] && [ "$uid" -ge 1000 ] && [ "$uid" -lt 60000 ] && [ "$home" = "/home/$name" ] && [ ! -L "$home" ] || continue
        echo "OOBE was interrupted while it made the account $name: it is completed now."
        getent group "$gid" >/dev/null || groupadd -g "$gid" "$name" || true
        if [ ! -e "$home" ]; then
            mkhomedir_helper "$name" 0077 "${WEX_SKEL:-/etc/skel}" || { wex_setup_say "The folder $home could not be made."; return 1; }
        elif [ -d "$home" ]; then
            wex_setup_hand_over "$uid:$gid" "$home"
            wex_setup_renew_home "$name" "$home" || { wex_setup_say "The files of the account $name could not be completed."; return 1; }
        fi
    done < "$list"
}

# OWNER HOME: what useradd had made and not handed over yet: the folder, and in it the names that the template has. No more: what is root's
# deeper in an old system's home is there on purpose (a backup, a container's files), and with hard links it can be the system's own files.
wex_setup_hand_over() {
    local file own skel=${WEX_SKEL:-/etc/skel}
    chown -h --from=0:0 "$1" "$2" || true
    for file in "$skel"/.[!.]*; do
        own=$2/${file##*/}
        [ ! -L "$own" ] && { [ -d "$own" ] || { [ -f "$own" ] && [ "$(stat -c %h -- "$own")" = 1 ]; }; } || continue
        chown -h --from=0:0 "$1" "$own" || true
    done
}

# After OOBE: an account that was begun and then given up for another name (Cancel, and the name changed) would stay on the Welcome screen,
# locked, perhaps an administrator. oobe.exe notes the accounts that it has finished (setup/accounts-finished); when that names no account
# that is there, nothing goes. The home folder stays in any case: it can be an old system's.
wex_setup_drop_unfinished() {
    local dir=${WEX_SETUP_ETC:-/etc/wineexplorer}/setup name uid home finished=' '
    [ -s "$dir/accounts-finished" ] && [ ! -L "$dir/accounts-finished" ] && [ -f "$dir/accounts-begun" ] && [ ! -L "$dir/accounts-begun" ] || return 0
    while IFS=:$'\r' read -r name _; do     # (a Windows program has written it: the line ends are its)
        [[ "$name" =~ ^[a-z0-9_][a-z0-9_-]*$ ]] && getent passwd "$name" >/dev/null && finished+="$name "
    done < "$dir/accounts-finished"
    [ "$finished" != ' ' ] || { echo "warning: no finished account is known: none goes" >&2; return 0; }
    while IFS=: read -r name _; do
        [[ "$name" =~ ^[a-z0-9_][a-z0-9_-]*$ ]] && [[ "$finished" != *" $name "* ]] || continue
        IFS=: read -r _ _ uid _ _ home _ < <(getent passwd "$name") || continue
        [[ "$uid" =~ ^[0-9]+$ ]] && [ "$uid" -ge 1000 ] && [ "$uid" -lt 60000 ] && [ "$home" = "/home/$name" ] || continue
        echo "The account $name was begun and given up for another one: it goes."
        # (its folder waits closed for an account of that name: the number can be the next account's)
        ! [ -x "${WEX_HOME_HANDOVER:-/usr/local/sbin/wex-home-handover}" ] || "${WEX_HOME_HANDOVER:-/usr/local/sbin/wex-home-handover}" --take-back "$name" || true
        userdel -f "$name" 2>/dev/null || true
        rm -f -- "/var/lib/AccountsService/users/$name"
    done < "$dir/accounts-begun"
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
        # The end of a server that fails comes through the pipe at once, so the limit is for one that hangs. A slow one is no failure: with
        # a disk of 120 requests a second Xorg took 16 s, and with a limit of 15 the installation ended there, at a text login.
        if IFS= read -r -t "${WEX_SETUP_XORG_WAIT:-300}" -u "$ready_fd" display_number && [ "$display_number" = 0 ]; then
            exec {ready_fd}<&-
        else
            exec {ready_fd}<&-
            wex_setup_say "Setup Xorg did not signal readiness on display :0."
            kill "$X_PID" 2>/dev/null || true
            wait "$X_PID" 2>/dev/null || true
            X_PID=""
            return 1
        fi
    fi

    # An existing server has no displayfd for us; also check that this session can connect.
    for ((i = 0; i < ${WEX_SETUP_XSET_TRIES:-240}; i++)); do
        [ -z "$X_PID" ] || kill -0 "$X_PID" 2>/dev/null || break
        if xset q >/dev/null 2>&1; then
            chvt 7 2>/dev/null || true
            xhost +SI:localuser:wexsetup 2>/dev/null || true
            return 0
        fi
        sleep 0.5
    done
    wex_setup_say "Setup cannot connect to Xorg on display :0."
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
# published file is left as it is, unless a power cut left one that was on its way (the renamed one).
wex_setup_publish() {
    local etc=${WEX_SETUP_ETC:-/etc/wineexplorer} name=$1
    local staged=$etc/setup/$1 temp=$etc/.$1.publish
    if [ -e "$staged" ] || [ -L "$staged" ]; then
        rm -f -- "$temp"
        mv -T -- "$staged" "$temp" || return 1
    fi
    [ -e "$temp" ] || [ -L "$temp" ] || return 0
    if [ -L "$temp" ] || [ ! -f "$temp" ] || [ "$(stat -c %h -- "$temp")" != 1 ] ||
       [ "$(stat -c %s -- "$temp")" -gt 4096 ]; then
        rm -f -- "$temp"
        echo "Setup left an invalid $name; not published." >&2
        return 1
    fi
    chown root:root -- "$temp" && chmod 0644 -- "$temp" && wex_put_ready "$temp" "$etc/$name"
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

# Wine's first start makes the template prefix, which takes minutes on a slow disk, and nothing would be on the screen: Setup's text screen
# ("starting", which the runner has started) comes back in front of the empty Xorg until it is made. A failure is none of this function's:
# setup.exe's start says it.
wex_setup_first_start() {
    chvt 1 2>/dev/null || true
    WINEDLLOVERRIDES="$(wex_wine_overrides addons)" su -s /bin/bash wexsetup -c '
        export DISPLAY=:0 WINEPREFIX=${WEX_SETUP_PREFIX:-/etc/skel/.wine} WINEDLLOVERRIDES WINEDEBUG=-all
        /usr/local/bin/wine wineboot -i' || true
    systemctl stop wex-setup-screen@starting.service 2>/dev/null || true
    chvt 7 2>/dev/null || true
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
                [ ! -f "$DONE_FILE" ] || break   # (written, and ended, between the two looks)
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
    ' -- wexsetup bash "$resolution" "$desktop" "$done_file" "$label" "$(wex_wine_overrides addons)" "$@" ||
        { wex_setup_say "$label ended before it was done."; return 1; }
}
