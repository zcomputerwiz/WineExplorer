#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors

set -u
harness=${1:?harness PID required}
sampler=${2:?sampler PID required}
tag=${3:?tag required}
H=${4:?harness log directory required}
idle=${WEX_HARNESS_STALL_IDLE:-600}
quiet=${WEX_HARNESS_STALL_QUIET:-7200}
for value in "$harness" "$sampler" "$idle" "$quiet"; do
    [[ $value =~ ^[0-9]+$ ]] && [ "$value" -gt 0 ] || { echo "watchdog: expected positive integer: $value" >&2; exit 2; }
done
[[ $tag =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "watchdog: invalid tag" >&2; exit 2; }
root=$(dirname "$(dirname "$H")")
K=${K:-$(dirname "$H")/keep-$tag}
if ! declare -F keep >/dev/null; then
    keep() { mkdir -p "$K"; cp -a "$@" "$K/"; }
fi

interval=30
[ "$idle" -ge 30 ] || interval=1
[ "$quiet" -ge 30 ] || interval=1
sleep_pid=
trap 'if [ -n "$sleep_pid" ]; then kill "$sleep_pid" 2>/dev/null; wait "$sleep_pid" 2>/dev/null; fi; exit 0' TERM INT

logs() {
    local paths=()
    shopt -s nullglob
    paths=("$root/wex-batch/$tag"* "$root/wex-run" "$root/wex-chain/$tag"*)
    shopt -u nullglob
    local existing=() path
    for path in "${paths[@]}"; do [ ! -e "$path" ] || existing+=("$path"); done
    [ "${#existing[@]}" -eq 0 ] || find "${existing[@]}" -type f \
        ! -path "$H/load.log" ! -path "$H/stall.txt" \
        -printf '%T@ %C@ %s %p\n'
}

# A single ps snapshot supplies the parent graph, live workers and report.
snapshot() {
    ps -ww -eo pid=,ppid=,stat=,wchan:32=,etimes=,args=
}
workers() {
    awk -v root="$harness" -v sampler="$sampler" -v watchdog="$$" '
        { parent[$1]=$2; state[$1]=$3; elapsed[$1]=$5 }
        END {
            for (p in parent) {
                q=p
                while (q != root && q != sampler && q != watchdog && q in parent) q=parent[q]
                if (q == root && p != root && state[p] !~ /^Z/) {
                    file="/proc/" p "/stat"
                    if ((getline stat < file) > 0) {
                        sub(/^.*\) /, "", stat)
                        split(stat, fields, " ")
                        print p, elapsed[p], fields[12]+fields[13]+fields[14]+fields[15]
                    }
                    close(file)
                }
            }
        }' <<<"$1"
}
tree() {
    awk -v root="$harness" '
        { lines[$1]=$0; parent[$1]=$2; order[++n]=$1 }
        END {
            print "PID PPID STATE WCHAN ELAPSED COMMAND"
            for (i=1; i<=n; i++) {
                p=order[i]; q=p
                while (q != root && q in parent) q=parent[q]
                if (q == root) print substr(lines[p], 1, 200)
            }
        }' <<<"$1"
}

start=$SECONDS
idle_since=$start
last_progress=$start
previous_logs=$(logs | sort | cksum)
declare -A old_cpu=() old_elapsed=()
reported=0
while :; do
    processes=$(snapshot) || { echo "watchdog: could not read process list" >&2; exit 1; }
    if ! awk -v p="$harness" '$1 == p && $3 !~ /^Z/ { found=1 } END { exit !found }' <<<"$processes"; then
        exit 0
    fi
    now=$SECONDS
    current_workers=$(workers "$processes")
    current_logs=$(logs | sort | cksum)
    progress=0
    [ "$current_logs" = "$previous_logs" ] || progress=1
    previous_logs=$current_logs
    declare -A new_cpu=() new_elapsed=()
    while read -r pid elapsed cpu; do
        [ -n "$pid" ] || continue
        new_cpu[$pid]=$cpu new_elapsed[$pid]=$elapsed
        if [ "$cpu" -gt "${old_cpu[$pid]:-0}" ] || \
           { [ -n "${old_elapsed[$pid]+set}" ] && [ "$elapsed" -lt "${old_elapsed[$pid]}" ] && [ "$cpu" -gt 0 ]; }; then
            progress=1
        fi
    done <<<"$current_workers"
    old_cpu=() old_elapsed=()
    for pid in "${!new_cpu[@]}"; do old_cpu[$pid]=${new_cpu[$pid]}; old_elapsed[$pid]=${new_elapsed[$pid]}; done
    unset new_cpu new_elapsed
    if [ -n "$current_workers" ]; then
        idle_since=-1
    elif [ "$idle_since" -lt 0 ]; then
        idle_since=$now
    fi
    [ "$progress" = 0 ] || last_progress=$now
    reason=
    if [ "$idle_since" -ge 0 ] && [ $((now - idle_since)) -ge "$idle" ]; then
        reason="no worker for $((now - idle_since)) seconds"
    elif [ $((now - last_progress)) -ge "$quiet" ]; then
        reason="no progress for $((now - last_progress)) seconds"
    fi
    if [ -z "$reason" ]; then
        reported=0
    elif [ "$reported" = 0 ]; then
        step=$(cat "$H/step" 2>/dev/null) || step=starting
        newest=$(logs | grep -E '\.(log|out|txt)$' | sort -nr | head -1)
        newest=${newest#* }; newest=${newest#* }; newest=${newest#* }
        {
            echo "STALL $tag: $reason; step ${step:-starting}"
            tree "$processes"
            if [ -n "$newest" ]; then
                echo "Last 5 lines of $newest:"
                tail -n 5 -- "$newest"
            else
                echo "No log files found."
            fi
        } | tee -a "$H/stall.txt"
        keep "$H/stall.txt" || echo "watchdog: could not keep $H/stall.txt" >&2
        # Harness stdout may itself be redirected to a monitored log.
        previous_logs=$(logs | sort | cksum)
        reported=1
    fi
    sleep "$interval" & sleep_pid=$!
    wait "$sleep_pid" 2>/dev/null
    sleep_pid=
done
