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
        backup=$(mktemp -d "${WINEPREFIX}.backup-$(date +%Y%m%d-%H%M%S).XXXXXX") || return 1
        mv -T -- "$WINEPREFIX" "$backup/prefix" || return 1
        echo "Saved interrupted prefix in $backup/prefix"
    fi
    staging=$(mktemp -d "${WINEPREFIX}.init.XXXXXX") || return 1
    echo "Initializing prefix from $skel (staging in $staging)..."
    if ! cp -a -- "$skel/." "$staging/" || [ ! -d "$staging/drive_c" ]; then
        echo "Prefix copy failed; retained staging directory $staging" >&2
        return 1
    fi
    # -T prevents nesting if a target appears while copying.
    if [ -e "$WINEPREFIX" ] || [ -L "$WINEPREFIX" ] || ! mv -T -- "$staging" "$WINEPREFIX"; then
        echo "Prefix publication failed; retained staging directory $staging" >&2
        return 1
    fi
}

# Stop this prefix's Wine and wait until its server is gone (instead of a fixed sleep). -k fails when no server
# runs, which is fine; only a server that does not go away within 30 s is a failure.
wex_stop_wine()
{
    local server="$(dirname "$WINE")/wineserver"
    timeout -k 2s 10s "$server" -k 2>/dev/null || true
    if ! timeout -k 2s 30s "$server" -w; then
        echo "Warning: Wine did not stop within 30 s for $WINEPREFIX" >&2
        return 1
    fi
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
        "$WINE" wineboot.exe -u || echo "warning: wineboot -u failed (exit $?)" >&2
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
            Shell) awk '
                /^"Shell"="/ {
                    s = $0
                    sub(/^"Shell"="/, "", s)
                    sub(/"[ \t\r]*$/, "", s)
                    out = ""
                    for (i = 1; i <= length(s); i++) {
                        ch = substr(s, i, 1)
                        if (ch == "\\" && i < length(s)) {
                            nxt = substr(s, i + 1, 1)
                            if (nxt == "\\" || nxt == "\"") {
                                out = out nxt
                                i++
                                continue
                            }
                        }
                        out = out ch
                    }
                    found = 1
                    val = out
                }
                END { if (found) print val }
            ' ;;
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

# Reads Winlogon's Shell value (defaulting to explorer.exe) into SHELL_CMD and its lower-case file name into SHELL_BASE.
# A value that is one quoted path counts as that path ("C:\windows\explorer.exe" is Explorer).
wex_winlogon_shell()
{
    local path
    SHELL_CMD=$(wex_winlogon_value Shell)
    SHELL_CMD="${SHELL_CMD:-explorer.exe}"
    path="$SHELL_CMD"
    case "$path" in
        \"*\"*\"*) ;;
        \"*\") path="${path#\"}"; path="${path%\"}" ;;
    esac
    SHELL_BASE=$(basename -- "${path//\\//}" | LC_ALL=C tr 'A-Z' 'a-z')
}

# Splits a Windows command line into the array WEX_CMD_ARGV without bash word splitting, globbing, expansion or eval.
# Follows Windows' argv[0] rule (backslashes are literal; double quotes delimit a span with spaces) and, for arguments,
# 2n backslashes before " emit n backslashes and keep " as a delimiter; 2n+1 emit n backslashes and a literal ";
# other backslashes are literal. For "" inside quotes, this keeps the quoted span open (the C runtime's rule;
# CommandLineToArgvW closes it).
# When the value does not start with a quote and its first word looks like a path (it has a \, / or :) that does not end
# in .exe, .com, .bat or .cmd (any case), everything up to and including the first word ending in one of those extensions
# is taken as argv[0] without touching the file system. This approximates CreateProcess's prefix search for unquoted
# paths with spaces, and does not cover other extensions, a directory ending in one of those extensions followed by a
# space, a path without an extension followed by an argument ending in one of those extensions, or quotes inside an
# unquoted path. A bare name (cmd /k start.bat) is never joined, and a later word that starts with / or - is an option
# and ends the search (C:\windows\system32\cmd /c C:\kiosk\start.bat).
wex_split_cmdline()
{
    local s="$1" len i=0 ch bs=0 k arg="" in_q=0 first=1
    local tail j wend
    WEX_CMD_ARGV=()
    len=${#s}
    # Skip leading spaces/tabs and handle unquoted paths with spaces before the main loop.
    while (( i < len )); do
        ch="${s:i:1}"
        [ "$ch" = ' ' ] || [ "$ch" = $'\t' ] || break
        i=$((i + 1))
    done
    if (( i < len )) && [ "${s:i:1}" != '"' ]; then
        tail="${s:i}"
        j=0
        while (( j < ${#tail} )); do
            wend=$j
            while (( wend < ${#tail} )); do
                ch="${tail:wend:1}"
                if [ "$ch" = ' ' ] || [ "$ch" = $'\t' ]; then break; fi
                wend=$((wend + 1))
            done
            if (( j == 0 )); then
                case "${tail:0:wend}" in *[\\/:]*) ;; *) break ;; esac
            else
                case "${tail:j:1}" in /|-) break ;; esac
            fi
            if (( wend >= 4 )); then
                case "${tail:wend-4:4}" in
                    .[eE][xX][eE]|.[cC][oO][mM]|.[bB][aA][tT]|.[cC][mM][dD])
                        WEX_CMD_ARGV=("${tail:0:wend}")
                        i=$((i + wend))
                        first=0
                        break
                        ;;
                esac
            fi
            j=$wend
            while (( j < ${#tail} )); do
                ch="${tail:j:1}"
                [ "$ch" = ' ' ] || [ "$ch" = $'\t' ] || break
                j=$((j + 1))
            done
        done
    fi
    while (( i < len )); do
        while (( i < len )); do
            ch="${s:i:1}"
            [ "$ch" = ' ' ] || [ "$ch" = $'\t' ] || break
            i=$((i + 1))
        done
        (( i < len )) || break

        arg=""
        in_q=0
        while (( i < len )); do
            ch="${s:i:1}"
            if [ "$first" = 0 ] && [ "$ch" = '\' ]; then
                bs=0
                while (( i < len )) && [ "${s:i:1}" = '\' ]; do
                    bs=$((bs + 1))
                    i=$((i + 1))
                done
                if (( i < len )) && [ "${s:i:1}" = '"' ]; then
                    for (( k=0; k < bs/2; k++ )); do arg+='\'; done
                    if (( bs % 2 == 1 )); then
                        arg+='"'
                        i=$((i + 1))
                    fi
                else
                    for (( k=0; k < bs; k++ )); do arg+='\'; done
                fi
                continue
            fi
            if [ "$ch" = '"' ]; then
                if [ "$first" = 1 ]; then
                    if [ "$in_q" = 1 ]; then
                        i=$((i + 1))
                        break
                    fi
                    in_q=1
                    i=$((i + 1))
                    continue
                fi
                if [ "$in_q" = 1 ] && (( i + 1 < len )) && [ "${s:i+1:1}" = '"' ]; then
                    arg+='"'
                    i=$((i + 2))
                else
                    in_q=$((1 - in_q))
                    i=$((i + 1))
                fi
                continue
            fi
            if [ "$in_q" = 0 ] && { [ "$ch" = ' ' ] || [ "$ch" = $'\t' ]; }; then
                break
            fi
            arg+="$ch"
            i=$((i + 1))
        done
        WEX_CMD_ARGV+=("$arg")
        first=0
    done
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

# Runs the shell as Winlogon does: when it ends while the session lives, it is started again (AutoRestartShell).
#   wex_run_shell COMMAND...
# A shell that ended with the session (Log Off, shutdown) ends the session too: wineboot leaves the marker file
# (wex_session_ending_marker) before it ends one, and the launcher's exit status cannot tell the two apart (it is 0
# after a kill -9 as well). The shell ending without the marker is restarted after WEX_SHELL_RESTART_DELAY (2) seconds,
# but not while another shell of the account runs (it waits for that to end). Crash loop guard: no more than
# WEX_SHELL_RESTARTS (3) restarts in WEX_SHELL_RESTART_WINDOW (60) seconds, then the session ends. A TERM, HUP or INT
# to the session is passed to the shell and ends the session.
wex_run_shell()
{
    local child= rc stopping=0 i now marker max=${WEX_SHELL_RESTARTS:-3} window=${WEX_SHELL_RESTART_WINDOW:-60}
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
        # and wineboot takes a moment to leave the marker: give it WEX_SHELL_MARKER_WAIT tenths of a second
        for i in $(seq "${WEX_SHELL_MARKER_WAIT:-40}"); do [ -e "$marker" ] && break; sleep 0.1; done
        if [ -e "$marker" ]; then
            echo "The shell ended (status $rc) with the session (the marker was there after $((i / 10)).$((i % 10)) s)."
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
            while [ "$stopping" = 0 ] && [ ! -e "$marker" ] && wex_wineserver_alive; do sleep "${WEX_SHELL_WAIT:-1}"; done
            trap - TERM HUP INT; return "$rc"
        fi
        times+=("$now")
        echo "The shell ended (status $rc) while the session runs; starting it again in ${WEX_SHELL_RESTART_DELAY:-2} s (AutoRestartShell)."
        sleep "${WEX_SHELL_RESTART_DELAY:-2}"
    done
}
