#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# other-system-test.sh: which disks the text phase of Setup takes for one that another system starts from (B326). The functions are
# taken out of installer/textsetup/screens.c and see small partitions of the test's own (loop devices); no disk is touched. One of them lies on
# a disk that is open for the list of partitions, as in Setup: with libfdisk's own way to open it no partition could be mounted.
# Needs root, gcc, libfdisk-dev, libblkid-dev, dosfstools. Not covered: the screens, an installation beside a real Linux.
# Last line: PASS or FAIL other-system-test.
[ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root for its loop devices"; exit 2; }
for t in gcc mkfs.vfat losetup sfdisk pkg-config; do command -v $t >/dev/null || { echo "refusing to run: no $t"; exit 2; }; done
W=$(cd "$(dirname "$0")/../.." && pwd); D=$(mktemp -d); cp "$W"/installer/textsetup/screens.c "$W"/installer/textsetup/*.h "$D/"
{ printf '%s\n' '#include "textsetup.h"' '#include <fcntl.h>' '#include <unistd.h>' '#include <stdio.h>' '#include <stdlib.h>' '#include <string.h>' '#include <strings.h>' '#include <dirent.h>' '#include <sys/mount.h>' '#include <sys/stat.h>' '#include <errno.h>'
  sed -n '/^#define GUID_BIOS_BOOT/,/^#define GUID_LINUX/p;/^#define GPT_ATTR_NO_AUTO/p;/^static const struct {$/,/^#define NUM_SYSTEM_PARTS/p' $D/screens.c
  for f in disk_has_system_part file_on_partition disk_starts_through_vintner partition_holds_data esp_has_other_system; do sed -n "/^static bool $f/,/^}/p" $D/screens.c; done
  sed -n '/^static void open_disk/,/^}/p' $D/screens.c
  sed -n '/^typedef struct {$/,/^} DiskFacts;/p;/^static DiskFacts read_disk_facts/,/^}/p;/^static bool uefi_system_left/,/^}/p;/^static unsigned missing_system_kinds/,/^}/p;/^typedef enum { OTHER_NONE/p;/^static OtherSystem other_system_on_disk/,/^}/p' $D/screens.c
cat <<'E'
static PartitionEntry part(SystemPartKind k, const char *dev, const char *fs, bool on_disk) { PartitionEntry p = {0}; p.sys_kind = k; p.size_mb = 100; p.on_disk = on_disk; snprintf(p.device, sizeof(p.device), "%s", dev); snprintf(p.fstype, sizeof(p.fstype), "%s", fs); return p; }
static int bad;
static void is(const char *what, int got, int want) { printf("%s %s (%d)\n", got == want ? "PASS" : "FAIL", what, got); if (got != want) bad = 1; }
int main(int c, char **v)
{
    PartitionEntry grub = part(SYS_BIOS_BOOT, v[1], "", true), zero = part(SYS_BIOS_BOOT, v[2], "", true), root = part(SYS_NONE, v[1], "ext4", true), ntfs = part(SYS_NONE, v[1], "ntfs", true);
    PartitionEntry ours = part(SYS_BOOT_STORAGE, v[3], "vfat", true), theirs = part(SYS_BOOT_STORAGE, v[4], "vfat", true), broken = part(SYS_BOOT_STORAGE, v[1], "vfat", true), made = part(SYS_BOOT_STORAGE, "/dev/none5", "Unformatted", false);
    PartitionEntry new_bios = part(SYS_BIOS_BOOT, "/dev/none1", "Unformatted", false), new_root = part(SYS_NONE, "/dev/none9", "Unformatted", false), esp_deb = part(SYS_ESP, v[5], "vfat", true), esp_ours = part(SYS_ESP, v[6], "vfat", true);
    PartitionEntry other[] = { grub, root }, after_c[] = { grub, root, made, new_root }, moved[] = { new_bios, root, made, new_root }, gone[] = { new_bios, made, new_root };
    PartitionEntry we[] = { grub, ours, root }, we_two[] = { grub, ours, root, root }, we_data[] = { grub, ours, root, ntfs }, sd[] = { grub, theirs, root }, unread[] = { grub, broken, root }, empty[] = { zero, root };
    DiskFacts f = read_disk_facts(other, 2);
    is("another Linux, free space", other_system_on_disk(&f, other, 2, -1), OTHER_YES);
    is("the same after C: our partitions are in memory only", other_system_on_disk(&f, after_c, 4, 3), OTHER_YES);
    is("its BIOS boot partition deleted and made again", other_system_on_disk(&f, moved, 4, 3), OTHER_YES);
    is("all of its partitions deleted", other_system_on_disk(&f, gone, 3, 2), OTHER_NONE);
    is("installing over that Linux", other_system_on_disk(&f, other, 2, 1), OTHER_NONE);
    f = read_disk_facts(we, 3); is("our own disk, over the old root", other_system_on_disk(&f, we, 3, 2), OTHER_NONE);
    f = read_disk_facts(we_two, 4); is("our own disk with another Linux", other_system_on_disk(&f, we_two, 4, 2), OTHER_MAYBE);
    f = read_disk_facts(we_data, 4); is("our own disk with a data partition", other_system_on_disk(&f, we_data, 4, 2), OTHER_NONE);
    f = read_disk_facts(sd, 3); is("another system with boot storage of its own", other_system_on_disk(&f, sd, 3, -1), OTHER_YES);
    f = read_disk_facts(unread, 3); is("boot storage that cannot be read", other_system_on_disk(&f, unread, 3, -1), OTHER_YES);
    f = read_disk_facts(empty, 2); is("an empty BIOS boot partition", other_system_on_disk(&f, empty, 2, -1), OTHER_NONE);
    f = read_disk_facts(&esp_deb, 1); is("UEFI: a system with a folder of its own", uefi_system_left(&f, &esp_deb, 1), 1);
    is("UEFI: its partition deleted in the list", uefi_system_left(&f, gone, 3), 0);
    f.created = 1u << SYS_ESP; is("UEFI: made anew at the same place", uefi_system_left(&f, &esp_deb, 1), 0);
    f = read_disk_facts(&esp_ours, 1); is("UEFI: only BOOT and vintner", uefi_system_left(&f, &esp_ours, 1), 0);
    is("made anew: boot storage and EFI, not BIOS boot", missing_system_kinds(other, 2), (1 << SYS_BOOT_STORAGE) | (1 << SYS_ESP));
    /* the list has the disk open while Setup looks into its partitions */
    DiskDevice disk = {0}; snprintf(disk.device, sizeof(disk.device), "%s", v[7]); open_disk(&disk);
    is("the disk is open and has a GPT", disk.cxt && disk.is_gpt, 1);
    is("a partition of the open disk can be looked into", esp_has_other_system(v[8]), 1);
    bool blocked = false; is("a file that is there", file_on_partition(v[3], "vfat", "/vintner/state/manifest-b", &blocked), 1); is("nothing in the way", blocked, 0);
    is("no file system at all", file_on_partition(v[1], "ext4", "/x", &blocked), 0); is("which is not being in the way", blocked, 0);
    int hold = open(v[3], O_RDONLY | O_EXCL); is("a partition somebody holds", file_on_partition(v[3], "vfat", "/vintner/state/manifest-b", &blocked), 0); is("is said to be so", blocked, 1); close(hold);
    DiskDevice none = {0}; snprintf(none.device, sizeof(none.device), "/dev/no-such-disk"); open_disk(&none); is("a disk that cannot be opened has no context", none.cxt == NULL && none.fd < 0, 1);
    return bad;
}
E
} > $D/t.c; gcc -Wall -D_GNU_SOURCE $(pkg-config --cflags fdisk blkid) -I$D -o $D/t $D/t.c $(pkg-config --libs fdisk blkid) || { echo "FAIL other-system-test (build)"; exit 1; }
head -c 1048576 /dev/zero > $D/empty; { head -c 512 /dev/zero; head -c 1048064 /dev/urandom; } > $D/used; mkdir $D/m
fat() { local n=$1 L; shift; truncate -s 40M $D/$n; mkfs.vfat $D/$n > /dev/null; L=$(losetup -f --show $D/$n); mount $L $D/m; for p in "$@"; do mkdir -p $D/m/$(dirname $p); echo x > $D/m/$p; done; umount $D/m; echo $L; }
A=$(fat va vintner/state/manifest-b); B=$(fat vb loader/entries/other.conf); C=$(fat vc EFI/BOOT/BOOTX64.EFI EFI/debian/grubx64.efi); E=$(fat vd EFI/BOOT/BOOTX64.EFI EFI/vintner/shimx64.efi)
truncate -s 48M $D/disk; printf 'label: gpt\nstart=2048, size=81920, type=U\n' | sfdisk -q $D/disk; K=$(losetup -fP --show $D/disk); udevadm settle 2>/dev/null; for i in 1 2 3 4 5; do [ -b ${K}p1 ] && break; sleep 0.5; done
mkfs.vfat ${K}p1 > /dev/null; mount ${K}p1 $D/m; mkdir -p $D/m/EFI/debian; umount $D/m
$D/t $D/used $D/empty $A $B $C $E $K ${K}p1; rc=$?; losetup -d $A $B $C $E $K
ls -d /run/wexsetup-* 2>/dev/null && { echo "FAIL a mount point is left"; rc=1; }
rm -rf "${D:?}"; [ $rc = 0 ] && { echo "PASS other-system-test"; exit 0; }
echo "FAIL other-system-test"; exit 1
