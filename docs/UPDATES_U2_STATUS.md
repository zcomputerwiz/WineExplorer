<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Stage U2 Status (`copilot/updates-service`)

This file tracks progress on `work-orders/updates-u2-service.md` and round 2 (`work-orders/updates-u2-service-2.md`).

## Done and tested

- **Service (`wex-update.service`, `tools/wex-updated/wex-updated.c`)**
  - C / `sd-bus` / `sd-event` daemon, zero warnings under `-Wall -Wextra -Werror`, shipped binary verified free of lab flags.
  - Round-2 fixes (C7–C12, S1–S3, S8): 2 s `sd_bus_set_method_call_timeout`, `MAX_PENDING_STATUS=16`, single open `SetSettings` prompt, 60 s `Check` cooldown, at most one `"check"` entry in history, session re-check (`Active`, `Remote`, `Class=="user"`, `User` UID) after polkit, root-only `ScheduledTick` invoked by `wex-update-auto.service` (all four modes tested with a movable clock), UPower `OnBattery` on `/org/freedesktop/UPower` + `Percentage` on `DisplayDevice`, separate `settings` file (defaults to `mode=0` if corrupt), `MAX_FILE_BYTES=2 MB`, `MAX_CHILD_STDOUT=512 KB`, separate stdout/stderr pipes with blocking child ends, stall timeout reset on progress, `index_stale` from `last_check` (including `0`), `Download` `"nothing to do"` != ready, `JOB_STAGE_FOR_INSTALL`, `verify_state_parents`, polkit `allow_any=no`/`allow_inactive=no`, `NoNewPrivileges=yes`, `RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6 AF_NETLINK`, `StateDirectory`/`CacheDirectory`/`LogsDirectory`.
  - Proven by:
    - `scripts/test_update_service.py`: **12/12 PASS**
    - `scripts/test_update_service_r2.py`: **6/6 PASS** (`S1_S2`, `C12_settings_and_stale`, `C9_session_class_and_uid`, `C12_large_list_stdout`, `C12_download_nothing_to_do`, `C10_scheduled_tick`)

- **APT helper (`installer/update/wex-update-apt`)**
  - Round-2 fixes (C5, C6, C12, + real-boot `-f install` recovery): immutable `staged/` snapshot (`stage`, `verify-staged`, `install-staged`) with isolated `pkgcache.bin`/`srcpkgcache.bin`, `Installed-Size` in `list`, `preserve_installed_deb` before `drop_unusable_archives`, 10 s `run.lock` wait on `check`, `kept` SHA-256 registry, `refused` exact-version filter, and `apt-get check` -> `-f install --no-remove` recovery after an interrupted unpack leaves `wineexplorer-session` unpacked at the new version and `wineexplorer` `reinstreq half-installed`.
  - Proven by `scripts/test_updates_repo.py`: **24/24 OK**, plus real booted cases `user_check_after_stage`, `kill_unpacking_1`, `one_cut_repeat`, `rollback_and_refuse`.

- **Offline step (`installer/update/wex-update-offline` + units)**
  - Round-2 fixes (C1–C4, S4–S7, + real-boot journal/retry fixes): separate `install_attempts`/`finish_attempts` counters (bumped only before attempt), `OUR_CHECK_PACKAGES`-only health check (foreign broken packages/triggers ignored), `is_dpkg_lock_held` (`F_GETLK` + `flock`), refuse reboot when state write or `/system-update` unlink fails, `fsync_dir` after `/system-update` unlink, `fsync` `machine-setup-needed` before APT/dpkg, move `rollback-order` to `rollback-order.failed` before `dpkg -i`, `JobTimeoutSec=7200` + `JobTimeoutAction=reboot`, `TimeoutStartSec=300` on `wex-update-check.service`, `[Install]\nWantedBy=system-update.target` (disabled by default) on `wex-update-install.service`.
  - Real-boot fixes committed on top of round 2:
    - `7bd14dcd`: merge uncommitted `/var/lib/dpkg/updates/*` journal entries in `parse_dpkg_status()` so mid-unpack power cuts are caught before LightDM starts; retry `cmd_finish()` once in `cmd_check()` while `finish_attempts < MAX_ATTEMPTS` before failing to `rescue.target`.
    - `30f2bcd7`: run `-f install --no-remove` in `wex-update-apt cmd_install()` when `apt-get check` reports broken dependencies after an interrupted unpack.
  - Proven by:
    - `scripts/test_update_offline.py`: **9/9 PASS**
    - `scripts/test_update_offline_r2.py`: **7/7 PASS** (`C1`, `C2`, `C3`, `C4`, `S7`, `C1_JOURNAL`, `C4_RETRY`)

- **D-Bus `.service` activation vs `"disabled"` unit**
  - `installer/dbus/org.wineexplorer.Update1.service` contains `SystemdService=wex-update.service`. Because D-Bus invokes systemd directly on activation, a `disabled` (or static, no `[Install]`) unit **still starts on the first D-Bus call** if that `.service` file is present in `/usr/share/dbus-1/system-services/`.
  - To keep the service genuinely off until the reviewed release batch enables it, packaging must either **omit `org.wineexplorer.Update1.service` from `/usr/share/dbus-1/system-services/`** (or ship it outside D-Bus's activation directory), or **mask `wex-update.service`**, or gate activation behind a `systemctl enable` alias (`Alias=dbus-org.wineexplorer.Update1.service`). In this branch no package install script enables or activates any U2 unit or drop-in by default.

- **Locked root account on `rescue.target`**
  - Documented in `docs/UPDATES_DESIGN.md` section 5: `sulogin` offers no way out without a root password or network, along with the proposed dedicated recovery screen ("Go back to the version before") without building it in U2.

## Real booted 21-case suite (`scripts/lab/updates-u2.sh`, `systemd-nspawn --boot`)

All 21 cases booted a fresh clone of the disposable Debian trixie rootfs (`/root/u2/base-rootfs`) via `systemd-nspawn --register=no --keep-unit --boot --private-network --console=pipe --quiet` with throwaway keys via `scripts/release/wex-repo.py`. `V1 = 11.19+wex20261225000001-1`, `V2 = 11.19+wex20261225000002-1`, `V3 = 11.19+wex20261225000003-1`. **21/21 passed**, all 5 kill points confirmed `cut_seen=1`, zero mixed logon screens, zero reboot loops:

| # | Case | Expected | `wineexplorer` | `wineexplorer-session` | `wexcomp` | `dpkg --audit` | Logon | Recovery | Boots | `/system-update` | Notes / Proof |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | `normal_update` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `setup=1` |
| 2 | `kill_verifying` | v1, logon, clean | V1 | V1 | V1 | clean | yes | no | 2 | gone | `cut_seen=1` |
| 3 | `kill_unpacking_1` | same ver or recovery | V2 | V2 | V2 | clean | yes | no | 4 | gone | `cut_seen=1` (recovered via dpkg journal + `-f install`) |
| 4 | `kill_unpacking_2` | same ver or recovery | V2 | V2 | V2 | clean | yes | no | 2 | gone | `cut_seen=1` |
| 5 | `kill_postinst` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `cut_seen=1` |
| 6 | `kill_finish` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 3 | gone | `cut_seen=1`, `setup=2` |
| 7 | `disk_full` | v1, logon, `disk_full` | V1 | V1 | V1 | clean | yes | no | 2 | gone | `err=disk_full` |
| 8 | `failing_postinst` | recovery, no logon | V2 | V2 | V2 | half-configured | no | yes | 4 | gone | `postinst_failed` |
| 9 | `unattended_upgrades` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `lock_held_4s` |
| 10 | `phased_zero` | v1, logon, clean | V1 | V1 | V1 | clean | yes | no | 2 | gone | `phasing=0%` |
| 11 | `three_weeks_off` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `expired_21d_installed` |
| 12 | `tampered_cache` | v1, logon, clean | V1 | V1 | V1 | clean | yes | no | 2 | gone | `tampered_deb_refused` |
| 13 | `bad_signature` | v1, logon, clean | V1 | V1 | V1 | clean | yes | no | 2 | gone | `bad_sig_refused` |
| 14 | `failed_machine_step_once` | v2, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `setup_count=2` (retried once in `check`) |
| 15 | `failed_machine_step_twice` | recovery, no logon | V2 | V2 | V2 | clean | no | yes | 2 | gone | `setup_count=2` (stopped after 2 attempts) |
| 16 | `foreign_sysupdate` | v1, link kept | V1 | V1 | V1 | clean | no | no | 1 | present | `foreign_saw=/var/lib/other-updater` |
| 17 | `rollback_and_refuse` | v1, refused v2, logon | V1 | V1 | V1 | clean | yes | no | 4 | gone | `refused_v2=yes`, `list` returned `"state": "none"` |
| 18 | `one_cut_repeat` | v2, logon, no recovery | V2 | V2 | V2 | clean | yes | no | 4 | gone | `cut_seen=1` (C1) |
| 19 | `foreign_half_configured` | v1, logon, 1 boot | V1 | V1 | V1 | foreign warning only | yes | no | 1 | gone | `foreign_broken_ignored` (C2) |
| 20 | `state_unwritable_no_loop` | no loop, 1 boot, recovery | V1 | V1 | V1 | half-configured (ours) | no | yes | 1 | gone | `eis_dir_blocked_reboot` (C3) |
| 21 | `user_check_after_stage` | v2 promised, logon, clean | V2 | V2 | V2 | clean | yes | no | 2 | gone | `live_replaced_with_v3` (C6) |

- **Windows suite (`scripts/updates-window-check.sh`)**
  - Re-run with the final sources (`W=/root/deskio/tree/build/wow64`): **32 passed, 0 failed** (64-bit all cases, 32-bit start, `en-US`/`de-DE`, real notification area shield/balloon/60s hang, unload probes 64/32, dirty edit survival, action sentences, sender match rule).

## Honest list of what was NOT tested

- **Real installed hardware / VMs with BIOS and UEFI firmware** (real hives, descriptors, and elevation values after offline update).
- **Real Vintner Boot try counters and `vintner-update-boot.service`** (`vintner` binary is absent in the disposable container rootfs).
- **Kernel update in the same restart** (no kernel/initramfs in the nspawn container).
- **Safe Mode holdback** and **`systemctl soft-reboot` offline-update generator**.
- **Old-release session on new-release user/machine data**.
- **Locked-root `rescue.target` user experience on a real booted VM** (lab overrides `rescue.service` to record the marker and power off rather than hanging on `sulogin`).
- **Nothing is enabled by default**: all new units, timer, D-Bus activation behavior, and the LightDM drop-in remain off until the reviewed release batch enables them.
