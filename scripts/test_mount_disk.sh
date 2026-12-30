#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test_mount_disk.sh: installer/systemd/wex-mount-disk with file systems in files (loop devices), in a mount name space of its own; as root.
# Needs ntfs-3g, dosfstools and e2fsprogs.
set -u
S=$(cd "$(dirname "$0")/.." && pwd)
[ "$(id -u)" = 0 ] || { echo "SKIP: not root"; exit 0; }
for t in mkfs.ntfs ntfs-3g mkfs.vfat mkfs.ext4 losetup sfdisk; do command -v $t >/dev/null || { echo "SKIP: no $t"; exit 0; }; done
[ -n "${WEX_IN:-}" ] || exec env WEX_IN=1 unshare -m --propagation private bash "$S/scripts/test_mount_disk.sh"
[ -z "$(blkid -c /dev/null -t TYPE=swsuspend)" ] || { echo "SKIP: a system is hibernated on a disk of this computer"; exit 0; }
T=$(mktemp -d); fail=0 loops=; mount -t tmpfs none /media 2>/dev/null || { mkdir -p /media; mount -t tmpfs none /media; }
mkdir -p /run/wineexplorer /var/lib/wineexplorer; mount -t tmpfs none /run/wineexplorer; mount -t tmpfs none /var/lib/wineexplorer
trap 'umount /media/* 2>/dev/null; for l in $loops; do losetup -d $l; done; umount /media; rm -rf "$T"' EXIT
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
disk() { truncate -s 64M "$T/$1"; "${@:2}" "$T/$1" >/dev/null 2>&1; loop=$(losetup -f --show "$T/$1"); loops="$loops $loop"; eval "$1=$(basename "$loop")"; }
wex() { sh "$S/installer/systemd/wex-mount-disk" "$@" >"$T/log" 2>&1; }
nobody() { setpriv --reuid=65534 --regid=65534 --clear-groups "$@" 2>/dev/null; }

disk data mkfs.ntfs -F -Q -L 'My data'; disk windows mkfs.ntfs -F -Q -L Win; disk asleep mkfs.ntfs -F -Q -L Asleep; disk fat mkfs.vfat -n CARD; disk linux mkfs.ext4 -q -F -L Linux; disk path mkfs.ntfs -F -Q -L ../../etc; disk twin mkfs.ntfs -F -Q -L "My data"
# formatted in the same second they have the same serial number
n=1; for d in $data $windows $asleep $path $twin; do ntfslabel --new-serial=000000000000000$n "/dev/$d" >/dev/null 2>&1; n=$((n + 1)); done
mkdir "$T/m"
mount -t ntfs-3g "/dev/$windows" "$T/m" && mkdir -p "$T/m/WINDOWS/system32" && umount "$T/m"
mount -t ntfs-3g "/dev/$asleep" "$T/m" && { printf hibr; head -c 8188 /dev/zero; } >"$T/m/hiberfil.sys"; umount "$T/m"

mkdir /media/CARD
for d in $data $windows $fat $linux $path; do wex mount $d; done; wex mount $twin
ok "a disk for data is for everybody" "nobody sh -c 'echo x >\"/media/My data/x\"'"
ok "FAT too" "nobody sh -c 'echo x >/media/CARD1/x'"
ok "nobody else looks into another Windows" "! nobody ls /media/Win"
ok "its administrators do" "setpriv --reuid=65534 --regid=65534 --groups $(getent group sudo | cut -d: -f3) ls /media/Win >/dev/null"
ok "a folder that was there is left alone, and empty" "[ -d /media/CARD ] && ! mountpoint -q /media/CARD"
ok "programs with the rights of root have none there" "findmnt -nro OPTIONS -S /dev/$data | grep -q nosuid"
ok "a label is no path" "[ \"\$(findmnt -nro TARGET -S /dev/$path)\" = /media/disk-$path ]"
ok "a second disk of the same name" "mountpoint -q '/media/My data1'"
ok "the disk of another Linux is left alone" "[ -z \"\$(findmnt -nro TARGET -S /dev/$linux)\" ]"
wex mount $data; ok "not a second time" "[ \$(findmnt -nro TARGET -S /dev/$data | wc -l) = 1 ]"
sum=$(sha256sum "$T/asleep"); wex mount $asleep
ok "a hibernated Windows is mounted read-only" "findmnt -nro OPTIONS -S /dev/$asleep | grep -q '^ro,'"
wex unmount $asleep; ok "and is not changed" "[ '$sum' = \"\$(sha256sum '$T/asleep')\" ]"
rm -f /run/wineexplorer/disks/$twin; umount "/media/My data1"; sleep 0.5; wex mount $twin
ok "the same folder after a power failure" "mountpoint -q '/media/My data1'"
for d in $data $windows $fat $path $twin; do wex unmount $d; done; rmdir /media/CARD
ok "nothing is left" "[ -z \"\$(ls -A /media /run/wineexplorer/disks | grep -v :)\" ]"
ntfslabel --new-serial=0000000000000001 /dev/$twin >/dev/null 2>&1
for n in 1 2 3 4 5; do
    for d in $data $twin; do sh "$S/installer/systemd/wex-mount-disk" mount $d >/dev/null 2>&1 & done; wait
    [ "$(findmnt -nro TARGET | grep -c '^/media/My')" = 2 ] && [ "$(findmnt -nro TARGET | grep '^/media/My' | sort -u | wc -l)" = 2 ] || n=bad
    for d in $data $twin; do wex unmount $d; done; [ $n != bad ] || break
done
ok "two copies of a disk at the same moment" "[ $n != bad ]"
truncate -s 64M "$T/swap"; echo 'size=32M' | sfdisk -q "$T/swap"; swap=$(losetup -fP --show "$T/swap"); loops="$loops $swap"; sleep 0.5; mkswap -q "${swap}p1"
wex mount $fat; ok "beside a system that is not hibernated" "[ -n \"\$(findmnt -nro TARGET -S /dev/$fat)\" ]"; wex unmount $fat
printf 'S1SUSPEND\0' | dd of="${swap}p1" bs=1 seek=4086 conv=notrunc 2>/dev/null
wex mount $fat; ok "nothing is mounted while another system is hibernated" "[ -z \"\$(findmnt -nro TARGET -S /dev/$fat)\" ]"
wipefs -qa "${swap}p1"
echo "/dev/$fat none vfat noauto 0 0" | cat /etc/fstab - >"$T/fstab"; mount --bind "$T/fstab" /etc/fstab
wex mount $fat; ok "a disk of fstab is left alone" "[ -z \"\$(findmnt -nro TARGET -S /dev/$fat)\" ]"
umount /etc/fstab
[ $fail = 0 ] && echo "ALL PASS"; exit $fail
