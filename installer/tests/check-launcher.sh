#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# check-launcher.sh VM...: the launcher's rights on installed test disks (VM: a folder of $VMTEST_DIR, default
# /var/tmp/vmtest-gpt). Without its capability everything starts and logs on all the same, but what elevated programs
# make belongs to the user again (BXSRV-25), and nothing says so. Reads the disk only; a running machine's is left alone.
# "ok NAME launcher ..." or "not ok NAME launcher ..."; the status is 1 when one is not ok, 2 when one was not looked at.
set -u
[ $# -gt 0 ] || { sed -n '5,9p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
. "$(cd "$(dirname "$0")" && pwd)/nbd-connect.sh"
D=${VMTEST_DIR:-/var/tmp/vmtest-gpt}; NBD=; M=$(mktemp -d); RC=0
detach() { ! mountpoint -q "$M" || umount "$M"; [ -z "$NBD" ] || qemu-nbd --disconnect "$NBD" >/dev/null; NBD=; }
trap 'detach; rmdir "$M"' EXIT
for v in "$@"; do
    disk=$D/$v/disk.qcow2; r=
    [ -f "$disk" ] || { echo "not looked at: no $disk"; RC=2; continue; }
    ! pgrep -f "file=$disk," >/dev/null || { echo "not looked at: $v runs"; RC=2; continue; }
    nbd_connect ro "$disk" || { echo "not looked at: cannot attach $disk"; RC=2; continue; }
    udevadm settle; sleep 1
    for p in "$NBD"p*; do [ "$(blkid -o value -s TYPE "$p" 2>/dev/null)" = ext4 ] && r=$p; done
    if [ -z "$r" ] || ! mount -o ro,noload "$r" "$M"; then echo "not looked at: no root file system on $v"; RC=2; detach; continue; fi
    l=/usr/local/libexec/wineexplorer/wex-sysrun; c=$M/etc/wineexplorer/sysrun.conf
    gid=$(awk -F: -v n="$(sed -n 's/^group=//p' "$c" 2>/dev/null)" '$1 == n { print $3 }' "$M/etc/group")   # the disk's, not this machine's
    got="$(stat -c '%a %u:%g' "$M$l" 2>&1) $(getcap "$M$l" 2>&1 | sed "s|^$M||")"
    if ! grep -q 'setcap cap_setuid' "$M/usr/local/bin/wex-setup-machine.sh" 2>/dev/null; then echo "ok $v launcher: this release's setup gives it no capability ($got)"
    elif [ -n "$gid" ] && [ "$got" = "2755 0:$gid $l cap_setuid=ep" ] && grep -q '^admins_user=.' "$c"; then echo "ok $v launcher: $got"
    else echo "not ok $v launcher: $got, group ${gid:-unknown}, $(grep '^admins_user=' "$c" || echo "no admins_user")"; [ "$RC" = 2 ] || RC=1; fi
    detach
done
exit "$RC"
