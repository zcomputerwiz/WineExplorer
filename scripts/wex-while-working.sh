#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-while-working [-w] [-u UNIT] QUIET LIMIT COMMAND [ARGUMENT...]: runs a step of a systemd unit for as long as it works.
#
# A start limit in seconds cannot tell a step that hangs from one that is slow: a cold hard disk or an emulated
# computer needs many times what a usual one does, and a step that is ended there never gets done, at this start or any
# other. So the step is ended only when the unit's processes have done nothing for QUIET seconds (neither used the
# processor nor read from the disk; wex-startup-check judges a whole start in the same way), or after LIMIT seconds in
# all. With -u the work of that system unit counts too (a server that works for the step), with -w what the processes write
# (an installer; not for a step beside which something writes now and then in any case). It then ends with 124, as with
# timeout(1), and says why. Otherwise it ends with the command's status, at once. Where the figures cannot be read only
# LIMIT ends the step.
#
# The unit's own TimeoutStartSec has to be longer than LIMIT, with the time to end the command. (Not a short one that is put
# off with EXTEND_TIMEOUT_USEC: systemd forgets that at a daemon-reload, which every installed package may cause, and ends
# the step.) For the tests: WEX_WORKING_CGROUPS (for /sys/fs/cgroup), WEX_WORKING_PROC and WEX_WORKING_INTERVAL.
unit=
writes=
if [ "$1" = -w ]; then writes=write_bytes:; shift; fi
if [ "$1" = -u ]; then unit=$2; shift 2; fi
quiet=$1
limit=$2
shift 2
proc=${WEX_WORKING_PROC:-/proc}
interval=${WEX_WORKING_INTERVAL:-30}
cgroups=${WEX_WORKING_CGROUPS:-/sys/fs/cgroup}
own=$cgroups$(sed -n 's/^0:://p' "$proc/self/cgroup")

# what the unit's processes have done: "MILLISECONDS KILOBYTES" of processor time and disk reads, or "unknown". The
# processor time has the processes that ended too; the bytes have not, so they can go down. One program for all the files:
# its own work is in the figures
work_done() {
    awk -v proc="$proc" -v writes="$writes" '
        function add(file, key,    line, part, sum) {
            sum = -1
            while ((getline line < file) > 0) if (split(line, part, " ") > 1 && part[1] == key) sum = part[2]
            close(file)
            return sum
        }
        BEGIN {
            for (i = 1; i < ARGC; i++) {
                if ((n = add(ARGV[i] "/cpu.stat", "usage_usec")) < 0) { print "unknown"; exit }
                time += n
                procs = ARGV[i] "/cgroup.procs"
                while ((getline pid < procs) > 0) {
                    if ((n = add(proc "/" pid "/io", "read_bytes:")) > 0) bytes += n
                    if (writes && (n = add(proc "/" pid "/io", writes)) > 0) bytes += n
                }
                close(procs)
            }
            printf "%d %d\n", time / 1000, bytes / 1024
        }' "$own" ${unit:+"$cgroups/system.slice/$unit"} 2>/dev/null
}
uptime_seconds() {
    read -r seconds _ < "$proc/uptime"
    echo "${seconds%%.*}"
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

# more than what programs that only wait use up: 8 % of a processor (an idle system as a whole: up to 4.4 %), or a megabyte
enough_ms=$((quiet * 80))
enough_kb=1024
waited=0
active=0
clock=$(uptime_seconds)
before=$(work_done)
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
    if [ "${now% *}" = "$now" ] || [ "${before% *}" = "$before" ]; then   # unknown
        active=$waited
        before=$now
    elif [ $((${now% *} - ${before% *})) -ge "$enough_ms" ] || [ $((${now#* } - ${before#* })) -ge "$enough_kb" ]; then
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
done
kill "$ticker" 2>/dev/null
exit "$status"
