#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b238-route-inventory-vm.sh SOURCE_DISK [NAME]: B238 WO-0a on an installed release disk.
#
# Boots a copy-on-write overlay of SOURCE_DISK (an installed disk.qcow2, e.g. a batch's
# /var/tmp/vmtest-gpt/<tag>-bios/disk.qcow2; never written), runs scripts/b238-route-inventory.sh in it as root over
# the serial console, shuts it down and copies the output and the image's kernel, initrd, kernel config and boot
# entries out of the overlay (offline, read-only) for the WO-0b rerun on the release kernel.
#
#   VMTEST_DIR   state directory (default /var/tmp/b238-wo0a); the overlay is VMTEST_DIR/NAME/disk.qcow2
#   WEX_TEST_FIRMWARE=bios|uefi (default bios): the firmware SOURCE_DISK was installed with
#
# The overlay's root gets a random throwaway password (NAME/rootpw, mode 600, never printed). Refuses to run while a
# batch runs on this machine. Requires root, QEMU/KVM, qemu-nbd (scripts/vmtest.py). Results in VMTEST_DIR/NAME/out.
set -euo pipefail

usage="usage: b238-route-inventory-vm.sh SOURCE_DISK [NAME]"
SRC_DISK=${1:?$usage}
NAME=${2:-b238-inv}
[[ "$NAME" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "Invalid name: $NAME"; exit 2; }
case "${WEX_TEST_FIRMWARE:-bios}" in
    bios) START_ARGS=() ;;
    uefi) START_ARGS=(--efi) ;;
    *) echo "Invalid firmware"; exit 2 ;;
esac

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/b238-wo0a}
V=(python3 "$REPO/scripts/vmtest.py")
STATE=$VMTEST_DIR/$NAME
OUT=$STATE/out
MNT=$STATE/root
PWFILE=$STATE/rootpw
NBD=

if pgrep -f '[w]ex-batch.sh|[r]un-chain.sh|[w]ex-run.sh' >/dev/null; then
    echo "a batch is running on this machine; not starting"; exit 3
fi
[ -f "$SRC_DISK" ] || { echo "no disk $SRC_DISK"; exit 2; }
if pgrep -f "file=$SRC_DISK," >/dev/null; then echo "$SRC_DISK is running"; exit 2; fi

attach() {   # attach: connect the overlay read-only and mount its root file system on $MNT
    local entry part rootdev='' _
    modprobe nbd max_part=16 || return 1
    NBD=
    for entry in /sys/block/nbd*; do
        if [ ! -e "$entry/pid" ]; then NBD=/dev/${entry##*/}; break; fi
    done
    [ -n "$NBD" ] || { echo "no unused NBD device"; return 1; }
    qemu-nbd --read-only --connect "$NBD" "$STATE/disk.qcow2" || { NBD=; return 1; }
    udevadm settle 2>/dev/null || true
    for _ in $(seq 1 30); do
        for part in "$NBD"p*; do
            if [ -b "$part" ] && [ "$(blkid -o value -s TYPE "$part" 2>/dev/null)" = ext4 ]; then rootdev=$part; fi
        done
        [ -n "$rootdev" ] && break
        sleep 1
    done
    [ -n "$rootdev" ] || { echo "no ext4 root on $NBD"; detach; return 1; }
    mkdir -p "$MNT"
    mount -o ro,noload "$rootdev" "$MNT" || { detach; return 1; }
}
detach() {
    if mountpoint -q "$MNT"; then umount "$MNT" 2>/dev/null || true; fi
    if [ -n "$NBD" ]; then qemu-nbd --disconnect "$NBD" >/dev/null 2>&1 || true; fi
    NBD=
}
cleanup() { detach; "${V[@]}" stop "$NAME" >/dev/null 2>&1 || true; }
trap cleanup EXIT

# ---- the overlay, with a throwaway root password set offline ----
"${V[@]}" stop "$NAME" >/dev/null 2>&1 || true
rm -rf -- "$STATE"
mkdir -p "$OUT"
qemu-img create -q -f qcow2 -b "$SRC_DISK" -F qcow2 "$STATE/disk.qcow2"
head -c 64 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 16 > "$PWFILE"   # pipefail: 88 bytes, written at once
chmod 600 "$PWFILE"
modprobe nbd max_part=16
NBD=
for entry in /sys/block/nbd*; do [ -e "$entry/pid" ] || { NBD=/dev/${entry##*/}; break; }; done
qemu-nbd --connect "$NBD" "$STATE/disk.qcow2"
udevadm settle 2>/dev/null || true
sleep 2
rootdev=
for part in "$NBD"p*; do [ "$(blkid -o value -s TYPE "$part" 2>/dev/null)" = ext4 ] && rootdev=$part; done
mkdir -p "$MNT"
mount "$rootdev" "$MNT"
printf 'root:%s\n' "$(cat "$PWFILE")" | chroot "$MNT" chpasswd
detach

# ---- the boot ----
echo "=== $NAME: overlay of $SRC_DISK, ${WEX_TEST_FIRMWARE:-bios}"
"${V[@]}" start "$NAME" "${START_ARGS[@]}" >/dev/null
up=0
for _ in $(seq 1 40); do
    sleep 10
    if [ "$("${V[@]}" sh "$NAME" root "$PWFILE" "echo up" --timeout 20 2>/dev/null | tr -d '\r')" = up ]; then up=1; break; fi
done
[ "$up" = 1 ] || { echo "FAIL: no serial login within 400 s"; "${V[@]}" shot "$NAME" "$OUT/fail.png" || true; exit 1; }
# let the machine settle (session 0 and the greeter start after the getty)
sleep 60

B64=$(base64 -w0 < "$REPO/scripts/b238-route-inventory.sh")
"${V[@]}" sh "$NAME" root "$PWFILE" "rm -f /root/inv.b64" --timeout 30 >/dev/null
while [ -n "$B64" ]; do
    "${V[@]}" sh "$NAME" root "$PWFILE" "printf %s '${B64:0:700}' >> /root/inv.b64" --timeout 30 >/dev/null
    B64="${B64:700}"
done
"${V[@]}" sh "$NAME" root "$PWFILE" "base64 -d /root/inv.b64 > /root/inv.sh; rm -f /root/inv.b64; (bash /root/inv.sh > /root/inv.out 2> /root/inv.err &)" --timeout 30 >/dev/null
done_seen=0
for _ in $(seq 1 60); do
    sleep 10
    c=$("${V[@]}" sh "$NAME" root "$PWFILE" "grep -c B238-INVENTORY-DONE /root/inv.out 2>/dev/null" --timeout 30 2>/dev/null | tr -d '\r') || true
    [ "$c" = 1 ] && { done_seen=1; break; }
done
"${V[@]}" shutdown "$NAME" --timeout 120 >/dev/null 2>&1 || "${V[@]}" stop "$NAME" >/dev/null 2>&1 || true
for _ in $(seq 1 30); do pgrep -f "file=$STATE/disk.qcow2," >/dev/null || break; sleep 1; done

# ---- offline: the output and the release kernel ----
attach
cp "$MNT/root/inv.out" "$MNT/root/inv.err" "$OUT/" 2>/dev/null || true
mkdir -p "$OUT/boot"
cp -L "$MNT"/boot/vmlinuz-* "$MNT"/boot/config-* "$OUT/boot/" 2>/dev/null || true
ls -la "$MNT/boot" > "$OUT/boot/ls.txt" 2>&1 || true
detach
echo "inventory lines: $(grep -c '^INV ' "$OUT/inv.out" 2>/dev/null || echo 0); done marker: $done_seen"
echo "results: $OUT"
[ "$done_seen" = 1 ]
