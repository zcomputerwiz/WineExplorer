#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Sourced by the X11 and Wayland session launchers. Keep account/prefix setup
# independent of the display backend (the prefix-split work owns that policy).
# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib"
export WINEPREFIX="${WINEPREFIX:-$HOME/.wine}"
export XDG_CURRENT_DESKTOP=WineExplorer
export XDG_SESSION_DESKTOP=WineExplorer
# (Mono and Gecko stay on for the user's programs: wex_wine_overrides says which step has what)
export WINEDLLOVERRIDES="${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}winemenubuilder.exe=d"
export WINEDEBUG="${WINEDEBUG:--all,err+all}"
WINE="${WINE:-/usr/local/bin/wine}"

# Called after the display backend is ready. Keep prefix-split policy shared.
# A user's policy applies after the profile has loaded and the shell is up, as on Windows (not during the logon, where
# a refresh and the session's own start-up compete for session 0): this asks for a refresh through gpupdate (gpsvc
# leaves the request for root's wex-gpupdate.path) once an explorer of this user runs, five seconds later. It runs for
# every normal logon, a local user's too (the local object's user policy); with no policy at all a refresh does
# nothing. Started in the background just before the shell, so the session itself does not wait for it.
wex_refresh_policy_after_logon()
{
    [ "${WEXMODE:-normal}" = normal ] || return 0
    (
        up=0
        for _ in $(seq 1 120); do
            if pgrep -u "$(id -u)" -x explorer.exe >/dev/null 2>&1; then up=1; break; fi
            sleep 1
        done
        # no shell within two minutes (the session failed or ended): nothing to refresh, and no new wineserver is
        # started in a prefix that nobody uses any more
        [ "$up" = 1 ] || exit 0
        sleep 5
        "$WINE" gpupdate.exe /target:user /wait:0 >/dev/null 2>&1
    ) &
}

# Publish only a complete template copy. Interrupted prefixes and failed copies
# stay on disk for recovery; never merge the template into an existing prefix.
wex_init_prefix()
{
    local skel="${WEX_SKEL_PFX:-/etc/skel/.wine}" staging backup
    [ ! -d "$WINEPREFIX/drive_c" ] || return 0
    # no template (a machine without Setup's skeleton): wineboot creates the prefix, as before
    [ -d "$skel/drive_c" ] || {
        echo "Warning: no complete prefix template in $skel; wineboot creates the prefix" >&2
        return 0
    }
    mkdir -p -- "$(dirname "$WINEPREFIX")" || return 1
    if [ -e "$WINEPREFIX" ] || [ -L "$WINEPREFIX" ]; then
        backup=$(wex_prefix_aside "$WINEPREFIX") || return 1
        echo "Saved interrupted prefix in $backup/prefix"
    fi
    staging=$(mktemp -d "${WINEPREFIX}.init.XXXXXX") || return 1
    echo "Initializing prefix from $skel (staging in $staging)..."
    if ! wex_copy_prefix "$skel" "$staging" || [ ! -d "$staging/drive_c" ]; then
        echo "Prefix copy failed; retained staging directory $staging" >&2
        return 1
    fi
    # -T prevents nesting if a target appears while copying.
    if [ -e "$WINEPREFIX" ] || [ -L "$WINEPREFIX" ] || ! mv -T -- "$staging" "$WINEPREFIX"; then
        echo "Prefix publication failed; retained staging directory $staging" >&2
        return 1
    fi
}

# Stop this prefix's Wine and wait until its server has saved the registry and is gone (instead of a fixed sleep). One that is still
# there after 5 minutes hangs: it is killed, as in the greeter, or each of the logon's calls would wait as long again.
# Status 1: it is there even so. (WEX_SERVER_WAIT shortens the wait for scripts/test_session_init.sh.)
wex_stop_wine()
{
    local server wait=${WEX_SERVER_WAIT:-300}
    server="$(dirname "$WINE")/wineserver"
    wex_end_wineserver "$server" "$wait" && return 0
    echo "Warning: Wine did not stop within $wait seconds for $WINEPREFIX; killing it. The last changes of its registry may be lost." >&2
    "$server" -k 2>/dev/null || true   # (kills it after 10 seconds)
    timeout -k 2 10 "$server" -w
}

wex_prepare_prefix()
{
    # Restore the shared view before wineboot updates. Changes take effect only
    # at login, never by replacing files underneath a running desktop.
    if [ -x /usr/local/bin/wex-graphics ] && [ -d "$WINEPREFIX/.wex-graphics" ]; then
        /usr/local/bin/wex-graphics vulkan restore || return 1
    fi
    wex_init_prefix || return 1

    # --- First logon of an account made by Setup: its prefix is a copy of /etc/skel/.wine, built by the setup account,
    # so the registry names that account's profile.  Point it at this user, then let shell32 create this user's profile
    # folders (Desktop, My Documents...) and shell folder entries; seconds instead of building a whole prefix.
    # The profile folder is the plain name, as Wine's WINEUSERNAME: a domain account "DOMAIN\user" (Winbind) gets
    # C:\users\user in its own prefix (docs/DOMAIN_LOGON.md, E).
    TEMPLATE_USER=wexsetup
    PROFILE_USER=${USER##*\\}
    # The template names no profile (B221: wex-personalize-prefix --strip leaves the marker .wex-new-profile in it, which
    # is copied with it); a template from before that still names the setup account.  Either one means this prefix has
    # not had its per-user setup.
    NEW_PROFILE_MARKER="$WINEPREFIX/.wex-new-profile"
    if [ "$PROFILE_USER" != "$TEMPLATE_USER" ] &&
       { [ -e "$NEW_PROFILE_MARKER" ] || grep -qs "users\\\\\\\\$TEMPLATE_USER\\\\\\\\" "$WINEPREFIX/user.reg"; }; then
        echo "Making the template prefix this user's..."
        /usr/local/bin/wex-personalize-prefix "$WINEPREFIX" "$PROFILE_USER" "$TEMPLATE_USER" ||
            echo "warning: wex-personalize-prefix failed (exit $?): the profile may still name $TEMPLATE_USER" >&2
        # Per-user setup only (shell32 DllInstall "U", as Windows' Active Setup); the machine part was done by wineboot.
        # The marker goes only when that worked, so a failed or interrupted first logon is tried again at the next one.
        FIRST_LOGON_WINESERVER=no
        pgrep -u "$(id -u)" -x wineserver >/dev/null 2>&1 && FIRST_LOGON_WINESERVER=yes
        # (the output goes to a file, not to a command substitution: the wineserver that regsvr32 starts keeps the
        # descriptor it was given, so a substitution would wait for that server to end)
        FIRST_LOGON_LOG=$(mktemp "${TMPDIR:-/tmp}/wex-first-logon.XXXXXX" 2>/dev/null) || FIRST_LOGON_LOG=/dev/null
        "$WINE" regsvr32.exe /s /n /i:U shell32.dll >"$FIRST_LOGON_LOG" 2>&1 </dev/null
        FIRST_LOGON_RC=$?
        FIRST_LOGON_OUT=$(tail -n 5 "$FIRST_LOGON_LOG" 2>/dev/null)
        [ "$FIRST_LOGON_LOG" = /dev/null ] || rm -f "$FIRST_LOGON_LOG"
        if [ "$FIRST_LOGON_RC" -eq 0 ]; then
            rm -f "$NEW_PROFILE_MARKER"
        else
            echo "warning: regsvr32 /n /i:U shell32.dll failed (exit $FIRST_LOGON_RC): the profile folders may be missing" >&2
        fi
        wex_stop_wine || true
        # Capture on failure (B221: one first logon once left the folders missing and the marker in place, with no trace):
        # when the marker is still there, say why, so the next occurrence explains itself.
        if [ -e "$NEW_PROFILE_MARKER" ]; then
            FIRST_LOGON_MSG="first logon of $PROFILE_USER: the new-profile marker is still in $WINEPREFIX after the per-user setup:"
            FIRST_LOGON_MSG="$FIRST_LOGON_MSG regsvr32 exit $FIRST_LOGON_RC, wineserver already running before it: $FIRST_LOGON_WINESERVER,"
            FIRST_LOGON_MSG="$FIRST_LOGON_MSG regsvr32 output: $(printf '%s' "$FIRST_LOGON_OUT" | tail -n 5 | tr '\n' '|')"
            echo "warning: $FIRST_LOGON_MSG" >&2
            logger -t wex-first-logon "$FIRST_LOGON_MSG" 2>/dev/null || true
            { date '+%F %T'; echo "$FIRST_LOGON_MSG"; } >> /var/log/wex-first-logon.log 2>/dev/null || true
        fi
    fi

    # --- Prefix update after a Wine (re)install or machine root update.
    # In the split prefix layout, machine updates advance /var/lib/wineexplorer/machine/.update-timestamp.
    MACHINE_ROOT="${WEX_MACHINE_ROOT:-$(wex_machine_root)}"
    if wex_prefix_needs_update "$WINEPREFIX" "$MACHINE_ROOT"; then
        echo "Updating the Wine prefix..."
        if "$WINE" wineboot.exe -u; then
            wex_prefix_updated "$WINEPREFIX"
        else
            echo "warning: wineboot -u failed (exit $?)" >&2
        fi
        wex_stop_wine || true
    fi

    # Safe Mode (docs/SAFE_MODE.md): the steps above are what logging on needs; the optional ones below are
    # skipped, so the account starts with Wine's defaults and the shared graphics view, and nothing is seeded.
    case "${WEXMODE:-normal}" in
        safe|safenet) return 0 ;;
    esac

    # Seed only missing native-runtime choices before starting the desktop. This
    # helper refuses live hives and never launches Wine; user/app overrides win.
    if [ -x /usr/local/bin/wex-components ]; then
        /usr/local/bin/wex-components --apply-user-defaults || \
            echo 'Runtime defaults could not be prepared; existing user settings retained.' >&2
    fi

    # Install project-authored theme definitions without replacing user themes.
    # On split prefixes, themes are already installed in the shared machine root;
    # only copy for standalone/unlinked prefixes when windows directory is real and writable.
    THEME_DATA_DIR="${WEX_THEME_DATA_DIR:-/usr/local/share/wineexplorer/themes}"
    if [ -d "$THEME_DATA_DIR" ] && [ ! -L "$WINEPREFIX/drive_c/windows" ] && [ -w "$WINEPREFIX/drive_c/windows" ]; then
        THEME_PREFIX_DIR="$WINEPREFIX/drive_c/windows/Resources/Themes"
        mkdir -p "$THEME_PREFIX_DIR" || echo 'Warning: theme directory could not be prepared.' >&2
        for theme_file in "$THEME_DATA_DIR/"*.theme; do
            [ -f "$theme_file" ] || continue
            theme_target="$THEME_PREFIX_DIR/$(basename "$theme_file")"
            [ -e "$theme_target" ] || install -m644 "$theme_file" "$theme_target" || echo "Warning: could not install $theme_target" >&2
        done
        for theme_dir in "$THEME_DATA_DIR/"*/; do
            [ -d "$theme_dir" ] || continue
            tname="$(basename "$theme_dir")"
            [ -e "$THEME_PREFIX_DIR/$tname" ] || cp -rf "$theme_dir" "$THEME_PREFIX_DIR/$tname" || echo "Warning: could not install theme $tname" >&2
        done
    fi

    # The default theme, as XP's: Open Luna, which also gives the XP Start menu (the shell takes the Start menu's
    # style from the account's theme, and an account without one gets the Classic Start menu). Applied once, at the
    # first normal logon of an account that never chose a theme (no CurrentTheme in its registry); Display
    # Properties' choice is kept from then on. Wine's own default (its aero.msstyles) is never shown.
    if ! grep -qs '^"CurrentTheme"=' "$WINEPREFIX/user.reg" \
            && [ -f "$WINEPREFIX/drive_c/windows/Resources/Themes/Luna.theme" ] \
            && [ -f "$WINEPREFIX/drive_c/windows/Resources/Themes/Luna/Luna.msstyles" ]; then
        echo "Applying the default theme (Open Luna)..."
        "$WINE" explorer.exe '/theme=C:\windows\Resources\Themes\Luna.theme' \
            || echo "warning: the default theme was not applied (exit $?)" >&2
        wex_stop_wine || true
    fi
    if [ -x /usr/local/bin/wex-graphics ] && [ -d "$WINEPREFIX/.wex-graphics" ]; then
        local graphics_overrides
        if graphics_overrides=$(/usr/local/bin/wex-graphics vulkan prepare); then
            [ -z "$graphics_overrides" ] || export WINEDLLOVERRIDES="$graphics_overrides;$WINEDLLOVERRIDES"
        else
            echo 'Vulkan preparation failed; retaining the shared Wine graphics view.' >&2
            /usr/local/bin/wex-graphics vulkan restore || return 1
        fi
    fi
    return 0
}

# Prints a value of HKLM\Software\Microsoft\Windows NT\CurrentVersion\Winlogon, or nothing when it is absent:
#   wex_winlogon_value Shell|AutoRestartShell      (AutoRestartShell as a number, in hexadecimal or decimal)
# Read without starting Wine: the first Wine program would start wineserver, wineboot and a bare desktop before the
# shell. The machine's hive is not readable for users (KNOWN_BUGS BXSRV-14): the launcher reads these two values from it,
# and nothing else. A prefix with a system.reg of its own is read as it is. "Could not be read" is not "absent": it is
# logged, and only then does the caller's default stand in.
wex_winlogon_value()
{
    local hive="$WINEPREFIX/system.reg" values rc=0
    if [ -r "$hive" ]; then
        wex_reg_section "$hive" 'Software\Microsoft\Windows NT\CurrentVersion\Winlogon' 2>/dev/null | case "$1" in
            Shell) awk '/^"Shell"=/ { sub(/^"Shell"="/, ""); sub(/"[ \t\r]*$/, ""); gsub(/\\\\/, "\001"); gsub(/\\"/, "\""); gsub(/\001/, "\\"); print; exit }' ;;
            *) awk '/^"AutoRestartShell"=dword:/ { sub(/^"AutoRestartShell"=dword:/, ""); sub(/[ \t\r].*$/, ""); print; exit }' ;;
        esac
        return 0
    fi
    [ -e "$hive" ] || return 0   # no prefix yet (first boot)
    values=$("${WEX_SYSRUN:-/usr/local/libexec/wineexplorer/wex-sysrun}" winlogon-values) || rc=$?
    case "$rc" in
        0) printf '%s\n' "$values" | sed -n "s/^$1=//p" ;;
        3) ;;   # the hive was read and has neither value
        *) echo "warning: Winlogon's $1 could not be read from the machine registry (status $rc); using the default" >&2 ;;
    esac
}

# Winlogon's Shell, for both sessions: SHELL_WORDS, the program and its arguments, and SHELL_BASE, the program's name in small
# letters without its folder (explorer.exe when there is no value: no prefix yet, the first boot).
# The value is a command line: a path with spaces is in quotes, or it is the whole value.
wex_read_shell()
{
    local command
    command=$(wex_winlogon_value Shell)
    command="${command:-explorer.exe}"
    echo "Winlogon Shell=$command"
    case "$command" in
        *\"*) mapfile -t SHELL_WORDS < <(printf '%s' "$command" | tr '\\' '\001' | xargs -n1 printf '%s\n' | tr '\001' '\\') ;;
        *.[Ee][Xx][Ee]) SHELL_WORDS=("$command") ;;
        *) read -ra SHELL_WORDS <<<"$command" ;;
    esac
    [ -n "${SHELL_WORDS[0]:-}" ] || SHELL_WORDS=("$command")   # a quote without its other one
    SHELL_BASE=$(basename "${SHELL_WORDS[0]//\\//}" | tr 'A-Z' 'a-z')
    [ "$SHELL_BASE" != explorer ] || SHELL_BASE=explorer.exe
}

# Winlogon's AutoRestartShell (a DWORD, 1 when the value is absent): prints 1 or 0.
wex_auto_restart_shell()
{
    local value
    value=$(wex_winlogon_value AutoRestartShell)
    case "$value" in
        "") echo 1 ;;
        *[!0]*) echo 1 ;;
        *) echo 0 ;;
    esac
}

# The file wineboot --end-session and --kill leave before a session ends on purpose (programs/wineboot, Log Off and
# shutdown; removed when the end is refused). The shell ending without it is a crash.
wex_session_ending_marker()
{
    # one name for the prefix (wineboot writes it unconditionally: its caller may lack the login session environment)
    echo "$WINEPREFIX/drive_c/wex-session-ending"
}

# Whether the prefix's wineserver is still running (wineserver -k0 sends no signal and says whether there is one).
wex_wineserver_alive()
{
    "${WEX_WINESERVER:-${WINESERVER:-$(dirname -- "$WINE")/wineserver}}" -k0 2>/dev/null
}

# Whether a shell of this account's desktop is running already (one the user started in the gap, or the supervisor's
# own); explorer.exe of the desktop manager has the command line "explorer.exe /desktop".
wex_shell_running()
{
    local pid env_prefix
    if [ -n "${WEX_SHELL_PGREP:-}" ]; then "$WEX_SHELL_PGREP"; return; fi
    # the X11 session's explorer has "/desktop=...", the Wayland session's "/shell"; of this prefix only (another
    # prefix's explorer of the same account must not hold the supervisor)
    for pid in $(pgrep -u "$(id -u)" -f 'C:.windows.system32.explorer.exe /(desktop|shell)' 2>/dev/null); do
        # an environment that cannot be read (another credential set, not dumpable: not a shell of this session) is skipped;
        # the redirect's own error is silenced by the group
        env_prefix=$( { tr '\0' '\n' < "/proc/$pid/environ" | sed -n 's/^WINEPREFIX=//p' | head -1; } 2>/dev/null ) || true
        [ -r "/proc/$pid/environ" ] || continue
        [ "${env_prefix:-$HOME/.wine}" = "$WINEPREFIX" ] && return 0
    done
    return 1
}

# Whether a Log Off or a shutdown of this prefix is under way: wineboot with --end-session or --kill, which ExitWindowsEx
# starts. ExitWindowsEx returns only once that process is there (CreateProcess waits for it), so a shell that ends right
# after it, as msgina's Log Off without logind does, always leaves a wineboot to be seen, however long it then takes to
# load and to leave the marker.
wex_session_end_running()
{
    local pid env_prefix
    for pid in $(pgrep -u "$(id -u)" -f 'wineboot(\.exe)?["'\'']? (.* )?--(end-session|kill)( |$)' 2>/dev/null); do
        # one whose environment cannot be read (an elevated program's) counts: it is no other prefix's as far as we know
        env_prefix=$( { tr '\0' '\n' < "/proc/$pid/environ" | sed -n 's/^WINEPREFIX=//p' | head -1; } 2>/dev/null ) || true
        if [ -r "/proc/$pid/environ" ] && [ "${env_prefix:-$HOME/.wine}" != "$WINEPREFIX" ]; then continue; fi
        return 0
    done
    return 1
}

# Waits for the marker while a wineboot that ends the session runs, for wex_run_shell (whose marker and stopping it reads).
# The marker is wineboot's first step: one that has not left it after WEX_SESSION_END_WAIT (300) seconds hangs, and the
# user sits in front of a desktop without a shell. ended_wait keeps the time over both of the loop's calls, and over the next
# end of the shell while the same wineboot still hangs. If the marker comes after all, the session ends as ever.
wex_wait_session_end()
{
    local since=$SECONDS before=$ended_wait limit=${WEX_SESSION_END_WAIT:-300}
    while [ ! -e "$marker" ] && [ "$stopping" = 0 ]; do
        wex_session_end_running || { ended_wait=0; return 0; }
        [ "$before" -lt "$limit" ] || return 0
        ended_wait=$((before + SECONDS - since))
        if [ "$ended_wait" -ge "$limit" ]; then
            echo "A wineboot that ends the session has run for $limit s without beginning to; not waiting for it any longer."
            return 0
        fi
        sleep 0.5
    done
}

# The Wayland session's compositor (its script's $compositor) has ended. Nothing can be seen without it, so the session
# has to end: the display manager then shows the logon screen (BGFX-43). Without a compositor of ours (X11): false.
wex_compositor_gone() { [ -n "${compositor:-}" ] && ! kill -0 "$compositor" 2>/dev/null; }

# Runs the shell as Winlogon does: when it ends while the session lives, it is started again (AutoRestartShell).
#   wex_run_shell COMMAND...
# A shell that ended with the session (Log Off, shutdown) ends the session too: wineboot leaves the marker file
# (wex_session_ending_marker) before it ends one, and the launcher's exit status cannot tell the two apart (it is 0
# after a kill -9 as well). While a wineboot that ends the session runs its marker is waited for, on a slow computer for
# minutes (wex_wait_session_end). The shell ending without either is restarted after WEX_SHELL_RESTART_DELAY (2) seconds,
# but not while another shell of the account runs (it waits for that to end). Crash loop guard: no more than
# WEX_SHELL_RESTARTS (3) restarts in WEX_SHELL_RESTART_WINDOW (60) seconds, then the session ends. A TERM, HUP or INT
# to the session is passed to the shell and ends the session.
wex_run_shell()
{
    local child= rc stopping=0 i now marker waited ended_wait=0 max=${WEX_SHELL_RESTARTS:-3} window=${WEX_SHELL_RESTART_WINDOW:-60}
    local -a times=() kept=()
    marker=$(wex_session_ending_marker)
    trap 'stopping=1; [ -z "$child" ] || kill -TERM "$child" 2>/dev/null || true' TERM HUP INT
    rm -f "$marker"
    while :; do
        "$@" &
        child=$!
        rc=0; wait "$child" || rc=$?
        while kill -0 "$child" 2>/dev/null; do wait "$child" || rc=$?; done
        child=
        [ "$stopping" = 0 ] || { trap - TERM HUP INT; return "$rc"; }
        # Log Off without logind ends the shell at once after starting wineboot (msgina: ExitWindowsEx, then ExitProcess),
        # which leaves the marker when it has loaded. One that ends without it was refused, or failed: then the shell is
        # missing, as after a crash
        waited=$SECONDS
        wex_wait_session_end
        if [ -e "$marker" ]; then
            echo "The shell ended (status $rc) with the session (the marker was there after $((SECONDS - waited)) s)."
            trap - TERM HUP INT; return "$rc"
        fi
        if [ "$(wex_auto_restart_shell)" != 1 ]; then
            echo "The shell ended (status $rc); AutoRestartShell is off."; trap - TERM HUP INT; return "$rc"
        fi
        # a shell the user started in the gap owns the desktop: not a crash of ours, and no restart over it
        while wex_shell_running && [ "$stopping" = 0 ] && [ ! -e "$marker" ]; do sleep "${WEX_SHELL_WAIT:-1}"; done
        if [ "$stopping" != 0 ] || [ -e "$marker" ]; then trap - TERM HUP INT; return "$rc"; fi
        now=$SECONDS; kept=()
        for i in "${times[@]}"; do [ $((now - i)) -lt "$window" ] && kept+=("$i"); done
        times=("${kept[@]}")
        if [ "${#times[@]}" -ge "$max" ]; then
            echo "The shell ended (status $rc) $max times in $window seconds; not starting it again."
            # the session stays until it ends on purpose (the marker) or the wineserver goes: the programs on the desktop
            # keep running (unsaved work), and a shell started by hand (Task Manager's New Task) is still possible
            while [ "$stopping" = 0 ] && [ ! -e "$marker" ] && ! wex_compositor_gone && wex_wineserver_alive; do sleep "${WEX_SHELL_WAIT:-1}"; done
            trap - TERM HUP INT; return "$rc"
        fi
        times+=("$now")
        echo "The shell ended (status $rc) while the session runs; starting it again in ${WEX_SHELL_RESTART_DELAY:-2} s (AutoRestartShell)."
        sleep "${WEX_SHELL_RESTART_DELAY:-2}"
        if wex_compositor_gone; then
            echo "The compositor has ended; the session ends."
            trap - TERM HUP INT; return "$rc"
        fi
        # the session can have begun to end meanwhile (logind's TERM reaches the shell and this script one after the other)
        wex_wait_session_end
        if [ "$stopping" != 0 ] || [ -e "$marker" ]; then
            echo "The session ends; the shell is not started again."
            trap - TERM HUP INT; return "$rc"
        fi
    done
}
