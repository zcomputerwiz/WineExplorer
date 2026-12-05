#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b238-kernel-probe.sh [EXTRA KERNEL ARGS] [TAG]: WO-0b. Boots Debian 13's packaged kernel in QEMU/KVM with
# scripts/b238-kernel-probe.c as /init (no disk, no network), prints one ROW line per check and the PASS/FAIL count.
# Runs as root on an agent's runner (wexgpo3), never on the shared Debian distribution; needs qemu, kvm, gcc, cpio.
# B238 WO-0b: boot Debian 13's packaged kernel in QEMU with the static probe as /init; no disk, no network.
# Work dir /root/b238-wo0b on the runner; output in result-<tag>.txt. Usage: run-wo0b.sh [extra kernel args]
set -eu
SRC=$(cd "$(dirname "$0")/.." && pwd)    # scripts/
W=${B238_WO0B_DIR:-/root/b238-wo0b}
mkdir -p "$W" && cd "$W"
EXTRA="${1:-}"
TAG="${2:-base}"

if [ ! -f vmlinuz ]; then
    pkg=$(apt-cache depends linux-image-amd64 | awk '/Depends: linux-image-[0-9]/{print $2; exit}')
    ver=$(apt-cache policy "$pkg" | awk '/Candidate/{print $2}')
    echo "kernel package: $pkg $ver" | tee kernel.txt
    rm -rf pkg && mkdir pkg && (cd pkg && apt-get download -q "$pkg" >/dev/null && dpkg-deb -x *.deb x)
    cp pkg/x/boot/vmlinuz-* vmlinuz
    grep -E '^CONFIG_(SECURITY_LANDLOCK|LSM|SECURITY_YAMA|SECCOMP_FILTER|PROC_MEM_ALWAYS_FORCE|USERFAULTFD|IA32_EMULATION)=' pkg/x/boot/config-* | tee -a kernel.txt
    rm -rf pkg
fi

gcc -static -O1 -Wall -Wno-unused-function -o init "$SRC/b238-kernel-probe.c"
rm -rf root && mkdir -p root/proc root/sys root/dev && cp init root/init
(cd root && find . | cpio -o -H newc --quiet) > initrd.cpio

timeout 300 qemu-system-x86_64 -enable-kvm -cpu host -m 1024 -smp 2 -nographic -no-reboot \
    -kernel vmlinuz -initrd initrd.cpio \
    -append "console=ttyS0 rdinit=/init panic=-1 loglevel=3 $EXTRA" > "result-$TAG.txt" 2>&1 || true
tr -d '\r' < "result-$TAG.txt" | sed 's/^.*kernel:/kernel:/' | grep -aE '^(kernel|cmdline|lsm|yama|ROW|note)' > "rows-$TAG.txt"
cat "rows-$TAG.txt"
echo "ROWS $(grep -c '^ROW' "rows-$TAG.txt") PASS $(grep -c ' PASS$' "rows-$TAG.txt") FAIL $(grep -c ' FAIL$' "rows-$TAG.txt")"
grep -q 'reboot: Power down' "result-$TAG.txt" && echo "guest powered off normally" || echo "guest did NOT power off (timeout or crash)"
