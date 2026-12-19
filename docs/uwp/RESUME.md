<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# UWP track: where to resume (written 2026-11-13, updated 2026-11-14)

**State on 2026-12-14:** the status table in README.md is current; the Windows App SDK (Notepad) work is in
HANDOFF_NOTEPAD.md. The sections below are the state of 2026-11-14 and are kept for their commands and traps. App
services are done (APP_SERVICES.md, phases 0 to 5 and the accept step; phase 4 shipped in batch 1228, phase 5 and the accept step go in batches 1229 and 1230); the
consent window for packages and the server-side compatibility gate are done. Next: the Store (lab copy) on the finished
app services (APP_SERVICES.md phase 6, STORE_APP.md). Not started: the storage gaps listed under Next steps, the
Copilot MSI and Office.

Read this first when the UWP work is picked up again. The status table is in `README.md` of this folder; the measured
behaviour is in `tests/uwp/u1_1/README.md` and `tests/uwp/u1_3/README.md`.

**Windows App SDK / Notepad (2026-11-24):** the current state, branches, lab configuration (candidate u13, the lab-only
fail-fast bypass), tooling and open work are in [HANDOFF_NOTEPAD.md](HANDOFF_NOTEPAD.md); findings and their basis in
[WINAPPSDK.md](WINAPPSDK.md).

## Where everything is

| What | Where | Commit |
|---|---|---|
| Wine code | repository `zcomputerwiz/wine`, branch `codex/uwp-runtime`; worktree `C:/Users/Owner/.codex/worktrees/uwp-runtime/wine` | fe9776eb |
| Wine integration branch | `development` (all UWP code) | fe9776eb |
| WineExplorer UWP branch | `claude/uwp`, worktree `D:/DeepThought/Projects/WineExplorer-uwp` (probes and docs since 2026-11-14; `master` gets it by an agreed merge) | this commit |
| Probes, runners, docs | this repository, `master`: `tests/uwp`, `docs/uwp`, `docs/STOCK_CHANGES.md` | this commit |
| Lab helper scripts | `tests/uwp/lab-helpers` (copies of the session's scratch scripts) | this commit |

Nothing is uncommitted and no job is running on the guest.

## Done, and how it was tested

U1.0 to U1.5 (package identity and activation, view lifecycle, presentation and input, package information, package
dependencies, `ApplicationData`, storage files with `FileIO`, `PathIO`, file streams, `DataReader`, `DataWriter`).

Each was measured on Windows 11 with `tests/uwp/u1_1/view.exe` (signed package, one application per mode) and the
`expected-*.txt` lists were written from that. The same binaries were then run on Wine x64 and x86 in the owned U1
guest, candidate `u11-2`:

* `guest-u11-present.sh u11-2 RUN`: all probe modes, with a display (Xvfb, 3D) and without. Last run `u15-run4`: pass,
  storage 87 checks.
* `guest-all.sh u11-2 TAG` and `guest-final.sh u11-2 TAG`: Wine tests of `windows.storage` (599), kernel32 `version`
  (541), `windows.ui` (12, 82), `twinapi.appcore` (73), the U1.0 fixture with 14 context negatives, the installer
  suites (63, 59). Last tag `u15c`: pass. The `rpcrt4` `server` test has two `np_basic` failures that are older than
  this work.
* `guest-wintypes.sh u11-2 RUN`: `wintypes` (1252) and `windows.storage.applicationdata` (12). Last run `wt-1`: pass.

The candidate was built from ee46bbaf plus the stream commit; it does not contain 0e5f4da1 (advapi32, another
session), which is under the stream commit on `development`. Different DLLs, but not built together by me.

## Next steps, in order

1. **Done 2026-11-14:** package resources (U1.6), 43 checks on Windows and Wine (`ViewResources`).
2. **Done 2026-11-14:** suspend and resume (U1.1c), 25 checks on Windows and Wine (`ViewSuspend`, `plm.exe`).
3. **Done:** installer signature check (so that Store-signed packages install), server-side compatibility gate,
   app services (2026-12-14). Next: the Store (lab copy) on them.
4. Smaller gaps: none left in storage. Done: pickers (2026-12-15, Wine `claude/storage-pickers`); `KnownFolders`; `MapChanged` events of the settings
   (2026-12-15, Wine `claude/appdata-mapchanged`); `IStorageItem2` (`GetParentAsync`, `IsEqual`) and the publisher
   cache folders (2026-12-15, Wine `claude/storage-item2`); file, folder and item queries without an indexer
   (2026-12-15, Wine `claude/storage-queries`); thumbnails (2026-12-15, Wine `claude/storage-thumbnails`).
5. `Windows.UI.Xaml`: `PLAN_XAML.md`. Runs on XamlShim; parity work on the Calculator since 2026-12-15 (`tests/uwp/lab-helpers/calc-parity.c` captures the same steps on Windows and Wine).
6. After UWP: the Copilot MSI (`E:\CopilotStableEnterpriseX64.msi`), then the Office installers from `E:` (2013, 2016,
   2021, 2024; success is: installer completes, Word opens and saves a document; media and keys stay out of the
   repository).

## XAML work in flight (2026-12-19)

Uno (`D:\DeepThought\uno-xbg`, branches pushed) and WineExplorer (`claude/xaml-*`), one stack, each on the one before:

| Uno branch | head | WE branch | head | state |
|---|---|---|---|---|
| `wex/selection-events` | b10f5b7a | `claude/xaml-selection-events` | 5a2702ab | BXAML-14: GO, for the release after 0.3.19 |
| `wex/wrap-grid` | 9398303d | `claude/xaml-wrap-grid` | fd10c2a9 | BXAML-23: GO with C1-C3; all done (C2 numbers in the row) |
| `wex/gridview-tiles` | 075a9d90 | `claude/xaml-gridview-tiles` | fe5fa4b0 | BXAML-20: untested on Wine (pictures to compare) |
| `wex/start-focus` | 257b1277 | | | BXAML-24 |
| `wex/composition-target` | 749e9cc8 | `claude/xaml-probe-start` | see the branch | BXAML-24..28, 30, 31 (GO; BXAML-28 interim, R1, R2 done); BXAML-32 filed; probe 1.0.66.0 |

Left, in order: BXAML-20 pictures on Wine (the guest's pictures sit in a subfolder `rs-png.sh` does not read);
the focus state a dialog's element reports (Wine "by pointer") and a `Popup` at start against Windows 10, when the lab
VM records again (only while wexbuild is idle, on the Orchestrator's word: see the hangs below), with dialogpool;
Windows: dialogpool, biglistkeys1000, biglistwheel1000; BXAML-29 with the panels keeping the focused container (WinUI's rule, BXAML-28/32; RecycledFocus goes then); then the items listed under 0.3.19 in `PLAN_XAML.md`. 0.3.19 is tagged
only on the Orchestrator's word; BXAML-19 (group headers) starts after the tag. Scripts: `D:\WSL\g4b2-xfer\items` (`*-1217.*`; `bigrun-1217.ps1`
runs the big and focus sessions on the guest, `bigvm-1217.ps1` on Windows 10).

U1 guest: nothing running; runs left on purpose: `parity-tbr60`, `tbr75`, `tbr300` (and `claude/keep-graph-tbr288`);
build disk 31 GB free (a run takes about 1.7 GB: remove runs after each series). The lab VM Copilot-Win10-B is off.

Lab VM hang (2026-12-19, three times): Copilot-Win10-B stops when probe 1.0.58.0/1.0.59.0's session `bigtiles5000`
starts (a `GridView` of 5,000 tiles): the guest clock stops at the launch minute, two screenshots 20 s apart are
identical, the guest script writes nothing more. All the sessions before it run (focus sessions, `bigtiles1000`,
`biglist1000`). Each time it was powered off (`VBoxManage controlvm Copilot-Win10-B poweroff`) and started cold
again; no snapshot was restored. `D:\VirtualBox_VMs\Copilot-Win10-B\Logs\VBox.log` of the hung run has no guru
meditation or error before the requested power-off. VM: 6 GB, 4 CPUs, `vboxsvga`, 128 MB VRAM, 3D off, NEM (Hyper-V)
backend. Not looked into further: the 1,000-tile numbers are enough for BXAML-29. Also: a command typed into the Run
box after boot (`vmrun.ps1`) can be lost; `bigvm-1217.ps1` now retries until the guest script's progress file appears.

Later on 2026-12-19, without `bigtiles5000` (VirtualBox 7.2.20r175154): a fourth clock-stopped hang (Run box
frozen with the command half sent; host load 5 % before the run), one run whose every scancode failed ("Failed to
send a scancode"), then a good run. An offline snapshot was taken after it (`xaml-probe-good-20261219`, VM off);
`bigvm-1217.ps1` restores it before each session, logs the VirtualBox version and host load, and powers the VM
off at the end. The next run, from that snapshot, hung again: the clock stopped at boot plus about four minutes,
before the Run box took the command (host load 7 % at the start, 52 % at the end, while the guest ran). Reported to
the Orchestrator, who decides on a rebuild.

## Open decisions for the owner

* Next piece (2026-11-21): MRT/PRI (U1.6), suspend/resume (U1.1c) and the installer signature check (`SIGNATURE_CHECK.md`: `appxsip`, `wexappx`; two Wine branches wait for a merge) are done. Left then: the consent window for packages and the server-side compatibility gate (both done since), then the smaller storage gaps (thumbnails, file queries, `KnownFolders`, pickers, `GetParentAsync`). The XAML track runs on XamlShim 0.3.3 (Calculator flows pass); `tests/uwp/calculator/README.md` and `GAPS.md` are current.
* XAML (`PLAN_XAML.md`), decided by the owner 2026-12-15: the Calculator is the first target, the installed Store package may be the test oracle, a .NET dependency is acceptable if the native route stalls. The questions were: is the Calculator the first target and may the installed Store package be used as a test
  oracle; is a .NET dependency acceptable if the native route stalls; XAML before or after Copilot and Office.

## Things that expire or need care

* **Test certificates.** The Windows oracle runs sign with two throwaway certificates (subject
  `CN=WineExplorer U1 Oracle`, thumbprints 2ACF46FB... for x64 and 839622FF... for x86). They expire
  **2026-11-14 19:35**. After that `package.ps1` makes a new one, and the owner has to import its public
  `oracle.cer` into `Cert:\LocalMachine\TrustedPeople` once from an elevated PowerShell. The old ones stay installed
  until the owner asks to remove them.
* **Shared checkout.** `D:\DeepThought\Projects\WineExplorer` local `master` was lined up with `origin/master` on
  2026-11-14 (`git reset --keep`; the old head was a95f3581, the system tier commit 7e7a02a2 is on
  `claude/system-tier-elevation`). Its working tree still has uncommitted files that are not from the UWP track
  (four files under `docs/uwp` from the earlier Codex work, the `wine` and `wexcomp` submodule checkouts, untracked
  scratch files): leave them.
* **Coordination.** Announce every push to Wine `development` to the other sessions. Before a push to WineExplorer
  `master` that moves the `wine` gitlink or touches `scripts/`, `installer/`, `docs/TOOLING.md` or
  `docs/STOCK_CHANGES.md`, send them the commit and agree who pushes. `development` moved to 5ec3c009 on 2026-11-14 (the system tier session merged
  `claude/run-dialog`, `shell32` only, on top of the UWP work); `codex/uwp-runtime` has that merged (a146951f, not
  built on the guest yet). The gitlink of `master` still pins 3ea5d0cb; the system tier session will propose moving it.

## The owned guest

QEMU guest "U1", controller `scripts/lab/uwp/owned-lab.py` (run through WSL as root: `status`, `ssh`, `push`,
`restart`; `ssh` and `push` stop after 55 s, so start long jobs detached with `setsid nohup` and poll a file).
Workspace `/home/debian/uwp-u1-20261111`; my files in `claude/` there, logs in `claude/logs`.

* Candidate `build/candidates/u11-2`: `source` and `build` are the tree described above, `phase` is BUILT. Rebuild in
  place: `lab.sh delta NAME` (tar of the changed files of the worktree), then `guest-u1r2-build.sh u11-2 <tar>`, or
  `fastbuild15.sh <tar>` to compile only `windows.storage` and `wintypes`.
* Run directories left in the candidate (results, each with a Wine prefix): `u15-run2` to `u15-run4`, `ui-u15b`,
  `ui-u15c`, `regress-u15b`, `regress-u15c`, `u1-run-u15b`, `u1-run-u15c`, `install*-u15b`, `install*-u15c`, `wt-1`.
  They may be deleted when space is needed: the build disk (`/dev/vdb`, 157 G) fills with such prefixes; it was at
  70 % when this was written, and a full disk makes the suites fail with "No space left on device".
* The other candidates (`merged-a524eaf3`, `r0a-1`, `r0b-1`, `r4-1`, `r4-clean-1`) are from the earlier Codex work;
  `merged-a524eaf3` is the origin that `guest-u1r2-build.sh` copies from.
* Fixture on the guest: `claude/u11fix`, pushed by `u11-fixture.sh` from the built probes of this repository.

## Traps found on the way

* The interface names of the WinRT headers are macros (`IAsyncOperation_StorageFile` and the like). Passing one
  through a wrapper macro before `##` pasting expands it and breaks the member names.
* Bash heredocs in the tool shell break on C text with quotes or backticks and collapse backslashes: write such text
  with an editor tool or a patch script file.
* `git fetch origin` in the Wine worktree does not move `origin/development` reliably: use `git ls-remote origin` or
  `git fetch origin development`.
* widl crashes on winmd generation when `include/windows.storage.idl` gets a class built on a collection: define such
  classes in the DLL's own `classes.idl`.
* A folder object must not keep its directory open: Wine removes a directory only when the last handle closes.
* The tool shell cannot send mouse or keyboard input to the Windows desktop: modes that need input are run by the
  owner (`run-present.ps1 -Manual`).
