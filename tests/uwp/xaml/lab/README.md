<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# XAML lab scripts

These scripts build XamlShim with a patched Uno.UI.dll and run the XAML probe (`../cx-probe`) on the U1 guest.
They decide whether a run counts. The runs use working copies outside the repository: `D:\WSL\g4b2-xfer` and the
agent's scratch folder. This folder holds the reviewed copies.

After changing a working copy, run `sync-lab.ps1`, review the diff and commit. `sync-lab.ps1 -Check` exits 1 when a
working copy differs or is missing. `sync-lab.ps1 -Restore` puts these files back in the working locations. The scratch
folder is `WEX_LAB_SCRATCH`, or the agent's scratch folder when that is unset.

## Run chain

- `host/cycle-1217.ps1 [-Message FILE] -Big N` builds the Uno.UI patch at the Uno worktree's HEAD into the cache
  (uno-uwp `wex/packaging/build-uno-ui.ps1`).
  - It pins the build in the shim's working copy (`uno-ui.pin.props`). It deletes the old pin's cache entry.
  - It builds both shim zips with the self-tests (`mark-1217.ps1`, `gp-np.ps1`, `build-np.ps1`, `acc-build.ps1`,
    `shim-quick-cp.ps1`, `quick-pack.py`, `icu86.py`, `tb_zip.py`). It checks that each zip holds the pinned dll.
  - It then runs `bigrun-1217.ps1`.
- `host/bigrun-1217.ps1` pushes the zips and runs the probe's list sessions through `itrun-big-1217.ps1`.
- `host/itrun-big-1217.ps1` runs one session on the guest. It generates `it-guest.sh` from `guest/fs-guest.sh`.
  - `itrun-diag-1217.ps1` does the same and also appends a lab trace build's `%TEMP%\bx36.txt`.
  - `itrun-diag75-1217.ps1` is the same for probe 1.0.75.0, which uses single selection.
- `host/u1push.ps1 NAME NAME` and `host/u1run.ps1 SCRIPT ARGS` reach the guest through
  `scripts/lab/uwp/owned-lab.py`. The names are relative to `D:\WSL\g4b2-xfer`.

## When a run counts

- `u1push.ps1` throws when a push is refused or fails, so the run stops. It rejects paths.
- `guest/fs-guest.sh` writes two kinds of hash to the run's summary: the SHA-256 of the `Uno.UI.dll` in the zip the
  guest used, and of every `Uno.UI.dll` installed in the prefix.
- `host/check-shim-1217.ps1` compares those hashes with the zip the host built. It prints `shim ok <hash>`, or
  `RUN INVALID: <reason>`, which also goes at the top of the run's output file. The runners exit 1 on `RUN INVALID`.

Not here: the released base shim zip (`xamlshim-0.3.14-win-x64.zip`) that `acc-build.ps1` starts from, and the probe
packages. No passwords or keys are in these scripts. The lab VM's password stays outside the repository.
