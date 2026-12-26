#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# installed-disk-widths.sh DISK...: on installed test disks, opened read-only, every program and library in the machine root's
# system32 is a 64-bit file and every one in syswow64 a 32-bit file. An installed system has links where a prefix of the harness has
# files, so the harness cannot see a wrong one (B356: no 64-bit program could print). Takes seconds; as root, no virtual machine.
# Exit code: 0 all right, 1 a wrong file, 2 a disk could not be read.
set -u
[ $# -gt 0 ] || { sed -n '5,8s/^# //p' "$0"; exit 2; }
M=$(mktemp -d) || exit 2
N=
cleanup() { mountpoint -q "$M" && umount "$M"; [ -z "$N" ] || qemu-nbd -d "$N" >/dev/null; rmdir "$M" 2>/dev/null; }
trap cleanup EXIT
modprobe nbd max_part=16 2>/dev/null
RC=0
for DISK in "$@"; do
    echo "== $DISK"
    N=; for d in /sys/block/nbd*; do [ "$(cat "$d/size")" = 0 ] && [ ! -e "$d/pid" ] && { N=/dev/${d##*/}; break; }; done
    [ -n "$N" ] && qemu-nbd -r -c "$N" "$DISK" || { echo "cannot open it"; N=; RC=2; continue; }
    for i in $(seq 1 50); do [ -n "$(lsblk -nro NAME "$N" | sed 1d)" ] && break; sleep 0.1; done
    FOUND=
    # the type from the disk itself (blkid -p): lsblk's comes from udev, which may not have looked yet (batch 1272)
    for p in $(lsblk -nro NAME "$N" | sed '1d; s#^#/dev/#'); do
        o=ro; case "$(blkid -p -o value -s TYPE "$p")" in ext4) o=ro,noload ;; btrfs|xfs) ;; *) continue ;; esac
        mount -o $o "$p" "$M" || continue
        if [ -d "$M/var/lib/wineexplorer/machine/drive_c/windows/system32" ]; then
            FOUND=1
            python3 -I - "$M" <<'EOF' || [ $RC = 2 ] || RC=1
import os, struct, sys

root = sys.argv[1]
windows = root + "/var/lib/wineexplorer/machine/drive_c/windows"
# the 32-bit printer drivers' folders, and descriptions of types, which are 32-bit files on Windows too
other = ("spool/", "winmetadata/")


def machine(path):
    """The machine type of a PE file, through links that are meant for the installed system; None for other files."""
    for _ in range(9):
        if not os.path.islink(path):
            break
        link = os.readlink(path)
        path = root + link if link.startswith("/") else os.path.join(os.path.dirname(path), link)
    try:
        with open(path, "rb") as f:
            data = f.read(4096)
    except OSError:
        return "missing"
    if data[:2] != b"MZ" or len(data) < 0x40:
        return None
    pos = struct.unpack_from("<I", data, 0x3c)[0]
    return struct.unpack_from("<H", data, pos + 4)[0] if data[pos:pos + 4] == b"PE\0\0" and len(data) >= pos + 6 else None


bad = 0
for folder, expected in (("system32", 0x8664), ("syswow64", 0x14c)):
    count = 0
    for base, _, files in os.walk(os.path.join(windows, folder)):
        for name in files:
            path = os.path.join(base, name)
            rel = os.path.relpath(path, os.path.join(windows, folder)).replace(os.sep, "/")
            if rel.lower().startswith(other):
                continue
            kind = machine(path)
            if kind is None:
                continue
            count += 1
            if kind != expected:
                bad += 1
                print("WRONG %s/%s: %s, %s" % (folder, rel, kind if kind == "missing" else "machine %04x" % kind,
                                               "link to " + os.readlink(path) if os.path.islink(path) else "a file of its own"))
    print("%s: %d files" % (folder, count))
    if count < 100:
        bad += 1
        print("WRONG %s: that are too few" % folder)
sys.exit(1 if bad else 0)
EOF
        fi
        umount "$M"
    done
    [ -n "$FOUND" ] || { echo "no machine root found"; RC=2; }
    qemu-nbd -d "$N" >/dev/null; N=
done
[ $RC = 0 ] && echo "PASS installed-disk-widths" || echo "FAIL installed-disk-widths ($RC)"
exit $RC
