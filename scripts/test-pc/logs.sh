#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# logs.sh: after testing, the logs of an installed system in one file: Setup, the installation of Copilot and Edge, Linux's messages of the last
# three starts, and who holds the graphics card. It changes nothing. Names of the computer, its users and programs are in it.
# sudo bash logs.sh; the result is logs-TIME.tgz beside it. About half a minute.
[ "$(id -u)" = 0 ] || { echo "Please start it with: sudo bash $0"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
name=logs-$(date +%m%d-%H%M%S)
T=$(mktemp -d /run/logs.XXXXXX) || exit 1
O=$T/$name; mkdir "$O"
run() { local out=$1; shift; timeout -k 3 30 "$@" >"$O/$out" 2>&1 </dev/null; }
echo "Collecting. Please wait."
run version.txt bash -c 'dpkg-query -W "wineexplorer*" wexcomp; uname -r; cat /proc/cmdline; cat /sys/class/tty/tty0/active'
for b in 0 -1 -2; do run "journal$b.txt" journalctl -q -b $b --no-pager -o short-monotonic; done
run units.txt systemctl --no-pager --failed
run devices.txt lspci -nnk
# the graphics card's master is the first program that opened card*, so only the session's screen program should be here
run graphics-card.txt bash -c 'ls -l /dev/dri; for d in /proc/[0-9]*; do for f in $d/fd/*; do case $(readlink $f) in /dev/dri/card*) echo "${d#/proc/} $(readlink $f) $(tr "\0" " " <$d/cmdline | cut -c1-90)";; esac; done; done'
run programs.txt ps -eo pid,ppid,user,etimes,stat,wchan:20,args --forest
mkdir -p "$O/log" "$O/EdgeUpdate"
cp -rL /var/log/*.log /var/log/Xorg* /var/log/lightdm /var/log/wineexplorer "$O/log/" 2>/dev/null
cp -rL /etc/wineexplorer/setup "$O/setup" 2>/dev/null
# what the sessions said, this one and the one before
for h in /home/*; do for f in "$h"/.local/state/wineexplorer-wayland/*.log* "$h"/.wine-session.log*; do
    [ ! -f "$f" ] || [ -L "$f" ] || { mkdir -p "$O/session/${h##*/}"; tail -c 2000000 "$f" >"$O/session/${h##*/}/${f##*/}"; }
done; done
C=/var/lib/wineexplorer/machine/drive_c
cp -r "$C/ProgramData/Microsoft/EdgeUpdate/Log/." "$O/EdgeUpdate/" 2>/dev/null
find "$C/windows/temp" -maxdepth 2 -iname '*.log' -size -5M -exec cp {} "$O/EdgeUpdate/" \; 2>/dev/null
# nothing that opens a door: answer files of Setup may hold a password
find "$O" -type f \( -iname '*secret*' -o -iname '*passw*' -o -iname '*answers*' -o -iname '*.key' \) -print -delete | sed "s|$O/|left out: |"
find "$O" -type f -size 0 -delete
tar czf "$here/$name.tgz" -C "$T" "$name" && sync && echo "Done: $here/$name.tgz ($(du -k "$here/$name.tgz" | cut -f1) KB)"
rm -r -- "$T"
