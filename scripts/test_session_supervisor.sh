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
export WEX_SHELL_RESTART_DELAY=0 WEX_SHELL_WAIT=0.1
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

# Shell: explorer.exe when absent, else a command line
shell_is() {   # shell_is BASE WORD...
    local base=$1; shift
    wex_read_shell >/dev/null
    [ "$SHELL_BASE" = "$base" ] && [ "$(printf '<%s>' "${SHELL_WORDS[@]}")" = "$(printf '<%s>' "$@")" ] ||
        fail "Shell: $SHELL_BASE $(printf '<%s>' "${SHELL_WORDS[@]}"), expected $base $(printf '<%s>' "$@")"
}
rm -f "$WINEPREFIX/system.reg"
shell_is explorer.exe explorer.exe
winlogon_reg '"Shell"="Explorer.exe"'
shell_is explorer.exe Explorer.exe
winlogon_reg '"Shell"="C:\\kiosk\\new menu.exe"'
shell_is 'new menu.exe' 'C:\kiosk\new menu.exe'
winlogon_reg '"Shell"="C:\\kiosk\\k.exe /full C:\\new.txt"'
shell_is k.exe 'C:\kiosk\k.exe' /full 'C:\new.txt'
winlogon_reg '"Shell"="\"C:\\Program Files\\K.exe\" /page \"a b\""'
shell_is k.exe 'C:\Program Files\K.exe' /page 'a b'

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

# Log Off without logind: the shell starts wineboot and ends first, and wineboot leaves the marker once it has loaded,
# which takes long on a slow disk (longer than any short fixed time). The stand-in for wineboot has its command line and
# leaves the marker after $WINEBOOT_TAKES seconds; "refused" ends without it.
cat > "$FIXTURE/wineboot" <<'SH'
#!/bin/bash
sleep "$1"
[ "$2" = refused ] || touch "$3"
sleep 0.3
SH
cat > "$FIXTURE/shell_logoff_slow" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
[ "\$(wc -l < "\$d/runs")" -lt 2 ] || { touch "$MARKER"; exit 0; }
WINEPREFIX=\${WINEBOOT_PREFIX:-\$WINEPREFIX} bash -c 'exec -a "C:\\\\windows\\\\system32\\\\wineboot.exe --end-session --force --shutdown" bash "\$@"' _ \\
    "\$d/wineboot" "\$WINEBOOT_TAKES" "\${WINEBOOT_ENDS:-well}" "$MARKER" &
# (CreateProcess returns once the new process is there)
until pgrep -f 'wineboot.exe --end-session' > /dev/null; do sleep 0.05; done
exit 0
SH
chmod +x "$FIXTURE/shell_logoff_slow"
reset; start=$SECONDS
WINEBOOT_TAKES=8 wex_run_shell "$FIXTURE/shell_logoff_slow" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 1 ] || fail "a slow Log Off: $(runs) starts, not 1"
grep -q 'with the session' "$FIXTURE/out" || fail 'a slow Log Off: the session did not end with it'
[ $((SECONDS - start)) -ge 7 ] || fail 'a slow Log Off: the marker was not waited for'
echo 'slow_logoff_is_waited_for=PASS'

# a Log Off that wineboot gives up (a program refused): the shell is missing and comes back
reset
WINEBOOT_TAKES=1 WINEBOOT_ENDS=refused wex_run_shell "$FIXTURE/shell_logoff_slow" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 2 ] || fail "a refused Log Off: $(runs) starts, not 2"
echo 'refused_logoff_restarts=PASS'

# a wineboot that hangs before its first step: the shell comes back in the end, once for the two waits together
reset; start=$SECONDS
WEX_SESSION_END_WAIT=4 WINEBOOT_TAKES=60 WINEBOOT_ENDS=refused \
    timeout 30 bash -c '. "$1/wine-explorer-session-common.sh"; wex_run_shell "$2"' _ "$SCRIPT_DIR" "$FIXTURE/shell_logoff_slow" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 2 ] || fail "a Log Off that hangs: $(runs) starts, not 2"
[ "$(grep -c 'has run for 4 s without beginning to' "$FIXTURE/out")" = 1 ] || fail 'a Log Off that hangs: not one line in the log'
[ $((SECONDS - start)) -ge 4 ] && [ $((SECONDS - start)) -lt 8 ] || fail "a Log Off that hangs: $((SECONDS - start)) s"
pkill -f 'wineboot.exe --end-session' || true
echo 'hung_logoff_restarts=PASS'

# a Log Off of another prefix is not this session's
reset; start=$SECONDS
WINEBOOT_PREFIX="$FIXTURE/other-prefix" WINEBOOT_TAKES=8 WINEBOOT_ENDS=refused \
    wex_run_shell "$FIXTURE/shell_logoff_slow" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 2 ] || fail "another prefix's Log Off: $(runs) starts, not 2"
[ $((SECONDS - start)) -lt 6 ] || fail "another prefix's Log Off was waited for"
pkill -f 'wineboot.exe --end-session' || true
echo 'logoff_of_another_prefix=PASS'

# a crash is not held up by looking for a Log Off: the shell is back after the restart delay (2 s) and little more
reset
cat > "$FIXTURE/shell_crash" <<SH
#!/bin/bash
d=\$(dirname "\$0")
echo run >> "\$d/runs"
date +%s%N >> "\$d/times"
[ "\$(wc -l < "\$d/runs")" -ge 2 ] && touch "$MARKER"
exit 0
SH
chmod +x "$FIXTURE/shell_crash"; rm -f "$FIXTURE/times"
WEX_SHELL_RESTART_DELAY=2 wex_run_shell "$FIXTURE/shell_crash" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 2 ] || fail "a crash: $(runs) starts, not 2"
gap=$(awk 'NR == 1 { a = $1 } NR == 2 { printf "%d", ($1 - a) / 1000000 }' "$FIXTURE/times")
[ "$gap" -lt 4000 ] || fail "a crash: the shell came back after $gap ms"
echo "crash_restarts_quickly=PASS ($gap ms)"

# the session's end begins during the restart delay: no new shell
reset
( sleep 1; touch "$MARKER" ) &
WEX_SHELL_RESTART_DELAY=2 wex_run_shell "$FIXTURE/shell" > "$FIXTURE/out" 2>&1 || true
wait
[ "$(runs)" = 1 ] || fail "the end during the delay: $(runs) starts, not 1"
echo 'end_during_the_delay=PASS'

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

# BGFX-43: the Wayland session's compositor ends and the shell with it: no new shell without a screen, the session ends.
# While the compositor runs, a shell that ends is a crash as always
reset
sleep 0 & compositor=$!; wait "$compositor"
wex_run_shell "$FIXTURE/shell_once" > "$FIXTURE/out" 2>&1 || true
[ "$(runs)" = 1 ] || fail "the compositor is gone: $(runs) starts, not 1"
grep -q 'The compositor has ended' "$FIXTURE/out" || fail 'the compositor is gone: no log line'
reset
sleep 60 & compositor=$!
wex_run_shell "$FIXTURE/shell_once" > "$FIXTURE/out" 2>&1 || true
kill "$compositor"; wait "$compositor" 2>/dev/null || true; compositor=
[ "$(runs)" = 2 ] || fail "the compositor runs: $(runs) starts, not 2"
echo 'compositor_gone_ends_the_session=PASS'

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
( XDG_SESSION_ID=7; wex_session_ending_marker ) | grep 'wex-session-ending$' >/dev/null || fail 'the marker name depends on the login session'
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
