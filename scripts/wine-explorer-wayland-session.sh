#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# LightDM's optional Wayland session. PAM/logind owns the runtime directory/VT.
set -eE
# a command failing here ends the session (lightdm then shows nothing): the log says which one (B126)
trap 'echo "The session script stopped: status $? at line $LINENO ($BASH_COMMAND)" >&2' ERR
. "$(dirname "$0")/wine-explorer-session-common.sh"
state="${XDG_STATE_HOME:-$HOME/.local/state}/wineexplorer-wayland"
mkdir -p "$state"
# the last session's logs stay: what a compositor says when it ends badly is nowhere else (BGFX-43)
for log in session compositor; do [ ! -e "$state/$log.log" ] || mv -f "$state/$log.log" "$state/$log.log.1"; done
exec > "$state/session.log" 2>&1
echo "=== WineExplorer Wayland session: $(date) ==="
echo "USER=$USER WAYLAND_SESSION=1"
: "${XDG_RUNTIME_DIR:?The login session must provide XDG_RUNTIME_DIR}"
test -d "$XDG_RUNTIME_DIR"

# Safe Mode (docs/SAFE_MODE.md), as in wine-explorer-session.sh: the session keeps its name, and the mode decides
# what starts. wex_prepare_prefix skips the optional logon steps in Safe Mode.
WEXMODE=$("${WEX_BOOTMODE_HELPER:-/usr/local/bin/wex-bootmode}" 2>/dev/null) || WEXMODE=normal
case "$WEXMODE" in
    safe|safenet|safecmd) ;;
    *) WEXMODE=normal ;;
esac
export WEXMODE
echo "WEXMODE=$WEXMODE"
# A Safe Mode logon leaves the account's session choice (X11 or Wayland) as it was (wex-session-choice)
if [ "$WEXMODE" != normal ]; then
    "${WEX_SESSION_CHOICE:-/usr/local/bin/wex-session-choice}" --restore || true
fi
# Safe Mode runs at 640x480, as XP's basic display driver does (docs/SAFE_MODE_WORKORDER.md C3), and so does Enable
# VGA Mode, a normal start (D2). wexcomp starts each output at WEX_OUTPUT_MODE when the output offers it; nothing is
# saved, so the next normal start has its usual mode.
WEXOPTION=$("${WEX_BOOTMODE_HELPER:-/usr/local/bin/wex-bootmode}" --option 2>/dev/null) || WEXOPTION=
if [ "$WEXMODE" != normal ] || [ "$WEXOPTION" = vga ]; then
    export WEX_OUTPUT_MODE=640x480
    echo "Mode $WEXMODE${WEXOPTION:+, option $WEXOPTION}: 640x480"
else
    # A normal start restores the mode accepted in Display Properties (wexhost writes the profile; the X11 session
    # reads the same file), at that size nearest 60 Hz
    profile="${XDG_CONFIG_HOME:-$HOME/.config}/wineexplorer/display"
    if [ -r "$profile" ] && read -r saved_width saved_height _ < "$profile" \
            && [[ "$saved_width $saved_height" =~ ^[0-9]+\ [0-9]+$ ]]; then
        export WEX_OUTPUT_MODE="${saved_width}x${saved_height}"
        echo "Saved display mode: $WEX_OUTPUT_MODE"
    fi
fi

compositor_bin="${WEX_WEXCOMP_BIN:-/usr/local/bin/wexcomp}"
compositor_config="${WEX_WAYLAND_CONFIG:-/etc/xdg/wineexplorer/wayland}"
server_bin="$(dirname "$WINE")/wineserver"
# wexcomp opens its privileged socket under WEX_SHELL_SOCKET (src/server.c); Explorer connects there. (Until
# 2026-11-11 this exported LABWC_WEX_SHELL_SOCKET, which nothing reads; both names meant the default, wex-shell-0.)
shell_socket=wex-shell-0
export WEX_SHELL_SOCKET=$shell_socket
export WEX_WAYLAND_NATIVE_WINDOWS=1
unset DISPLAY WAYLAND_DISPLAY

wex_start_compositor_env() {
    # Export system keyboard layout from /etc/default/keyboard for wexcomp/wlroots (parsed safely, never sourced).
    if [ -r /etc/default/keyboard ]; then
        local k v
        while IFS='=' read -r k v || [ -n "$k" ]; do
            k=${k#"${k%%[![:space:]]*}"}; k=${k%"${k##*[![:space:]]}"}
            case "$k" in
                XKBMODEL|XKBLAYOUT|XKBVARIANT|XKBOPTIONS) ;;
                *) continue ;;
            esac
            v=${v#"${v%%[![:space:]]*}"}; v=${v%"${v##*[![:space:]]}"}
            v=${v#\"}; v=${v%\"}; v=${v#\'}; v=${v%\'}
            [[ "$v" =~ ^[A-Za-z0-9_,:-]*$ ]] || continue
            [[ "$v" != -* ]] || continue
            case "$k" in
                XKBMODEL)   [ -z "$v" ] || export XKB_DEFAULT_MODEL="$v" ;;
                XKBLAYOUT)  [ -z "$v" ] || export XKB_DEFAULT_LAYOUT="$v" ;;
                XKBVARIANT) export XKB_DEFAULT_VARIANT="$v" ;;
                XKBOPTIONS) export XKB_DEFAULT_OPTIONS="$v" ;;
            esac
        done < /etc/default/keyboard
    fi
}
wex_start_compositor_env

# With Command Prompt the recovery console replaces the shell, as Windows starts its AlternateShell. It is an xterm,
# so it runs on the compositor's XWayland (which sets DISPLAY for it), needs no Wine, and the compositor ends with
# it (-S), which ends the session.
if [ "$WEXMODE" = safecmd ]; then
    echo "Safe Mode with Command Prompt: starting the recovery console"
    exec "$compositor_bin" -C "$compositor_config" -S "${WEX_SAFE_TERMINAL:-/usr/local/bin/wex-safe-terminal.sh}" \
        > "$state/compositor.log" 2>&1
fi

compositor=
cleanup()
{
    wex_stop_wine || echo 'Warning: Wine cleanup failed while ending the session.' >&2
    if [ -n "$compositor" ]; then
        local status=0
        kill "$compositor" 2>/dev/null || true
        wait "$compositor" 2>/dev/null || status=$?
        echo "Compositor: exit status $status"   # 0 or 143: ended here; 128 + N: it ended by itself with signal N
    fi
}
trap cleanup EXIT
# X11 is the fallback: when the compositor cannot start (it ended, or hangs: wex_start_compositor), the account's next
# logon starts the X11 session (outside Safe Mode, wex-session-choice --fallback), and this one ends back at the logon
# screen. That is for good, so a compositor that is only slow must not get here.
compositor_failed() {
    echo "wexcomp did not start"
    cat "$state/compositor.log"
    "${WEX_SESSION_CHOICE:-/usr/local/bin/wex-session-choice}" --fallback wine-explorer || true
    wex_stop_compositor   # one that hangs may not end when it is asked to
    exit 1
}
# wexcomp-fx is the SceneFX build (backdrop blur and the material blend on a GPU); it runs only on SceneFX's GLES2
# renderer. SceneFX is opt-in until B150 (black frames after a start) and B152 (stale blur padding) are fixed:
# WEX_BLUR=1 starts wexcomp-fx when a DRM render node is accessible; WEX_BLUR=auto does the same (the setting the default
# becomes in the batch that fixes them: change wex_blur_default); unset or 0 starts wexcomp. WEX_WEXCOMP_BIN skips the
# choice. wexcomp, the plain build (pixman where there is no GPU), also starts when wexcomp-fx does not come up.
wex_blur_default=0
wex_render_node()
{
    local node
    for node in ${WEX_RENDER_NODE_GLOB:-/dev/dri/renderD*}; do
        test -r "$node" && test -w "$node" && return 0
    done
    return 1
}
# What the compositor has done so far, "DISK PROCESSOR": page faults and bytes read from the disk, processor time. It
# changes for as long as the compositor works.
wex_compositor_work()
{
    local line key value bytes=
    local -a field
    { read -r line < "/proc/$compositor/stat"; } 2>/dev/null || return 0
    read -r -a field <<< "${line##*) }"   # (the fields after the name)
    { while read -r key value; do [ "$key" != read_bytes: ] || bytes=$value; done < "/proc/$compositor/io"; } 2>/dev/null || true
    echo "${field[9]}/$bytes $((field[11] + field[12]))"
}
# wex_start_compositor PROGRAM SECONDS: until its socket is there. How long that takes says nothing: on a busy computer the drivers alone
# took 5 seconds (B387), and a cold hard disk takes minutes. So it is given up when it ends, which is noticed at once,
# and when it hangs: no work at all (wex_compositor_work) for SECONDS, or for WEX_COMPOSITOR_SPIN seconds nothing but
# processor time (a bad driver; a slow disk shows in reads and page faults). WEX_COMPOSITOR_LIMIT seconds end the wait for
# one that reads and never gets there.
wex_start_compositor()
{
    local i work last="" quiet=0 no_disk=0 limit=${WEX_COMPOSITOR_LIMIT:-900} spin=${WEX_COMPOSITOR_SPIN:-300}
    "$1" -C "$compositor_config" > "$state/compositor.log" 2>&1 &
    compositor=$!
    for ((i=0;i<limit*10;i++)); do
        test ! -S "$XDG_RUNTIME_DIR/$shell_socket" || return 0
        kill -0 "$compositor" 2>/dev/null || return 1
        if [ $((i % 10)) = 0 ]; then
            work=$(wex_compositor_work)
            if [ "$work" != "$last" ]; then quiet=0; else quiet=$((quiet + 1)); fi
            if [ "${work% *}" != "${last% *}" ]; then no_disk=0; else no_disk=$((no_disk + 1)); fi
            last=$work
            if [ "$quiet" -ge "$2" ]; then
                echo "$1 runs, but has done nothing for $2 seconds and has not opened its socket"
                return 1
            fi
            if [ "$no_disk" -ge "$spin" ]; then
                echo "$1 has only used the processor for $spin seconds and has not opened its socket"
                return 1
            fi
        fi
        sleep .1
    done
    test ! -S "$XDG_RUNTIME_DIR/$shell_socket" || return 0
    echo "$1 has not opened its socket in $limit seconds, though it is still busy"
    return 1
}
# Ends the compositor just started, bounded: SIGTERM, up to about 2 seconds, then SIGKILL. A wexcomp-fx stuck in GPU
# initialisation (a hung driver, an uninterruptible wait) must not hold the session up, with wexcomp never starting.
wex_stop_compositor()
{
    local i
    kill "$compositor" 2>/dev/null || true
    for ((i=0;i<20;i++)); do
        kill -0 "$compositor" 2>/dev/null || break
        sleep .1
    done
    if kill -0 "$compositor" 2>/dev/null; then
        echo "The compositor did not end on SIGTERM; sending SIGKILL"
        kill -KILL "$compositor" 2>/dev/null || true
    fi
    wait "$compositor" 2>/dev/null || true
    compositor=
}
# After a session that was ended abruptly its compositor can still be there for a moment. The new one went on without the shell's
# socket then, the old file passed for it, and the desktop had no taskbar (BGFX-110). libwayland holds the .lock file by flock.
if ! flock -w "${WEX_OLD_COMPOSITOR_WAIT:-15}" "$XDG_RUNTIME_DIR/$shell_socket.lock" rm -f "$XDG_RUNTIME_DIR/$shell_socket"; then
    echo "The compositor of an earlier session still has $shell_socket"
fi
fx_bin="${WEX_WEXCOMP_FX_BIN:-/usr/local/bin/wexcomp-fx}"
case "${WEX_BLUR:-$wex_blur_default}" in 1|auto) want_fx=1 ;; *) want_fx=0 ;; esac
if [ -z "${WEX_WEXCOMP_BIN:-}" ] && [ "$want_fx" = 1 ] && [ -x "$fx_bin" ] && wex_render_node; then
    echo "Render node found: starting wexcomp-fx (SceneFX)"
    wex_start_compositor "$fx_bin" 20 || {
        echo "wexcomp-fx did not start; starting wexcomp"
        cat "$state/compositor.log"
        wex_stop_compositor
        rm -f "$XDG_RUNTIME_DIR/$shell_socket"
        wex_start_compositor "$compositor_bin" 60 || compositor_failed
    }
else
    wex_start_compositor "$compositor_bin" 60 || compositor_failed
fi
export WAYLAND_DISPLAY=$shell_socket
export WINELOADER="$WINE" WINESERVER="$server_bin"
wex_prepare_prefix || { echo 'Session setup failed.' >&2; exit 1; }
# The shell and all Wine children use the private endpoint. Native desktop-file
# launches obtain the public endpoints through wexhost's compositor inventory.
"$WINE" reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d x11,wayland /f || echo "Warning: the graphics driver setting was not written (status $?)" >&2
# The first client performs any required prefix update. Stop its bare desktop
# before starting Explorer as the shell; do not force a reinstall on every login.
wex_stop_wine || true
wex_refresh_policy_after_logon
wex_read_shell
# Safe Mode, an administrator, Explorer as the shell: the desktop runs elevated, as in the X11 session (docs/SAFE_MODE_ELEVATED_DESKTOP.md);
# when the launcher refuses (77) or the desktop ends within 15 seconds, it starts as usual
SYSRUN="${WEX_SYSRUN:-/usr/local/libexec/wineexplorer/wex-sysrun}"
IS_ADMIN="${WEX_IS_ADMIN_HELPER:-/usr/local/libexec/wineexplorer/wex-is-admin}"
if [ "$WEXMODE" != normal ] && [ "$SHELL_BASE" = explorer.exe ] && [ -x "$SYSRUN" ] && [ -x "$IS_ADMIN" ] && "$IS_ADMIN" "$USER" >/dev/null 2>&1; then
    echo "Safe Mode: the administrator's desktop runs elevated"
    started=$SECONDS
    rc=0; "$SYSRUN" safe-shell-wayland || rc=$?
    if [ "$rc" != 77 ] && [ $((SECONDS - started)) -ge 15 ]; then exit "$rc"; fi
    echo "Safe Mode: no elevated desktop (status $rc); starting it as usual"
fi
# Winlogon starts the shell again when it ends alone (AutoRestartShell, wex_run_shell); the session ends with the shell otherwise
if [ "$SHELL_BASE" = explorer.exe ]; then
    wex_run_shell "$WINE" explorer.exe /shell
else
    # another program as the shell: the compositor's screen is its desktop, as the X11 session's plain desktop is there
    wex_run_shell "$WINE" "${SHELL_WORDS[@]}"
fi
exit $?
