#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The hook zz-wex-trim on a copy of an initramfs tree (docs/INITRD_SIZE.md, KNOWN_BUGS B180): what it removes, what it keeps
# because the running system uses it (a SAN's qed under qedf), and that it never fails: whatever is wrong with its list, its
# queue file or its tree, it exits 0 and the others' removals still happen. Needs no root and no VM:
#
#   check-trim-hook.sh [--hook FILE]
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
HOOK=$HERE/../live-build/config/includes.chroot/etc/initramfs-tools/hooks/zz-wex-trim
[ "${1:-}" != --hook ] || HOOK=${2:?}
FAILS=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; FAILS=$((FAILS + 1)); }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

# fresh: a tree with the modules and firmware of the list, a queue naming them, a list, no running modules
fresh() {
    rm -rf "$T/d" "$T/sys"; mkdir -p "$T/d/usr/lib/firmware/qed" "$T/d/usr/lib/firmware/netronome" "$T/d/usr/lib/firmware/amdgpu" \
        "$T/d/usr/lib/modules/6/kernel/drivers/net" "$T/sys"
    : > "$T/d/usr/lib/firmware/qed/a.fw"; : > "$T/d/usr/lib/firmware/netronome/b.fw"; : > "$T/d/usr/lib/firmware/amdgpu/c.bin"
    for m in qed qede nfp ahci; do : > "$T/d/usr/lib/modules/6/kernel/drivers/net/$m.ko.xz"; done
    printf 'qed\nqede\nnfp\nahci\n' > "$T/queue"
    printf 'firmware qed qed qede\nfirmware netronome nfp\nmodule qed\nmodule qede\nmodule nfp\n' > "$T/list"
}
# run [VAR=value ...]: the hook with its test files; sets RC and ERR
run() {
    ERR=$(env DESTDIR="$T/d" WEX_TRIM_LIST="$T/list" WEX_TRIM_LIVE_HOOK="$T/no-live-hook" WEX_TRIM_SYSMOD="$T/sys" "$@" sh "$HOOK" 2>&1 >/dev/null)
    RC=$?
}
has() { [ -e "$T/d/usr/lib/$1" ]; }
queue_has() { grep -qx "$1" "$T/queue"; }

# mkinitramfs passes over a hook that is not executable, and the build takes the modes of the checkout
for f in "$HERE"/../live-build/config/includes.chroot/etc/initramfs-tools/hooks/*; do
    [ -x "$f" ] && pass "$(basename "$f") is executable" || fail "$(basename "$f") is not executable"
done
if modes=$(git -C "$HERE" ls-files -s -- ../live-build/config/includes.chroot/etc/initramfs-tools/hooks 2>/dev/null) && [ -n "$modes" ]; then
    grep -qv '^100755 ' <<<"$modes" && fail "a hook is not executable in git: $(grep -v '^100755 ' <<<"$modes")" || pass "all hooks are executable in git"
fi

fresh; run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && pass "plain run exits 0" || fail "plain run exits $RC"
! has firmware/qed && ! has firmware/netronome && ! has modules/6/kernel/drivers/net/qed.ko.xz && ! has modules/6/kernel/drivers/net/nfp.ko.xz \
    && pass "the listed firmware and modules are gone" || fail "listed files are still there"
has firmware/amdgpu/c.bin && has modules/6/kernel/drivers/net/ahci.ko.xz && pass "what is not listed stays" || fail "an unlisted file is gone"
! queue_has qed && ! queue_has nfp && queue_has ahci && pass "the removed modules are off the queue, ahci is on it" || fail "the queue is wrong: $(tr '\n' ' ' < "$T/queue")"

# G1: qed loaded with qedf as its holder: qed stays with its firmware (and the firmware's other module qede goes), nfp goes
fresh; mkdir -p "$T/sys/qed/holders/qedf"; echo 1 > "$T/sys/qed/refcnt"
run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && pass "in-use run exits 0" || fail "in-use run exits $RC"
has modules/6/kernel/drivers/net/qed.ko.xz && has firmware/qed/a.fw && pass "qed and its firmware stay: qedf uses it" || fail "qed or its firmware was removed"
grep -q 'keeping qed (in use by qedf' <<<"$ERR" && pass "the log says why: $(grep keeping <<<"$ERR" | head -1)" || fail "no 'keeping qed (in use by qedf)' in: $ERR"
! has modules/6/kernel/drivers/net/nfp.ko.xz && ! has firmware/netronome && pass "an unused module (nfp) is still removed" || fail "nfp stayed"
queue_has qed && pass "a kept module stays on the queue" || fail "qed was taken off the queue"

# a module that is loaded and used by nothing goes (a NIC bound to a device, refcnt 0, no holders)
fresh; mkdir -p "$T/sys/nfp/holders"; echo 0 > "$T/sys/nfp/refcnt"
run __MODULES_TO_ADD="$T/queue"
! has modules/6/kernel/drivers/net/nfp.ko.xz && pass "a loaded module nothing uses is removed" || fail "a loaded unused module stayed"
# a refcount above 0 without holders (a user in the kernel) keeps it
fresh; mkdir -p "$T/sys/nfp"; echo 2 > "$T/sys/nfp/refcnt"
run __MODULES_TO_ADD="$T/queue"
has modules/6/kernel/drivers/net/nfp.ko.xz && has firmware/netronome && pass "a refcount above 0 keeps the module and its firmware" || fail "refcnt 2 did not keep nfp"

# G2: it never fails
fresh; printf 'bogus line\nmodule\nfirmware ../etc\nmodule /abs\n\x01\x02 junk \x03\nfirmware qed qed\nmodule qed\n' > "$T/list"
run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && ! has firmware/qed && ! has modules/6/kernel/drivers/net/qed.ko.xz && pass "garbage lines in the list: exit 0, the good lines still work" || fail "garbage list: rc $RC"
fresh; run __MODULES_TO_ADD="$T/no-such-queue"
[ "$RC" = 0 ] && ! has modules/6/kernel/drivers/net/qed.ko.xz && pass "a missing queue file: exit 0, the modules are still removed" || fail "missing queue: rc $RC"
fresh; : > "$T/queue"; chmod 0444 "$T/queue"
run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && pass "a read-only queue file: exit 0" || fail "read-only queue: rc $RC"
fresh; run env -u __MODULES_TO_ADD
[ "$RC" = 0 ] && grep -q '__MODULES_TO_ADD is not set' <<<"$ERR" && pass "no queue variable: exit 0 and one warning for a newer initramfs-tools" || fail "unset queue variable: rc $RC, $ERR"
fresh; rm -rf "$T/d/usr/lib/modules" "$T/d/usr/lib/firmware"; run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && pass "no modules or firmware directory: exit 0" || fail "no directories: rc $RC"
fresh; chmod 0000 "$T/list"; run __MODULES_TO_ADD="$T/queue"
[ "$RC" = 0 ] && pass "an unreadable list: exit 0, nothing done" || fail "unreadable list: rc $RC"
chmod 0644 "$T/list"
fresh; mkdir -p "$T/d/usr/lib/firmware/qed/sub"; chmod 0555 "$T/d/usr/lib/firmware/qed/sub"
run __MODULES_TO_ADD="$T/queue"; chmod -R u+w "$T/d" 2>/dev/null
[ "$RC" = 0 ] && pass "a removal that fails (unwritable subdirectory): exit 0" || fail "failing removal: rc $RC"

[ "$FAILS" = 0 ] && { echo "ALL PASS"; exit 0; }
echo "$FAILS FAILED"; exit 1
