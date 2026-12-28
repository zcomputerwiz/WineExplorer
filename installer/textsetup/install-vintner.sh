#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Text-mode Setup's start-up step with Vintner Boot (docs/VINTNER_BOOT.md section 4.2), which build-iso.sh puts on
# the ISO with the packages. textsetup runs it in the live system as root once the files are copied to TARGET and the
# live packages are purged from it, with the live system's /dev, /dev/pts, /proc, /sys and /run bound into TARGET.
#
#   install-vintner.sh TARGET DISK ROOT_PART BOOT_STORAGE_PART ESP_PART BIOS_BOOT_PART [MOK_PASSWORD_FILE]
#
# ESP_PART or BIOS_BOOT_PART may be empty; the disk is made to start on each firmware it has a partition for.
# When MOK_PASSWORD_FILE (on /run or inside TARGET) and ESP_PART are both given, vintner install is invoked with
# --secure-boot B --mok-password-file <path in chroot>; the file's content is never read or logged here.
# The packages are read from /setup/vintner (WEX_VINTNER_DEBS). Everything goes to TARGET/var/log/vintner-install.log.
# With WEX_SETUP_STATUS_FD=3, descriptor 3 gets a line for each part, in Setup's words.
# Exit status 0 only when the disk now starts through Vintner Boot and the stock loader is gone.
set -eu

TARGET=$1
DISK=$2
ROOT_PART=$3
BS_PART=$4
ESP_PART=${5:-}
BIOS_PART=${6:-}
MOK_PW_FILE=${7:-}
DEBS=${WEX_VINTNER_DEBS:-/setup/vintner}
WORK=/var/tmp/wex-vintner
BS_DIR=/mnt/wex-bootstorage

mkdir -p "$TARGET/var/log"
exec >>"$TARGET/var/log/vintner-install.log" 2>&1
echo "=== $(date -u '+%Y-%m-%d %H:%M:%S') Vintner Boot: disk $DISK, root $ROOT_PART, boot storage $BS_PART," \
     "ESP ${ESP_PART:-none}, BIOS boot ${BIOS_PART:-none}"

in_target() {
    chroot "$TARGET" /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C \
        DEBIAN_FRONTEND=noninteractive "$@" 3>&-
}

# What Setup does now, for the log and for the status line of its screen, which textsetup draws from descriptor 3
say() {
    echo "--- $1"
    if [ "${WEX_SETUP_STATUS_FD:-}" = 3 ]; then echo "$1" >&3 || true; fi
}

# Setup over an old WineExplorer keeps the boot storage partition, and vintner install refuses one that holds an installed system. Its
# manifests name that system's root partition: when Setup installs to that very partition, or when it is gone from this computer, nothing
# can start from these files any more, and they are removed. When either manifest names another partition that is there, all stays, and
# vintner install says so. The manifests go last: after a power cut Setup finds them again and removes the rest. Only names that Vintner
# Boot makes.
BY_PARTUUID=/dev/disk/by-partuuid
clear_old_installation() {   # BOOT_STORAGE_DIR ROOT_PARTUUID
    old=
    for f in "$1/vintner/state/manifest-a" "$1/vintner/state/manifest-b"; do
        [ -f "$f" ] || continue
        root=$(sed -n 's/^.*"root":{"partuuid":"\([0-9A-Fa-f-]*\)".*$/\1/p' "$f" | tr 'A-F' 'a-f')
        [ -n "$root" ] || continue
        if [ "$root" != "$(echo "$2" | tr 'A-F' 'a-f')" ] &&
           { [ -e "$BY_PARTUUID/$root" ] || [ -n "$(blkid -t "PARTUUID=$root" -o device)" ]; }; then
            echo "--- the boot storage belongs to an installation on another partition, PARTUUID $root: left as it is"
            return 0
        fi
        old=$root
    done
    [ -n "$old" ] || return 0
    echo "--- the boot storage has the start-up files of the old system, root PARTUUID $old: removed"
    rm -rf "$1/EFI/vintner" "$1"/EFI/Linux/vintner-* "$1"/loader/entries/vintner* "$1/grub" "$1/vintner/bios"
    sync -f "$1"
    rm -rf "$1/vintner"
    sync -f "$1"
}

# vintner install takes an ESP only without a loader.conf or with its own, byte for byte. "Time to display list of operating systems" in
# System Properties changes that file, and another version of Vintner Boot may have other words in it.
take_over_loader_conf() {   # ESP_DIR PAYLOAD_LOADER_CONF
    conf=$1/loader/loader.conf
    [ -f "$conf" ] || return 0
    grep -q '^default vintner-\*' "$conf" || return 0   # another boot manager's: vintner install refuses it
    if cmp -s "$conf" "$2"; then return 0; fi
    echo "--- loader.conf is an older one of Vintner Boot's, or its menu time was changed: replaced"
    cp "$2" "$conf.new"
    sync -f "$1"
    mv "$conf.new" "$conf"
    sync -f "$1"
}

ESP_MOUNTED=false
EFIVARS_MOUNTED=false
cleanup() {
    status=$?
    mountpoint -q "$TARGET$BS_DIR" && umount "$TARGET$BS_DIR"
    rmdir "$TARGET$BS_DIR" 2>/dev/null || true
    if $ESP_MOUNTED; then umount "$TARGET/boot/efi" || true; fi
    if $EFIVARS_MOUNTED; then umount "$TARGET/sys/firmware/efi/efivars" || true; fi
    rm -rf "$TARGET$WORK"
    if [ "$status" -eq 0 ]; then echo "=== done"; else echo "=== FAILED (exit $status)"; fi
}
trap cleanup EXIT

core=
platform=
for f in "$DEBS"/vintner-core_*.deb; do [ -f "$f" ] && core=$f; done
for f in "$DEBS"/vintner-platform_*.deb; do [ -f "$f" ] && platform=$f; done
if [ -z "$core" ] || [ -z "$platform" ]; then
    echo "vintner-core or vintner-platform is missing from $DEBS"
    exit 1
fi

if [ -n "$ESP_PART" ] && [ -n "$BIOS_PART" ]; then
    firmware=both
elif [ -n "$ESP_PART" ]; then
    firmware=uefi
elif [ -n "$BIOS_PART" ]; then
    firmware=bios
else
    echo "the disk has neither an EFI system partition nor a BIOS boot partition"
    exit 1
fi

partuuid() {
    value=$(blkid -s PARTUUID -o value "$1" || true)
    [ -n "$value" ] || { echo "no PARTUUID for $1" >&2; exit 1; }
    echo "$value"
}
ROOT_PARTUUID=$(partuuid "$ROOT_PART")
BS_PARTUUID=$(partuuid "$BS_PART")
set -- --root-partuuid "$ROOT_PARTUUID" --boot-storage-partuuid "$BS_PARTUUID"
if [ -n "$ESP_PART" ]; then
    ESP_PARTUUID=$(partuuid "$ESP_PART")
    set -- "$@" --esp-partuuid "$ESP_PARTUUID"
fi

# 1. vintner-core. Its kernel and initramfs hooks do nothing here: the command line in the chroot is the live
#    system's, which has no vintner.bootstorage=.
mkdir -p "$TARGET$WORK"
cp "$core" "$TARGET$WORK/vintner-core.deb"
cp "$platform" "$TARGET$WORK/vintner-platform.deb"
say "Setup is installing the start-up files..."
in_target dpkg -i "$WORK/vintner-core.deb"

# 2. vintner install reads the payloads from the unpacked vintner-platform, which is installed afterwards, once any
#    stock loader it conflicts with is gone (as in Vintner Boot's ci/install row). Since 2026-11-11 the live system
#    has none, only grub-common, whose grub-mkimage builds the BIOS core image.
dpkg-deb -x "$TARGET$WORK/vintner-platform.deb" "$TARGET$WORK/platform"

# 3. The kernel options of every generation (vintner install adds root=, ro and vintner.bootstorage=).
mkdir -p "$TARGET/etc/kernel"
if [ ! -s "$TARGET/etc/kernel/cmdline" ]; then
    # "splash" starts Plymouth (docs/VINTNER_BOOT.md D2). plymouth.ignore-serial-consoles keeps the splash on the screen when
    # a serial console is also on the command line (virtual machines, lab boards); without it Plymouth falls back to text.
    echo "quiet splash vt.global_cursor_default=0 plymouth.ignore-serial-consoles" > "$TARGET/etc/kernel/cmdline"
fi
echo "--- kernel options: $(cat "$TARGET/etc/kernel/cmdline")"

# 4. The copied initramfs is the live system's (live-boot is purged now): build the installed system's own.
say "Setup is making the start-up files for this computer..."
in_target update-initramfs -u -k all

# 5. Mounts: boot storage, the ESP (a BIOS install does not mount it), and efivarfs for the NVRAM boot entry (the
#    bind of /sys does not carry the live system's efivarfs mount).
mkdir -p "$TARGET$BS_DIR"
mount -t vfat "$BS_PART" "$TARGET$BS_DIR"
clear_old_installation "$TARGET$BS_DIR" "$ROOT_PARTUUID"
if [ -n "$ESP_PART" ] && ! mountpoint -q "$TARGET/boot/efi"; then
    mkdir -p "$TARGET/boot/efi"
    mount -t vfat "$ESP_PART" "$TARGET/boot/efi"
    ESP_MOUNTED=true
fi
if [ -d /sys/firmware/efi ] && [ -d "$TARGET/sys/firmware/efi/efivars" ] && \
   ! mountpoint -q "$TARGET/sys/firmware/efi/efivars"; then
    mount -t efivarfs efivarfs "$TARGET/sys/firmware/efi/efivars"
    EFIVARS_MOUNTED=true
fi
if [ -n "$ESP_PART" ]; then
    take_over_loader_conf "$TARGET/boot/efi" "$TARGET$WORK/platform/usr/lib/vintner/payloads/uefi/loader.conf"
fi

# 6. vintner install: stage, publish generation 1, take booting over, remove the stock loader, verify.
#    The recovery images' menu titles are "WineExplorer Recovery Console" and the same with " (backup)" (decision
#    D6). With a MOK password file and an ESP, enroll the tier-B Secure Boot key.
if [ -n "$MOK_PW_FILE" ] && [ -n "$ESP_PART" ]; then
    if [ ! -f "$MOK_PW_FILE" ] || [ ! -r "$MOK_PW_FILE" ] || [ ! -s "$MOK_PW_FILE" ]; then
        echo "MOK password file is missing, unreadable, or empty: $MOK_PW_FILE"
        exit 1
    fi
    TARGET_ABS=${TARGET%/}
    case "$MOK_PW_FILE" in
        "$TARGET_ABS"/*)
            MOK_PW_CHROOT=${MOK_PW_FILE#"$TARGET_ABS"}
            ;;
        /run/*)
            if [ ! -f "$TARGET_ABS$MOK_PW_FILE" ]; then
                echo "MOK password file is not visible in $TARGET: $MOK_PW_FILE"
                exit 1
            fi
            MOK_PW_CHROOT=$MOK_PW_FILE
            ;;
        *)
            echo "MOK password file must be on /run or inside $TARGET: $MOK_PW_FILE"
            exit 1
            ;;
    esac
    for sbtool in sbsign sbverify; do
        if ! in_target /bin/sh -c 'command -v "$1" >/dev/null 2>&1' _ "$sbtool"; then
            echo "$sbtool is missing in target (package sbsigntool is required for Secure Boot)"
            exit 1
        fi
    done
    set -- "$@" --secure-boot B --mok-password-file "$MOK_PW_CHROOT"
fi
set -- "$@" --recovery-title "WineExplorer Recovery Console"
say "Setup is installing the boot loader..."
echo "--- vintner install --disk $DISK --firmware $firmware $*"
in_target vintner install --disk "$DISK" --firmware "$firmware" --target / --esp /boot/efi --boot-storage "$BS_DIR" \
    --payload-dir "$WORK/platform/usr/lib/vintner/payloads" --update-initramfs "$@"

# 7. The stock loader is gone, so vintner-platform installs now.
if in_target dpkg-query -W -f='${Status}\n' grub-pc 2>/dev/null | grep -q 'install ok installed'; then
    echo "grub-pc is still installed"
    exit 1
fi
say "Setup is completing the start-up files..."
in_target dpkg -i "$WORK/vintner-platform.deb"
