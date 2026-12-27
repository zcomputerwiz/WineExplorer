#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# old-disk.sh: a disk with an old system on it, for Setup's "Leave the current file system intact" (OS-146), and what became of it
#
#   old-disk.sh make IMAGE     a new disk image (raw, sparse): GPT, an EFI partition and an ext4 partition with an old system
#   old-disk.sh plant DIR      the same traps in a real old system that is mounted at DIR
#   old-disk.sh check IMAGE    after an installation over it (shut down): PASS or FAIL for each point, the last line for all
#
# For make: SIZE=40 (GB). FREE_MB=N leaves so much room (Setup says how much it needs: try a little less than that). DIRTY=1: the power
# went while the old system wrote, its journal is not replayed. OLDER_MB=N: there is a /previous-system of N MB from an installation before,
# which Setup offers to delete when the room is short. PLAIN_SWAPFILE=1: /swapfile is a file of somebody's, no swap file.
# The old system does not start; it is there to be put aside. Its accounts are anna (1002), bob (1001) and administrator (1005): make anna
# first and then bob in the first start, and the new numbers are exchanged. Make only one of them to see the other's folder stay closed.
# What must not work in the new system is called old-trap-*. Needs root and loop devices; about 5 seconds.
set -e
ESP_START=2048 ESP_SECTORS=1048576
ROOT_START=$((ESP_START + ESP_SECTORS))
[ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root"; exit 2; }
die() { echo "old-disk.sh: $*" >&2; exit 1; }

plant() {
    local d=$1 name uid h
    [ -d "$d/etc" ] && [ "$(realpath "$d")" != / ] || die "$d is no old system"
    mkdir -p "$d"/etc/{cron.d,sudoers.d,udev/rules.d,polkit-1/rules.d,systemd/system/multi-user.target.wants} "$d"/{srv,opt,data,home} "$d/var/lib"
    # each of these would leave /var/tmp/old-ran, or give rights
    echo '* * * * * root touch /var/tmp/old-ran' >"$d/etc/cron.d/old-trap-cron"
    echo 'anna ALL=(ALL) NOPASSWD: ALL' >"$d/etc/sudoers.d/old-trap-sudo"; chmod 440 "$d/etc/sudoers.d/old-trap-sudo"
    echo 'polkit.addRule(function(a, s) { if (s.user == "anna") return "yes"; });' >"$d/etc/polkit-1/rules.d/00-old-trap.rules"
    echo 'ACTION=="add", RUN+="/bin/touch /var/tmp/old-ran"' >"$d/etc/udev/rules.d/99-old-trap.rules"
    printf '[Service]\nExecStart=/bin/touch /var/tmp/old-ran\n[Install]\nWantedBy=multi-user.target\n' >"$d/etc/systemd/system/old-trap.service"
    ln -sfn ../old-trap.service "$d/etc/systemd/system/multi-user.target.wants/old-trap.service"
    for h in srv opt data; do cp /bin/true "$d/$h/old-trap-setuid"; chmod 4755 "$d/$h/old-trap-setuid"; done
    [ -e "$d/data/old-trap-device" ] || mknod -m 666 "$d/data/old-trap-device" b 7 0
    for name in anna:1002 bob:1001 administrator:1005; do
        uid=${name#*:}; name=${name%:*}; h=$d/home/$name
        if grep -q "^$name:" "$d/etc/passwd" 2>/dev/null; then uid=$(grep "^$name:" "$d/etc/passwd" | cut -d: -f3)
        else echo "$name:x:$uid:$uid::/home/$name:/bin/bash" >>"$d/etc/passwd"; echo "$name:x:$uid:" >>"$d/etc/group"; fi
        mkdir -p "$h/Documents" "$h/.wine/drive_c"; echo "# the old $name" >>"$h/.bashrc"
        echo "the old $name" >"$h/Documents/letter.txt"; [ -e "$h/.wine/user.reg" ] || echo "WINE REGISTRY Version 2" >"$h/.wine/user.reg"
        echo twice >"$h/twice"; ln -f "$h/twice" "$h/Documents/twice"
        chown -hR "$uid:$uid" "$h"; chmod 755 "$h"
        cp /bin/true "$h/old-trap-setuid"; chmod 4755 "$h/old-trap-setuid"
    done
    mkdir -p "$d/home/OLDCORP/carl"; chown 20001:20001 "$d/home/OLDCORP/carl"   # a domain's accounts
    cp /bin/true "$d/home/OLDCORP/carl/old-trap-setuid"; chmod 4755 "$d/home/OLDCORP/carl/old-trap-setuid"
    mkdir -p "$d/home/old-shared"; echo "root's" >"$d/home/old-shared/file"
    cp /bin/true "$d/home/old-trap-setuid"; chmod 4755 "$d/home/old-trap-setuid"; ln -sfn ../data "$d/home/old-link"
}

mounted() {   # mounted IMAGE START SECTORS TYPE OPTIONS: at $M
    M=$(mktemp -d /tmp/old-disk.XXXXXX); MOUNTS+=("$M")
    mount -t "$4" -o "loop,offset=$(($2 * 512))${3:+,sizelimit=$(($3 * 512))}${5:+,$5}" "$1" "$M" || die "cannot mount $1 (loop devices?)"
}
MOUNTS=()
cleanup() { local m; for m in "${MOUNTS[@]}"; do ! mountpoint -q "$m" || umount "$m"; rmdir "$m"; done; MOUNTS=(); }
trap cleanup EXIT

make_disk() {
    local image=$1 sectors root_sectors free
    [ ! -e "$image" ] || die "$image is there already"
    sectors=$((${SIZE:-40} * 2097152)); root_sectors=$((sectors - ROOT_START - 2048))
    truncate -s $((sectors * 512)) "$image"
    sfdisk -q "$image" <<END
label: gpt
start=$ESP_START, size=$ESP_SECTORS, type=U
start=$ROOT_START, size=$root_sectors, type=L
END
    # (it warns that the image is larger than the partition)
    mkfs.vfat -F32 -s 4 --offset=$ESP_START "$image" $((ESP_SECTORS / 2)) >/dev/null 2>&1 || die "mkfs.vfat failed"
    mkfs.ext4 -q -F -b 4096 -E "offset=$((ROOT_START * 512))" "$image" $((root_sectors / 8))
    mounted "$image" $ESP_START $ESP_SECTORS vfat
    mkdir -p "$M"/EFI/{BOOT,debian,Linux} "$M/loader/entries"
    for f in EFI/debian/grubx64.efi EFI/Linux/old-kernel.efi; do echo "the old system's" >"$M/$f"; done
    printf 'title The old system\nlinux /EFI/Linux/old-kernel.efi\n' >"$M/loader/entries/old-system.conf"
    sync -f "$M"
    mounted "$image" $ROOT_START $root_sectors ext4
    mkdir -p "$M"/{etc,usr/{bin,sbin,lib,lib64},var/lib/wineexplorer/machine,var/tmp,root,boot/efi,tmp,proc,sys,dev,run,mnt,media}; chmod 1777 "$M/tmp" "$M/var/tmp"
    for f in bin sbin lib lib64; do ln -s "usr/$f" "$M/$f"; done
    printf 'PRETTY_NAME="The old system"\nID=debian\n' >"$M/etc/os-release"
    echo 'root:x:0:0::/root:/bin/bash' >"$M/etc/passwd"; echo 'root:x:0:' >"$M/etc/group"
    echo "WINE REGISTRY Version 2" >"$M/var/lib/wineexplorer/machine/system.reg"
    plant "$M"
    if [ "$PLAIN_SWAPFILE" ]; then echo "somebody's file" >"$M/swapfile"
    else fallocate -l 256M "$M/swapfile"; chmod 600 "$M/swapfile"; mkswap "$M/swapfile" >/dev/null; fi
    if [ "$OLDER_MB" ]; then
        mkdir -m 700 -p "$M/previous-system/srv"; echo "the older letter" >"$M/previous-system/srv/letter"; fallocate -l "${OLDER_MB}M" "$M/previous-system/srv/film"
        ln -s ../home "$M/previous-system/home"
    fi
    if [ "$FREE_MB" ]; then
        free=$(($(stat -f -c '%a * %S / 1048576' "$M")))
        [ "$free" -gt "$FREE_MB" ] || die "the disk has only $free MB of room"
        fallocate -l $((free - FREE_MB))M "$M/data/fill"
    fi
    sync -f "$M"
    if [ "$DIRTY" ]; then   # the image as it is while the old system is in use
        for f in 1 2 3; do echo "written last" >"$M/home/anna/last$f"; sync "$M/home/anna/last$f"; done
        cp --sparse=always "$image" "$image.dirty"; cleanup; mv "$image.dirty" "$image"
        dd if="$image" bs=512 skip=$ROOT_START count=8 status=none | dd of="$image.sb" status=none
        [ $(($(od -An -tu4 -j$((1024 + 96)) -N4 "$image.sb") & 4)) = 4 ] || { rm "$image.sb"; die "the journal is clean after all"; }
        rm "$image.sb"
    fi
    cleanup
    echo "$image: ${SIZE:-40} GB, an old system with $(($(du -k "$image" | cut -f1) / 1024)) MB${FREE_MB:+, $FREE_MB MB free}${DIRTY:+, a journal to replay}"
}

FAIL=0
is() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; FAIL=1; fi; }

check_disk() {
    local start size type name uid h old found
    read -r start size < <(sfdisk -d "$1" | sed -n 's/.*start= *\([0-9]*\), size= *\([0-9]*\), type=0FC63DAF.*/\1 \2/p' | tail -1)
    [ "$start" ] || die "$1 has no Linux partition"
    mounted "$1" "$start" "$size" ext4 ro,noload; D=$M
    old=; for h in "$D"/previous-system*; do [ ! -e "$h/etc/cron.d/old-trap-cron" ] || old=$h; done   # (another one: what a cut installation left)
    is "the old system is in previous-system" '[ "$old" ] && [ ! -e "$D/previous-system.part" ] && [ -e "$old/etc/cron.d/old-trap-cron" ]'
    is "only root enters it" '[ "$(stat -c "%u %a" "$old")" = "0 700" ]'
    is "a new system is there" '[ -s "$D/etc/os-release" ] && ! grep -q "The old system" "$D/etc/os-release"'
    found=$(find "$D" -xdev -path "$D/previous-system*" -prune -o -path "$D/home" -prune -o -name '*old-trap*' -print)
    is "nothing of the old one is anywhere else${found:+: $found}" '[ -z "$found" ]'
    found=$(find "$D/home" -xdev -name '*old-trap*' \( -perm /6000 -o -type b -o -type c \) -printf '%p %m %u\n' | while read -r f mode uid; do
                h=${f#"$D/home/"}; [ "$(stat -c "%u %a" "$D/home/${h%%/*}")" = "0 700" ] || echo "$f"; done)
    is "nothing in an open home gives rights${found:+: $found}" '[ -z "$found" ]'
    is "nothing old has run" '[ ! -e "$D/var/tmp/old-ran" ]'
    is "nothing is left of the copy" '[ ! -e "$D/new-system.part" ]'
    is "/home is root's" '[ "$(stat -c "%u %a" "$D/home")" = "0 755" ]'
    is "the domain's homes are closed" '[ "$(stat -c "%u %a" "$D/home/OLDCORP")" = "0 700" ]'
    is "what was root's in /home is closed" '[ "$(stat -c "%u %a" "$D/home/old-shared")" = "0 700" ] && [ ! -L "$D/home/old-link" ]'
    for name in anna bob administrator; do
        h=$D/home/$name; uid=$(grep "^$name:" "$D/etc/passwd" | cut -d: -f3)
        is "$name: the files are kept" 'grep -q "the old $name" "$h/Documents/letter.txt" && grep -q "the old $name" "$h/.bashrc"'
        if [ "$uid" ]; then
            is "$name has them (number $uid)" '[ "$(stat -c %u "$h" "$h/Documents/letter.txt" "$h/twice" "$h/.bashrc" | sort -u)" = "$uid" ]'
            is "$name: the old .wine is aside" 'ls "$h"/.wine.backup-*/prefix/user.reg >/dev/null 2>&1'
        else is "$name: no account, so the folder waits" '[ "$(stat -c "%u %a" "$h")" = "0 700" ] && grep -q " $name\$" "$D/home/.previous-owners"'; fi
    done
    for h in "$D"/previous-system*; do [ ! -e "$h/srv/letter" ] || echo "INFO the older system is still there: ${h#"$D"}"; done
    [ ! -e "$D/home/anna/last1" ] || is "what the journal had is there" 'grep -q "written last" "$D/home/anna/last3"'
    if [ -e "$old/swapfile" ]; then is "somebody's /swapfile is kept" 'grep -q "somebody" "$old/swapfile"'; fi
    if [ -e "$D/swapfile" ]; then is "/swapfile is a swap file" 'dd if="$D/swapfile" bs=1 skip=4086 count=10 status=none | grep -q SWAPSPACE2'; fi
    # not decided by Setup over an old system: look at it
    read -r start size < <(sfdisk -d "$1" | sed -n 's/.*start= *\([0-9]*\), size= *\([0-9]*\), type=C12A7328.*/\1 \2/p' | head -1)
    if [ "$start" ]; then mounted "$1" "$start" "$size" vfat ro; echo "INFO on the EFI partition: $(cd "$M" && find . -type f | sort | tr '\n' ' ')"; fi
    [ $FAIL = 0 ] && echo "PASS all" || echo "FAIL"
    return $FAIL
}

case $1:$# in
    make:2) make_disk "$2" ;;
    plant:2) plant "$2" ;;
    check:2) check_disk "$2" ;;
    *) sed -n '5,8p' "$0" | cut -c3-; exit 2 ;;
esac
