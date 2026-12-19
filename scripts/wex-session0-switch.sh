#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# BXSRV-18 (1): the elevation switch (HKLM\Software\Wine\Elevation\Helper) is a boot setting, as EnableLUA is on
# Windows: a change takes a restart. Session 0 fixes the value when it starts and records it in session0.elevation in
# its directory ("0" or "1", written before it tells systemd it is ready). This step runs as root right after session 0
# is ready (wex-session0-services.service). When the recorded value differs from the one this step applied last
# (APPLIED, kept in /run: at boot no session runs yet), the users' sessions that ran under the old value end: every
# launcher-started wineserver (its effective or saved group is the system group) of an account other than root and
# session 0's that started before this session 0's process. Session 0 cannot do it: its account must not signal other
# accounts' processes, and it stays below Linux root. A server in a logind session ends with its session
# (loginctl terminate-session, as Log Off does); one outside any session is sent SIGTERM, then SIGKILL. Servers that
# relink end by themselves on the mismatch (B84) as well; this step covers those that do not link again, so the old
# value is not served for longer than this step takes.
#
# Usage: wex-session0-switch.sh   (root only; ends with 0 also when it ends nothing, so the unit goes on)
# Test hooks: WEX_MACHINE_ROOT, WEX_SWITCH_APPLIED, WEX_SYSRUN_CONF, WEX_SESSION0_PID, WEX_SWITCH_NO_LOGIND=1.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

MACHINE_ROOT=${WEX_MACHINE_ROOT:-/var/lib/wineexplorer/machine}
APPLIED=${WEX_SWITCH_APPLIED:-/run/wineexplorer/session0-elevation}
CONF=${WEX_SYSRUN_CONF:-/etc/wineexplorer/sysrun.conf}
RECORD=$MACHINE_ROOT/session0.elevation

say() { echo "wex-session0-switch: $*" >&2; }
[ "$(id -u)" = 0 ] || { say "root only"; exit 1; }

conf() { sed -n "s/^$1=//p" "$CONF" 2>/dev/null | tail -n 1; }
S0_USER=$(conf session0_user)
SYS_GROUP=$(conf group)
S0_UID=$(id -u "$S0_USER" 2>/dev/null) || { say "no session 0 account in $CONF; nothing to do"; exit 0; }
SYS_GID=$(getent group "$SYS_GROUP" 2>/dev/null | cut -d: -f3)
[ -n "$SYS_GID" ] || { say "no system group in $CONF; nothing to do"; exit 0; }

# start time of a process in clock ticks since boot (field 22 of /proc/PID/stat, counted after the command's ")")
start_of() { local s; s=$(cat "/proc/$1/stat" 2>/dev/null) || return 1; s=${s##*) }; set -- $s; echo "${20}"; }

S0_PID=${WEX_SESSION0_PID:-$(systemctl show -p MainPID --value wex-session0.service 2>/dev/null)}
[ -n "$S0_PID" ] && [ "$S0_PID" != 0 ] || S0_PID=$(pgrep -o -u "$S0_UID" -x wineserver)
S0_START=$(start_of "$S0_PID") || { say "session 0 does not run; nothing to do"; exit 0; }
[ "$(stat -c %u "/proc/$S0_PID" 2>/dev/null)" = "$S0_UID" ] || { say "pid $S0_PID is not session 0's; nothing to do"; exit 0; }

# this session 0's record: session 0's own file (not a link), "0" or "1", written after the process started
if [ -L "$RECORD" ] || [ ! -f "$RECORD" ] || [ "$(stat -c %u "$RECORD")" != "$S0_UID" ]; then
    say "session 0 recorded no elevation switch in $RECORD; nothing to do"; exit 0
fi
NEW=$(head -c 2 "$RECORD")
case "$NEW" in 0|1) ;; *) say "the record $RECORD holds no switch value; nothing to do"; exit 0 ;; esac
BOOT=$(sed -n 's/^btime //p' /proc/stat)
HZ=$(getconf CLK_TCK)
# (2 s of slack: btime and the start are whole seconds apart from the record's mtime)
if [ "$(stat -c %Y "$RECORD")" -lt $((BOOT + S0_START / HZ - 2)) ]; then
    say "the record $RECORD is older than session 0's process; nothing to do"; exit 0
fi

OLD=$(head -c 2 "$APPLIED" 2>/dev/null)
record_applied() {
    mkdir -p "$(dirname "$APPLIED")" && printf '%s\n' "$NEW" > "$APPLIED.tmp" && mv -f "$APPLIED.tmp" "$APPLIED" ||
        say "cannot keep the applied value in $APPLIED"
}
if [ "$OLD" != 0 ] && [ "$OLD" != 1 ] || [ "$OLD" = "$NEW" ]; then record_applied; exit 0; fi

word() { [ "$1" = 1 ] && echo on || echo off; }
say "the elevation switch is $(word "$NEW") (it was $(word "$OLD")): the sessions that ran under it end"

# the launcher-started servers older than this session 0
old_servers() {
    local p uid gid start
    for p in $(pgrep -x wineserver); do
        uid=$(stat -c %u "/proc/$p" 2>/dev/null) || continue
        [ "$uid" != 0 ] && [ "$uid" != "$S0_UID" ] || continue
        gid=$(awk '/^Gid:/ { print " " $3 " " $4 " " }' "/proc/$p/status" 2>/dev/null)
        case "$gid" in *" $SYS_GID "*) ;; *) continue ;; esac
        start=$(start_of "$p") || continue
        [ "$start" -lt "$S0_START" ] && echo "$p"
    done
}

ended=0
for p in $(old_servers); do
    uid=$(stat -c %u "/proc/$p" 2>/dev/null) || continue
    sess=$(sed -n 's/.*\/session-\([^/]*\)\.scope$/\1/p' "/proc/$p/cgroup" 2>/dev/null | head -n 1)
    if [ -n "$sess" ] && [ "${WEX_SWITCH_NO_LOGIND:-0}" != 1 ] && loginctl terminate-session "$sess" 2>/dev/null; then
        say "ended session $sess of uid $uid (server $p)"
    else
        kill -TERM "$p" 2>/dev/null && say "ended the server $p of uid $uid (in no logind session)"
    fi
    ended=$((ended + 1))
done
# what is left after 10 s is killed
if [ "$ended" != 0 ]; then
    for i in $(seq 1 100); do [ -z "$(old_servers)" ] && break; sleep 0.1; done
    for p in $(old_servers); do kill -KILL "$p" 2>/dev/null && say "killed the server $p, which did not end"; done
fi
record_applied
exit 0
