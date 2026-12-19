#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# BXSRV-18 (1): the elevation switch (HKLM\Software\Wine\Elevation\Helper) is a boot setting, as EnableLUA is on
# Windows: a change takes a restart. Session 0 fixes the value when it starts and records it in session0.elevation in
# its directory ("VALUE PID STARTTIME": "0" or "1", its pid and its start time in clock ticks after boot, written
# before it tells systemd it is ready). This step runs as root right after session 0 is ready
# (wex-session0-services.service). When the recorded value differs from the one this step applied last (APPLIED, kept
# in /run: at boot no session runs yet), the users' sessions that ran under the old value end: every launcher-started
# wineserver (its effective or saved group is the system group) of an account other than root and session 0's that
# started before this session 0's process. That includes a logon that was still waiting for session 0 while it was
# down (its server is older): it ends too.
# - A server in a graphical session of the display manager (logind Type x11, wayland or mir) ends with its session
#   (loginctl terminate-session, as Log Off does). In any other session (ssh, a tty, a sudo shell), or in none, only
#   the server is ended (SIGTERM, then SIGKILL after 10 s): the session itself is not the switch's business.
# - Session 0 cannot do this: its account must not signal other accounts' processes, and it stays below Linux root.
# - Servers that relink end by themselves on the mismatch (B84); this step covers those that do not link again. The
#   applied value is recorded before anything is ended, so a step that is killed halfway does not end sessions again at
#   the next ordinary restart; a server it missed is the relink check's.
# - A record that cannot be trusted (missing, not session 0's own regular file, malformed, or not this session 0
#   process's) ends nothing and makes the applied value unknown, so that the next run acts on nothing either.
#
# Usage: wex-session0-switch.sh   (root only; ends with 0 also when it ends nothing, so the unit goes on; the unit
#   caps it with timeout(1))
# Test hooks: WEX_MACHINE_ROOT, WEX_SWITCH_APPLIED, WEX_SYSRUN_CONF, WEX_SESSION0_PID, WEX_SWITCH_NO_LOGIND=1.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

MACHINE_ROOT=${WEX_MACHINE_ROOT:-/var/lib/wineexplorer/machine}
APPLIED=${WEX_SWITCH_APPLIED:-/run/wineexplorer/session0-elevation}
CONF=${WEX_SYSRUN_CONF:-/etc/wineexplorer/sysrun.conf}
RECORD=$MACHINE_ROOT/session0.elevation

say() { echo "wex-session0-switch: $*" >&2; }
[ "$(id -u)" = 0 ] || { say "root only"; exit 1; }
# nothing to act on: the applied value becomes unknown
untrusted() { say "$*; nothing to do"; rm -f "$APPLIED"; exit 0; }

conf() { sed -n "s/^$1=//p" "$CONF" 2>/dev/null | tail -n 1; }
S0_USER=$(conf session0_user)
SYS_GROUP=$(conf group)
S0_UID=$(id -u "$S0_USER" 2>/dev/null) || untrusted "no session 0 account in $CONF"
SYS_GID=$(getent group "$SYS_GROUP" 2>/dev/null | cut -d: -f3)
[ -n "$SYS_GID" ] || untrusted "no system group in $CONF"

# start time of a process in clock ticks since boot (field 22 of /proc/PID/stat, counted after the command's ")")
start_of() { local s; s=$(cat "/proc/$1/stat" 2>/dev/null) || return 1; s=${s##*) }; set -- $s; echo "${20}"; }

S0_PID=${WEX_SESSION0_PID:-$(systemctl show -p MainPID --value wex-session0.service 2>/dev/null)}
[ -n "$S0_PID" ] && [ "$S0_PID" != 0 ] || S0_PID=$(pgrep -o -u "$S0_UID" -x wineserver)
S0_START=$(start_of "$S0_PID") || untrusted "session 0 does not run"
[ "$(stat -c %u "/proc/$S0_PID" 2>/dev/null)" = "$S0_UID" ] || untrusted "pid $S0_PID is not session 0's"

# this session 0's record, checked on the one open that is read (stat of the open file, not of the path again):
# session 0's own regular file, "VALUE PID STARTTIME" naming this session 0 process. The open is bounded in time: a
# FIFO put there would block it.
[ ! -L "$RECORD" ] || untrusted "the record $RECORD is a link"
READ=$(timeout 5 bash -c 'exec 3<"$1" || exit 1; stat -L -c "%F %u" /dev/fd/3; head -c 64 <&3' _ "$RECORD" 2>/dev/null) ||
    untrusted "session 0 recorded no elevation switch in $RECORD"
KIND=${READ%%$'\n'*}
CONTENT=${READ#*$'\n'}
[ "$KIND" = "regular file $S0_UID" ] || untrusted "the record $RECORD is not session 0's own file ($KIND)"
read -r NEW REC_PID REC_START REST <<<"$CONTENT"
case "$NEW" in 0|1) ;; *) untrusted "the record $RECORD holds no switch value" ;; esac
[ "$REC_PID" = "$S0_PID" ] && [ "$REC_START" = "$S0_START" ] && [ -z "$REST" ] ||
    untrusted "the record $RECORD is not this session 0 process's"

OLD=$(head -c 2 "$APPLIED" 2>/dev/null)
record_applied() {
    mkdir -p "$(dirname "$APPLIED")" && printf '%s\n' "$NEW" > "$APPLIED.tmp" && mv -f "$APPLIED.tmp" "$APPLIED" ||
        say "cannot keep the applied value in $APPLIED"
}
# recorded first (E4): whatever happens below, the next run compares with the value now in force
record_applied
[ "$OLD" = 0 ] || [ "$OLD" = 1 ] || exit 0
[ "$OLD" != "$NEW" ] || exit 0

word() { [ "$1" = 1 ] && echo on || echo off; }
say "the elevation switch is $(word "$NEW") (it was $(word "$OLD")): the sessions that ran under it end"

# the launcher-started servers older than this session 0, as "PID:STARTTIME:UID"
old_servers() {
    local p uid gid start
    for p in $(pgrep -x wineserver); do
        uid=$(stat -c %u "/proc/$p" 2>/dev/null) || continue
        [ "$uid" != 0 ] && [ "$uid" != "$S0_UID" ] || continue
        gid=$(awk '/^Gid:/ { print " " $3 " " $4 " " }' "/proc/$p/status" 2>/dev/null)
        case "$gid" in *" $SYS_GID "*) ;; *) continue ;; esac
        start=$(start_of "$p") || continue
        [ "$start" -lt "$S0_START" ] && echo "$p:$start:$uid"
    done
}
# the process is still the one selected (E1: the pid may have ended and been reused meanwhile)
same() { [ "$(start_of "$1" 2>/dev/null)" = "$2" ] && [ "$(stat -c %u "/proc/$1" 2>/dev/null)" = "$3" ]; }

SELECTED=$(old_servers)
for e in $SELECTED; do
    IFS=: read -r p start uid <<<"$e"
    sess=$(sed -n 's/.*\/session-\([^/]*\)\.scope$/\1/p' "/proc/$p/cgroup" 2>/dev/null | head -n 1)
    type=
    [ -z "$sess" ] || [ "${WEX_SWITCH_NO_LOGIND:-0}" = 1 ] ||
        type=$(timeout 5 loginctl show-session -p Type --value "$sess" 2>/dev/null)
    same "$p" "$start" "$uid" || continue   # ended with an earlier session, or no longer this server
    case "$type" in
        x11|wayland|mir)
            if timeout 5 loginctl terminate-session "$sess" 2>/dev/null; then
                say "ended the $type session $sess of uid $uid (server $p)"; continue
            fi ;;
    esac
    where="in no logind session"
    [ -z "$sess" ] || where="in session $sess${type:+ ($type)}"
    same "$p" "$start" "$uid" && kill -TERM "$p" 2>/dev/null && say "ended the server $p of uid $uid ($where)"
done
# what is left of them after 10 s is killed
if [ -n "$SELECTED" ]; then
    left() { local e p start uid; for e in $SELECTED; do IFS=: read -r p start uid <<<"$e"; same "$p" "$start" "$uid" && echo "$p"; done; }
    for i in $(seq 1 100); do [ -z "$(left)" ] && break; sleep 0.1; done
    for p in $(left); do kill -KILL "$p" 2>/dev/null && say "killed the server $p, which did not end"; done
fi
exit 0
