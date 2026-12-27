#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Test ISO installs with Secure Boot on (tier B, MOK enrollment via MokManager) and off (unchanged).
# Replaces the named disposable QEMU disks. Requires root, QEMU/KVM with OVMF_CODE_4M.ms.fd /
# OVMF_VARS_4M.ms.fd, qemu-nbd, xorriso, Tesseract and ImageMagick. Both VMs end stopped.
#
#   secureboot-install.sh ISO [VM_PREFIX]
#   WEX_SB_STICK=1 secureboot-install.sh ISO [VM_PREFIX]   only case 1, installed from a USB stick that stays in and boots
#                                                          first: the stick's "Continue Setup" entry starts the disk's shim
#
# Reuses scripts/vmtest.py, installer/tests/prepare-unattended-iso.py, installer/tests/install-unattended.sh,
# nbd-connect.sh, check-disk-layout.py, check-vintner.py and check-lightdm.py.
set -euo pipefail

ISO=${1:?usage: secureboot-install.sh ISO [VM_PREFIX]}
PREFIX=${2:-wex-secureboot}
[[ "$PREFIX" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "Invalid test VM prefix"; exit 2; }
[ -f "$ISO" ] || { echo "ISO not found: $ISO"; exit 2; }

command -v sbverify >/dev/null || { echo "sbverify is missing (package sbsigntool)"; exit 2; }

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
V=(python3 "$REPO/scripts/vmtest.py")
. "$HERE/nbd-connect.sh"

VM_ON="$PREFIX-on"
VM_OFF="$PREFIX-off"
BASE_STATE=${VMTEST_DIR:-/tmp/vmtest}
STATE="$BASE_STATE/$VM_ON"
WORK=$(mktemp -d /tmp/wex-sb-test.XXXXXX)
NBD=
CONNECTED=false
MOUNTED=false

cleanup() {
    for m in check-esp check-bootstorage; do
        if mountpoint -q "$STATE/$m" 2>/dev/null; then umount "$STATE/$m" || true; fi
    done
    if $MOUNTED; then umount "$STATE/check-root" || true; fi
    if $CONNECTED; then qemu-nbd --disconnect "$NBD" >/dev/null 2>&1 || true; fi
    rm -rf "$WORK"
}
trap cleanup EXIT

fail() {
    echo "FAIL: $*"
    "${V[@]}" shot "$VM_ON" "$STATE/fail.png" >/dev/null 2>&1 || true
    exit 1
}

gen_pw() {
    python3 -c 'import secrets; a="bcdefghjknprstx23456789"; print("".join(secrets.choice(a) for _ in range(8)))'
}

# Build per-run unattended answer files (never written into the repository).
umask 077
MOK_PW_FILE="$WORK/mok-password"
ADMIN_PW_FILE="$WORK/admin-password"
gen_pw > "$MOK_PW_FILE"
gen_pw > "$ADMIN_PW_FILE"

BASE_SIF="$WORK/unattend-off.sif"
SB_SIF="$WORK/unattend-on.sif"
sed 's|^; TargetDisk = /dev/sda .*$|TargetDisk = /dev/vda|' "$REPO/installer/setupinfs/unattend.sif.example" \
    > "$BASE_SIF"
awk -v mok_file="$MOK_PW_FILE" -v adm_file="$ADMIN_PW_FILE" '
    BEGIN { getline mok < mok_file; close(mok_file); getline adm < adm_file; close(adm_file) }
    /^Repartition = / { print; print "MokPassword = \"" mok "\""; next }
    /^AdminPassword = / { print "AdminPassword = \"" adm "\""; next }
    { print }
' "$BASE_SIF" > "$SB_SIF"

OFF_ISO="$WORK/unattended-off.iso"
SB_ISO="$WORK/unattended-on.iso"
python3 "$HERE/prepare-unattended-iso.py" "$ISO" "$BASE_SIF" "$OFF_ISO"
python3 "$HERE/prepare-unattended-iso.py" "$ISO" "$SB_SIF" "$SB_ISO"

# --- Case 1: UEFI with Secure Boot ON ---
echo "=== Case 1: Secure Boot ON ($VM_ON) ==="
"${V[@]}" stop "$VM_ON" 2>/dev/null || true
rm -rf "$STATE"
if [ "${WEX_SB_STICK:-0}" = 1 ]; then
    # OVMF makes only the devices of the boot order ready: without an index the stick's menu does not see the disk (B323)
    VMTEST_QEMU_EXTRA="-drive if=none,id=stick,file=$SB_ISO,format=raw,readonly=on -device usb-storage,drive=stick,bootindex=0,removable=on -global virtio-blk-pci.bootindex=1" \
        "${V[@]}" start "$VM_ON" --efi-secure
else
    "${V[@]}" start "$VM_ON" --iso "$SB_ISO" --efi-secure
fi

# the stick's menu shows for five seconds at a start: a picture and a note of when it was seen
saw_menu() {   # saw_menu TEXT WHEN
    if printf '%s' "$1" | tr '[:upper:]' '[:lower:]' | grep -q "continue setup"; then
        [ -e "$STATE/continue-menu-$2.png" ] || { "${V[@]}" shot "$VM_ON" "$STATE/continue-menu-$2.png" >/dev/null || true; echo "\"Continue Setup\" menu seen $2 the key"; }
    fi
}

# Wait for MokManager after text-mode Setup completes and restarts.
# Note: with MokPassword set in unattend.sif, Setup does not pause for ENTER before rebooting.
mok_ready=false
deadline=$((SECONDS + 1200))
while [ "$SECONDS" -lt "$deadline" ]; do
    screen=$("${V[@]}" text "$VM_ON" 2>/dev/null || true)
    low=$(printf '%s' "$screen" | tr '[:upper:]' '[:lower:]')
    saw_menu "$screen" before
    if printf '%s' "$low" | grep -q "enroll mok"; then
        mok_ready=true
        break
    fi
    # MokManager's own prompt only: the CD asks "Press any key to boot from CD", and a key would start Setup again
    if printf '%s' "$low" | grep -q "mok management"; then
        "${V[@]}" key "$VM_ON" ret >/dev/null
        sleep 1
        continue
    fi
    sleep 3
done
$mok_ready || fail "MokManager did not appear within 1200s"
"${V[@]}" shot "$VM_ON" "$STATE/mok-menu.png" >/dev/null

# Drive MokManager: Enroll MOK -> Continue -> Yes -> password -> Reboot.
"${V[@]}" key "$VM_ON" down ret >/dev/null
"${V[@]}" wait "$VM_ON" "View key" --timeout 30 || fail "MokManager did not show the key (View key 0, Continue)"
"${V[@]}" shot "$VM_ON" "$STATE/mok-enroll.png" >/dev/null

"${V[@]}" key "$VM_ON" down ret >/dev/null
"${V[@]}" wait "$VM_ON" "Enroll the key" --timeout 30 || fail "MokManager did not ask \"Enroll the key(s)?\" (No, Yes)"
"${V[@]}" shot "$VM_ON" "$STATE/mok-confirm.png" >/dev/null

"${V[@]}" key "$VM_ON" down ret >/dev/null
# "Password:" stands over what is left of the menu and is not always read: a moment, a picture, and the outcome decides
sleep 4
"${V[@]}" shot "$VM_ON" "$STATE/mok-password.png" >/dev/null

"${V[@]}" type "$VM_ON" "$(cat "$MOK_PW_FILE")"
"${V[@]}" key "$VM_ON" ret >/dev/null
"${V[@]}" wait "$VM_ON" "Perform MOK" --timeout 30 || fail "MokManager did not return to its menu: the password was not taken"
"${V[@]}" shot "$VM_ON" "$STATE/mok-reboot.png" >/dev/null
"${V[@]}" key "$VM_ON" ret >/dev/null

# Continue through GUI setup and OOBE to the desktop.
desktop=false; deadline=$((SECONDS + 900))
while [ "$SECONDS" -lt "$deadline" ]; do
    screen=$("${V[@]}" text "$VM_ON" 2>/dev/null || true)
    saw_menu "$screen" after
    if printf '%s' "$screen" | grep -q "My Documents"; then desktop=true; break; fi
    sleep 1
done
$desktop || fail "no desktop after MokManager enrollment"
if [ "${WEX_SB_STICK:-0}" = 1 ] && [ ! -e "$STATE/continue-menu-after.png" ]; then
    fail "the stick's \"Continue Setup\" menu was not seen after the key was confirmed: this run says nothing about it"
fi
"${V[@]}" wait "$VM_ON" "Recycle Bin" --timeout 30 || fail "desktop icons missing"
"${V[@]}" shot "$VM_ON" "$STATE/desktop.png" >/dev/null

# In-guest checks over serial console as root (AdminPassword set in unattend-on.sif).
EFIVAR=/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c
sb_hex=$("${V[@]}" sh "$VM_ON" root "$ADMIN_PW_FILE" "od -An -tx1 $EFIVAR" --timeout 60) \
    || fail "cannot read SecureBoot EFI variable in guest"
echo "SecureBoot efivar bytes: $sb_hex"
sb_val=$(printf '%s\n' "$sb_hex" | tr -s '[:space:]' '\n' | grep -E '^[0-9a-f]{2}$' | sed -n '5p')
[ "$sb_val" = "01" ] || fail "SecureBoot is not enabled inside guest (byte 5 = '${sb_val:-missing}')"

lockdown=$("${V[@]}" sh "$VM_ON" root "$ADMIN_PW_FILE" "cat /sys/kernel/security/lockdown 2>/dev/null || echo unavailable" --timeout 30) \
    || lockdown="read-error"
echo "Kernel lockdown (report only): $lockdown"

vstatus=$("${V[@]}" sh "$VM_ON" root "$ADMIN_PW_FILE" "vintner status" --timeout 60) \
    || fail "vintner status failed in guest"
echo "vintner status:"
echo "$vstatus"

"${V[@]}" shutdown "$VM_ON"

# Offline installed-disk checks (same helpers as install-unattended.sh).
nbd_connect ro "$STATE/disk.qcow2" || fail "cannot connect the installed disk"
CONNECTED=true
udevadm settle
for _ in $(seq 1 30); do
    [ -b "${NBD}p4" ] && break
    sleep 1
done
ROOTDEV=$(python3 "$HERE/check-disk-layout.py" "$NBD") || fail "installed partition layout is wrong"
mkdir -p "$STATE/check-root" "$STATE/check-esp" "$STATE/check-bootstorage"
mount -o ro,noload "$ROOTDEV" "$STATE/check-root"
MOUNTED=true
ROOT="$STATE/check-root"
python3 "$HERE/check-disk-layout.py" "$NBD" "$ROOT" >/dev/null || fail "installed fstab is wrong"
grep -q '[[:space:]]/boot/efi[[:space:]]' "$ROOT/etc/fstab" || fail "UEFI install does not mount /boot/efi"
mount -o ro "${NBD}p2" "$STATE/check-esp"
mount -o ro "${NBD}p3" "$STATE/check-bootstorage"
python3 "$HERE/check-vintner.py" --secure-boot --layout profiles "$ROOT" "$STATE/check-bootstorage" "$STATE/check-esp" \
    || fail "Vintner Boot checks failed"
for log in vintner-install.log wineexplorer-setup.log; do
    [ -f "$ROOT/var/log/$log" ] || fail "no $log on the installed system"
    cp "$ROOT/var/log/$log" "$STATE/"
    if grep -qF -f "$MOK_PW_FILE" "$ROOT/var/log/$log"; then fail "MOK password leaked into $log"; fi
done
python3 "$HERE/check-lightdm.py" "$ROOT" wineuser || fail "installed display manager checks failed"
umount "$STATE/check-esp" "$STATE/check-bootstorage" "$STATE/check-root"
MOUNTED=false
qemu-nbd --disconnect "$NBD" >/dev/null
CONNECTED=false

echo "PASS (Case 1): Secure Boot ON install, MokManager enrollment, and guest checks; evidence in $STATE"

[ "${WEX_SB_STICK:-0}" != 1 ] || exit 0

# --- Case 2: UEFI with Secure Boot OFF (unchanged) ---
echo "=== Case 2: Secure Boot OFF ($VM_OFF) ==="
WEX_TEST_FIRMWARE=uefi bash "$HERE/install-unattended.sh" "$OFF_ISO" "$VM_OFF"
echo "PASS: Secure Boot ON and OFF tests completed"
