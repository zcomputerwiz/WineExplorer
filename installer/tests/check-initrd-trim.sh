#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# What the initramfs of an installed system has and has not (docs/INITRD_SIZE.md, KNOWN_BUGS B180). Run as root, on the
# installed system or on its root file system mounted somewhere (lsinitramfs of initramfs-tools-core is needed):
#
#   check-initrd-trim.sh [--root DIR] [--initrd FILE] [--limit-mib N] [--expect-untrimmed]
#
#   --root DIR          the installed root (default /); its /etc/initramfs-tools/wex-trim.list says what must be gone
#   --initrd FILE       the initramfs to read (default: every ROOT/boot/initrd.img-*)
#   --limit-mib N       the initramfs file is at most N MiB (default 95)
#   --expect-untrimmed  for the live ISO's initramfs: everything on the list is still in it, and so is live-boot; the
#                       size limit is not applied
#
# This is the proof that the hook zz-wex-trim ran after the modules and the firmware were copied (mkinitramfs copies them
# before it runs any hook): the listed paths are absent from the file that was built, and what mounting a root needs is in it.
set -u
ROOT=/
INITRD=
LIMIT=95
UNTRIMMED=0
while [ $# -gt 0 ]; do
    case "$1" in
        --root) ROOT=${2:?}; shift 2 ;;
        --initrd) INITRD=${2:?}; shift 2 ;;
        --limit-mib) LIMIT=${2:?}; shift 2 ;;
        --expect-untrimmed) UNTRIMMED=1; shift ;;
        -h|--help) sed -n '5,17p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
        *) echo "unknown option $1"; exit 2 ;;
    esac
done
command -v lsinitramfs >/dev/null || { echo "lsinitramfs is missing (initramfs-tools-core)"; exit 2; }
LIST="$ROOT/etc/initramfs-tools/wex-trim.list"
[ -r "$LIST" ] || [ "$UNTRIMMED" = 1 ] || { echo "FAIL: no $LIST"; exit 1; }
FAILS=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; FAILS=$((FAILS + 1)); }

# what mounting a root needs, as modules of this kernel (6.12.118+deb13): storage controllers, USB mass storage,
# filesystems, md and device-mapper, virtio disks. (virtio_pci, virtio_ring and the md core are built into the kernel; vfat
# and fat are modules that mounting a root does not use and the initramfs has never carried.)
REQUIRED_MODULES="ahci libahci ata_piix sd_mod sr_mod nvme nvme_core virtio_blk virtio_scsi usb_storage uas xhci_hcd
xhci_pci ehci_hcd ehci_pci uhci_hcd ohci_hcd ext4 jbd2 mbcache xfs btrfs md_mod raid1 raid10 dm_mod"
# kept on purpose (variant B of the note): the hypervisors' graphics adapters and the vendor GPUs that stay
KEPT_MODULES="bochs virtio-gpu qxl cirrus vmwgfx amdgpu i915 xe radeon"
KEPT_FIRMWARE="amdgpu i915 xe radeon"

if [ -n "$INITRD" ]; then FILES=("$INITRD"); else FILES=("$ROOT"/boot/initrd.img-*); fi
[ -e "${FILES[0]}" ] || { echo "FAIL: no initramfs"; exit 1; }

for f in "${FILES[@]}"; do
    echo "== $f"
    listing=$(lsinitramfs "$f" 2>/dev/null) || { fail "lsinitramfs cannot read $f"; continue; }
    mib=$(( $(stat -c %s "$f") / 1048576 ))
    has() { grep -qE "$1" <<<"$listing"; }
    modre() { local n=${1//[-_]/[-_]}; echo "/${n}\\.ko"; }

    if [ "$UNTRIMMED" = 1 ]; then
        # the live system's initramfs is left alone: the hook does nothing where live-boot's hook is
        while read -r kind name _; do
            case "$kind" in ''|'#'*) continue ;; esac
            case "$kind" in
                firmware) has "(^|/)lib/firmware/$name(/|\$)" && pass "live initramfs still has firmware $name" || fail "live initramfs lost firmware $name" ;;
                module) has "$(modre "$name")" && pass "live initramfs still has module $name" || fail "live initramfs lost module $name" ;;
            esac
        done <"$LIST"
        has '(^|/)scripts/live$|(^|/)lib/live/' && pass "live-boot is in the live initramfs" || fail "no live-boot in the live initramfs"
        echo "(size $mib MiB: not limited)"
        continue
    fi

    while read -r kind name _; do
        case "$kind" in ''|'#'*) continue ;; esac
        case "$kind" in
            firmware) has "(^|/)lib/firmware/$name(/|\$)" && fail "firmware $name is in the initramfs" || pass "firmware $name is not in the initramfs" ;;
            module) has "$(modre "$name")" && fail "module $name is in the initramfs" || pass "module $name is not in the initramfs" ;;
        esac
    done <"$LIST"

    missing=
    for m in $REQUIRED_MODULES; do has "$(modre "$m")" || missing="$missing $m"; done
    [ -z "$missing" ] && pass "every module a root needs is in the initramfs ($(wc -w <<<"$REQUIRED_MODULES") checked)" || fail "modules a root needs are missing:$missing"
    missing=
    for m in $KEPT_MODULES; do has "$(modre "$m")" || missing="$missing $m"; done
    [ -z "$missing" ] && pass "the kept graphics modules are in the initramfs" || fail "kept graphics modules are missing:$missing"
    missing=
    for d in $KEPT_FIRMWARE; do has "(^|/)lib/firmware/$d/" || missing="$missing $d"; done
    [ -z "$missing" ] && pass "the kept GPU firmware is in the initramfs" || fail "kept GPU firmware is missing:$missing"
    for p in 'kernel/x86/microcode/GenuineIntel\.bin' 'kernel/x86/microcode/AuthenticAMD\.bin'; do
        has "$p" && pass "early microcode ${p##*/}" || fail "no early microcode ${p##*/}"
    done
    for p in 'plymouth/renderers/drm\.so' 'plymouth/renderers/frame-buffer\.so' 'plymouth/label-pango\.so' 'plymouthd$'; do
        has "$p" && pass "plymouth: $p" || fail "plymouth lacks $p"
    done
    if [ "$mib" -le "$LIMIT" ]; then pass "size $mib MiB is at most $LIMIT MiB"; else fail "size $mib MiB is over $LIMIT MiB"; fi
    echo "(modules: $(grep -cE '\.ko(\.xz|\.zst)?$' <<<"$listing"), files: $(wc -l <<<"$listing"), $(stat -c %s "$f") bytes)"
done
[ "$FAILS" = 0 ] && { echo "ALL PASS"; exit 0; }
echo "$FAILS FAILED"; exit 1
