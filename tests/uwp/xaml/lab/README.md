<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# XAML lab scripts

These scripts build XamlShim with a patched Uno.UI.dll and run the XAML probe (`../cx-probe`) on the U1 guest.
They decide whether a run counts. The runs use working copies in `D:\WSL\g4b2-xfer` (host scripts in `items\`). This
folder holds the reviewed copies.

After changing a working copy, run `sync-lab.ps1`, review the diff and commit. `sync-lab.ps1 -Check` exits 1 when a
working copy differs or is missing. `sync-lab.ps1 -Restore` puts these files back in the working locations. The
comparison ignores CR, because a checkout gives `.ps1` files CRLF and the working copies are LF.

## Where things go

`host/lab-common-1217.ps1` is dot-sourced by the other host scripts. It sets these locations:

- `WEX_LAB_SCRATCH` (default `D:\WSL\g4b2-xfer\lab-scratch`) holds the build outputs: the shim publishes, the
  self-test results, and the released base zip `xamlshim-0.3.14-win-x64.zip`. The base zip is a binary input and is
  not versioned. The scripts refuse a scratch folder inside a git repository.
- `WEX_LAB_UNO_UI_CACHE` (default `D:\WSL\g4b2-xfer\lab-uno-ui-cache`) is the lab's own Uno.UI.dll cache. The lab
  never writes to or deletes from the shared component cache, which the ISO and XamlShim release builds read.

## Run chain

- `host/cycle-1217.ps1 [-Message FILE] -Big N` handles one Uno.UI patch at the Uno worktree's HEAD.
  - With `-Message FILE` it commits and pushes the patch, and stops if either fails.
  - It builds the patch into the lab cache (uno-uwp `wex/packaging/build-uno-ui.ps1`, two cold builds).
  - It pins that build in the shim's working copy (`uno-ui.pin.props`) for the duration, then puts the pin back.
  - It builds both shim zips with their self-tests (`build-np.ps1`, `acc-build.ps1`, `shim-quick-cp.ps1`,
    `quick-pack.py`, `icu86.py`, `tb_zip.py`).
  - It stops before any run unless both self-tests pass, and both zips were written by this cycle and hold the
    Uno.UI.dll it built.
  - It then runs `bigrun-1217.ps1` with that dll's SHA-256.
- `host/bigrun-1217.ps1 -Want SHA` pushes the zips and runs the probe's list sessions through `itrun-big-1217.ps1`. It
  ends with a tally of valid and invalid runs, and exits 1 if any run was invalid.
- `host/itrun-big-1217.ps1 -Name tbrN -Want SHA` runs one session on the guest.
  - It generates `it-guest.sh` from `guest/fs-guest.sh` with a fresh nonce.
  - It pushes everything the guest side runs: the probe packages, `e2e-component.py`, `lab-wm.c`, and the scripts
    through `u1run.ps1`.
  - It requires the guest's `started`, so a reused run name does not count.
  - `-Probe` picks the probe version. `-Trace` appends a lab trace build's `%TEMP%\bx36.txt`.
- `host/u1push.ps1 NAME NAME` and `host/u1run.ps1 SCRIPT ARGS` reach the guest through
  `scripts/lab/uwp/owned-lab.py`. The names are relative to `D:\WSL\g4b2-xfer`. `u1run` pushes the script through
  `u1push` first. `u1push` throws when a push is refused or fails, so the run stops.
- `host/mark-1217.ps1` is the quick x64 self-test loop. It is not part of a counted run.

## When a run counts

- `guest/fs-guest.sh` writes these to the run's summary:
  - the run's nonce;
  - the SHA-256 of the whole zip file the guest used;
  - the SHA-256 of the Uno.UI.dll in that zip;
  - the SHA-256 of every Uno.UI.dll installed in the prefix.
- `host/check-shim-1217.ps1` passes the run only if:
  - the host's zip holds the Uno.UI.dll under test (`-Want`, from the build);
  - the summary has this run's nonce;
  - the guest's zip file equals the host's;
  - every Uno.UI.dll the guest had is the one under test.
- It prints `shim ok <hash> nonce <nonce>`, or `RUN INVALID: <reason>`, which also goes at the top of the run's output
  file. The runner exits 1 on `RUN INVALID`.

## Windows recordings

`windows/winrec-1217.ps1` records the probe's sessions in a Windows lab VM, as the oracle for the Wine runs. Its
parameters are `-Transport VirtualBox|HyperV`, `-VmName`, `-Tag` and `-Sessions`.

- **VirtualBox:** files go through the shared folder (`\\vboxsvr\xfer`). The guest script is started by typing into
  the Run box, and screenshots come from `screenshotpng`.
- **Hyper-V:** files go in and out through PowerShell Direct. The guest script is started by a scheduled task in the
  lab user's interactive session, because a PowerShell Direct session has no desktop. Host screenshots come from
  `GetVirtualSystemThumbnailImage`. `Msvm_Keyboard` sends only the key that wakes the screen.
- `windows/winrec-guest.ps1` runs in the guest. It installs the probe, runs each session alone and takes pictures.
  It sends the keys or the wheel a session waits for, inside the VM.
- A recording counts only when the guest's output starts with:
  - this run's nonce;
  - the SHA-256 of the guest script and of the package the host copied in;
  - an installed package of the probe version under test.
- Otherwise `RUN INVALID` goes at the top of the output file. When the guest's progress stops for 60 s, the run is
  aborted, the VM is powered off and, with `-Snapshot`, restored.
- The lab password is read from a file into a credential and never printed. The VM is left powered off.
- `-DryRun` checks the inputs and touches no VM.
- `-ViaBroker` (Hyper-V only) is for a shell whose token has no Hyper-V rights. It writes `job.ps1` for the broker
  task (`-BrokerTask`, `-BrokerDir`), which runs the whole script in one process with its output in
  `items\winrec-TAG.log`. It then starts the task, waits for `job.done` and reports `rc=N` and the log.
  `BrokerDir\busy.lock` allows one broker job at a time; a held lock stops the run before anything is written.

## Not here

- The probe packages are built with `../cx-probe/build.ps1`.
- The released base shim zips: `xamlshim-0.3.14-win-x64.zip` in the scratch folder, `xamlshim-tb-win-*.zip` in
  `D:\WSL\g4b2-xfer`, and the frozen cache's `xamlshim-0.3.16-win-x86.zip` that `icu86.py` reads.
- These guest files:
  - `claude/applaunch.exe`, built from `tests/uwp/lab-helpers/applaunch.c`;
  - `claude/fw/wex-components.py`, the component installer of the U1 guest's build;
  - `claude/warp`, which the full-screen session's picture loop builds from `warp.sh`. That loop is cut from the
    runs here.
- The probe source edits and older runners in `D:\WSL\g4b2-xfer\items` (`gp.py`, `itrun.ps1`, `tilelin-1217.ps1`).
  They are not part of this chain.

No passwords or keys are in these scripts. The lab VM's password stays outside the repository.
