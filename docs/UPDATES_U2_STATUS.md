<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Stage U2 Status (`copilot/updates-service`)

This file tracks progress on `work-orders/updates-u2-service.md` so work can resume cleanly at any point.

## Done and tested

- **Part 1: `wex-update.service` (`tools/wex-updated/wex-updated.c`)**
  - Implemented in C with `sd-bus` / `sd-event` (after the model of `tools/wex-accountsd`), zero warnings under `-Wall -Wextra -Werror`, shipped binary verified free of lab options.
  - D-Bus policy, activation file, polkit policy, and systemd units (all disabled by default):
    - `installer/dbus/org.wineexplorer.Update1.conf`
    - `installer/dbus/org.wineexplorer.Update1.service`
    - `installer/polkit/org.wineexplorer.update1.policy`
    - `installer/systemd/wex-update.service`
    - `installer/systemd/wex-update-auto.service` & `wex-update-auto.timer`
  - Proven by `scripts/test_update_service.py` (12/12 `PASS` on private `dbus-daemon` with fake `login1`, `PolicyKit1`, `UPower`, `NetworkManager`).
- **Part 2 & 3: Offline install, finish, and check**
  - `installer/update/wex-update-offline` (`install`, `finish`, `check`, `rollback-order`)
  - `installer/systemd/wex-update-install.service`, `wex-update-finish.service`, `wex-update-check.service`
  - `installer/systemd/dropins/lightdm-wex-update-check.conf` (not enabled by default)
  - Fail-safe decision table recorded in `docs/UPDATES_DESIGN.md` section 5.
  - Proven by `scripts/test_update_offline.py` (9/9 `PASS`).
- **Part 4: Rollback support & U1 helper updates**
  - `installer/update/wex-update-apt`: 10-second `run.lock` wait for `check`, `/var/lib/wineexplorer/update/kept` SHA-256 registry, `/var/lib/wineexplorer/update/refused` exact-version filter (higher versions still allowed).
  - `wex-update-offline`: refuses kernel/headers/DKMS packages in rollback, validates kept SHA-256 without expired `InRelease`, records refused versions and separate `history`.
  - Proven by `scripts/test_update_offline.py` (9/9 `PASS`) and `scripts/test_updates_repo.py` (24/24 `OK`).
- **Part 5: Package `postinst` offline-boot mark**
  - Updated both `wineexplorer` and `wineexplorer-session` `postinst` blocks in `installer/package-wine.sh` to leave `/var/lib/wineexplorer/update/machine-setup-needed` when `/run/wineexplorer-update-offline` exists; ordinary `apt install` is unchanged.
- **Windows against real `wex-updated` service**
  - Proven on private D-Bus with mock `login1`/`PolicyKit1`/`UPower`/`NetworkManager`: `wupdmgr.exe` clicked **Check now** (`state=available`, `1 update is available`, `wineexplorer-session 11.19+wex1-1 -> 11.19+wex2-1`) and **Download** (`state=ready`, `ready=1`, `pct=100`); `control.exe wuaucpl.cpl` opened cleanly against the real service (`PASS windows_vs_real_wex_updated`).
- **Lab harness script**
  - `scripts/lab/updates-u2.sh` written and syntax-checked (`bash -n`: `OK`).

## Honest list of what was NOT tested

- **`scripts/lab/updates-u2.sh` booted rootfs runs**: `mmdebstrap`, `debootstrap`, `systemd-nspawn`, `qemu-system-x86_64`, `gpgv`, and `reprepro` are not installed in `wexcopilot` (and installing host packages is forbidden). Therefore the 17 live booted cases (5 kill points, full disk, failing postinst, `unattended-upgrades`, phased 0, +21 days clock, tampered cache, bad signature, failed machine step 1x/2x, foreign `/system-update`, live rollback) were not booted in a real Debian trixie container/VM.
- **Real installed machine tests**: both firmwares (BIOS and UEFI), real hives/descriptors/elevation value after offline update, real Vintner Boot try counters and `vintner-update-boot.service`, kernel update in the same restart, Safe Mode holdback, `systemctl soft-reboot` offline-update generator, and old-release session on new-release data.
- **Nothing is enabled by default**: all new units and the LightDM drop-in are shipped disabled until the reviewed batch enables them.
- **Note on `updates-window-check.sh`**: not re-run in this session because no window/client source file was changed after `94b4fe1c` (which passed 32/32); windows were tested directly against the real C `wex-updated` daemon above.
