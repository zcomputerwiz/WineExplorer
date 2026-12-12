#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Windows 8 reference VM, agent copy: start, stop, look at, and run PowerShell jobs in the guest.
# Runs on wexbuild (the WSL distro), as root. See docs/WIN8_REFERENCE_VM.md.
#
#   win8-lab.sh start            start the agent VM (autologon is set on the overlay)
#   win8-lab.sh stop             ACPI power off, wait; never kills by name
#   win8-lab.sh status           running or not, and the VNC port
#   win8-lab.sh shot FILE.png    screenshot
#   win8-lab.sh run JOB.ps1      run a PowerShell script in the guest, print everything it outputs
#                                (not elevated; WIN8_TIMEOUT seconds, default 300)
#   win8-lab.sh qmp ARGS...      pass through to win8ref-qmp.py (key, type, click, ...)
#   win8-lab.sh reset            delete the agent overlay and make a fresh one (autologon is lost, see manual)
#
# The reference disk is never written to: the VM runs on the overlay $A/agent.qcow2.
set -euo pipefail

R=/root/vmtest-spp/win8-native-reference
A=/root/vmtest-spp/win8-agent
HERE=$(cd "$(dirname "$0")" && pwd)
QMP_PY=${QMP_PY:-$HERE/win8ref-qmp.py}
[ -f "$QMP_PY" ] || QMP_PY=/root/win8ref-qmp.py
VNC=${WIN8_VNC:-45}

q() { python3 "$QMP_PY" "$A/qmp.sock" "$@"; }
alive() { [ -s "$A/qemu.pid" ] && kill -0 "$(cat "$A/qemu.pid")" 2>/dev/null; }

case "${1:-}" in
start)
    alive && { echo "already running"; exit 0; }
    [ -f "$A/agent.qcow2" ] || qemu-img create -q -f qcow2 -b "$R/disk.qcow2" -F qcow2 "$A/agent.qcow2"
    rm -f "$A/qmp.sock"; : > "$A/serial.log"
    qemu-system-x86_64 -daemonize -pidfile "$A/qemu.pid" \
        -enable-kvm -machine q35 -cpu host -smp 4 -m 4096 \
        -drive "file=$A/agent.qcow2,format=qcow2,if=ide,cache=none" \
        -nic none -boot order=c -vga std -display none -vnc "127.0.0.1:$VNC" \
        -device qemu-xhci -device usb-tablet \
        -qmp "unix:$A/qmp.sock,server,nowait" -serial "file:$A/serial.log"
    echo "started, VNC 127.0.0.1:59$VNC, autologon takes about a minute"
    ;;
stop)
    alive || { echo "not running"; exit 0; }
    pid=$(cat "$A/qemu.pid")
    q powerdown
    for _ in $(seq 1 90); do kill -0 "$pid" 2>/dev/null || break; sleep 2; done
    kill -0 "$pid" 2>/dev/null && { echo "still running after 3 minutes; leave it or ask"; exit 1; }
    echo "powered off"
    ;;
status)
    if alive; then echo "running (pid $(cat "$A/qemu.pid"), VNC 127.0.0.1:59$VNC)"; else echo "not running"; fi
    ;;
shot)
    out=${2:?usage: shot FILE.png}
    q shot "$A/.shot.ppm" && convert "$A/.shot.ppm" "$out" && rm -f "$A/.shot.ppm" && echo "$out"
    ;;
run)
    job=${2:?usage: run JOB.ps1}
    alive || { echo "not running; start it first" >&2; exit 1; }
    work=$(mktemp -d /var/tmp/win8-job.XXXXXX)
    img=$work/job.img
    truncate -s 32M "$img"; mkfs.vfat -n WEXJOB "$img" >/dev/null
    mcopy -i "$img" "$job" ::wexjob.ps1
    # the wrapper captures everything the job prints into result.txt and says WEXJOB-DONE on COM1 when finished
    cat > "$work/wexrun.ps1" <<'PS'
$d = Split-Path -Parent $MyInvocation.MyCommand.Path
try { & (Join-Path $d 'wexjob.ps1') *>&1 | Out-String -Width 200 | Set-Content (Join-Path $d 'result.txt') -Encoding ASCII }
catch { ("job failed: " + $_) | Set-Content (Join-Path $d 'result.txt') -Encoding ASCII }
$p = New-Object IO.Ports.SerialPort COM1,115200
$p.Open(); $p.WriteLine('WEXJOB-DONE'); $p.Close()
PS
    mcopy -i "$img" "$work/wexrun.ps1" ::wexrun.ps1
    : > "$A/serial.log"
    q attach-disk "$img" wexjob
    sleep 10
    q key meta_l+r; sleep 3
    q key ctrl+a; sleep 1; q key delete; sleep 1
    q type 'cmd /c "for %d in (D E F G H I J) do if exist %d:\wexrun.ps1 powershell -NoProfile -ExecutionPolicy Bypass -File %d:\wexrun.ps1"'
    sleep 6; q key ret
    for _ in $(seq 1 "${WIN8_TIMEOUT:-300}"); do
        grep -q WEXJOB-DONE "$A/serial.log" && break
        sleep 1
    done
    grep -q WEXJOB-DONE "$A/serial.log" || echo "timed out waiting for the job" >&2
    q detach wexjob >/dev/null; sleep 2
    echo "--- result"; MTOOLS_SKIP_CHECK=1 mtype -i "$img" ::result.txt 2>/dev/null || echo "(none)"
    if [ -n "${WIN8_KEEP:-}" ]; then echo "kept $work"; else rm -rf "$work"; fi
    ;;
qmp)
    shift; q "$@"
    ;;
reset)
    alive && { echo "stop it first" >&2; exit 1; }
    rm -f "$A/agent.qcow2"
    qemu-img create -q -f qcow2 -b "$R/disk.qcow2" -F qcow2 "$A/agent.qcow2"
    echo "fresh overlay; log in once by hand and set autologon again (docs/WIN8_REFERENCE_VM.md)"
    ;;
*)
    sed -n '4,17p' "$0"; exit 2
    ;;
esac
