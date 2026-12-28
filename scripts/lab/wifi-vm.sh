#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wifi-vm.sh IMAGE OUT BUILD: the wireless networks on the first start's page for the Internet connection (oobe_wifi.c,
# WexNetJoinWifi) with the kernel, NetworkManager and wpa_supplicant of an installation image, in a VM whose wireless
# adapters are simulated (mac80211_hwsim). setup-wifi-check.sh tests the same page faster, with a stand-in for NetworkManager.
#
#   IMAGE  an installation image (.iso); it is only read, and its own WineExplorer is not used
#   OUT    a folder for the results; wifi-vm-64 and wifi-vm-32 in it are made anew
#   BUILD  a Wine build directory (WoW64) with this checkout's oobe.exe and wexhost
#   BITS   "64 32" (default): which oobe.exe; the VMs run at the same time, 3 GB of memory each
#
# Each VM starts three times. 1: no adapter, then WPA2 with a wrong and the right password, turned off and on. 2: connected
# again after the restart with nobody logged on; hidden networks, WPA3, WPA2 with WPA3, an access point that is switched off, an
# open network, a name that is not there, and the program stopped in the middle of an attempt. 3: connected again to the last
# one; the network dialog, for a user who is no administrator. About ten minutes.
# Pictures of the page: OUT/wifi-vm-*/START-NN-NAME.png. The networks' passwords are random, made for the run.
# Nothing comes from the network and the VM has no network card. Needs /dev/kvm; status 1 for a failed check, 2 when it cannot run.
SELF_DIR=$(cd "$(dirname "$0")" && pwd); REPO=$SELF_DIR/../..
. "$SELF_DIR/../wexbuild-root/lib-lab-tools.sh"
[ $# = 3 ] || { sed -n '5,20s/^# \{0,1\}//p' "$0"; exit 2; }
IMAGE=$(readlink -e "$1") && BUILD=$(readlink -e "$3") && mkdir -p "$2" && OUT=$(readlink -e "$2") || { echo "refusing to run: no $1, $3 or $2"; exit 2; }
need_tools qemu-system-x86_64 xorriso mkfs.ext4 python3 base64 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
[ -w /dev/kvm ] || { echo "refusing to run: no access to /dev/kvm"; exit 2; }
SRC=$(cd "$BUILD" && readlink -e "$(sed -n 's/^srcdir = //p' Makefile)") || { echo "refusing to run: $BUILD is not a Wine build"; exit 2; }
LIMIT=${LIMIT:-900}   # seconds for one start

# picture SOCKET FILE: QEMU's screen
picture() {
    python3 - "$1" "$2" <<'PYEOF'
import json, socket, sys
s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(sys.argv[1]); f = s.makefile('rw')
def ask(**command):
    f.write(json.dumps(command) + '\n'); f.flush()
    while True:
        answer = json.loads(f.readline())
        if 'error' in answer: sys.exit(str(answer['error']))
        if 'return' in answer: return
f.readline()
ask(execute='qmp_capabilities')
ask(execute='screendump', arguments={'filename': sys.argv[2], 'format': 'png'})
PYEOF
}

random_password() { head -c 256 /dev/urandom | tr -dc A-Za-z0-9 | head -c 20; }

vm() {
    local bits=$1 d=$OUT/wifi-vm-$1 share start pid i n=0 unit name rc=0 cc=x86_64-w64-mingw32-gcc
    [ "$bits" = 64 ] || cc=i686-w64-mingw32-gcc
    rm -rf --one-file-system "${d:?}"; share=$d/share; mkdir -p "$share" "$d/disk"
    $cc -municode -O2 -Wall -o "$share/probe.exe" "$REPO/scripts/setup-slow-probe.c" -luser32 >"$d/build.log" 2>&1 ||
        { echo "FAIL $bits: setup-slow-probe.exe does not build ($d/build.log)"; return 2; }
    for i in scripts/lab/wifi-vm-guest.sh installer/scripts/wex-setup-common.sh installer/systemd/49-wexsetup.rules; do
        tr -d '\r' <"$REPO/$i" >"$share/${i##*/}"
    done
    printf 'BITS=%q SRC=%q BUILD=%q KEY=%q WRONG=%q\n' "$bits" "$SRC" "$BUILD" "$(random_password)" "$(random_password)" >"$share/params"
    xorriso -osirrox on -indev "$IMAGE" -extract /live/vmlinuz "$d/vmlinuz" -extract /live/initrd.img "$d/initrd.img" >"$d/image.log" 2>&1 ||
        { echo "FAIL $bits: no kernel in $IMAGE ($d/image.log)"; return 2; }
    # what the system writes is on a disk of its own and there after a restart
    echo "/ union" >"$d/disk/persistence.conf"
    truncate -s 8G "$d/disk.raw" && mkfs.ext4 -q -L persistence -d "$d/disk" "$d/disk.raw" || return 2
    unit=$(printf '%s\n' '[Unit]' 'After=NetworkManager.service dbus.service' '[Service]' 'Type=exec' 'ExecStartPre=modprobe 9pnet_virtio' \
        'ExecStartPre=mkdir -p /run/wifi-vm' 'ExecStartPre=mount -t 9p -o trans=virtio,version=9p2000.L share /run/wifi-vm' \
        'ExecStart=bash /run/wifi-vm/wifi-vm-guest.sh' | base64 -w0)
    for start in 1 2 3; do
        qemu-system-x86_64 -accel kvm -cpu host -smp 4 -m 3072 -machine q35 -vga std -display none -nic none \
            -kernel "$d/vmlinuz" -initrd "$d/initrd.img" \
            -append "boot=live persistence nocomponents systemd.unit=multi-user.target plymouth.enable=0 console=ttyS0 wifivm=$start systemd.wants=wifi-vm.service $(printf 'systemd.mask=%s.service ' lightdm display-manager wex-setup wex-oobe wex-textsetup)" \
            -smbios "type=11,value=io.systemd.credential.binary:systemd.extra-unit.wifi-vm.service=$unit" \
            -drive "file=$d/disk.raw,if=virtio,format=raw,cache=unsafe" \
            -drive "if=none,id=cd,media=cdrom,readonly=on,file=$IMAGE" -device ide-cd,drive=cd \
            -virtfs "local,path=$SRC,mount_tag=src,security_model=none,readonly=on,multidevs=remap" \
            -virtfs "local,path=$BUILD,mount_tag=build,security_model=none,readonly=on,multidevs=remap" \
            -virtfs "local,path=$share,mount_tag=share,security_model=none,multidevs=remap" \
            -qmp "unix:$d/qmp,server=on,wait=off" -serial "file:$d/serial-$start.txt" >"$d/qemu-$start.log" 2>&1 &
        pid=$!
        for ((i = 0; i < LIMIT * 2; i++)); do
            kill -0 $pid 2>/dev/null || break
            if [ -e "$share/picture" ]; then   # the VM waits until the request is gone
                name=$(tr -dc 'a-z0-9-' <"$share/picture"); n=$((n + 1))
                picture "$d/qmp" "$d/$start-$(printf %02d $n)-$name.png" 2>>"$d/pictures.log" || echo "FAIL $bits: no picture $name" >>"$share/result"
                rm -f "$share/picture"
            fi
            sleep 0.5
        done
        kill $pid 2>/dev/null && echo "FAIL $bits: start $start did not end in $LIMIT s" >>"$share/result"
        wait $pid 2>/dev/null
        [ -e "$share/ended-$start" ] || { echo "FAIL $bits: start $start stopped early ($d/serial-$start.txt, $share/log-$start.txt)" >>"$share/result"; break; }
    done
    rm -rf --one-file-system "$share/params" "$d/disk.raw" "$d/disk" "$d/vmlinuz" "$d/initrd.img" "$d/qmp"
    mv "$share/result" "$d/result.txt"
    grep -q '^FAIL' "$d/result.txt" && rc=1
    return $rc
}

FAIL=0 pids=
for b in ${BITS:-64 32}; do vm "$b" >"$OUT/wifi-vm-$b.txt" 2>&1 & pids="$pids $b:$!"; done
for p in $pids; do
    b=${p%%:*}; wait "${p#*:}" || FAIL=1
    cat "$OUT/wifi-vm-$b.txt" "$OUT/wifi-vm-$b/result.txt" 2>/dev/null; rm -f "$OUT/wifi-vm-$b.txt"
done
if [ $FAIL = 0 ]; then echo "PASS wireless networks in a VM ($OUT)"; else echo "FAIL wireless networks in a VM ($OUT)"; exit 1; fi
