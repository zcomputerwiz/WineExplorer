#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# The session's shell supervisor (wex_run_shell in wine-explorer-session-common.sh, Winlogon's AutoRestartShell) with a
# fake shell: no Wine needed. The session ends on purpose when wineboot has left the marker file (programs/wineboot).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FIXTURE=$(mktemp -d)
trap 'rm -rf -- "$FIXTURE"' EXIT
export HOME="$FIXTURE/home"
export WINEPREFIX="$HOME/.wine"
export WEX_SKEL_PFX="$FIXTURE/skel/.wine"
mkdir -p "$HOME" "$WINEPREFIX/drive_c"
. "$SCRIPT_DIR/wine-explorer-session-common.sh"
export WEX_SHELL_RESTART_DELAY=0 WEX_SHELL_WAIT=0.1 WEX_SHELL_MARKER_WAIT=3
MARKER="$(wex_session_ending_marker)"

fail() { echo "FAIL: $*" >&2; exit 1; }

# a fake pgrep: another shell runs while the file $FIXTURE/other exists
cat > "$FIXTURE/pgrep" <<'SH'
#!/bin/bash
[ -e "$(dirname "$0")/other" ]
SH
chmod +x "$FIXTURE/pgrep"
export WEX_SHELL_PGREP="$FIXTURE/pgrep"
# the fake shell counts its starts and ends with the status in $FIXTURE/status (default 0)
cat > "$FIXTURE/shell" <<'SH'
#!/bin/bash
d=$(dirname "$0")
echo run >> "$d/runs"
exit "$(cat "$d/status" 2>/dev/null || echo 0)"
SH
chmod +x "$FIXTURE/shell"
runs() { if [ -e "$FIXTURE/runs" ]; then wc -l < "$FIXTURE/runs"; else echo 0; fi; }
reset() { rm -f "$FIXTURE/runs" "$FIXTURE/other" "$FIXTURE/status" "$MARKER" "$FIXTURE/out"; }
winlogon_reg() {   # winlogon_reg LINE: a system.reg whose Winlogon key has LINE
    printf 'WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon] 1\n%s\n' "$1" > "$WINEPREFIX/system.reg"
}

# AutoRestartShell: 1 when absent, the DWORD otherwise
rm -f "$WINEPREFIX/system.reg"
[ "$(wex_auto_restart_shell)" = 1 ] || fail 'no system.reg: AutoRestartShell is not 1'
winlogon_reg '"Shell"="explorer.exe"'
[ "$(wex_auto_restart_shell)" = 1 ] || fail 'no value: AutoRestartShell is not 1'
winlogon_reg '"AutoRestartShell"=dword:00000000'
[ "$(wex_auto_restart_shell)" = 0 ] || fail 'dword 0: AutoRestartShell is not 0'
winlogon_reg '"AutoRestartShell"=dword:00000001'
[ "$(wex_auto_restart_shell)" = 1 ] || fail 'dword 1: AutoRestartShell is not 1'
echo 'auto_restart_shell_value=PASS'

# Winlogon Shell reading (default, Explorer spellings, escaping, last value wins, leading dash) and splitting
rm -f "$WINEPREFIX/system.reg"
wex_winlogon_shell
[ "$SHELL_CMD" = explorer.exe ] && [ "$SHELL_BASE" = explorer.exe ] || fail "no system.reg: got [$SHELL_CMD] [$SHELL_BASE]"
for spelling in 'explorer.exe' 'Explorer.EXE' 'C:\\windows\\explorer.exe' 'C:\\Windows\\EXPLORER.EXE' 'c:/windows/explorer.exe'; do
    winlogon_reg "\"Shell\"=\"$spelling\""
    wex_winlogon_shell
    [ "$SHELL_BASE" = explorer.exe ] || fail "spelling [$spelling]: SHELL_BASE=[$SHELL_BASE]"
done
printf 'WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon] 1\n"Shell"="first.exe"\n"Shell"="\\"C:\\\\Program Files\\\\Kiosk\\\\app.exe\\" --flag \\"two words\\" \\"a\\\\\\"b\\" \\"a\\\\\\\\\\""\n' > "$WINEPREFIX/system.reg"
wex_winlogon_shell
want_cmd='"C:\Program Files\Kiosk\app.exe" --flag "two words" "a\"b" "a\\"'
[ "$SHELL_CMD" = "$want_cmd" ] || fail "escaped Shell: got [$SHELL_CMD] want [$want_cmd]"
wex_split_cmdline "$SHELL_CMD"
[ "${#WEX_CMD_ARGV[@]}" -eq 5 ] || fail "split count: got ${#WEX_CMD_ARGV[@]}, want 5"
[ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\Kiosk\app.exe' ] || fail "split[0]: [${WEX_CMD_ARGV[0]}]"
[ "${WEX_CMD_ARGV[1]}" = '--flag' ] || fail "split[1]: [${WEX_CMD_ARGV[1]}]"
[ "${WEX_CMD_ARGV[2]}" = 'two words' ] || fail "split[2]: [${WEX_CMD_ARGV[2]}]"
[ "${WEX_CMD_ARGV[3]}" = 'a"b' ] || fail "split[3]: [${WEX_CMD_ARGV[3]}]"
[ "${WEX_CMD_ARGV[4]}" = 'a\' ] || fail "split[4]: [${WEX_CMD_ARGV[4]}]"
# special bash characters must never expand, glob or execute
mkdir -p "$FIXTURE/globdir"
touch "$FIXTURE/globdir/decoy"
pwned="$FIXTURE/pwned"
(
    cd "$FIXTURE/globdir"
    EVIL=EXPANDED
    export EVIL
    wex_split_cmdline "C:\\Kiosk\\app.exe \$EVIL \`touch $pwned\` * ; \$(touch $pwned.2)"
    [ "${#WEX_CMD_ARGV[@]}" -eq 8 ] || fail "special count: got ${#WEX_CMD_ARGV[@]}, want 8"
    [ "${WEX_CMD_ARGV[0]}" = 'C:\Kiosk\app.exe' ] || fail "special[0]: [${WEX_CMD_ARGV[0]}]"
    [ "${WEX_CMD_ARGV[1]}" = '$EVIL' ] || fail "special[1]: [${WEX_CMD_ARGV[1]}]"
    [ "${WEX_CMD_ARGV[2]}" = '`touch' ] || fail "special[2]: [${WEX_CMD_ARGV[2]}]"
    [ "${WEX_CMD_ARGV[3]}" = "$pwned\`" ] || fail "special[3]: [${WEX_CMD_ARGV[3]}]"
    [ "${WEX_CMD_ARGV[4]}" = '*' ] || fail "special[4]: [${WEX_CMD_ARGV[4]}]"
    [ "${WEX_CMD_ARGV[5]}" = ';' ] || fail "special[5]: [${WEX_CMD_ARGV[5]}]"
    [ "${WEX_CMD_ARGV[6]}" = '$(touch' ] || fail "special[6]: [${WEX_CMD_ARGV[6]}]"
    [ "${WEX_CMD_ARGV[7]}" = "$pwned.2)" ] || fail "special[7]: [${WEX_CMD_ARGV[7]}]"
)
[ ! -e "$pwned" ] && [ ! -e "$pwned.2" ] || fail 'special characters were executed'
# leading dash, empty/whitespace, doubled quotes and empty argument
winlogon_reg '"Shell"="-custom"'
wex_winlogon_shell
[ "$SHELL_CMD" = '-custom' ] && [ "$SHELL_BASE" = '-custom' ] || fail "leading dash: [$SHELL_CMD] [$SHELL_BASE]"
wex_split_cmdline '   '
[ "${#WEX_CMD_ARGV[@]}" -eq 0 ] || fail "whitespace-only split: got ${#WEX_CMD_ARGV[@]}"
wex_split_cmdline '""'
[ "${#WEX_CMD_ARGV[@]}" -eq 1 ] && [ -z "${WEX_CMD_ARGV[0]}" ] || fail "two-quotes split: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}]"
wex_split_cmdline 'C:\Program Files\My Kiosk\kiosk.exe --full'
[ "${#WEX_CMD_ARGV[@]}" -eq 2 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\My Kiosk\kiosk.exe' ] && [ "${WEX_CMD_ARGV[1]}" = '--full' ] ||
    fail "unquoted spaces: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}] [${WEX_CMD_ARGV[1]-}]"
wex_split_cmdline 'C:\Program Files\My Kiosk\Kiosk App.EXE /a /b'
[ "${#WEX_CMD_ARGV[@]}" -eq 3 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\My Kiosk\Kiosk App.EXE' ] && [ "${WEX_CMD_ARGV[1]}" = '/a' ] && [ "${WEX_CMD_ARGV[2]}" = '/b' ] ||
    fail "unquoted upper-case EXE: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}]"
wex_split_cmdline 'C:\a.exe.d\b c.exe --opt'
[ "${#WEX_CMD_ARGV[@]}" -eq 2 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\a.exe.d\b c.exe' ] && [ "${WEX_CMD_ARGV[1]}" = '--opt' ] ||
    fail "unquoted .exe in dir: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}] [${WEX_CMD_ARGV[1]-}]"
wex_split_cmdline 'C:\bin\kiosk.exe arg.exe --flag'
[ "${#WEX_CMD_ARGV[@]}" -eq 3 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\bin\kiosk.exe' ] && [ "${WEX_CMD_ARGV[1]}" = 'arg.exe' ] && [ "${WEX_CMD_ARGV[2]}" = '--flag' ] ||
    fail "arg with .exe after .exe: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}] [${WEX_CMD_ARGV[1]-}]"
wex_split_cmdline 'kiosk --full'
[ "${#WEX_CMD_ARGV[@]}" -eq 2 ] && [ "${WEX_CMD_ARGV[0]}" = 'kiosk' ] && [ "${WEX_CMD_ARGV[1]}" = '--full' ] ||
    fail "no extension: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}] [${WEX_CMD_ARGV[1]-}]"
wex_split_cmdline 'C:\Program Files\App\tool.cmd'
[ "${#WEX_CMD_ARGV[@]}" -eq 1 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\App\tool.cmd' ] ||
    fail "unquoted .cmd at end: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}]"
wex_split_cmdline $'C:\\Program Files\\App\\tool.bat\t--x'
[ "${#WEX_CMD_ARGV[@]}" -eq 2 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\App\tool.bat' ] && [ "${WEX_CMD_ARGV[1]}" = '--x' ] ||
    fail "unquoted .bat with tab: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]-}] [${WEX_CMD_ARGV[1]-}]"
wex_split_cmdline '"C:\Program Files\App\app.exe" "" "a""b" "unclosed'
[ "${#WEX_CMD_ARGV[@]}" -eq 4 ] || fail "edge count: got ${#WEX_CMD_ARGV[@]}"
[ "${WEX_CMD_ARGV[0]}" = 'C:\Program Files\App\app.exe' ] || fail "edge[0]: [${WEX_CMD_ARGV[0]}]"
[ "${WEX_CMD_ARGV[1]}" = '' ] || fail "edge[1]: [${WEX_CMD_ARGV[1]}]"
[ "${WEX_CMD_ARGV[2]}" = 'a"b' ] || fail "edge[2]: [${WEX_CMD_ARGV[2]}]"
[ "${WEX_CMD_ARGV[3]}" = 'unclosed' ] || fail "edge[3]: [${WEX_CMD_ARGV[3]}]"
wex_split_cmdline 'cmd /k start.bat'
[ "${#WEX_CMD_ARGV[@]}" -eq 3 ] && [ "${WEX_CMD_ARGV[0]}" = cmd ] && [ "${WEX_CMD_ARGV[2]}" = start.bat ] ||
    fail "a bare name must not be joined: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]}]"
wex_split_cmdline 'C:\windows\system32\cmd /c C:\kiosk\start.bat'
[ "${#WEX_CMD_ARGV[@]}" -eq 3 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:\windows\system32\cmd' ] && [ "${WEX_CMD_ARGV[1]}" = /c ] ||
    fail "an option must end the search: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]}]"
wex_split_cmdline 'C:/Program Files/App/app.exe x'
[ "${#WEX_CMD_ARGV[@]}" -eq 2 ] && [ "${WEX_CMD_ARGV[0]}" = 'C:/Program Files/App/app.exe' ] ||
    fail "forward slashes: got ${#WEX_CMD_ARGV[@]} [${WEX_CMD_ARGV[0]}]"
echo 'winlogon_shell_and_split=PASS'

# the shell ends with the marker (Log Off): the session ends, with the shell's status, no restart
reset; echo 3 > "$FIXTURE/status"
cat > "$FIXTURE/shell_logoff" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
touch "$MARKER"
exit 3
SH
chmod +x "$FIXTURE/shell_logoff"
rc=0; wex_run_shell "$FIXTURE/shell_logoff" > "$FIXTURE/out" 2>&1 || rc=$?
[ "$rc" = 3 ] || fail "with the session: status $rc, not 3"
[ "$(runs)" = 1 ] || fail "with the session: $(runs) starts, not 1"
echo 'ends_with_the_session=PASS'

# Log Off without logind: the shell ends first and wineboot leaves the marker a moment later (within the grace time)
reset
cat > "$FIXTURE/shell_late" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
( sleep 0.6; touch "$MARKER" ) &
exit 0
SH
chmod +x "$FIXTURE/shell_late"
WEX_SHELL_MARKER_WAIT=20 wex_run_shell "$FIXTURE/shell_late" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 1 ] || fail "late marker: $(runs) starts, not 1"
grep -q 'with the session' "$FIXTURE/out" || fail 'late marker: the session did not end with it'
echo 'late_marker_is_waited_for=PASS'

# a stale marker from an earlier session is removed at the start: a crash is then restarted
reset; touch "$MARKER"
cat > "$FIXTURE/shell_once" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
[ "\$(wc -l < "\$d/runs")" -ge 2 ] && touch "$MARKER"
exit 0
SH
chmod +x "$FIXTURE/shell_once"
rc=0; wex_run_shell "$FIXTURE/shell_once" > "$FIXTURE/out" 2>&1 || rc=$?
[ "$(runs)" = 2 ] || fail "one crash after a stale marker: $(runs) starts, not 2"
echo 'restarts_once=PASS'

# the shell ends and no marker comes (a crash, status 0 as after a kill -9): started again, until the loop guard
reset
rc=0; wex_run_shell "$FIXTURE/shell" > "$FIXTURE/out" 2>&1 || rc=$?
[ "$(runs)" = 4 ] || fail "crash loop: $(runs) starts, not 4 (1 + 3 restarts)"
grep -q 'not starting it again' "$FIXTURE/out" || fail 'crash loop: no log line for the guard'
echo 'restarts_with_loop_guard=PASS'

# B125: the Wayland session script runs under "set -e" and calls wex_run_shell bare; a shell killed with -9 ends with a
# status other than 0 there (137), and the supervisor must not end the script on the failing wait
reset
cat > "$FIXTURE/shell_nz" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
[ "\$(wc -l < "\$d/runs")" -ge 2 ] && touch "$MARKER"
exit 137
SH
chmod +x "$FIXTURE/shell_nz"
WEX_LIB_DIR="$SCRIPT_DIR/lib" bash -c 'set -e; . "$1/wine-explorer-session-common.sh"; wex_run_shell "$2"; echo "after $?"' _ "$SCRIPT_DIR" "$FIXTURE/shell_nz" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 2 ] || fail "set -e, a shell ending with status 137: $(runs) starts, not 2"
grep -q 'starting it again' "$FIXTURE/out" || fail 'set -e: the supervisor did not restart the shell'
echo 'restarts_under_set_e=PASS'

# another shell of the account runs in the gap: no restart while it runs, one after it ends
reset; touch "$FIXTURE/other"
( sleep 1; rm -f "$FIXTURE/other"; touch "$MARKER.later" ) &
cat > "$FIXTURE/shell_gap" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
[ "\$(wc -l < "\$d/runs")" -ge 2 ] && touch "$MARKER"
exit 0
SH
chmod +x "$FIXTURE/shell_gap"
start=$SECONDS
rc=0; wex_run_shell "$FIXTURE/shell_gap" > "$FIXTURE/out" 2>&1 || rc=$?
wait
[ "$(runs)" = 2 ] || fail "other shell: $(runs) starts, not 2"
[ $((SECONDS - start)) -ge 1 ] || fail 'other shell: restarted before the other shell ended'
rm -f "$MARKER.later"
echo 'waits_for_another_shell=PASS'

# AutoRestartShell=0: no restart
reset; winlogon_reg '"AutoRestartShell"=dword:00000000'
wex_run_shell "$FIXTURE/shell" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 1 ] || fail "AutoRestartShell 0: $(runs) starts, not 1"
echo 'auto_restart_off=PASS'
winlogon_reg '"AutoRestartShell"=dword:00000001'

# the crash loop guard stops restarting but keeps the session while the wineserver lives and no marker is there
cat > "$FIXTURE/wineserver" <<'SH'
#!/bin/bash
[ -e "$(dirname "$0")/server" ]
SH
chmod +x "$FIXTURE/wineserver"
export WEX_WINESERVER="$FIXTURE/wineserver"
reset; touch "$FIXTURE/server"
export WEX_SHELL_RESTARTS=1
( wex_run_shell "$FIXTURE/shell" > "$FIXTURE/out" 2>&1; echo $? > "$FIXTURE/rc" ) &
SUP=$!
for _ in $(seq 50); do grep -q 'not starting it again' "$FIXTURE/out" 2>/dev/null && break; sleep 0.1; done
grep -q 'not starting it again' "$FIXTURE/out" || fail 'guard: it did not trip'
sleep 0.5
kill -0 "$SUP" 2>/dev/null || fail 'guard: the session ended while the wineserver was there'
touch "$MARKER"   # Log Off after the guard tripped
for _ in $(seq 50); do kill -0 "$SUP" 2>/dev/null || break; sleep 0.1; done
! kill -0 "$SUP" 2>/dev/null || { kill -9 "$SUP"; fail 'guard: the session did not end with the marker'; }
unset WEX_SHELL_RESTARTS
reset
echo 'guard_keeps_the_session=PASS'

# one marker name for the prefix, whatever the caller's environment (an elevated broker or a logoff script has no XDG_SESSION_ID)
( XDG_SESSION_ID=7; wex_session_ending_marker ) | grep -q 'wex-session-ending$' || fail 'the marker name depends on the login session'
echo 'marker_name_is_fixed=PASS'

# another shell: only of this prefix, by its WINEPREFIX; unset WEX_SHELL_PGREP for this one
unset WEX_SHELL_PGREP
for want in same other; do
    if [ $want = same ]; then pfx="$WINEPREFIX"; else pfx="$FIXTURE/other-prefix"; fi
    WINEPREFIX="$pfx" bash -c 'exec -a "C:\\windows\\system32\\explorer.exe /shell" sleep 20' &
    OTHER=$!
    sleep 0.5
    if wex_shell_running; then got=same; else got=other; fi
    kill "$OTHER" 2>/dev/null || true; wait "$OTHER" 2>/dev/null || true
    [ "$got" = "$want" ] || fail "wex_shell_running: an explorer of the $want prefix was seen as $got"
done
export WEX_SHELL_PGREP="$FIXTURE/pgrep"
echo 'shell_running_by_prefix=PASS'

# a TERM to the session ends the shell and the session, with no restart
reset
cat > "$FIXTURE/shell3" <<'SH'
#!/bin/bash
echo run >> "$(dirname "$0")/runs"
exec sleep 30
SH
chmod +x "$FIXTURE/shell3"
( wex_run_shell "$FIXTURE/shell3" > "$FIXTURE/out" 2>&1; echo $? > "$FIXTURE/rc" ) &
SUP=$!
for _ in $(seq 50); do [ "$(runs)" -ge 1 ] && break; sleep 0.1; done
sleep 0.3
kill -TERM "$SUP"
for _ in $(seq 50); do kill -0 "$SUP" 2>/dev/null || break; sleep 0.1; done
! kill -0 "$SUP" 2>/dev/null || { kill -9 "$SUP"; fail 'TERM did not end the session'; }
[ "$(runs)" = 1 ] || fail "TERM: $(runs) starts, not 1"
echo 'term_ends_the_session=PASS'
echo 'OK: session shell supervisor'
