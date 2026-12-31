#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# packages-from-iso.sh ISO DIR: our packages as they are on an image, for update-install.sh --debs. build-iso.sh deletes
# the .deb files it made, so wineexplorer, wineexplorer-session and wexcomp are packed again from the image's file system
# (dpkg-repack), and every file and maintainer script is compared with what dpkg recorded when the image was built.
# vintner-core and vintner-platform lie on the image as they are. DIR must not exist. Requires root and dpkg-repack.
set -uo pipefail
[ $# = 2 ] || { sed -n '5,9p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
ISO=$1; OUT=$2
[ -f "$ISO" ] || { echo "no $ISO"; exit 2; }
[ ! -e "$OUT" ] || { echo "$OUT exists"; exit 2; }
command -v dpkg-repack >/dev/null || { echo "no dpkg-repack (Debian package dpkg-repack)"; exit 2; }
W=$(mktemp -d /var/tmp/wex-packages.XXXXXX); mkdir "$W/iso" "$W/fs"
trap 'umount "$W/fs" 2>/dev/null; umount "$W/iso" 2>/dev/null; rm -rf --one-file-system "$W"' EXIT
fail() { echo "FAIL: $*"; exit 1; }
mount -o loop,ro "$ISO" "$W/iso" && mount -o loop,ro "$W/iso/live/filesystem.squashfs" "$W/fs" || fail "cannot read $ISO"
# a bit that flips on the way from the build is in no other check (squashfs has no checksums; a kernel or a font would go unnoticed).
# Not all files of the list: xorriso changes GRUB's boot image afterwards
( cd "$W/iso" && grep -F " ./live/" sha256sum.txt | sha256sum --quiet -c ) || fail "the image is damaged: not what its build made"
P=(wineexplorer wineexplorer-session wexcomp)
mkdir -p "$OUT" || exit 1
changed=$(dpkg --root="$W/fs" --admindir="$W/fs/var/lib/dpkg" --verify "${P[@]}") || true
[ -z "$changed" ] || { echo "$changed" | head -5; fail "the image's files are not the packages' any more"; }
( cd "$OUT" && dpkg-repack --root="$W/fs" "${P[@]}" ) > "$W/repack.log" 2>&1 || { tail -5 "$W/repack.log"; fail "dpkg-repack"; }
for p in "${P[@]}"; do
    d=$(ls "$OUT/${p}"_*.deb) || fail "no package $p"
    x=$W/x; rm -rf "$x"; dpkg-deb -R "$d" "$x" || fail "$d"
    i=$W/fs/var/lib/dpkg/info/$p; [ -f "$i.list" ] || i=$i:amd64
    ( cd "$x" && md5sum --quiet -c "$i.md5sums" ) || fail "$p: a file is not what the build packed"
    for m in preinst postinst prerm postrm conffiles triggers; do
        [ ! -f "$i.$m" ] || cmp -s "$i.$m" "$x/DEBIAN/$m" || fail "$p: $m differs"
    done
    echo "ok $p: $(wc -l < "$i.md5sums") files as the build packed them"
done
find "$W/fs" -xdev -name 'vintner-*.deb' -exec cp {} "$OUT/" \;
[ "$(ls "$OUT"/vintner-*.deb 2>/dev/null | wc -l)" = 2 ] || fail "not two vintner packages on the image"
( cd "$OUT" && sha256sum *.deb | tee SHA256SUMS )
