<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Stage U2 Status (`copilot/updates-service`)

This file tracks progress on `work-orders/updates-u2-service.md` so work can resume cleanly at any point.

## Done and tested

- **Part 1: `wex-update.service` (`tools/wex-updated/wex-updated.c`)**
  - Implemented in C with `sd-bus` / `sd-event` (after the model of `tools/wex-accountsd`), zero warnings under `-Wall -Wextra -Werror`, shipped binary verified free of lab options.
  - D-Bus policy, activation file, polkit policy, and systemd units (installed disabled by default):
    - `installer/dbus/org.wineexplorer.Update1.conf`
    - `installer/dbus/org.wineexplorer.Update1.service`
    - `installer/polkit/org.wineexplorer.update1.policy`
    - `installer/systemd/wex-update.service` (hardening documented; explains why `ProtectSystem=strict`, `PrivateNetwork=`, `RestrictAddressFamilies=`, and `NoNewPrivileges=` cannot be used with APT/dpkg/`/system-update`)
    - `installer/systemd/wex-update-auto.service` & `wex-update-auto.timer` (random delay, mode `0` skips, battery `< 30%` skips, metered skips)
  - Proven by `scripts/test_update_service.py` (12/12 `PASS` on private `dbus-daemon` with fake `login1`, `PolicyKit1`, `UPower`, `NetworkManager`):
    - `static_files`, `shipped_refuses_lab_flags`, `status_keys_and_corrupt_state`, `status_can_configure_polkit`, `caller_checks_active_local`, `invalid_args_and_types`, `set_settings_polkit_and_unchanged`, `check_list_caps_and_apt_locked`, `busy_status_responsive_and_cancel`, `download_battery_foreign_link_stage_cancel`, `sigkill_recovery_and_stale`, `symlink_state_refused`.
  - Real bugs caught and fixed by testing: `sd_bus_creds_unref` double-free fallback path, `fork`/`setpgid` race on `Cancel`, and forked children inheriting blocked `SIGTERM`.

## In progress / next

- **Part 2 & 3**: `wex-update-install.service` (`system-update.target`), `wex-update-finish.service`, `wex-update-check.service`, `lightdm.service` drop-in, console/Plymouth progress message, fail-safe decision table in `docs/UPDATES_DESIGN.md`.
- **Part 4**: Rollback order ("Remove the last update"), kept package SHA-256 registry, refused version tracking.
- **Part 5**: `installer/package-wine.sh` postinst offline-boot mark (`setup-machine-root.sh` deferred to `wex-update-finish.service`).
- **Tests**: Extend `scripts/test_update_service.py` for offline install/check/finish/rollback logic; write `scripts/lab/updates-u2.sh` (`systemd-nspawn --boot` / QEMU KVM); test windows against the real `wex-updated` on a private bus.

## Environment notes (`wexcopilot`)

- Available: `gcc`, `make`, `flock`, `python3`, `python3-dbus`, `python3-gi`, `libsystemd-dev`, `libdbus-1-dev`, `gpg`, `sqv`, `dpkg-deb`, `/dev/kvm`.
- Not installed (and not installed by us per rules): `mmdebstrap`, `debootstrap`, `systemd-nspawn`, `qemu-system-x86_64`, `gpgv`, `reprepro`.
