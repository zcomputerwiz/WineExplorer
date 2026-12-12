# Windows 8 reference VM: a short manual for an agent

A native Windows 8 guest on the `wexbuild` WSL distribution, for black-box observation of real Windows behaviour. It has
**no network adapter** and it is **not ours to break**: the disk is the reference. Read this whole page before you start.
Verified on 2026-12-12 inside the guest: start on an overlay, screenshots, keys and typing, attaching a USB disk (the
drive appears, a script on it runs), output back through the serial port and as a file on the disk. The sections below
the quick start are the manual steps; the quick start is the way in.

## Quick start: the agent VM and `win8-lab.sh`

There is a permanent **agent overlay** of the reference disk, `/root/vmtest-spp/win8-agent/agent.qcow2`, with autologon
set for `ReferenceAdmin` (set up 2026-12-12 by the person at the machine's request). It logs on by itself, and the
password is never typed or shown. The script `scripts/win8-lab.sh` (copy it and `win8ref-qmp.py` to `/root/wexlab/`) does
the rest:

```bash
L=/root/wexlab/win8-lab.sh
$L start                      # about a minute to the desktop; VNC 127.0.0.1:5945
$L shot /tmp/s.png            # screenshot
$L run job.ps1                # run a PowerShell script in the guest, print everything it outputs
$L qmp key meta_l+r           # any helper command (key, type, click, ...)
$L stop                       # ACPI power off, by pidfile only
```

Notes: `run` is not elevated (UAC applies; a job that needs it can `Start-Process -Verb RunAs` and the consent prompt can
be clicked on the secure desktop: `$L qmp click 600 403`), and it takes about 45 seconds. It uses the Win+R box, so
nothing may hold the keyboard focus. State persists on the overlay between runs; `reset` makes a fresh overlay from the
reference disk, and then autologon is gone (log in by hand once, and set the `Winlogon` registry values again). The
reference disk is never written to.

## Rules

1. **Never write to the reference disk.** Always work on a throwaway overlay (step 1). Delete the overlay when done.
2. The VM is 4 CPUs and 4 GiB. **Do not start it while a batch or timed run is going** on `wexbuild` (look at
   `pgrep -af wex-batch` and `ls -la /mnt/wsl/wex-timing.lock` and ask the Orchestrator, Session 0). `wexbuild` is the
   Orchestrator's machine.
3. **Never kill QEMU by name** (`pkill qemu...` matches every VM on the machine). Kill only the pid in your own pidfile.
4. The login is in the root-only file `/root/vmtest-spp/win8-native-reference/ACCESS.txt`. Do not copy it into a note, a
   commit or a message, and do not type it yourself: the agent overlay logs on by itself (quick start). For a fresh
   overlay, ask the person at the machine to log in once.
5. Nothing you copy into the guest may contain a key, a password or Microsoft files from elsewhere; no copying out of the
   guest except files you wrote or listed results.

## Where things are (all on `wexbuild`, run as root: `wsl -d wexbuild -u root -- bash -lc '...'`)

| What | Path |
|---|---|
| Reference VM folder | `/root/vmtest-spp/win8-native-reference/` (`disk.qcow2`, `start.sh`, `README.md`, `media/`) |
| The disk | `disk.qcow2`, qcow2, 48 GiB virtual, about 10 GiB used, IDE |
| Windows guest folder with setup and verification logs | `C:\Win8Reference` inside the guest |
| Tools on `wexbuild` | `qemu-system-x86_64`, `qemu-img`, `xorriso`, `mkfs.vfat`, `mcopy`, `convert`, `tesseract`, `python3` (no `socat`, no `nc`) |
| The control helper | `scripts/win8ref-qmp.py` in this repository (copy it to `/root/`; Python standard library only) |

The original `start.sh` starts the real disk. **Do not use it** unless the person asking says to change the reference.

## 1. Start it on a throwaway overlay

```bash
R=/root/vmtest-spp/win8-native-reference
W=/var/tmp/win8-$(date +%s); mkdir -p $W
qemu-img create -f qcow2 -b $R/disk.qcow2 -F qcow2 $W/disk.qcow2
qemu-system-x86_64 -daemonize -pidfile $W/qemu.pid -enable-kvm -machine q35 -cpu host -smp 4 -m 4096 \
  -drive file=$W/disk.qcow2,format=qcow2,if=ide,cache=none -nic none -boot order=c -vga std -display none \
  -vnc 127.0.0.1:44 -device qemu-xhci -device usb-tablet \
  -qmp unix:$W/qmp.sock,server,nowait -serial file:$W/serial.log
echo $W
```

Checks: `python3 /root/win8ref-qmp.py $W/qmp.sock status` prints `'status': 'running'`. If another overlay is already
running, pick a different VNC number and folder. Windows 8 takes one to two minutes to reach the logon screen.

## 2. See the screen

```bash
Q="python3 /root/win8ref-qmp.py $W/qmp.sock"
$Q shot $W/screen.ppm && convert $W/screen.ppm $W/screen.png      # look at screen.png
tesseract $W/screen.png - 2>/dev/null | head -20                    # the text on it
```

The screen is 1024 x 768 unless the guest changes it; `identify $W/screen.png` tells you. VNC on `127.0.0.1:5944`
(display 44) works from inside the distribution, and a person can look at it from the Windows side through a VNC client
if the port is forwarded; you normally do not need it.

After boot the guest shows the **lock screen** (clock over a mountain picture). Send `$Q key spc` and the logon screen
appears: user `ReferenceAdmin`, password box focused. **The password is in `ACCESS.txt`; an agent does not type it.** Ask
the person at the machine to log in (VNC `127.0.0.1:5944`, or tell them to read the password and type it), then continue.

## 3. Control it (keyboard and mouse)

```bash
$Q key ctrl+alt+delete          # key names are QEMU qcodes: ret, esc, tab, spc, f5, meta_l (Windows key), alt+f4 ...
$Q type 'notepad'               # types text (no Enter); then:
$Q key ret
$Q click 512 384 1024 768       # pixel X Y of a screen of W x H (the last two numbers are optional, default 1024 768)
$Q dblclick 100 200
```

Always `shot` after an action and read the result before the next one. Use `meta_l+r` for the Run box, then `type`
the command, then `key ret`. Wait a few seconds between steps (`sleep 3`).

## 4. Copy files in

There is no network. Attach a read-only ISO as a USB drive while the guest runs:

```bash
mkdir -p $W/in && cp my-tool.exe $W/in/
xorriso -as mkisofs -quiet -V WEXIN -J -r -o $W/in.iso $W/in
$Q attach-iso $W/in.iso wexin        # the guest shows a new CD/USB drive: open it (File Explorer) or run from the Run box
# ... use the files ...
$Q detach wexin                       # when the guest is done with it
```

Copy files from the drive to `C:\` before running them if they write next to themselves.

## 5. Run a program and get the output back

Two ways, use the first:

- **Serial port (text, small).** Have the guest write to `COM1`; it appears in `$W/serial.log`. A PowerShell one-liner in
  the guest (typed with `$Q type`, run with Enter):
  `powershell -NoProfile -Command "$p=New-Object IO.Ports.SerialPort COM1,115200; $p.Open(); $p.WriteLine((whoami)); $p.Close()"`
  then `cat $W/serial.log` on the host. The `C:\Win8Reference\verify.ps1` on the disk does the same (`Note` function).
- **Writable USB disk (files).** Make a FAT image, attach it, let the guest copy results onto it, detach, read it:
  ```bash
  truncate -s 64M $W/out.img && mkfs.vfat -n WEXOUT $W/out.img
  $Q attach-disk $W/out.img wexout
  # guest: copy the result files to the WEXOUT drive, then in the guest eject/"safely remove" it
  $Q detach wexout
  mcopy -i $W/out.img -s ::/ $W/results/        # read the files on the host
  ```

Programs that need a console: start `cmd` from the Run box (`meta_l+r`, `cmd`), then `type` the commands and `shot` to
read the result, or redirect to `COM1` as above (`mode COM1` first if needed; `type file > COM1` writes a file).

## 6. Stop it and clean up

```bash
$Q powerdown            # polite (the guest shuts down); wait, then confirm: kill -0 $(cat $W/qemu.pid) fails
kill $(cat $W/qemu.pid) # only if it did not stop after a minute, and only this pid
rm -rf $W               # the overlay and everything you made
```

Never run `rm` on anything under `/root/vmtest-spp/win8-native-reference/`.

## If something goes wrong

- `QMP error: Input handler not found for event type abs`: the guest has no `usb-tablet`; use the command above.
- A black screen from `shot` right after start: wait and try again; the guest is still booting.
- The guest hangs at the boot logo: `$Q reset`, wait. If it keeps happening, delete the overlay and start again; never
  repair the reference.
- Anything you did not expect on the reference disk, or a VM that is already running when you did not start it: stop and
  tell the Orchestrator (Session 0).
