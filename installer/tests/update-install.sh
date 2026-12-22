#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# A package update on an installed machine (KNOWN_BUGS BXSRV-28: no batch had ever updated one).
#
#   update-install.sh [--times N] [--debs DIR] [--break-with SCRIPT] [--setup SCRIPT] SOURCE_VM TARGET_VM
#
#   SOURCE_VM     an installed disk under $VMTEST_DIR (never written), e.g. b1260-uefi
#   TARGET_VM     a new overlay of it; what is left there is the updated machine, powered off. Named NAME-uefi or
#                 NAME-bios, the chain's logon stages run on it:
#                 run-chain.sh -j 1 --fws uefi NAME logon=safe,normal wayland
#   --times N     N updates, each in a start of its own (default 2)
#   --debs DIR    install the packages in DIR (dpkg -i, all in one call); without it the installed packages' postinst
#                 scripts are run again ("configure"), which is what an update of the same version does
#   --break-with SCRIPT   first run this setup-machine-root.sh --update once (an old one, to break the machine)
#   --setup SCRIPT        put this setup-machine-root.sh on the machine before the updates (test it without packages)
#   WEX_TEST_FIRMWARE=uefi|bios   the firmware SOURCE_VM was installed with (default uefi)
#
# Each start runs one step as root from a one-shot unit and powers off. After each update, without a restart, and again
# at the next start before anything is changed: session 0 reads its files, and they are its account's. The files and
# folders below drive_c that others cannot read are listed before the first update and after each (changes are shown,
# not judged: KNOWN_BUGS BXSRV-29). One line per check, "ok NAME" or "not ok NAME: detail"; exit 0 when all are ok.
# Requires root, QEMU/KVM, qemu-nbd.
set -uo pipefail
usage() { sed -n '7,20p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
TIMES=2; DEBS=; BREAK=; SETUP=
while [ $# -gt 0 ]; do
    case "$1" in
        --times) TIMES=${2:?}; shift 2 ;;
        --debs) DEBS=${2:?}; shift 2 ;;
        --break-with) BREAK=${2:?}; shift 2 ;;
        --setup) SETUP=${2:?}; shift 2 ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# = 2 ] && [ "$1" != "$2" ] && [[ "$1$2" =~ ^[a-zA-Z0-9_-]+$ ]] && [[ "$TIMES" =~ ^[1-9]$ ]] || usage
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
SOURCE=$1; TARGET=$2; FW=${WEX_TEST_FIRMWARE:-uefi}
HERE=$(cd "$(dirname "$0")" && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/vmtest-gpt}
V=(python3 "$HERE/../../scripts/vmtest.py")
. "$HERE/nbd-connect.sh"
DIR=$VMTEST_DIR/$TARGET; DISK=$DIR/disk.qcow2; MNT=$DIR/root; NBD=; BAD=0
START=(); [ "$FW" != uefi ] || START=(--efi)
for f in "$VMTEST_DIR/$SOURCE/disk.qcow2" ${BREAK:+"$BREAK"} ${SETUP:+"$SETUP"}; do [ -f "$f" ] || { echo "no $f"; exit 2; }; done
[ -z "$DEBS" ] || ls "$DEBS"/*.deb >/dev/null || exit 2

running() { pgrep -f "file=$DISK," >/dev/null; }
detach() { mountpoint -q "$MNT" && umount "$MNT"; [ -z "$NBD" ] || qemu-nbd --disconnect "$NBD" >/dev/null; NBD=; }
trap detach EXIT
die() { echo "FAIL: $*"; exit 1; }
attach()
{
    local p r=
    nbd_connect rw "$DISK" || die "cannot attach the disk"
    udevadm settle; sleep 1
    for p in "$NBD"p*; do [ "$(blkid -o value -s TYPE "$p" 2>/dev/null)" = ext4 ] && r=$p; done
    [ -n "$r" ] && mkdir -p "$MNT" && mount "$r" "$MNT" || die "no root file system on $TARGET"
}
in_machine()   # in_machine NAME < SCRIPT: one start that runs SCRIPT as root and powers off; its output is NAME.log
{
    local i u=wex-test-once.service
    attach
    { printf '#!/bin/bash\nexec > /root/wex-test-once.log 2>&1\nsystemctl disable %s; rm -f /etc/systemd/system/%s\nsleep 15\n' "$u" "$u"
      cat; printf '\nsync; systemctl poweroff\n'; } > "$MNT/root/wex-test-once.sh"
    chmod 755 "$MNT/root/wex-test-once.sh"
    printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=oneshot\nExecStart=/root/wex-test-once.sh\n' > "$MNT/etc/systemd/system/$u"
    mkdir -p "$MNT/etc/systemd/system/multi-user.target.wants"
    ln -sf "../$u" "$MNT/etc/systemd/system/multi-user.target.wants/$u"
    sync; detach
    "${V[@]}" start "$TARGET" "${START[@]}" >/dev/null || die "QEMU did not start"
    for i in $(seq 120); do sleep 5; running || break; done
    if running; then "${V[@]}" shot "$TARGET" "$DIR/$1-stuck.png" >/dev/null; "${V[@]}" stop "$TARGET" >/dev/null; die "$1: the machine did not power off in 600 s ($DIR/$1-stuck.png)"; fi
    attach
    cp "$MNT/root/wex-test-once.log" "$DIR/$1.log" || die "$1: no output"
    cp "$MNT"/root/wex-test-private.* "$DIR/" 2>/dev/null
    rm -f "$MNT/root/wex-test-once.sh" "$MNT/root/wex-test-once.log"
    detach
    grep -E '^(not )?ok ' "$DIR/$1.log"
    ! grep -q '^not ok ' "$DIR/$1.log" || BAD=1
}
# what each start defines: check NAME: session 0's private files are its account's and it reads them, now
GUEST='M=/var/lib/wineexplorer/machine; S0=$(sed -n "s/^session0_user=//p" /etc/wineexplorer/sysrun.conf)
check() {
    local f bad= seen=0 since
    for f in "$M"/session0.* "$M/wexsd.key"; do [ -f "$f" ] || continue; seen=$((seen + 1)); [ "$(stat -c %U "$f")" = "$S0" ] || bad="$bad ${f##*/}=$(stat -c %U:%a "$f")"; done
    if [ "$seen" -ge 3 ] && [ -z "$bad" ]; then echo "ok $1_files_are_session_0s"; else echo "not ok $1_files_are_session_0s: $seen files,$bad"; fi
    for f in "$M/session0.ids" "$M/wexsd.key"; do runuser -u "$S0" -- cat "$f" >/dev/null 2>&1 || bad="$bad unreadable:${f##*/}"; done
    since=$(systemctl show -p ActiveEnterTimestamp --value wex-session0.service)
    bad="$bad$(journalctl -u wex-session0.service -o cat --no-pager --since "${since#* }" 2>/dev/null | grep -E "cannot read session0|key cannot be opened" | tail -1)"
    if [ "$(systemctl is-active wex-session0.service)" = active ] && [ -z "$bad" ]; then echo "ok $1_session_0_reads_them"; else echo "not ok $1_session_0_reads_them: $bad"; fi
}
private() { find "$M/drive_c" ! -type l ! -perm -004 -printf "%m %u:%g %P\n" | sort -k3 > "/root/wex-test-private.$1"; echo "$(wc -l < "/root/wex-test-private.$1") files and folders below drive_c that others cannot read ($1)"; }
'

echo "=== $(date +%T) $TARGET: $TIMES updates of $SOURCE, $FW"
"${V[@]}" stop "$TARGET" >/dev/null 2>&1
rm -rf -- "$DIR"; mkdir -p "$DIR"
qemu-img create -q -f qcow2 -b "$VMTEST_DIR/$SOURCE/disk.qcow2" -F qcow2 "$DISK" || die "no overlay"
for f in "$VMTEST_DIR/$SOURCE/efivars.fd" "$VMTEST_DIR/${SOURCE%-*}-base-$FW/efivars.fd"; do
    [ "$FW" != uefi ] || [ -f "$DIR/efivars.fd" ] || [ ! -f "$f" ] || cp "$f" "$DIR/"
done
if [ -n "$BREAK" ]; then
    attach; install -m 755 "$BREAK" "$MNT/root/wex-test-old-setup.sh"
    # it finds its helpers beside itself, as the packaged one does
    cp -a "$MNT/usr/local/bin/wex-setup-machine.sh" "$MNT/root/wex-test-kept-setup.sh"; detach
    echo "--- $(date +%T) the old setup, to break it (its checks are expected to fail)"
    in_machine broken <<< "$GUEST"'private before; cp /root/wex-test-old-setup.sh /usr/local/bin/wex-setup-machine.sh
/usr/local/bin/wex-setup-machine.sh --update > /root/wex-test-update.log 2>&1; echo "update rc=$?"
cp -a /root/wex-test-kept-setup.sh /usr/local/bin/wex-setup-machine.sh; rm /root/wex-test-kept-setup.sh /root/wex-test-old-setup.sh; check old_update'
    BAD=0
fi
attach
[ -z "$SETUP" ] || install -m 755 "$SETUP" "$MNT/usr/local/bin/wex-setup-machine.sh"
[ -z "$DEBS" ] || { rm -rf "$MNT/root/wex-test-debs"; mkdir "$MNT/root/wex-test-debs"; cp "$DEBS"/*.deb "$MNT/root/wex-test-debs/"; }
detach
for i in $(seq "$TIMES"); do
    echo "--- $(date +%T) update $i"
    in_machine "update$i" <<< "$GUEST"'N='"$i"'
[ -e /root/wex-test-private.before ] || private before
[ "$N" = 1 ] || check "restart_after_update_$((N - 1))"
export DEBIAN_FRONTEND=noninteractive; rc=0
if [ -d /root/wex-test-debs ]; then dpkg -i /root/wex-test-debs/*.deb > /root/wex-test-update.log 2>&1 || rc=$?
else
    : > /root/wex-test-update.log
    for p in wineexplorer wineexplorer-session; do "/var/lib/dpkg/info/$p.postinst" configure "$(dpkg-query -W -f "\${Version}" $p)" >> /root/wex-test-update.log 2>&1 || rc=$?; done
fi
if [ "$rc" = 0 ] && grep -q "Setup Completed Successfully" /root/wex-test-update.log; then echo "ok update_$N"; else echo "not ok update_$N: rc=$rc $(tail -2 /root/wex-test-update.log | tr "\n" " ")"; fi
grep -E "given back|removed \(" /root/wex-test-update.log; sleep 5; check "after_update_$N"; private "after$N"'
    grep -E 'given back|removed \(|cannot read \(' "$DIR/update$i.log"
    diff "$DIR/wex-test-private.before" "$DIR/wex-test-private.after$i" > "$DIR/private$i.diff"
    echo "  $(grep -c '^<' "$DIR/private$i.diff") of them changed or can be read by others after update $i ($DIR/private$i.diff)"
done
echo "--- $(date +%T) the start after the last update"
in_machine last <<< "$GUEST"'check "restart_after_the_last_update"; rm -rf /root/wex-test-debs /root/wex-test-private.* /root/wex-test-update.log'
"${V[@]}" start "$TARGET" "${START[@]}" >/dev/null || die "QEMU did not start"
if "${V[@]}" wait "$TARGET" "My Documents" --timeout 300 >/dev/null 2>&1; then echo "ok automatic_logon_desktop"; else echo "not ok automatic_logon_desktop"; BAD=1; fi
"${V[@]}" shot "$TARGET" "$DIR/desktop.png" >/dev/null
"${V[@]}" shutdown "$TARGET" --timeout 90 >/dev/null 2>&1 || "${V[@]}" stop "$TARGET" >/dev/null 2>&1
[ "$BAD" = 0 ] && echo "=== $(date +%T) PASS: $TARGET updated" || echo "=== $(date +%T) FAIL: $TARGET"
exit "$BAD"
