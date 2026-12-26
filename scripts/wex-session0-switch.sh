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
# - A server in a graphical session of its own user (logind Type x11, wayland or mir; or a type not set, with a seat
#   or a display manager's PAM service) ends with its session (loginctl terminate-session, as Log Off does), so that
#   the desktop does not stay frozen. In any other session (ssh, a tty, another user's session it was started from
#   with sudo or su), or in none, only the server is ended (SIGTERM, then SIGKILL after 10 s).
# - Session 0 cannot do this: its account must not signal other accounts' processes, and it stays below Linux root.
# - Servers that relink end by themselves on the mismatch (B84); this step covers those that do not link again. The
#   applied value is recorded before anything is ended, so a step that is killed halfway does not end sessions again at
#   the next ordinary restart; a server it missed is the relink check's.
# - A record that cannot be trusted (missing, not session 0's own regular file, malformed, or not this session 0
#   process's) ends nothing and makes the applied value unknown, so that the next run acts on nothing either.
#
# Usage: wex-session0-switch.sh   (root only; ends with 0 also when it ends nothing, so the unit goes on; the unit
#   caps it with timeout(1))
# Test hooks: WEX_MACHINE_ROOT, WEX_SWITCH_APPLIED, WEX_SYSRUN_CONF, WEX_IS_ADMIN_HELPER, WEX_SESSION0_PID, WEX_SWITCH_NO_LOGIND=1,
#   WEX_LOGINCTL (a fake loginctl) with WEX_SWITCH_SESSION (the session every server is taken to be in).
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH

say() { echo "wex-session0-switch: $*" >&2; }
[ "$(id -u)" = 0 ] || { say "root only"; exit 1; }
# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository (never from the caller's
# environment, see below)
for wex_lib in /usr/local/lib/wineexplorer/wex-common.sh "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
unset WEX_PUT_STAGE
. "$wex_lib" || exit 1

# The test hooks come from the caller's environment, which systemd and sudo's env_reset keep clean; a sudo rule with
# env_keep or a wrapper would not. So a hook is honoured only when it cannot make root run, read or write what its
# caller chose: a path is absolute, no link, root's own and not writable by group or others (each directory of the
# path too, where root writes or runs it); otherwise it is ignored, said, and the default is used.
root_only() {   # PATH: root's own, absolute, no link, not group or world writable, and so are its directories
    local p=$1
    case "$p" in /*) ;; *) return 1 ;; esac
    while [ -n "$p" ] && [ "$p" != / ]; do
        [ ! -L "$p" ] && [ "$(stat -c %u "$p" 2>/dev/null)" = 0 ] || return 1
        case "$(stat -c %A "$p")" in ?????w????|????????w?) return 1 ;; esac
        p=${p%/*}
    done
}
hook() {   # NAME DEFAULT KIND: the hook's value when it is safe, else DEFAULT (KIND: file, dir, parent)
    local value=${!1}
    [ -n "$value" ] || { echo "$2"; return; }
    case "$3" in
        file)   [ -f "$value" ] && root_only "$value" ;;
        dir)    [ -d "$value" ] && [ ! -L "$value" ] && [ "$(stat -c %u "$value")" = 0 ] && root_only "${value%/*}" ;;
        parent) [ ! -L "$value" ] && [ ! -e "$value" -o -f "$value" ] && root_only "${value%/*}" ;;
    esac && { echo "$value"; return; }
    say "ignoring $1=$value (not root's own, or writable by others)"
    echo "$2"
}
CONF=$(hook WEX_SYSRUN_CONF /etc/wineexplorer/sysrun.conf file)
READER=$(hook WEX_IS_ADMIN_HELPER /usr/local/libexec/wineexplorer/wex-is-admin file)
# the machine root itself is root's and the system group's (2775): its owner and its directories are checked
# (a file that is not root's is refused by the reader below, before anything is done with it)
CONF_ROOT=$(unset WEX_MACHINE_ROOT; WEX_SYSRUN_CONF=$CONF; wex_machine_root)
MACHINE_ROOT=$(hook WEX_MACHINE_ROOT "$CONF_ROOT" dir)
APPLIED=$(hook WEX_SWITCH_APPLIED /run/wineexplorer/session0-elevation parent)
LOGINCTL=$(hook WEX_LOGINCTL loginctl file)
# the session hook only with a fake loginctl that passed; the pid hook is checked against session 0's account and
# its record below; WEX_SWITCH_NO_LOGIND only ends less (servers instead of their sessions)
SESSION_HOOK=
[ "$LOGINCTL" = loginctl ] || case "$WEX_SWITCH_SESSION" in ''|*[!0-9a-z]*) ;; *) SESSION_HOOK=$WEX_SWITCH_SESSION ;; esac
case "$WEX_SESSION0_PID" in ''|*[!0-9]*) WEX_SESSION0_PID= ;; esac
RECORD=$MACHINE_ROOT/session0.elevation
# nothing to act on: the applied value becomes unknown
untrusted() { say "$*; nothing to do"; rm -f "$APPLIED"; exit 0; }

S0_USER=$(wex_sysrun_value session0_user "$CONF" "$READER") || untrusted "no session 0 account in $CONF, or the file is refused"
SYS_GROUP=$(wex_sysrun_value group "$CONF" "$READER") || untrusted "no system group in $CONF, or the file is refused"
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
    untrusted "the record $RECORD is not this session 0 process's (it names ${REC_PID:-none} started ${REC_START:-?}, session 0 is $S0_PID started $S0_START)"

OLD=$(head -c 2 "$APPLIED" 2>/dev/null)
record_applied() {
    mkdir -p "$(dirname "$APPLIED")" && wex_put_output "$APPLIED" 0644 printf '%s\n' "$NEW" ||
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
# one property of a logind session (one property per call: with several, --value prints them in D-Bus order)
prop() { timeout 5 $LOGINCTL show-session -p "$2" --value "$1" 2>/dev/null; }
# the display managers' PAM services, for sessions that do not say their type
GRAPHICAL_SERVICES=" lightdm lightdm-autologin gdm-password gdm-autologin gdm-fingerprint gdm-smartcard sddm sddm-autologin xrdp-sesman "
# SESSION is a graphical session of the server's own user UID (F1: the cgroup is inherited, so a server of another
# account started from someone's terminal with sudo or su sits in that someone's session, which must not end). A
# session is graphical by its type (x11, wayland, mir), or, when the type is not set ("unspecified", or no answer:
# F2), by a seat or a display manager's PAM service. An ssh session with X forwarding (tty, sshd) is not. DESC says
# what was found.
graphical() {
    local sess=$1 uid=$2 user type seat service
    DESC=
    [ -n "$sess" ] || return 1
    user=$(prop "$sess" User)
    [ "$user" = "$uid" ] || { DESC="the session of uid ${user:-unknown}"; return 1; }
    type=$(prop "$sess" Type)
    DESC="type ${type:-unknown}"
    case "$type" in x11|wayland|mir) return 0 ;; unspecified|"") ;; *) return 1 ;; esac
    seat=$(prop "$sess" Seat)
    service=$(prop "$sess" Service)
    DESC="$DESC, seat ${seat:-none}, service ${service:-unknown}"
    [ -n "$seat" ] && return 0
    case "$GRAPHICAL_SERVICES" in *" $service "*) [ -n "$service" ] && return 0 ;; esac
    return 1
}
# the process is still the one selected (E1: the pid may have ended and been reused meanwhile)
same() { [ "$(start_of "$1" 2>/dev/null)" = "$2" ] && [ "$(stat -c %u "/proc/$1" 2>/dev/null)" = "$3" ]; }

SELECTED=$(old_servers)
for e in $SELECTED; do
    IFS=: read -r p start uid <<<"$e"
    sess=${SESSION_HOOK:-$(sed -n 's/.*\/session-\([^/]*\)\.scope$/\1/p' "/proc/$p/cgroup" 2>/dev/null | head -n 1)}
    [ "${WEX_SWITCH_NO_LOGIND:-0}" != 1 ] || sess=
    why=
    graphical "$sess" "$uid" && why=graphical
    same "$p" "$start" "$uid" || continue   # ended with an earlier session, or no longer this server
    if [ -n "$why" ] && timeout 5 $LOGINCTL terminate-session "$sess" 2>/dev/null; then
        say "ended the graphical session $sess of uid $uid (server $p; $DESC)"; continue
    fi
    where="in no logind session"
    [ -z "$sess" ] || where="in session $sess: $DESC"
    same "$p" "$start" "$uid" && kill -TERM "$p" 2>/dev/null && say "ended the server $p of uid $uid ($where)"
done
# what is left of them after 10 s is killed
if [ -n "$SELECTED" ]; then
    left() { local e p start uid; for e in $SELECTED; do IFS=: read -r p start uid <<<"$e"; same "$p" "$start" "$uid" && echo "$p"; done; }
    for i in $(seq 1 100); do [ -z "$(left)" ] && break; sleep 0.1; done
    for p in $(left); do kill -KILL "$p" 2>/dev/null && say "killed the server $p, which did not end"; done
fi
exit 0
