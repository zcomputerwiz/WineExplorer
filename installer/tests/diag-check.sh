#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# One check of installer/tests/test-diag.sh (B93's stuck-state capture): boots an overlay of an installed disk with a
# service that SIGSTOPs accounts-daemon five seconds into the boot, so the guest is wedged on purpose, and checks
# that Alt+SysRq+W (what fail() in safe-mode.sh sends) brings the state out over the serial port and onto the disk
# without a login. This is not a reproduction of B93.
#   As root, from a script file in WSL Debian:
#   VMTEST_DIR=/var/tmp/vmtest-gpt bash installer/tests/diag-check.sh SOURCE_VM [TEST_VM] [WAIT_SECONDS]
# SOURCE_VM: an installed disk ($VMTEST_DIR/SOURCE_VM/disk.qcow2; BIOS), never written. WAIT_SECONDS (default 120):
# how long the guest runs before the state is asked for.
set -u
SOURCE=${1:?usage: diag-check.sh SOURCE_VM [TEST_VM] [WAIT_SECONDS]}
TEST=${2:-diag-check}
WAIT=${3:-120}
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/tmp/vmtest}
V=(python3 "$REPO/scripts/vmtest.py")
. "$HERE/nbd-connect.sh"
. "$HERE/test-diag.sh"
STATE=$VMTEST_DIR/$TEST
OUT=$STATE/diag-check
MNT=$STATE/root
PHASE=force
NBD=

detach() {
    if mountpoint -q "$MNT"; then umount "$MNT"; fi
    if [ -n "$NBD" ]; then qemu-nbd --disconnect "$NBD" >/dev/null 2>&1; fi
    NBD=
}
attach() {   # attach ro|rw
    local part rootdev='' _
    nbd_connect "$1" "$STATE/disk.qcow2" || return 1
    udevadm settle 2>/dev/null || true
    for _ in $(seq 1 30); do
        for part in "$NBD"p*; do
            [ -b "$part" ] && [ "$(blkid -o value -s TYPE "$part" 2>/dev/null)" = ext4 ] && rootdev=$part
        done
        [ -n "$rootdev" ] && break
        sleep 1
    done
    [ -n "$rootdev" ] || { echo "no ext4 root file system on $NBD"; detach; return 1; }
    mkdir -p "$MNT"
    if [ "$1" = ro ]; then mount -o ro,noload "$rootdev" "$MNT" || { detach; return 1; }
    else mount "$rootdev" "$MNT" || { detach; return 1; }; fi
}
cleanup() { detach; "${V[@]}" stop "$TEST" >/dev/null 2>&1 || true; }
trap cleanup EXIT
die() { echo "FAIL: $*"; exit 1; }

[ -e "$VMTEST_DIR/$SOURCE/disk.qcow2" ] || die "no $VMTEST_DIR/$SOURCE/disk.qcow2"
if [ -e "$STATE/disk.qcow2" ]; then
    "${V[@]}" stop "$TEST" >/dev/null 2>&1 || true
    sleep 2
fi
rm -rf -- "$STATE"
mkdir -p "$OUT"
qemu-img create -q -f qcow2 -b "$VMTEST_DIR/$SOURCE/disk.qcow2" -F qcow2 "$STATE/disk.qcow2" || die "no overlay"

attach rw || die "cannot mount the overlay"
printf '%s\n' '# installer/tests/diag-check.sh' 'kernel.sysrq = 1' > "$MNT/etc/sysctl.d/90-wex-test-sysrq.conf" || die sysrq
diag_install || die "diag_install"
cat > "$MNT/usr/lib/systemd/system/wex-test-force-wedge.service" <<'EOF'
# installer/tests/diag-check.sh: wedge accounts-daemon on purpose
[Unit]
Description=Test: stop accounts-daemon (SIGSTOP) five seconds after it starts

[Service]
Type=oneshot
ExecStart=/bin/sh -c 'systemctl start accounts-daemon; sleep 5; pkill -STOP -x accounts-daemon; echo wedged'

[Install]
WantedBy=multi-user.target
EOF
ln -sf /usr/lib/systemd/system/wex-test-force-wedge.service \
    "$MNT/etc/systemd/system/multi-user.target.wants/wex-test-force-wedge.service" || die "enable"
detach

echo "=== $TEST: overlay of $SOURCE, booting; the state is asked for after ${WAIT}s"
"${V[@]}" start "$TEST" >/dev/null || die "QEMU did not start"
sleep "$WAIT"
diag_capture
"${V[@]}" key "$TEST" alt-sysrq-s >/dev/null 2>&1; sleep 3
"${V[@]}" stop "$TEST" >/dev/null 2>&1; sleep 3
attach ro || die "cannot mount the overlay to read the disk"
diag_collect
detach

rc=0
for f in "$OUT/$PHASE-stuck-state-serial.txt" "$OUT/$PHASE-stuck-state.txt"; do
    if [ -f "$f" ] && grep -q 'WEX-STUCK-STATE END' "$f"; then echo "ok: $(basename "$f") has the whole dump"
    else echo "not ok: $(basename "$f") has no complete dump"; rc=1; fi
done
f=$OUT/$PHASE-stuck-state.txt
if [ -f "$f" ]; then
    grep -E -A3 '^##### ping accounts-daemon' "$f" | head -n 6
    grep -E 'accounts-daemon' "$f" | grep -E ' T ' | head -n 2
fi
exit $rc
