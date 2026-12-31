#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# hung.sh: a desktop that hangs, looked at from a text console (Ctrl+Alt+F3), before a restart: what every process waits for, who has the
# mouse and the keyboard in X, the journal. About two minutes. It changes nothing and takes no memory contents; the names of windows and
# programs are in it. Run it from the stick: sudo bash hung.sh. The result is hung-TIME.tgz beside it.
[ "$(id -u)" = 0 ] || { echo "Please start it with: sudo bash $0"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
name=hung-$(date +%m%d-%H%M%S)
T=$(mktemp -d /run/hung.XXXXXX) || exit 1
O=$T/$name; mkdir "$O"
run() { local out=$1; shift; echo "  $out"; timeout -k 3 "${LIMIT:-15}" "$@" >"$O/$out" 2>&1 </dev/null; }
threads() {     # what each thread waits for in the kernel, without one line per idle kernel thread
    local t p
    for t in /proc/[0-9]*/task/[0-9]*; do
        p=${t%/task/*}; [ -n "$(tr '\0' ' ' <"$p/cmdline" 2>/dev/null)" ] || continue
        echo "== ${p#/proc/}/${t##*/} $(cat "$t/comm" 2>/dev/null) [$(tr '\0' ' ' <"$p/cmdline" | cut -c1-120)]"
        grep -E '^(State|voluntary)' "$t/status" 2>/dev/null | tr '\n' ' '; echo "syscall $(cat "$t/syscall" 2>/dev/null)"
        head -n 8 "$t/stack" 2>/dev/null
    done
}
export -f threads
echo "Collecting. Please wait about two minutes."
run ps1.txt ps -eLo pid,tid,user,stat,pcpu,time,wchan:32,comm --sort=-pcpu
LIMIT=40 run threads1.txt bash -c threads
run top.txt top -b -H -n 2 -d 3 -w 200
LIMIT=40 run threads2.txt bash -c threads
run memory.txt bash -c 'free -m; df -h / /tmp /run; cat /proc/pressure/*'

# X, as the user of the session: the windows, and who has grabbed the mouse or the keyboard (Xorg writes that into its log)
X=$(pgrep -x Xorg | head -1)
if [ -n "$X" ]; then
    user=$(ps -eo user:32,args | awk '/explorer\.exe/ && !/awk/ && $1 != "root" && $1 != "wexsys" { print $1; exit }')
    home=$(getent passwd "$user" | cut -d: -f6)
    export DISPLAY=:0 XAUTHORITY=$home/.Xauthority
    [ -f "$XAUTHORITY" ] || XAUTHORITY=$(tr '\0' '\n' <"/proc/$X/cmdline" | grep -A1 -x -e -auth | tail -1)
    run x-tree.txt xwininfo -root -tree
    run x-root.txt xprop -root
    run x-pointer.txt xdotool getmouselocation
    run x-focus.txt xdotool getwindowfocus getwindowname
    run x-grabs.txt xdotool key XF86LogGrabInfo
    run x-screen.txt xrandr
    sleep 1
fi
cp /var/log/Xorg.*.log "$O/" 2>/dev/null
run journal.txt journalctl -b --no-pager -o short-monotonic -n 6000
cp /var/log/wineexplorer/session0.log "$O/" 2>/dev/null

# last, because it stops each program for a moment: where the Windows programs are
if [ -n "$user" ]; then
    p=$(pgrep -u "$user" -f 'explorer\.exe' | head -1)
    prefix=$(tr '\0' '\n' <"/proc/$p/environ" 2>/dev/null | sed -n 's/^WINEPREFIX=//p')
    LIMIT=70 run backtraces.txt runuser -u "$user" -- env HOME="$home" WINEPREFIX="${prefix:-$home/.wine}" WINEDEBUG=-all wine winedbg --command "bt all"
fi
tar czf "$here/$name.tgz" -C "$T" "$name" && sync && echo "Done: $here/$name.tgz ($(du -k "$here/$name.tgz" | cut -f1) KB)"
rm -r -- "$T"
