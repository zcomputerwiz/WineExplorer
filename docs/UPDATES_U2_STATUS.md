<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Stage U2: state (`copilot/updates-service`)

Work orders: `work-orders/updates-u2-service.md`, `-2.md`, `-3.md`. How it works: `docs/UPDATES_DESIGN.md` sections 5 and 8. This page says what was tried, and what was not.

**Everything is off.** No package installs the units, the drop-ins, `wex-update-offline`, `wex-update-end`, the service or its bus file yet; `installer/package-wine.sh` has only the APT part of U1. The batch that takes U2 up has to add them:

- `installer/update/wex-update-offline`, `wex-update-end` to `/usr/lib/wineexplorer/update/` (0755), `wex-updated` to `/usr/local/libexec/wineexplorer/`;
- the units `wex-update{,-install,-packages,-finish,-check,-failed,-auto}.service` and `wex-update-auto.timer`;
- the drop-ins: `lightdm-wex-update-check.conf` for `lightdm.service`, `session0-wex-update-packages.conf` for `wex-session0.service` **and** `wex-session0-services.service`. With a drop-in its unit is in use, so they come together with the units;
- enabled: `wex-update-install.service` (it has an `[Install]` section), a link for `wex-update-finish.service` in `multi-user.target.wants`, the timer;
- the bus policy and polkit's file. With `org.wineexplorer.Update1.service` in D-Bus's folder a call starts the service even when its unit is "disabled": as long as it has to stay off, that file must not be installed, or the unit has to be masked.

## Tests

| Test | Result |
|---|---|
| `scripts/test_update_offline.py` (what is judged and counted, with the real `dpkg-query`) | 29 of 29 |
| `scripts/test_update_service.py`, `_r2.py`, `_r3.py` (private bus) | all pass; the 7 of `_r3` fail on 42160e4b |
| `scripts/test_updates_repo.py` | 24 of 24 |
| `scripts/test_safemode.py` (with the failure screen) | 180 of 180 |
| `scripts/updates-window-check.sh` | 33 of 33 (before the line about "taken back" was added; that one ran by itself, next row) |
| `scripts/updates-idle-check.sh` (the shell leaves an ended service alone; "taken back" is said) | 1 start in 45 s; 9 with the client of 42160e4b |
| `scripts/lab/updates-u2.py` | 39 of 39; 25 of the 39 that were also run on 42160e4b fail there |

## The cases with real starts

`scripts/lab/updates-u2.py`: a Debian trixie system in which systemd really starts (`systemd-nspawn --boot`), a new copy for each case, six starts at most (more is a loop). V1 is installed with `dpkg` as Setup does it, so there is no version before. V2 and V3 are installed by the product, so there is one.
"Session 0" is the real unit with a stand-in program that writes down the versions it finds, compared with the journal; "never" means that it was not started in the whole case. The machine's step fails when it is called without session 0. The screen is driven through the console.

| # | Case | Expected | Packages | Logon | Screen | Starts | Session 0 (start: version) | Machine's step | Result | On 42160e4b |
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

`dpkg --audit` is clean everywhere except where the case leaves something broken on purpose (8, 19, 20, 23b, 25, 26, 29a, 29c).

## Not tested

- A real installed machine, with BIOS and with UEFI: real hives, descriptors, the elevation value; the real `setup-machine-root.sh`, which can take longer than the 15 minutes it has now on a very slow disk; Plymouth and tty1 (the lab has a console and no virtual terminals).
- Vintner Boot: its tries, `vintner-update-boot.service`, the recovery console, a kernel in the same restart. The going back of Vintner's packages was tried with a stand-in only.
- Safe Mode with a broken update, `systemctl soft-reboot`, the old release on data of the new one.
- A power cut is SIGKILL for the whole system: what the kernel had not yet written to the disk is not lost in it.
- polkit in the container (the service's own tests have a stand-in).

## Known and open

- A foreign package that is broken *before* the download keeps APT from making a plan, so nothing is offered; ours are only installed past it once they are staged.
- The first update after an installation from the ISO cannot be taken back; the proposal is in the design, section 8.
