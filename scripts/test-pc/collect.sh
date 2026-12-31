#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# collect.sh, as root. Writes into a folder "logs-TIME" beside this script.
#   From the install stick's debug shell:  sh collect.sh         logs of the installed system; the disk is not changed
#                                          sh collect.sh shell   the same, and opens a command line on Ctrl+Alt+F9 of the installed system
#   On the installed system itself:        sh collect.sh         what runs there now; closes that command line again (from the next start on)
here=$(cd "$(dirname "$0")" && pwd)
out=$here/logs-$(date +%H%M%S); mkdir -p "$out" || exit 1
unit=/etc/systemd/system/sysinit.target.wants/debug-shell.service
echo "Writing to $out"

if [ -d /etc/wineexplorer ] && ! grep -q boot=live /proc/cmdline && [ "$1" != disk ]; then
    ps -eo pid,ppid,user,etimes,stat,wchan:20,args --forest >"$out/programs.txt" 2>&1
    journalctl -q -b --no-pager -o short-monotonic >"$out/this-start.txt" 2>&1
    systemctl --no-pager --failed >"$out/units.txt" 2>&1; systemctl --no-pager list-jobs >>"$out/units.txt" 2>&1
    { ls -laR /etc/wineexplorer/setup; ls -la /etc/skel/.wine /var/lib/wexsetup; df -h; free -m; cat /sys/class/tty/tty0/active; } >"$out/state.txt" 2>&1
    export DISPLAY=:0 XAUTHORITY=/var/lib/wexsetup/.Xauthority
    { xdpyinfo | head -60; xwininfo -root -tree; xset q; } >"$out/screen.txt" 2>&1
    xwd -root -silent >"$out/screen.xwd" 2>/dev/null
    # who writes to the disk or works: twice, five seconds apart
    look() { for d in /proc/[0-9]*; do [ -r "$d/io" ] && echo "${d#/proc/} $(awk '/^(read|write)_bytes/ {printf "%s ", $2}' "$d/io" 2>/dev/null) $(awk '{print $14 + $15}' "$d/stat" 2>/dev/null) $(tr '\0' ' ' <"$d/cmdline" 2>/dev/null | cut -c1-90)"; done; }
    look >/tmp/look1 2>/dev/null; sleep 5; look >/tmp/look2 2>/dev/null
    awk 'NR == FNR {r[$1] = $2; w[$1] = $3; c[$1] = $4; next} ($1 in r) && ($2 != r[$1] || $3 != w[$1] || $4 != c[$1]) {print "read " $2 - r[$1] ", written " $3 - w[$1] ", ticks " $4 - c[$1] ": " $0}' /tmp/look1 /tmp/look2 >"$out/busy.txt"
    mkdir -p "$out/log"; cp -rL /var/log/*.log /var/log/Xorg* "$out/log/" 2>/dev/null
    rm -f "$unit"
    find "$out" -type f -size 0 -exec rm -f {} +
    sync; echo "Done. Turn the computer off by Ctrl+Alt+F1, then Ctrl+Alt+Del, or by its button."
    exit 0
fi

disk=$(mktemp -d)
lsblk -o NAME,SIZE,TYPE,FSTYPE,PARTTYPENAME,MODEL >"$out/disks.txt" 2>&1
efibootmgr -v >"$out/firmware.txt" 2>&1
mokutil --sb-state >>"$out/firmware.txt" 2>&1
lspci -nnk >"$out/devices.txt" 2>&1
dmesg >"$out/stick-kernel.txt" 2>&1
found=
for p in ${2:-$(lsblk -lnpo NAME,FSTYPE | awk '$2 == "ext4" || $2 == "btrfs" || $2 == "vfat" {print $1}')}; do
    n=$(basename "$p")
    options=ro; [ "$(blkid -o value -s TYPE "$p")" != ext4 ] || options=ro,noload   # noload: the journal of the file system stays as it is
    mount -o $options "$p" "$disk" 2>/dev/null || continue
    if [ -d "$disk/etc/wineexplorer" ]; then
        found=$p; echo "The installed system is on $p"
        ls -laR "$disk/etc/wineexplorer/setup" "$disk/boot" >"$out/$n-files.txt" 2>&1
        { ls -la "$disk/etc/skel/.wine" "$disk/var/lib/wexsetup" "$disk/var/log" "$disk/home"; du -sh "$disk/etc/skel/.wine"; } >>"$out/$n-files.txt" 2>&1
        cat "$disk/etc/wineexplorer/setup/stage" "$disk/etc/kernel/cmdline" >"$out/$n-stage.txt" 2>&1
        journalctl -q -D "$disk/var/log/journal" --list-boots --no-pager >"$out/$n-starts.txt" 2>&1
        for b in 0 -1 -2 -3; do journalctl -q -D "$disk/var/log/journal" -b $b --no-pager -o short-monotonic >"$out/$n-start$b.txt" 2>/dev/null; done
        mkdir -p "$out/$n-log"; for f in "$disk"/var/log/*.log "$disk"/var/log/lightdm "$disk"/var/log/Xorg*; do [ ! -e "$f" ] || cp -rL "$f" "$out/$n-log/" 2>/dev/null; done
        echo "Checking the installed files, this takes a few minutes ..."
        dpkg --root="$disk" --verify wineexplorer wineexplorer-session wexcomp >"$out/$n-changed-files.txt" 2>&1; echo "end $?" >>"$out/$n-changed-files.txt"
    elif [ -d "$disk/loader" ] || [ -d "$disk/EFI" ]; then
        { echo "== $p"; find "$disk" -maxdepth 4 | head -200; cat "$disk"/loader/*.conf "$disk"/loader/entries/*.conf 2>/dev/null; } >"$out/$n-start-files.txt"
    fi
    umount "$disk"
done
if [ -s /run/live/medium/sha256sum.txt ]; then
    echo "Checking the install stick, this takes a few minutes ..."
    ( cd /run/live/medium && grep -F ' ./live/' sha256sum.txt | sha256sum -c ) >"$out/stick-check.txt" 2>&1
    tail -n 3 "$out/stick-check.txt"
fi
if [ "$1" = shell ] && [ -n "$found" ] && mount "$found" "$disk"; then
    mkdir -p "$disk${unit%/*}" && ln -sf /usr/lib/systemd/system/debug-shell.service "$disk$unit" && echo "The installed system has a command line on Ctrl+Alt+F9 at its next start."
    umount "$disk"
fi
find "$out" -type f -size 0 -exec rm -f {} +
sync
[ -n "$found" ] && echo "Done." || echo "No installed system found: please send the folder all the same."
