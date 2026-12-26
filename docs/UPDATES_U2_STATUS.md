<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Stage U2: state (`copilot/updates-service`)

Work orders: `work-orders/updates-u2-service.md`, `-2.md`, `-3.md`. How it works: `docs/UPDATES_DESIGN.md` sections 5 and 8. This page says what was tried, and what was not.

**Everything is off.** `installer/package-wine.sh` installs only the APT part of U1; none of what follows is in a package yet.

## What the package has to install

All of it belongs to `wineexplorer-session`, in one batch: the drop-ins are what switches the checks on, and with a drop-in but without its unit session 0 and LightDM do not start.

| From | To | Mode |
|---|---|---|
| `installer/update/wex-update-apt` | `/usr/lib/wineexplorer/update/wex-update-apt` (there already) | 0755 |
| `installer/update/wex-update-offline`, `wex-update-end` | `/usr/lib/wineexplorer/update/` | 0755 |
| `tools/wex-updated/wex-updated.c`, built as `wex-accountsd` is, with `-lsystemd` and **without** `-DWEX_UPDATED_LAB_TEST` | `/usr/local/libexec/wineexplorer/wex-updated` | 0755 |
| `scripts/wex-advanced-options.py` | `/usr/local/sbin/wex-advanced-options` (there already; the version with `--update-failed`) | 0755 |
| Units: `wex-update.service`, `wex-update-install.service`, `wex-update-packages.service`, `wex-update-finish.service`, `wex-update-check.service`, `wex-update-failed.service`, `wex-update-auto.service`, `wex-update-auto.timer` | `/lib/systemd/system/` | 0644 |
| `installer/systemd/dropins/session0-wex-update-packages.conf`, **twice** | `/lib/systemd/system/wex-session0.service.d/wex-update-packages.conf` and `/lib/systemd/system/wex-session0-services.service.d/wex-update-packages.conf` | 0644 |
| `installer/systemd/dropins/lightdm-wex-update-check.conf` | `/lib/systemd/system/lightdm.service.d/wex-update-check.conf` | 0644 |
| `installer/dbus/org.wineexplorer.Update1.conf` (the bus policy) | `/usr/share/dbus-1/system.d/` | 0644 |
| `installer/dbus/org.wineexplorer.Update1.service` | `/usr/share/dbus-1/system-services/` | 0644 |
| `installer/polkit/org.wineexplorer.update1.policy` (one action, `org.wineexplorer.update1.configure`; no rules file) | `/usr/share/polkit-1/actions/` | 0644 |

- **Folders:** `/var/lib/wineexplorer` and everything above and below `update/` has to be root's and not writable for others, or `wex-updated` and `wex-update-apt` refuse to work. The rest they make themselves.
- **To enable in `postinst`:** `wex-update-install.service` (wanted by `system-update.target`) and `wex-update-auto.timer`. `wex-update-finish.service` has no `[Install]` section yet: it needs `WantedBy=multi-user.target` and to be enabled, or a link in `/lib/systemd/system/multi-user.target.wants/`. Without it an update still ends well, because the check does the
  machine's step, but with one attempt in each start instead of two. The others are never enabled: they are required by the drop-ins, started by D-Bus, by the timer or by a failure.
- **Dependencies:** `libsystemd0` for `wex-updated`. `python3`, `sqv` (through `apt`) and `dpkg` are there.
- **Lists that name the package's files:** `installer/tests/safe-mode.sh` (from line 297), the check of the ISO, `scripts/lab/test-map.txt`.
- **To keep one part off:** with `org.wineexplorer.Update1.service` in D-Bus's folder a call starts the service even when its unit is "disabled". As long as it has to stay off, leave that file out or mask the unit. Mode 0 ("Off") of the settings only stops the automatic part.
- **The first update that brings all this** is still an ordinary installation on a running system: its `postinst` restarts session 0, whose new drop-in starts `wex-update-packages.service` for the first time in the middle of dpkg's work. The program knows this (session 0's folder is there and dpkg's lock is held) and lets it pass. To be seen in the first batch.

## Tests on installed machines, with BIOS and with UEFI

Nothing of this has been done. Each row runs once for each firmware, on a new overlay of an installed disk (`qemu-img create -b`), with two more real batches of packages, B and C, signed with test keys, so that a version before exists: B is installed through the update service first, C is the update of the row.

**Preparation, the same for all**
- The repository is accepted only over TLS or on the loopback address. So it lies in the guest (`vmtest.py put`) behind `python3 -m http.server --bind 127.0.0.1`; `/etc/wineexplorer/update/source.conf` names it, and the test keyring takes the place of ours.
- To see the update boot from outside, a drop-in for the test only sends it to the serial port: `wex-update-install.service.d/test.conf` with `StandardOutput=tty` and `TTYPath=/dev/ttyS0`. A script on the host reads `serial.sock` and acts on a line. That this works in the update boot has to be tried first.
- **The power cut:** `kill -9` for the QEMU process of that disk, at the line plus a random part of a second. `vmtest.py` opens the disk with `cache=none`, so what the guest had not flushed is lost, as with a real cut; the lab with containers cannot show that. Three cuts for each row, at different moments.
- The update is ordered as the window does it: `busctl call org.wineexplorer.Update1 /org/wineexplorer/Update1 org.wineexplorer.Update1 InstallAtRestart s restart` as root, then `systemctl reboot`.

**Afterwards, for each row:** `dpkg --audit`; the versions of our packages; `offline-record`, `history` and `state` in `/var/lib/wineexplorer/update`; the journal of all starts (session 0 never on two versions; how many starts); `/system-update` gone; `wex-session0` active and `system.reg` readable by its account; the elevation value and the rights of `wex-sysrun` as
`update-install.sh` checks them; a logon at the Welcome screen and a program started; `vintner status --json` before and after: the generation still good, `failed_attempts` not higher than the ordinary starts that did not come to the logon screen, no try used up by the update boot.

| # | What | How it is brought about | What has to be seen |
|---|---|---|---|
| 1 | No fault | B, then C | Two starts for each; the message with "2 of 3" on the screen through Plymouth and without it; the machine's step once; how long the real step takes on this machine (the limit is 15 minutes) |
| 2 | Cut during dpkg | At `Unpacking wineexplorer` plus 0 to 20 s (the package is 2.2 GB unpacked), at `Setting up wineexplorer`, and at `Setting up vintner-core` with a new Vintner in the set | The next start does not start session 0, restarts into the update boot, ends on C; with `vintner-core` cut, boot storage can still be started from (UEFI: the files on the ESP; BIOS: the loader's) |
| 3 | Cut between the two attempts | A C whose `wineexplorer-session` fails in `postinst` the first time (a counter in a file); cut at `installing, attempt 1` | One attempt is left: the next update boot makes one, not two. With a C that always fails: back on B |
| 4 | Cut while going back | A C that always fails; cut at `Going back to the version before` plus 0 to 20 s | Going back goes on, C is never tried again and is in `refused`; ends on B at the Welcome screen, whose shield says once that the update was removed |
| 5 | Cut during the machine's step | After the update boot, in the ordinary start: at `Starting wex-update-finish` (the kernel's `console=ttyS0` and `systemd.show_status=1` for this row) plus 1, 10 and 40 s | The step runs again from the start and succeeds; the registry of the machine is whole (B361); not taken back by itself, because session 0 has run |
| 6 | Full disk | a) before the restart: `fallocate` until less than the need is left; b) after `InstallAtRestart`, in the shutdown; c) at `2 of 3`, by a unit in `system-update.target.wants` | a) the call is refused with `disk_full`; b) nothing is installed, B starts, `disk_full` in the window; c) dpkg fails, then B again, or the screen if nothing can be written: never a loop, and the screen's "Start without WineExplorer" leads to a logon where space can be freed |
| 7 | `/system-update` cannot be removed | a) after `InstallAtRestart`: `chattr +i /`; b) the root read-only: `ro` in `/etc/fstab` and on the command line | a) one start, the failure screen on tty1 with Plymouth gone, keys work, no restart; "Start WineExplorer without the update" reaches the Welcome screen; after `chattr -i /` "Try again" installs C. b) the screen too, and it can be left |
| 8 | Turn off instead of restart | a) in the window: Install, then "Shut down"; b) `InstallAtRestart s off`, then `systemctl reboot`, with a C that always fails; c) the power button (`system_powerdown`) at `2 of 3` | a) the computer starts into the update first and is off afterwards: the QEMU process ends; the next start is an ordinary one with C. b) off as well, then B. c) it goes off and does not restart; the next start mends what was cut off |
| 9 | The failure screen's choices | An installed computer without a version before, and a C that always fails | Each choice with the real keyboard on tty1; root's account locked, as Setup leaves it; ssh and the network stay up |
| 10 | Safe Mode | F8 at the start after the update boot; with the machine's step still to do, and with broken packages | The step is done, then the logon; with broken packages the screen, not a half started session 0 |
| 11 | The clock | `VMTEST_QEMU_EXTRA="-rtc base=1970-01-02"`, and a year ahead | C is installed in both |
| 12 | Vintner's tries | An update boot in a generation that is not good yet; two power cuts in a row in it | The generation does not fall back because of the update boots |
| 13 | The first batch that brings U2 | `update-in-use.sh` with its packages on a machine without U2 | Session 0 comes back while dpkg runs; the drop-ins do not hold it back |

## Tests

| Test | Result |
|---|---|
| `scripts/test_update_offline.py` (what is judged and counted, with the real `dpkg-query`) | 35 of 35 |
| `scripts/test_update_service.py`, `_r2.py`, `_r3.py` (private bus) | all pass; the 7 of `_r3` fail on 42160e4b |
| `scripts/test_updates_repo.py` | 24 of 24 |
| `scripts/test_safemode.py` (with the failure screen) | 180 of 180 |
| `scripts/updates-window-check.sh` | 34 of 34 |
| `scripts/updates-idle-check.sh` (the shell leaves an ended service alone; "taken back" is said) | 1 start in 45 s; 9 with the client of 42160e4b |
| `scripts/lab/updates-u2.py` | 47 of 47; 25 of the 39 that were also run on 42160e4b fail there; of the 8 new ones of the last round 7 were run on 8408bc9d, and 5 fail there |

## The cases with real starts

`scripts/lab/updates-u2.py`: a Debian trixie system in which systemd really starts (`systemd-nspawn --boot`), a new copy for each case, six starts at most (more is a loop). V1 is installed with `dpkg` as Setup does it, so there is no version before. V2 and V3 are installed by the product, so there is one.
"Session 0" is the real unit with a stand-in program that writes down the versions it finds, compared with the journal; "never" means that it was not started in the whole case. The machine's step fails when it is called without session 0. The screen is driven through the console.

| # | Case | Expected | Packages | Logon | Screen | Starts | Session 0 (start: version) | Machine's step | Result | Before (42160e4b) |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | `normal_update` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | passes |
| 2 | `kill_verifying` | V2 (nothing changed), logon | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 3 | `kill_unpacking_1` | V2, logon; session 0 not before | V2 | yes | no | 4 | 4: V2 | 1 | PASS | fails: s0: V1/V2/V1 V2 |
| 4 | `kill_unpacking_2` | V2, logon | V2 | yes | no | 2 | 2: V2 | 1 | PASS | fails: setup: 3 |
| 5 | `kill_postinst` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | fails: setup: 2 |
| 6 | `kill_finish` | V3, logon | V3 | yes | no | 3 | 2: V3, 3: V3 | 2 | PASS | passes |
| 7 | `disk_full` | V2, logon, `disk_full` | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 8 | `failing_postinst` | no version before: screen, session 0 never | V2 | no | yes | 2 | never | 0 | PASS | fails: starts: 4; s0: V2 |
| 9 | `unattended_upgrades` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | passes |
| 10 | `phased_zero` | V2, no update boot | V2 | yes | no | 2 | 1: V2, 2: V2 | 0 | PASS | fails: core: V3/V3/V3; starts: 3; s0: V2 V3; a stopped version was accepted |
| 11 | `three_weeks_off` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | passes |
| 12 | `tampered_cache` | V2, logon | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 13 | `bad_signature` | V2, logon | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 14 | `failed_machine_step_once` | V3, logon | V3 | yes | no | 2 | 2: V3 | 2 | PASS | passes |
| 15 | `failed_machine_step_twice` | screen | V3 | no | yes | 2 | 2: V3 | 2 | PASS | passes |
| 15b | `step_without_finish_unit` | Safe Mode's order: V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | (8408bc9d) fails: logon: False; screen: True; s0: ; setup: 0; the machine's step was called without session 0 |
| 16 | `foreign_sysupdate` | its link left alone | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 17 | `rollback_and_refuse` | V2; V3 refused, V4 offered | V2 | yes | no | 2 | 2: V2 | 1 | PASS | fails: error: ; the machine's step was called without session 0; V3 is offered again |
| 18 | `one_cut_repeat` | V3, logon | V3 | yes | no | 4 | 4: V3 | 1 | PASS | fails: s0: V2/V3/V2 V3 |
| 18b | `two_cuts` | two cuts: back to V2 | V2 | yes | no | 6 | 6: V2 | 1 | PASS | fails: core: V2/V3/V2; logon: False; screen: True; s0: V2/V3/V2; error: |
| 19 | `foreign_half_configured` | logon, no restart | V2 | yes | no | 1 | 1: V2 | 0 | PASS | passes |
| 20 | `state_unwritable_no_loop` | screen, no restart | V2 | no | yes | 1 | never | 0 | PASS | fails: s0: V2 |
| 21 | `user_check_after_stage` | V3 as promised | V3 | yes | no | 2 | 2: V3 | 1 | PASS | passes |
| 22 | `cut_while_going_back` | V2, V3 refused | V2 | yes | no | 4 | 4: V2 | 1 | PASS | fails: core: V3/V3/V3; logon: False; screen: True; s0: V3/V2/V2 V3; error: internal; V3 is not refused |
| 23 | `vintner_fails` | all back to V2, no loop | V2 | yes | no | 2 | 2: V2 | 1 | PASS | fails: core: V3/V3/V3; logon: False; starts: 6; s0: V3; link: ours; error: internal; vintner: 0.3.0; LOOP |
| 23b | `vintner_fails_no_version_before` | no version before: V2, logon, no loop | V2 | yes | no | 3 | 2: V2, 3: V2 | 1 | PASS | fails: logon: False; starts: 7; LOOP |
| 24 | `held` | logon, no restart | V2 | yes | no | 1 | 1: V2 | 0 | PASS | fails: logon: False; starts: 6; LOOP |
| 25 | `foreign_unmet_dependency` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | fails: core: V2/V2/V2; s0: V2 |
| 26 | `foreign_reinstreq` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | fails: core: V2/V2/V2; s0: V2 |
| 27 | `keyring_in_the_set` | V3 and keyring and vintner-core | V3 | yes | no | 4 | 4: V3 | 1 | PASS | fails: s0: V2/V3/V2 V3 |
| 27b | `keyring_after_a_repair` | V3 and the keyring | V3 | yes | no | 2 | 2: V3 | 1 | PASS | fails: the keyring was forgotten |
| 28 | `always_failing_postinst` | V2 at the logon screen in one update boot | V2 | yes | no | 2 | 2: V2 | 1 | PASS | fails: core: V3/V3/V3; logon: False; screen: True; starts: 4; s0: V3; error: internal |
| 29a | `screen_try_again` | one attempt more, screen again | V2 | no | yes | 4 | never | 0 | PASS | fails: s0: V2; install_attempts=None |
| 29b | `screen_try_again_helps` | V2, logon | V2 | yes | yes | 4 | 4: V2 | 1 | PASS | fails: screen: False; setup: 2 |
| 29c | `screen_console` | logon on tty1, sudo | V2 | no | yes | 2 | never | 0 | PASS | fails: screen: False; s0: V2; link: ours; no logon |
| 29d | `screen_go_back` | V2, logon, in the history | V2 | yes | yes | 4 | 2: V3, 4: V2 | 3 | PASS | fails: core: V3/V3/V3; s0: V3; error: ; no word about the settings; not in the history |
| 30 | `restart_now` | V3, logon | V3 | yes | no | 3 | 1: V2, 3: V3 | 1 | PASS | fails: core: V2/V2/V2; s0: V2 |
| 31 | `link_stays` | screen, no restart | V2 | no | yes | 1 | never | 0 | PASS | fails: screen: False; starts: 6; LOOP |
| 31b | `link_stays_start_anyway` | logon with V2, no restart | V2 | yes | yes | 1 | 1: V2 | 0 | PASS | fails: logon: False; screen: False; starts: 6; s0: ; LOOP |
| 31c | `crash_in_the_update_boot` | killed in the update boot: V2, logon | V2 | yes | no | 2 | 2: V2 | 0 | PASS | passes |
| 32 | `newer_by_hand` | V3 by hand runs, V4 by hand cut off: screen, never V2 | V3/V4/V4 | yes | yes | 3 | 1: V2, 1: V3, 2: V3 | 2 | PASS | (8408bc9d) fails: screen: False; starts: 5; s0: V2 V3 V2; audit: clean; V2 was installed over V3 |
| 32b | `finished_set_repairs` | own package damaged: mended with V2 | V2 | yes | no | 3 | 3: V2 | 1 | PASS | (8408bc9d) passes |
| 33 | `clock_at_1970` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | (8408bc9d) fails: core: V2/V2/V2; s0: V2; setup: 0 |
| 33b | `clock_a_year_ahead` | V3, logon | V3 | yes | no | 2 | 2: V3 | 1 | PASS | (8408bc9d) passes |
| 33c | `clock_at_1970_and_another_index` | another index: refused, V2, logon | V2 | yes | no | 2 | 2: V2 | 0 | PASS | (8408bc9d) not run |
| 34 | `install_and_turn_off` | off after the update; V3 at the next start | V3 | yes | no | 3 | 1: V2, 3: V3 | 1 | PASS | (8408bc9d) fails: starts: 4; not off after the update: restart, restart, off |
| 34b | `turned_off_while_installing` | turned off in the update boot: stays off; V2 | V2 | yes | no | 2 | 2: V2 | 0 | PASS | (8408bc9d) fails: it restarted |

`dpkg --audit` is clean everywhere except where the case leaves something broken on purpose (8, 19, 20, 23b, 25, 26, 29a, 29c, 32).

## Not tested

- A real installed machine, with BIOS and with UEFI: real hives, descriptors, the elevation value; the real `setup-machine-root.sh`, which can take longer than the 15 minutes it has now on a very slow disk; Plymouth and tty1 (the lab has a console and no virtual terminals).
- Vintner Boot: its tries, `vintner-update-boot.service`, the recovery console, a kernel in the same restart. The going back of Vintner's packages was tried with a stand-in only.
- Safe Mode with a broken update, `systemctl soft-reboot`, the old release on data of the new one.
- A power cut is SIGKILL for the whole system: what the kernel had not yet written to the disk is not lost in it.
- The wrong clock is a library in front of libc, because the clock belongs to the host; systemd kept the right one.
- polkit in the container (the service's own tests have a stand-in).

## Known and open

- A foreign package that is broken *before* the download keeps APT from making a plan, so nothing is offered; ours are only installed past it once they are staged.
- The first update after an installation cannot be taken back. To be decided before U5: design, section 10, point 5.
- An update that waits is not installed when the computer is only turned off in the Start menu: it comes at the next power-on, before the logon screen, and with "off" chosen the computer would turn itself off after it. The Start menu's own "Install updates and turn off" (design, section 6) does not exist yet; it has to restart, as the window does now. The shield's
  sentence "will be installed the next time you shut down" is wrong until then.
- After a newer version was installed by hand and cut off, "Go back" on the failure screen offers what `previous/` has, the version before the last *update*, and not that update's own set in `staged/`, which would be nearer.
