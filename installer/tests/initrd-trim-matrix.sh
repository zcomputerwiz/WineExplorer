#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The installed image boots with the trimmed initramfs (docs/INITRD_SIZE.md, KNOWN_BUGS B180): on each graphics adapter QEMU
# has that the initramfs keeps a driver for, with the vendor drivers' modules out of the initramfs (nomodeset: no DRM driver at
# all, the framebuffer only), and with the root on each controller a machine can have. Run as root in the VM test distro,
# after run-chain.sh has installed NAME and made its baselines (NAME-base-bios, NAME-base-uefi):
#
#   initrd-trim-matrix.sh NAME [--fws "bios uefi"] [--out DIR] [--only ID,ID...] [-j LANES]
#
# Cases (ID): std (QEMU's default VGA, bochs), virtio (virtio-vga), qxl, cirrus, vmware, nomodeset (std adapter, `nomodeset`
# on the kernel command line of a generation published for the test), ahci, nvme, usb (the root disk on that controller).
# Each case boots an overlay of the baseline, takes a screenshot every 3 s for the first 30 s (the splash is up for a few
# seconds of them), waits for the serial console and reads what it needs there (root device, command line, graphical.target,
# the graphics modules loaded, the firmware load failures in the kernel log), and prints one PASS or FAIL line. A case
# passes when the serial console answers, graphical.target is active, the root is on the controller of the case, and, for
# a graphics adapter, a graphics module of that adapter is loaded (the framebuffer driver for nomodeset). The screenshots
# are for a person to look at: OUT/ID-FW-tNN.png (the splash) and OUT/ID-FW-desktop.png.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
NAME=${1:-}; [ -n "$NAME" ] || { sed -n '5,20p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
shift
FWS="bios uefi"; ONLY=; LANES=3
OUT=/var/tmp/initrd-trim/$NAME
while [ $# -gt 0 ]; do
    case "$1" in
        --fws) FWS=${2:?}; shift 2 ;;
        --out) OUT=${2:?}; shift 2 ;;
        --only) ONLY=${2:?}; shift 2 ;;
        -j) LANES=${2:?}; shift 2 ;;
        *) echo "unknown option $1"; exit 2 ;;
    esac
done
export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/vmtest-gpt}
V="python3 $HERE/../../scripts/vmtest.py"
mkdir -p "$OUT"

CASES="std virtio qxl cirrus vmware nomodeset ahci nvme usb"
[ -z "$ONLY" ] || CASES=${ONLY//,/ }

# per case: extra QEMU arguments, the disk controller, the root device the case must show, the modules that show the adapter
case_extra() { case "$1" in virtio) echo "-vga virtio" ;; qxl) echo "-vga qxl" ;; cirrus) echo "-vga cirrus" ;; vmware) echo "-vga vmware" ;; *) echo "" ;; esac; }
case_if() { case "$1" in ahci|nvme|usb) echo "$1" ;; *) echo virtio ;; esac; }
case_root() { case "$1" in ahci|usb) echo '^/dev/sd[a-z]4$' ;; nvme) echo '^/dev/nvme0n1p4$' ;; *) echo '^/dev/vda4$' ;; esac; }
case_gfx() { case "$1" in std|nomodeset|ahci|nvme|usb) echo "bochs" ;; virtio) echo "virtio_gpu" ;; qxl) echo "qxl" ;; cirrus) echo "cirrus" ;; vmware) echo "vmwgfx" ;; esac; }

run_case() {   # run_case ID FW
    local id=$1 fw=$2 base="$NAME-base-$2" T="$NAME-mx-$1-$2" efi= pw
    pw="$VMTEST_DIR/$base/safe-mode/password"
    [ -f "$pw" ] || { echo "FAIL $id $fw: no $base (run-chain.sh makes it)"; return; }
    [ "$fw" != uefi ] || efi=--efi
    $V stop "$T" >/dev/null 2>&1; rm -rf "${VMTEST_DIR:?}/$T"; mkdir -p "$VMTEST_DIR/$T"
    qemu-img create -q -f qcow2 -b "$VMTEST_DIR/$base/disk.qcow2" -F qcow2 "$VMTEST_DIR/$T/disk.qcow2" || { echo "FAIL $id $fw: overlay"; return; }
    [ ! -f "$VMTEST_DIR/$base/efivars.fd" ] || cp "$VMTEST_DIR/$base/efivars.fd" "$VMTEST_DIR/$T/efivars.fd"
    boot_and_shoot() {   # one boot: start, screenshots, serial
        VMTEST_QEMU_EXTRA="$(case_extra "$id")" VMTEST_DISK_IF="$(case_if "$id")" $V start "$T" $efi >/dev/null 2>&1 || return 1
        local k s=0
        for k in $(seq 0 3 30); do
            $V shot "$T" "$OUT/$id-$fw-t$(printf %02d "$k").png" >/dev/null 2>&1
            sleep 3
        done
        for k in $(seq 1 60); do
            $V sh "$T" wineuser "$pw" 'echo serial=up' --timeout 20 2>/dev/null | grep -q '^serial=up' && { s=1; break; }
            sleep 3
        done
        [ "$s" = 1 ]
    }
    if ! boot_and_shoot; then echo "FAIL $id $fw: the serial console never answered"; $V shot "$T" "$OUT/$id-$fw-failed.png" >/dev/null 2>&1; $V stop "$T" >/dev/null 2>&1; return; fi
    if [ "$id" = nomodeset ]; then
        # publish a generation whose command line has nomodeset, restart into it, and look at that boot
        local opts bid
        opts=$($V sh "$T" wineuser "$pw" "cat /etc/kernel/cmdline" --timeout 30 2>/dev/null | tr -d '\r' | grep -v '^B[0-9a-f]\{8\}$' | tr '\n' ' ')
        $V sh "$T" wineuser "$pw" "printf '%s\\n' '$(cat "$pw")' | sudo -S -p '' vintner cmdline --json set ${opts:-quiet splash} nomodeset" --timeout 300 >/dev/null 2>&1
        bid=$($V sh "$T" wineuser "$pw" 'cat /proc/sys/kernel/random/boot_id' --timeout 20 2>/dev/null | tr -d '\r' | grep -E '^[0-9a-f-]{36}$' | tail -n 1)
        $V sh "$T" wineuser "$pw" "printf '%s\\n' '$(cat "$pw")' | sudo -S -p '' systemctl reboot" --timeout 15 >/dev/null 2>&1
        local k nb s=0
        for k in $(seq 0 3 24); do $V shot "$T" "$OUT/$id-$fw-t$(printf %02d "$k").png" >/dev/null 2>&1; sleep 3; done
        for k in $(seq 1 60); do
            nb=$($V sh "$T" wineuser "$pw" 'cat /proc/sys/kernel/random/boot_id' --timeout 20 2>/dev/null | tr -d '\r' | grep -E '^[0-9a-f-]{36}$' | tail -n 1)
            [ -n "$nb" ] && [ "$nb" != "$bid" ] && { s=1; break; }
            sleep 3
        done
        [ "$s" = 1 ] || { echo "FAIL $id $fw: no serial console after the restart with nomodeset"; $V stop "$T" >/dev/null 2>&1; return; }
    fi
    cat > "$OUT/guest-info.sh" <<'GUEST'
#!/bin/sh
# what the case needs to know about the guest (copied in and run over the serial console)
for i in $(seq 1 60); do systemctl is-active --quiet graphical.target && break; sleep 2; done
sleep 5
echo root=$(findmnt -no SOURCE /)
echo cmdline=$(cat /proc/cmdline)
echo target=$(systemctl is-active graphical.target)
echo lightdm=$(systemctl is-active lightdm)
echo dri=$(ls /dev/dri 2>/dev/null | tr '\n' ' ')
echo fb=$(ls /dev/fb* 2>/dev/null | tr '\n' ' ')
echo mods=$(lsmod | awk '{print $1}' | grep -E '^(bochs|qxl|cirrus|virtio_gpu|vmwgfx|nouveau|amdgpu|i915|nfp)$' | tr '\n' ' ')
echo fwfail=$(journalctl -b --no-pager 2>/dev/null | grep -ci 'direct firmware load.*failed')
echo plymouth=$(journalctl -b --no-pager 2>/dev/null | grep -ci plymouth)
GUEST
    $V put "$T" wineuser "$pw" "$OUT/guest-info.sh" /tmp/guest-info.sh --timeout 120 >/dev/null 2>&1
    $V sh "$T" wineuser "$pw" 'sh /tmp/guest-info.sh' --timeout 200 2>/dev/null | tr -d '\r' | grep -E '^(root|cmdline|target|lightdm|dri|fb|mods|fwfail|plymouth)=' > "$OUT/$id-$fw.info"
    $V shot "$T" "$OUT/$id-$fw-desktop.png" >/dev/null 2>&1
    $V stop "$T" >/dev/null 2>&1
    local root target mods why=
    root=$(sed -n 's/^root=//p' "$OUT/$id-$fw.info"); target=$(sed -n 's/^target=//p' "$OUT/$id-$fw.info"); mods=$(sed -n 's/^mods=//p' "$OUT/$id-$fw.info")
    [ "$target" = active ] || why="$why graphical.target is [$target];"
    grep -qE "$(case_root "$id")" <<<"$root" || why="$why root is [$root], not $(case_root "$id");"
    if [ "$id" != nomodeset ]; then
        grep -qw "$(case_gfx "$id")" <<<"$mods" || why="$why module $(case_gfx "$id") not loaded [$mods];"
    else
        grep -q nomodeset "$OUT/$id-$fw.info" || why="$why nomodeset is not on the command line;"
        ! grep -qwE 'bochs|qxl|cirrus|virtio_gpu|vmwgfx' <<<"$mods" || why="$why a DRM module loaded under nomodeset [$mods];"
    fi
    if [ -z "$why" ]; then echo "PASS $id $fw: root $root, modules [$mods], $(sed -n 's/^fwfail=/firmware load failures /p' "$OUT/$id-$fw.info")"; else echo "FAIL $id $fw:$why"; fi
}

# the cases of all firmwares, LANES at a time, staggered (the chain does the same)
jobs=0
for fw in $FWS; do
    for id in $CASES; do
        ( run_case "$id" "$fw" ) >> "$OUT/summary.txt" &
        jobs=$((jobs + 1)); sleep 4
        [ $((jobs % LANES)) != 0 ] || wait
    done
done
wait
echo "== $NAME: $(grep -c '^PASS' "$OUT/summary.txt") passed, $(grep -c '^FAIL' "$OUT/summary.txt") failed (screenshots and .info files in $OUT)"
sort "$OUT/summary.txt"
! grep -q '^FAIL' "$OUT/summary.txt"
