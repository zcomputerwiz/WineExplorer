#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The start-up check (docs/SAFE_MODE.md), run by wex-startup-check.service. A start counts as successful once the
# logon screen is up: the Welcome screen (logonui.exe) or the GTK greeter for the lightdm account, a graphical
# session after an automatic logon, or, while Setup runs, a setup stage screen. Vintner Boot counts a start as good at
# boot-complete.target (docs/VINTNER_BOOT.md section 4.4), and the unit is ordered before it: if the logon screen
# does not come up, the check fails and the start is not counted, so the next one shows "WineExplorer did not
# start successfully". A successful start after Setup also becomes the last known good configuration (wex-lastgood
# save), as XP updates its copy once a start succeeds.
#
# Slow is not failed. A cold hard disk can need longer than any fixed time (a prefix update after a Wine update), and
# three starts that count as failed bring the older version back. So after WEX_STARTUP_TIMEOUT seconds the start fails
# only once what brings the logon screen up (session 0, LightDM, the greeter) has done nothing for WEX_STARTUP_QUIET
# seconds: neither used the processor nor read from the disk. WEX_STARTUP_HARD_LIMIT ends the wait for a start that is
# busy and never gets there. Waiting too long costs nothing (a restart meanwhile is a start that did not finish, as it
# is after the check failed); failing too early costs a try. A restart before the start is marked good costs one as
# well, so the check ends as soon as the logon screen is up; what only records the good start comes after Vintner Boot
# has marked it (wex-startup-record.service: this script with --record).
#
# A start through the Advanced Options menu (its variant, with wexmode=) counts as on XP unless it is a Safe Mode
# (docs/SAFE_MODE_WORKORDER.md, decision 3 as revised 2026-11-12). Vintner Boot counts nothing for the variant, so the
# menu records such a start on disk (menu-start); a successful start of any kind removes the record, and an ordinary
# start that finds it shows the failure screen (wex-advanced-options --failure-check). The WEX_* variables let
# scripts/test_safemode.py use other paths.
cmdline_file=${WEX_BOOTMODE_CMDLINE:-/proc/cmdline}
bootmode=${WEX_BOOTMODE_HELPER:-/usr/local/bin/wex-bootmode}
stage=${WEX_BOOTMODE_SETUP_STAGE:-/etc/wineexplorer/setup/stage}
lastgood=${WEX_LASTGOOD_HELPER:-/usr/local/sbin/wex-lastgood}
menu_start=${WEX_MENU_START:-/var/lib/wineexplorer/menu-start}
advanced=${WEX_ADVANCED_OPTIONS:-/usr/local/sbin/wex-advanced-options}
limit=${WEX_STARTUP_TIMEOUT:-900}
interval=${WEX_STARTUP_INTERVAL:-1}   # (nobody turns the computer off from a logon screen within this time)
steady=${WEX_STARTUP_STEADY:-10}   # how long the same logon screen has to be there
vintner=${WEX_VINTNER:-/usr/sbin/vintner}
# (longer than the greeter's own waits, in which nothing runs: up to a minute for a Wine server to end, twice)
quiet_limit=${WEX_STARTUP_QUIET:-180}
hard_limit=${WEX_STARTUP_HARD_LIMIT:-7200}
proc=${WEX_STARTUP_PROC:-/proc}
cgroups=${WEX_STARTUP_CGROUPS:-/sys/fs/cgroup}

# What only records that this start succeeded. A cut here loses nothing: the older copy stays, and the failure screen
# shows once more.
record() {
    # the failure of the generation this start fell back from was shown: record it only now that the start succeeded
    [ ! -x "$advanced" ] || "$advanced" --ack-failure || echo "could not record the acknowledged failure"
    # Setup's starts are not a configuration to go back to
    if [ ! -e "$stage" ]; then
        "$lastgood" save || echo "could not save the last known good configuration"
    fi
}

if [ "${1:-}" = --record ]; then   # wex-startup-record.service
    record
    exit 0
fi

cmdline=" $(cat "$cmdline_file" 2>/dev/null) "
case "$cmdline" in
    *" wexmode="*)
        mode=$("$bootmode" 2>/dev/null) || mode=normal
        case "$mode" in
            safe|safenet|safecmd)
                echo "not counted: Safe Mode through the Advanced Options menu ($mode)"
                exit 0
                ;;
        esac
        echo "started through the Advanced Options menu ($mode): it counts, as on XP"
        ;;
esac

found=
setup_screen() {
    [ -e "$stage" ] || return 1
    for unit in wex-setup.service wex-oobe.service wex-textsetup.service; do
        if systemctl -q is-active "$unit" 2>/dev/null; then found="the setup screen ($unit)"; return 0; fi
    done
    return 1
}

# The program itself, not a command line that names it: Explorer's "/desktop=Logon,... logonui.exe" runs before the
# Welcome screen exists. Wine shows a program's command line with or without its Windows path. It counts once the same
# process has been there for a while: one that crashes and is started again and again is no logon screen.
seen=             # the logon screen's processes, and since when one of them is there
seen_at=0
screens=0         # how many came: a second one is there because the first ended
logon_screen() {
    if pids=$(pgrep -u lightdm -f '^([^ ]*[\/])?logonui\.exe( |$)' 2>/dev/null); then
        found="the Welcome screen"
    elif pids=$(pgrep -u lightdm -f '^([^ ]*/)?lightdm-gtk-greeter( |$)' 2>/dev/null); then
        found="the GTK greeter"
    else
        seen=
        return 1
    fi
    same=
    for pid in $seen; do
        # shellcheck disable=SC2086,SC2116  # one line of them
        case " $(echo $pids) " in *" $pid "*) same=1 ;; esac
    done
    [ -n "$same" ] || { seen=$pids; seen_at=$waited; screens=$((screens + 1)); }
    up_at=$seen_at
    [ $((waited - seen_at)) -ge "$steady" ]
}

graphical_session() {   # an automatic logon skips the logon screen; a serial or text console logon does not count
    for session in $(loginctl list-sessions --no-legend 2>/dev/null | awk '{ print $1 }'); do
        case "$(loginctl show-session "$session" -p Class --value 2>/dev/null)/$(loginctl show-session "$session" -p Type --value 2>/dev/null)" in
            user/x11|user/wayland) found="a desktop session (session $session)"; return 0 ;;
        esac
    done
    return 1
}

# What brings the logon screen up, by its control group: session 0, the display manager (the X server too) and the
# greeter's session, which logind keeps in the slice of the lightdm account.
greeter_uid=$(id -u lightdm 2>/dev/null) || greeter_uid=
watched=${greeter_uid:+user.slice/user-$greeter_uid.slice}
for unit in wex-session0 wex-session0-services wex-accounts wex-locale-gen lightdm display-manager; do
    watched="$watched system.slice/$unit.service"
done

# One line for each of them: its name, processor time in milliseconds, kilobytes read from the disk. The group's own
# figures have the programs that ended too (a prefix update is many short ones). Where the kernel does not count the
# group's disk reads (io.stat, a controller that is off by default) there is a line for each process instead.
work_done() {
    by_process=
    for group in $watched; do
        [ -r "$cgroups/$group/cpu.stat" ] || continue
        if [ -r "$cgroups/$group/io.stat" ]; then io=$cgroups/$group/io.stat; else io=; by_process="$by_process|/$group"; fi
        # shellcheck disable=SC2086  # none or one
        awk -v group="$group" '
            $1 == "usage_usec" { t = $2 }
            { for (i = 2; i <= NF; i++) if ($i ~ /^rbytes=/) b += substr($i, 8) }
            END { printf "%s %d %d\n", group, t / 1000, b / 1024 }' "$cgroups/$group/cpu.stat" $io 2>/dev/null
    done
    [ -n "$by_process" ] || return 0
    grep -lE "(${by_process#|})(/|\$)" "$proc"/[0-9]*/cgroup 2>/dev/null | while read -r file; do
        dir=${file%/cgroup}
        { read -r line < "$dir/stat"; } 2>/dev/null || continue   # it ended meanwhile
        # shellcheck disable=SC2086  # the fields after the name, which can have spaces and brackets
        set -- ${line##*) }
        bytes=0
        { while read -r key value; do [ "$key" != read_bytes: ] || bytes=$value; done < "$dir/io"; } 2>/dev/null
        echo "${dir##*/}/${20} 0 $((bytes / 1024))"
    done
}

# work_since BEFORE NOW: what was done between two lists, "MILLISECONDS KILOBYTES". What is new, or a unit that was
# started again (its figures went down), did all of its work since; what ended is left out.
work_since() {
    printf '%s\n--\n%s\n' "$1" "$2" | awk '
        $1 == "--" { now = 1; next }
        !now { ms[$1] = $2; kb[$1] = $3; next }
        NF == 3 { t += $2 - ($2 < ms[$1] ? 0 : ms[$1]); b += $3 - ($3 < kb[$1] ? 0 : kb[$1]) }
        END { printf "%d %d\n", t, b }'
}

uptime_seconds() {
    read -r seconds _ < "$proc/uptime"
    echo "${seconds%%.*}"
}

# The start did something: more than what programs that only wait use up, and far less than a program gets that shares a slow
# disk with ten others. Measured on an installed system with a slow disk (2026-12-26), in 180 seconds: idle 2 to 5 seconds
# of processor time (all programs together) and no reads; a start that works reads 100 MB and more in 10 seconds.
enough_milliseconds=15000
enough_kilobytes=8192

waited=0
active=0          # when the start had last done enough, and what it has done since
milliseconds=0
kilobytes=0
before=           # the last list, and when it was made
sampled=0
clock=$(uptime_seconds)
up_at=

# Whoever turns the computer off or restarts it from a logon screen that has only just come did not fail to start it (B445). The shutdown
# ends this script, and boot-complete.target is not reached any more: Vintner Boot is told here. A start without a logon screen still
# counts as failed, and so does one whose logon screen has already ended once.
shut_down() {
    trap '' TERM
    # (is-system-running says "starting" until this unit has ended, whatever else goes on)
    case "$(systemctl show -p Job --value shutdown.target 2>/dev/null)" in ""|0) exit 143 ;; esac
    [ -n "$seen" ] || logon_screen || :
    if [ -z "$seen" ] || [ "$screens" -ne 1 ]; then
        echo "the computer is shut down before the logon screen was up: this start counts as failed"
        exit 143
    fi
    echo "the computer is shut down from the logon screen: this start counts as successful"
    rm -f "$menu_start"
    [ ! -x "$vintner" ] || "$vintner" bless || echo "Vintner Boot could not mark the start good"
    exit 0
}
trap shut_down TERM

until setup_screen || graphical_session || logon_screen; do
    if [ "$waited" -ge "$hard_limit" ]; then
        echo "the logon screen did not come up within $hard_limit seconds, though the start was still busy: it counts as failed"
        exit 1
    fi
    # (a start that is over in the usual time is not looked at)
    if [ "$waited" -ge $((limit - quiet_limit)) ] && { [ -z "$before" ] || [ $((waited - sampled)) -ge 10 ]; }; then
        sampled=$waited
        now=$(work_done)
        if [ -n "$before" ]; then
            work=$(work_since "$before" "$now")
            milliseconds=$((milliseconds + ${work% *}))
            kilobytes=$((kilobytes + ${work#* }))
            if [ "$milliseconds" -ge "$enough_milliseconds" ] || [ "$kilobytes" -ge "$enough_kilobytes" ]; then
                active=$waited
                milliseconds=0
                kilobytes=0
            fi
        fi
        before="$now "   # (never empty, also when nothing runs)
    fi
    # (not while a logon screen is there that has only just come)
    if [ "$waited" -ge "$limit" ] && [ $((waited - active)) -ge "$quiet_limit" ] && [ -z "$seen" ]; then
        echo "the logon screen did not come up within $waited seconds, and nothing works on it any more: this start counts as failed"
        exit 1
    fi
    sleep "$interval"
    # the time that really passed (the checks take long on a slow disk), but a computer that slept did not wait
    then=$clock
    clock=$(uptime_seconds)
    step=$((clock - then))
    [ "$step" -le 60 ] || step=60
    waited=$((waited + step))
done

case "$found" in "the Welcome screen"|"the GTK greeter") ;; *) up_at=$waited ;; esac
echo "$found is up after about $up_at seconds: this start counts as successful"
rm -f "$menu_start"
# After Vintner Boot has marked the start good, which this script's end allows; at once where the unit is not there
systemctl start --no-block wex-startup-record.service 2>/dev/null || record
exit 0
