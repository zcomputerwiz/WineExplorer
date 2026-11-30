<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The installed initramfs: size, and how to make it smaller (design note, KNOWN_BUGS B180)

Status: design note, 2026-11-29, second runner. No code is written. Decision taken by the system tier session (option B of
the firmware discussion): keep Vintner's firmware `both`, and shrink the initramfs instead. This note says what is in it,
what can leave without any machine losing its boot, what it would be worth, and how to test it.

## 1. Why it matters

Boot storage is 2044 MiB (a 2 GiB FAT partition). Vintner publishes each generation three times for `firmware both` (its
UKI, the Advanced Options variant's UKI, the BIOS slot), and each copy holds the kernel and the initramfs, so one generation
costs `3 x (vmlinuz 11.62 MiB + initrd) + 0.15 MiB`. With the installed initrd of 132.83 MiB that is 433.5 MiB (measured on
bios and uefi). Four generations (retain 3 plus 1 staging) and the two recovery slots (92.9 MiB) are 1827 MiB: 217 MiB of
headroom, half a generation. B180 has the measurements. Every MiB taken out of the initrd saves three MiB per generation.

## 2. What is in the 132.83 MiB

Measured on the initrd that the test image boots (`/boot/initrd.img-6.12.118+deb13-amd64`, 139,279,391 bytes, built by
`update-initramfs` in the installed system after live-boot is purged: `installer/textsetup/install-vintner.sh:102-104`).
`MODULES=most`, `COMPRESS=zstd` (`-9`, the mkinitramfs default) in `/etc/initramfs-tools/initramfs.conf`. It is four
segments:

| segment | what | size |
|---|---|---|
| 0, uncompressed cpio | AMD microcode | 0.14 MiB |
| 1, uncompressed cpio | Intel microcode (`GenuineIntel.bin`) | 14.41 MiB |
| 2, uncompressed cpio | the kernel modules, 885 `.ko.xz` (already compressed) | 35.0 MiB |
| 3, zstd | everything else: 249.4 MiB unpacked, 83.31 MiB compressed | 83.31 MiB |

Segment 3 is mostly firmware: `usr/lib/firmware` is 1040 regular files, 198.1 MiB (hard links counted once; `du` says
202), the rest being libraries (32 MiB: libcrypto, libsystemd-shared, glib/gio/cairo/X11/harfbuzz for plymouth), udev (14),
plymouth and its fonts (about 3). Firmware by owner (unpacked MiB): amdgpu 77.8, nvidia 61.6 (two GSP blobs of 36.3 and 22.7
MiB, repeated by hard link per chip), netronome 24.9, i915 10.0, liquidio 4.8, radeon 3.2, xe 3.0, intel/ice 2.2, cxgb4 1.9,
phanfw.bin 1.8, bnx2x 1.3, qed 0.9, and about 4 MiB for storage host adapters (qlogic ql2xxx, isci, advansys, ene-ub6250) and
small old NICs. So the GPU firmware is about 156 MiB of the 198, the network firmware about 40.

Why it is there: `MODULES=most` puts every common driver in the initramfs (885 modules: 35 GPU, 218 network, storage, USB,
filesystems), and `hook-functions` copies the firmware each included module names (`add_firmware`). The `firmware-*`
packages come from `installer/live-build/config/package-lists/wineexplorer.list.chroot:50-62` (firmware-linux, -realtek,
-iwlwifi, -atheros, -brcm80211, -libertas, -mediatek, -amd-graphics, -intel-graphics, -nvidia-graphics, -nvidia-gsp,
-sof-signed); the root holds 914 MiB of them. No wireless firmware (iwlwifi, atheros, mediatek, marvell-prestera) is in the
initramfs, so it only costs the root; I did not check the module list for wireless drivers.

Not in the installed initrd, although an earlier message of mine said so: live-boot. The installed system's `dpkg` has no
live-boot, live-config or live-tools, its `usr/share/initramfs-tools/hooks` has no `live` or `kms` hook, and the unpacked
initrd has nothing with `live` in a path. The `live` hook and `usr/lib/live` (about 1 MiB) were in the ISO's own live initrd
(141,421,045 bytes, 134.9 MiB), which is what I had looked at first. `install-vintner.sh` builds the installed one after the
purge, so there is nothing to remove. The installed system's hooks are `amd64_microcode dmsetup fsck fuse intel_microcode
keymap klibc-utils kmod mdadm plymouth plymouth-vintner resume thermal udev zz-busybox`; `plymouth-vintner` comes from
vintner-core and adds the `vintner-bgrt` theme and `simpledrm bochs bochs-drm virtio-gpu` (this kernel has no `simpledrm`:
`CONFIG_DRM_SIMPLEDRM` is not set, the hook tolerates the missing module).

## 3. The constraints, one by one

### 3.1 No machine loses its boot

What mounts the root must stay: nothing in this proposal touches the storage, USB, filesystem, md or device-mapper modules
(NVMe, SATA/AHCI, SCSI, virtio-blk, USB mass storage, ext4/xfs/btrfs, raid1/raid10/md-mod are all in segment 2 and stay) nor
the storage host adapters' firmware (qlogic, isci, advansys, ene-ub6250, 4 MiB; kept). What is removed is firmware and
drivers of devices that the root does not need: network cards, and graphics.

Two rules keep a removal safe, because a driver that is in the initramfs probes early, and a probe that fails for a missing
firmware is not retried after the root is mounted (udev does not reload a module that is already bound or has failed
binding):

1. Remove a driver's firmware and its module together. The driver then loads from the root filesystem, where
   `/usr/lib/modules` and `/usr/lib/firmware` are complete (the `firmware-*` packages stay), after switch_root.
2. Never remove firmware and leave the module in the initramfs. (An estimate that does only the firmware is smaller but
   unsafe; this note does not use it.)

LVM and LUKS: the installed image does not support them today, whatever Vintner supports. The initramfs has no cryptsetup
or LVM hooks and no `dm-crypt`, text-mode Setup offers no encryption (`installer/textsetup` has no `luks` or `cryptsetup`),
and `lvm2`/`cryptsetup-initramfs` are not installed. md RAID is (`mdadm` is installed, `raid1`, `raid10`, `md-mod` are in the
initramfs). So the "LUKS root" check of section 6 is a check for the day the installer offers it; nothing here changes
what a LUKS root needs (cryptsetup, `dm-crypt`, a keyboard: the USB HID drivers stay).

### 3.2 Network firmware

It is never needed to mount a root that is not on the network, which the platform does not support. Measured size: the
firmware that matters (netronome 24.9, liquidio 4.8, intel/ice 2.2, cxgb4 1.9, phanfw.bin 1.8, bnx2x 1.3, qed 0.9 MiB
unpacked, about 38 MiB) and their drivers (`nfp liquidio liquidio_vf liquidio-core cxgb4 netxen_nic bnx2x qed qede ice`, 10
modules) are worth 7.3 MiB of initrd compressed (132.8 to 125.5), because netronome's firmware compresses well. The small
firmware of old NICs (tigon, tehuti, rtl_nic, e100, 3com, myri10ge, kaweth; 1 MiB each or less) is not worth the risk:
some of those drivers need their firmware to probe at all, and the saving is under 1 MiB.

How: an initramfs-tools hook that runs after the others and removes named directories (and the named modules) from
`${DESTDIR}`. It needs a `PREREQ` naming the hooks that add what it removes (`kmod`, `udev`, and whatever copies the
firmware), because hooks run by prerequisite and then by name; I did not test the order. It is a plain shell hook in
`/etc/initramfs-tools/hooks/`, installed through
`installer/live-build/config/includes.chroot/etc/initramfs-tools/hooks/` (so the live system, the copy and the rebuild by
`update-initramfs` all carry it), reading a list of firmware directories and module names from one file next to it. It
removes only what exists and says nothing otherwise. To my reading of `hook-functions` there is no deny list for firmware in
initramfs-tools (`add_firmware` only adds), which is why a trim hook is needed; the alternative, `MODULES=list` with a
module list, would have to enumerate every storage and USB driver by hand and is not portable (see 3.3). `MODULES=dep` is
excluded for the same reason: it keeps only the drivers of the machine that built it, and a disk moved to another machine
(the reason for firmware `both`) would not boot.

### 3.3 GPU drivers and firmware

This is where the size is: 156 MiB of the 198 MiB of firmware, and the two NVIDIA GSP blobs alone are 38 MiB of the compressed
initrd. The kernel is built so that nothing graphic is needed to boot: `DRM` is `m` (every DRM driver, `bochs`,
`virtio-gpu`, `qxl`, `cirrus`, `vmwgfx`, `i915`, `xe`, `amdgpu`, `radeon`, `nouveau`, is a module) but the framebuffer
drivers are built in: `FB_EFI=y`, `FB_VESA=y`, `FB_SIMPLE=y`, `FRAMEBUFFER_CONSOLE=y`, `VGA_CONSOLE=y`, `DRM_FBDEV_EMULATION=y`.

What each case shows without the vendor drivers in the initramfs (both plymouth renderers, `drm.so` and `frame-buffer.so`,
and the `label-pango.so` text plugin are in the unpacked initrd; I checked that they are there, not how they behave):

- UEFI: the framebuffer of the firmware's GOP (`efifb`) exists from the start, no module needed. Plymouth finds no DRM
  device, falls back to its `frame-buffer` renderer and shows the `vintner-bgrt` theme at the firmware's mode. When udev loads
  the vendor driver from the root, the driver takes the framebuffer over (a mode switch, a flicker) and plymouth carries on
  on KMS. That is how I understand plymouth's device manager to work; I did not watch it on this image.
- BIOS: Vintner's GRUB sets `gfxmode=auto` and `gfxpayload=keep` (`/grub/grub.cfg` on boot storage), so the kernel gets the
  VBE mode GRUB chose through `vesafb` (`FB_VESA=y`) when GRUB had a graphical mode; otherwise the console is the text-mode
  VGA console and plymouth falls back to its text or details theme. The hypervisor GPUs (`bochs` for QEMU's default VGA,
  `virtio-gpu`, `qxl`, `cirrus`, `vmwgfx`) are kept in every variant below: the lab and the tests keep the DRM renderer.
- The LUKS passphrase prompt, if the installer ever offers it, uses `plymouth ask-for-password` when plymouth runs (so it
  needs `label-pango.so`, which stays, and a framebuffer: efifb or vesafb, kept) and falls back to the console otherwise
  (fbcon or vgacon, built in). Neither depends on a vendor GPU driver. The keyboard is a USB or PS/2 HID driver, unchanged.
- Safe Mode's `Enable VGA Mode` is not this path: `docs/SAFE_MODE.md` describes it as a normal start at 640x480 with the
  display driver the machine has. So no existing test boots without a DRM driver; section 6 adds one (`nomodeset`).

What changes for users: the first frames come at the firmware's mode instead of the native mode and there is one mode
switch when the vendor driver loads; on a machine whose vendor driver has the firmware in the initramfs today (any AMD,
Intel or NVIDIA card) the native-mode splash from the very start is lost. That is a visible regression for those users,
not a boot failure, and it is the price of the larger saving (variant C below). The small saving (variant B) keeps it for AMD
and Intel.

### 3.4 live-boot

Not in the installed initramfs (section 2). Nothing to remove.

### 3.5 Microcode

Kept, both segments (14.55 MiB). It is 25% of the initrd after variant C; it could be cut to the CPU vendor of the machine
only by `MODULES=dep`-style logic, which is not portable. Not proposed.

## 4. What it would be worth (measured by repacking)

Method: the initrd was split into its four segments, segment 3 unpacked to a directory, the named files removed, the tree
packed again with `cpio -H newc` and `zstd -9`. The unmodified tree repacked this way gives 87,357,089 bytes against the
real 87,357,471 (0.0004% off), and the formula gives the measured 433.5 MiB generation, so the others are as good as the
selection of files. They are estimates of the files removed, not builds of an image.

| variant | removes | initrd | one generation | 4 gens + recovery | generations that fit |
|---|---|---|---|---|---|
| now | | 132.8 MiB | 433.5 MiB | 1827 MiB | 4 |
| A | NIC firmware and their 10 modules | 125.5 MiB | 411.4 MiB | 1739 MiB | 4 |
| B | A, and NVIDIA firmware and `nouveau` | 84.8 MiB | 289.5 MiB | 1251 MiB | 6 |
| C | B, and amdgpu, i915, xe, radeon firmware and modules (6 modules) | 57.7 MiB | 208.1 MiB | 925 MiB | 9 |

(Generations that fit: `floor((2044 - 92.9) / generation)`. Variant C leaves 6 MiB of firmware: storage adapters and the
small old NICs of 3.2.) A publish copies less than half as much with C, which should shorten the publish that took 8 to 38 s
in the B161 measurements (not measured).

Recommendation: B first. It removes what no boot needs and costs little that is visible: the NVIDIA GSP blobs are, as I
understand it, used by `nouveau` on Turing and newer cards (and by NVIDIA's own driver, which loads from the root anyway),
and the root has them, so such a machine loads `nouveau` after switch_root instead
of in the initramfs (a mode switch it does not have today, on a driver most users replace anyway), while AMD and Intel keep
their native early splash. That is 48 MiB less initrd and 144 MiB less per generation. C only after the plymouth checks of
section 6 have been looked at by eye on a real AMD and a real Intel GPU; the lab has no GPU passthrough, so I could not.

## 5. Where the code would go, and what it touches

- The hook and its list: `installer/live-build/config/includes.chroot/etc/initramfs-tools/hooks/zz-wex-trim` and
  `.../zz-wex-trim.list` (new). The textsetup copy of the live system carries it; `install-vintner.sh:104` runs
  `update-initramfs -u -k all` and Vintner's own `--update-initramfs` rebuilds again, both with the hook in place.
- Nothing in Vintner, nothing in the kernel, no `initramfs.conf` change (`MODULES=most` stays).
- A future change of the firmware packages (the root's 914 MiB) is separate: the root needs them for the drivers that load
  after switch_root.
- Open question for Vintner (not here): the Advanced Options variant's UKI is a full copy of the main one for a different
  command line; a UKI with two profiles would save a third more per generation than anything above (not checked that
  Vintner can emit them).

## 6. The test checks

1. The Safe Mode chain's install on both firmwares (`check-vintner.py`: generation 1, firmware `both`, titles) and its
   `defaults` stage on both: the images still boot and reach the desktop.
2. Size: the initrd of the installed image is below a stated limit (variant B: 90 MiB), and four publishes in one boot fit
   (the B180 measurement run), five generations fit after a bless.
3. The trim is exactly the list: `lsinitramfs` of the installed initrd against the list (no listed file present, no storage,
   USB, filesystem or md module and no storage-adapter firmware missing; 885 modules less the listed ones).
4. Plymouth on each graphics adapter of the lab: QEMU `-vga std` (`bochs`), `virtio-vga`, `qxl`, `cirrus`, `vmware`, with a
   screenshot of the splash and of the logon screen on BIOS and UEFI; and once with `nomodeset` (the fbdev renderer: this is
   the no-vendor-driver case) on both firmwares, screenshot of the splash.
5. The `nomodeset` boot of item 4 as a chain phase of its own (no existing phase boots without a DRM driver): desktop
   reached on both firmwares, the logon screen shown, a plymouth screenshot.
6. Root on each controller QEMU can offer: virtio-blk (the chain's default), AHCI SATA, NVMe, usb-storage; a RAID1 root if
   a chain image exists (none today).
7. A machine with a vendor GPU: the one check that cannot be done in the lab (no passthrough). Needed for C, and for the
   native-mode splash claim of B on AMD and Intel hardware: boot with and without the change, compare the first frames, then
   see that the driver loads from the root and the logon screen comes up at the native mode.
8. A LUKS or LVM root install, when the installer has one: the passphrase prompt on BIOS (vesafb or the VGA console) and UEFI
   (efifb), with and without plymouth. Not testable now.
9. A hardware NIC case for A: a machine with one of the removed NICs (nfp, liquidio, cxgb4, bnx2x, qed, ice) comes up with
   its network after boot, the driver having loaded from the root. Not testable in the lab; the risk is the early-probe
   rule of 3.1, which is why modules and firmware go together.

## 7. Results of the build of variant B (2026-11-29, branch `claude/initrd-size-note` at 52d8bfff, second runner)

The hook is `zz-wex-trim` with `wex-trim.list` (variant B: the NIC firmware and modules, NVIDIA's firmware and nouveau).

- Order of the hook: the first build kept `nouveau` and `nvidia/` (initrd 125.5 MiB, only the NIC part gone). mkinitramfs copies
  the modules of `MODULES=most` before the hooks, but Debian's plymouth hook queues every DRM driver
  (`copy_modules_dir kernel/drivers/gpu/drm`) and mkinitramfs copies that queue, with the firmware of its modules, once more
  after the last hook. The hook therefore also deletes the listed names from the queue file mkinitramfs exports as
  `__MODULES_TO_ADD` (initramfs-tools 0.148.4: a private variable, so the check script is what keeps this honest).
- The installed system's initramfs from the rebuilt ISO: 88,927,029 bytes (84.81 MiB) on BIOS, 88,943,588 on UEFI (estimate
  84.8); `installer/tests/check-initrd-trim.sh` passes on both: every listed firmware and module absent, the 26 storage, USB,
  filesystem, md, dm and virtio modules present, the kept graphics modules and GPU firmware present, both microcode archives,
  plymouth's two renderers and `label-pango.so`, and 84 MiB below the 95 MiB limit (873 modules instead of 885).
- Boot storage after the install: 383 MiB used (526.5 before). One generation is 96.51 (UKI) + 96.51 (Advanced Options UKI) +
  96.43 (BIOS slot: initrd 84.81 + vmlinuz 11.62) = 289.45 MiB, against the 289.5 MiB estimated and the 433.5 MiB before;
  the recovery slots are unchanged (46.4 MiB each). With 1662 MiB free after the install, five more publishes fit and a sixth
  needs 289 MiB where 215 are free (estimated, not run).
- `update-initramfs -u -k all` on the installed image, which is what a kernel update runs (`vintner publish` follows): 88,927,798
  bytes, the check passes. That run used the fixed hook installed by hand on the image of the first build; the final image
  carries the same file.
- The live ISO's own initramfs is untouched: all 19 listed items still in it and live-boot, 141,421,044 bytes against
  141,421,045 for the ISO built without the hook (`check-initrd-trim.sh --expect-untrimmed`).
- The Safe Mode chain on the final ISO: install on both firmwares (with `check-vintner.py`) and `defaults` on both: PASS
  (18 and 27 min).

Not run yet: the boot matrix (`installer/tests/initrd-trim-matrix.sh`: the adapters std, virtio, qxl, cirrus, vmware, `nomodeset`,
and the root on AHCI, NVMe and USB, with the screenshots of the splash); the six-generation publish check; the
`update-initramfs` run on an image installed from the final ISO.

## 7a. Results on the final image (2026-11-30, branch `claude/initrd-trim`, ISO built from 1596b2bf: master 358c8ba5 with vintner 89670b9c)

- Install and the `defaults` stage pass on bios and uefi.
- Boot matrix (`installer/tests/initrd-trim-matrix.sh`, 18 cases): std (bochs), virtio-vga, qxl, cirrus and the root on ahci pass on both firmwares, nvme passes on uefi; firmware load failures 0 in every passing case. The other cases fail the same way on the untrimmed baseline of master d2c63f94 (b180), so they are not caused by the trim: vmware (`graphical.target` inactive, no DRM device), nomodeset (LightDM failed on the framebuffer), usb root (serial console never answers) and nvme on bios (same). Their causes in the lab (QEMU adapters and controllers, the harness) are not investigated here.
- Six generations (`vintner cmdline set`, one boot): publishes 1 to 6 succeed on bios and uefi, free space 1661, 1372, 1083, 793, 504, 214, 21 MiB. After the reboot into generation 7 and its bless, the next publish succeeds as well (garbage collection removes generation 1; vintner-boot#112), so the stuck state of the untrimmed image does not occur.
- `update-initramfs -u -k all` on the installed system (hook from the ISO, no manual copy): initrd.img 84.8 MiB, `check-initrd-trim.sh` ALL PASS, Vintner publishes generation 2.

## 7b. Guards (review of the trim, 2026-11-30)

- The hook keeps a listed module that the running system has loaded and that something uses (`/sys/module/NAME/holders` not
  empty, or `refcnt` above 0), together with the firmware lines that name it, and logs "W: wex-trim: keeping X (in use by Y)".
  qed, bnx2x and cxgb4 are the bases of storage drivers that MODULES=most keeps (qedf and qedi, bnx2fc and bnx2i through cnic,
  cxgb4i and csiostor), so a machine that boots from such a SAN would not come up after the next kernel update without them.
  At install time the running system is the live system, which has loaded what the hardware needs.
- The same rule applies to every module on the list, `nouveau` included. On a machine whose NVIDIA card runs `nouveau`, the
  driver has users (the console and the DRM clients; the module's refcount is above 0, other modules may hold it), so the
  hook keeps `nouveau` and, because the firmware line names it, the 40.7 MiB of NVIDIA firmware. The 84.8 MiB initramfs
  (289.5 MiB a generation, six generations in boot storage) is therefore the size on a machine without NVIDIA graphics, or
  with `nouveau` not loaded (the proprietary driver, or `nomodeset`); on a machine with `nouveau` loaded the initramfs stays
  near the 125 MiB of variant A (the NIC part is still removed where those drivers are not loaded) and a generation near
  411 MiB, about four generations. The qemu lab has no NVIDIA card, so this was not measured.
- The hook never fails: no `set -e`, `exit 0` at the end, every removal that goes wrong is a warning. A failing hook would fail
  mkinitramfs and so update-initramfs, and a kernel update could be left without an initramfs. It warns once when
  `__MODULES_TO_ADD` is not set (a newer initramfs-tools).
- `installer/tests/check-trim-hook.sh` runs the hook on a copy of an initramfs tree (no root, no VM): the removals, the queue, a
  module kept for its holder, garbage in the list, a missing, read-only or unset queue, no directories, an unreadable list, a
  failing removal.

## 8. Open: what the lab cannot test

- A machine with a real NVIDIA, AMD or Intel GPU: the native-resolution early splash (kept for AMD and Intel in variant B,
  gone for NVIDIA's `nouveau` until the root is mounted) and the hand-over of the framebuffer to the vendor driver after
  switch_root.
- A machine with one of the removed network cards (nfp, liquidio, cxgb4, bnx2x, qed, ice): its network after boot, with the driver
  loaded from the root.
- A LUKS or LVM root, when the installer offers one.
- A LUKS passphrase prompt on an NVIDIA machine: with `nouveau` out of the initramfs the prompt is on simpledrm (UEFI) or the VGA text
  console (BIOS) until the root is mounted; unseen, as there is no such machine in the lab.
- A machine that boots from a SAN (FC or iSCSI on a QLogic, Broadcom or Chelsio adapter): the guard in the hook keeps `qed`,
  `bnx2x` and `cxgb4` with their firmware when the running system has them loaded and in use (qedf and qedi, bnx2fc and bnx2i,
  cxgb4i and csiostor are the users), and `installer/tests/check-trim-hook.sh` tests that on a copy of an initramfs tree, but the
  real adapters and a kernel update on such a machine have not been seen.
