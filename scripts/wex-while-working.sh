#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-while-working [-u UNIT] QUIET LIMIT COMMAND [ARGUMENT...]: runs a step of a systemd unit for as long as it works.
#
# A start limit in seconds cannot tell a step that hangs from one that is slow: a cold hard disk or an emulated
# computer needs many times what a usual one does, and a step that is ended there never gets done, at this start or any
# other. So the step is ended only when the unit's processes have done nothing for QUIET seconds (neither used the
# processor nor read from the disk; wex-startup-check judges a whole start in the same way), or after LIMIT seconds in
# all. With -u the work of that system unit counts too (a server that works for the step). It then ends with 124, as with timeout(1), and says why. Otherwise it ends with the command's status, at once.
#
# The unit needs NotifyAccess=exec: its own TimeoutStartSec, which has to be longer than QUIET, is put off meanwhile
# (EXTEND_TIMEOUT_USEC) and stays behind this script. For the tests: WEX_WORKING_CGROUPS (for /sys/fs/cgroup),
# WEX_WORKING_PROC and WEX_WORKING_INTERVAL.
unit=
if [ "$1" = -u ]; then unit=$2; shift 2; fi
quiet=$1
limit=$2
shift 2
proc=${WEX_WORKING_PROC:-/proc}
interval=${WEX_WORKING_INTERVAL:-10}
cgroups=${WEX_WORKING_CGROUPS:-/sys/fs/cgroup}
own=$cgroups$(sed -n 's/^0:://p' "$proc/self/cgroup")

# what the unit's processes have done: "MILLISECONDS KILOBYTES" of processor time and disk reads. The processor time
# has the processes that ended too; the bytes have not, so they can go down
work_done() {
    for group in "$own" ${unit:+"$cgroups/system.slice/$unit"}; do
        cat "$group/cpu.stat"
        while read -r pid; do cat "$proc/$pid/io"; done < "$group/cgroup.procs"
    done 2>/dev/null | awk '
        $1 == "usage_usec" { t += $2 }
        $1 == "read_bytes:" { b += $2 }
        END { printf "%d %d\n", t / 1000, b / 1024 }'
}
uptime_seconds() {
    read -r seconds _ < "$proc/uptime"
    echo "${seconds%%.*}"
}
extend() {   # the unit's own limit, from now on
    [ -z "${NOTIFY_SOCKET:-}" ] || systemd-notify "EXTEND_TIMEOUT_USEC=$((quiet + 60))000000" 2>/dev/null
}

"$@" &
command=$!
tick=
trap 'tick=1' USR1
# a clock that interrupts the "wait" below, which otherwise ends with the command
main=$$
( trap 'kill "$nap" 2>/dev/null; exit 0' TERM
  while :; do sleep "$interval" & nap=$!; wait "$nap"; kill -USR1 "$main" 2>/dev/null || exit 0; done ) &
ticker=$!
trap 'kill "$command" 2>/dev/null' TERM INT

# more than what programs that only wait use up: 3 % of a processor (an idle system as a whole: 1 to 3 %), or a megabyte
enough_ms=$((quiet * 30))
enough_kb=1024
waited=0
active=0
clock=$(uptime_seconds)
before=$(work_done)
extend
while :; do
    wait "$command"
    status=$?
    # (ended: "wait" gave its status, and it is gone)
    if [ -z "$tick" ] || ! kill -0 "$command" 2>/dev/null; then break; fi
    tick=
    then=$clock
    clock=$(uptime_seconds)
    step=$((clock - then))
    [ "$step" -le 60 ] || step=60   # (a computer that slept did not wait)
    waited=$((waited + step))
    now=$(work_done)
    # (compared with when it had last done enough, so that many small pieces count)
    if [ $((${now% *} - ${before% *})) -ge "$enough_ms" ] || [ $((${now#* } - ${before#* })) -ge "$enough_kb" ]; then
        active=$waited
        before=$now
    else   # what went down starts again there
        [ "${now% *}" -ge "${before% *}" ] || before="${now% *} ${before#* }"
        [ "${now#* }" -ge "${before#* }" ] || before="${before% *} ${now#* }"
    fi
    why=
    if [ $((waited - active)) -ge "$quiet" ]; then why="it has done nothing for $quiet seconds"
    elif [ "$waited" -ge "$limit" ]; then why="it is still busy after $limit seconds"
    fi
    if [ -n "$why" ]; then
        echo "wex-while-working: ending $1: $why" >&2
        kill "$command" 2>/dev/null
        n=0
        while kill -0 "$command" 2>/dev/null && [ "$n" -lt 10 ]; do sleep 1; n=$((n + 1)); done
        kill -KILL "$command" 2>/dev/null
        status=124
        break
    fi
    extend
done
kill "$ticker" 2>/dev/null
exit "$status"
