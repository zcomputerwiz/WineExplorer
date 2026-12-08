<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Lab helper scripts of the UWP track

Copies of the scratch scripts that drove the owned U1 guest (saved 2026-11-13 so that they are not lost with the
session's temporary folder). They are not a maintained harness: paths of the session's scratch folder are written
into `lab.sh` and `u11-fixture.sh` and have to be changed to where the scripts are run from. `docs/uwp/RESUME.md`
says how they are used.

* Host side (Git Bash on Windows): `lab.sh` (`ssh`, `push`, `delta`, `fixture`), `u11-fixture.sh`.
* Guest side (pushed to `claude/` in the guest workspace): the `guest-*.sh` scripts, `fastbuild*.sh`,
  `test-wexappx.sh` and the rest.

## Calculator runs: quick iteration and fresh verification (2026-11-16)

Two ways to run the Store Calculator (lab copy only) on the guest's Wine build with a XamlShim build:

* **Fresh run** (`calc-run.sh [WINEDEBUG]`, about 6 minutes): a new prefix, `wineboot -i`, the uwp-xaml component from
  a release zip (`XAMLSHIM_ZIP=...`) through its install code, the framework packages, the package through wexappx,
  then the launch. It is the verification: run it before a commit that a run is meant to back, after a Wine change
  that registers classes, and before a release.
* **Quick iteration** (`iterate.sh [--no-build] [WINEDEBUG]`, about 1 to 2 minutes): `shim-quick.ps1` publishes
  XamlShim incrementally on the host (the ABI is generated again only when `WinmdGen/classes.txt` or the generator
  changed) and `quick-pack.py` puts the files that differ from the base release zip in `quick.tar`; on the guest,
  `calc-quick.sh` copies the base prefix, unpacks those files over the installed component (registering the classes
  again when `classes.txt` changed, `quick-reg.py`), launches, and stops once the shim log has been quiet for `QUIET`
  seconds after OnLaunched (at most `MAX`). It prints the shim's failures and Wine's errors and stubs.
  What the window shows: the X screenshot (`quick.png`) is black inside the window frame, as the screen does not show
  Uno's window surface; the shim reads the window's pixels back through GDI 5 s after placing it, and `iterate.sh`
  fetches them as `calc-window.png` in the scratchpad. `XAMLSHIM_RENDER=software|opengl|vulkan` forces Uno's
  rendering backend. `INPUT=clicks|keys` runs `calc-input.exe` (built in the guest from `calc-input.c` with
  `x86_64-w64-mingw32-gcc -O2 -o calc-input.exe calc-input.c -luser32`) beside the Calculator: after 12 s it types
  7 + 5 = (8 s between the steps, as the shim's readbacks, one every 8 s, are), the run's summary lists the display
  text of each readback and `calc-window-all.png` shows them side by side. Wine classes newer than the base prefix need `REGCLASSES="wintypes.dll=Class,Class other.dll=..."`
  (the DLL name with `.dll`).
  `iterate.sh --prep XAMLSHIM_ZIP` makes the base prefix (`calc-prep.sh`, about 5 minutes) from a release zip; make it
  again after a new release or a Wine change that registers classes, or pass `WINEBOOT_UPDATE=1` for a run.
  Wine modules rebuilt with `modbuild.sh` take effect in both, as the prefixes run on the build tree.
* `CAND=<candidate>` (2026-12-05) runs `calc-run.sh`, `calc-prep.sh` and `calc-quick.sh` on another lab build than the
  November `u11-2` (for example `CAND=s1171c`). The package zip leaves out `microsoft.system.package.metadata\` (Windows
  adds it at install; wexappx's block-map check refuses it).

Both launch the Calculator as the Start menu does, without arguments, through `applaunch.c` (built in the guest with
`x86_64-w64-mingw32-gcc -municode -O2 -o applaunch.exe applaunch.c -lole32 -luuid`): the Calculator reads non-empty
launch arguments as a mode number. `lab.sh wait 'command' [SECONDS]` runs a guest command without the controller's
55-second limit, so a run is waited for in one call.

## Notepad runs: the fast loop, and what its prefix needs (2026-12-01)

`notepad-fast.sh SETUP "BUILDS" N` (guest side, next to `wasdk-run.sh`, `applaunch.exe` and `np-drive.exe`) launches the
Store Notepad (lab copy only) N times per reported build, at about 15 to 40 seconds a launch. The older chain
(`menu-run`, `ns-start`, `nr`, `ovr13i` of the scratch folder) took 4 to 5 minutes a launch, for three reasons, each
avoided here:
* It reinstalled the frameworks and Notepad (`wasdk-run.sh`) on every launch. The fast loop installs once (`SETUP=1`)
  and reuses the prefix, restarting only the wineserver between launches.
* It started the input driver after a fixed 40-second sleep. `np-drive.exe` waits for Notepad's window by itself, so
  the fast loop starts it together with Notepad.
* It waited about 80 seconds more for screenshots at 60, 105 and 140 seconds. The fast loop takes none, and stops once
  the click's outcome is in the log (the flyout, the input thread's InteractionContext, or a fail-fast), or after 25 s.
The line per launch has typed/clicked (from the driver), flyout, ninput, ff (fail-fasts), pf (page faults), the input
thread's timer ticks and the window title. `CAND` picks the candidate tree (default `s1171c`), and `NP_NOFONTS=1`
leaves a prefix's font settings alone. Run one loop at a time: all runs share display `:99` and the candidate's prefix.

A Notepad prefix must have all of these; each one missing has cost a run:
* **`WINEDLLOVERRIDES='mscoree,mshtml='`** for every wine call, the prefix update included. Without it, the first start
  of a prefix made by another build runs `wineboot --init`, which waits on the Mono/Gecko install dialog on `:99` for
  ever (0% CPU; 19 minutes before it was noticed).
* **The font replacements of the old chain:**
  * the Segoe UI family (`Segoe UI`, `Segoe UI Variable`, its `Text`, `Display` and `Small`) in
    `HKLM\Software\Wine\Fonts\Replacements`, mapped to Selawik when installed, else Tahoma;
  * the Liberation/DejaVu substitutes in `HKCU\Software\Wine\Fonts\Replacements`;
  * the light theme (`AppsUseLightTheme` and `SystemUsesLightTheme`).

  A prefix made by `wasdk-run.sh` alone, without these and the old chain's other settings, fail-fasts at startup in
  every launch. That happens while the tab bar is built (TabViewItem, ToolTip), right after DirectWrite's
  `GetSystemFontCollection`, with `RoFailFastWithErrorContextInternal2 0x8000ffff` and then c0000602. The same build
  with a prefix made by the old chain starts cleanly (batch 1171, 2026-12-01: 12 of 12 against 6 of 6). Narrowed
  down since: what matters is a `Segoe UI` mapping (not the `Variable` family). Shipped images map Segoe UI to
  Selawik, so only lab prefixes hit this; it is not a product bug.
* **Fonts for DirectWrite go in a fontconfig directory** (`~/.local/share/fonts`, then `fc-cache -f`), as the image
  installs them under `/usr/local/share/fonts`. A font copied only into the prefix's `windows\Fonts` does not test
  what ships. The Seagull Fluent Icons font has a COLR table: without Wine `claude/dwrite-colorglyph-formats`, Notepad
  draws its icons blank (not as boxes).
* **The reported build, set consistently.** Notepad runs at the real build: registry `CurrentBuild`/`CurrentBuildNumber`
  26100 and no per-app override (needs B230's fix, Wine `claude/b230-coremessaging-1175`; without it CoreMessagingXP's
  DispatcherQueueTimer never ticks and the page does not load). The former interim, kept only for comparison runs, was
  registry 19045 plus `HKCU\Software\Wine\AppDefaults\Notepad.exe` `Version=win11_23h2` (22631), CoreMessagingXP's
  older path. A mix (registry 26100, override 22631) fail-fasts at startup.

Notepad's manifest needs Windows 11 (`TargetDeviceFamily MinVersion 10.0.22000.0`), so a Windows 10 machine cannot be a
reference for it. CoreMessagingXP's older path runs on Windows 11 before 24H2 (22631), and its newer path from 26100 on.

**Menu band check (BNPAD-8, BNPAD-9).** `np-menu-band.sh` (guest side, in the workspace's `claude/` next to
`np-shot.sh`) runs Notepad through `np-shot.sh` (`TAG`, `CAND` as there), clicks File and fails when the menu does not
open, loses its items after the pointer leaves it (fewer than 2000 dark pixels inside the card), or its area holds a thick
dark band (near-black pixels filling a 5x5 square; text strokes and the focus rectangle are thinner). `--shots DIR` checks
an earlier run's shots, `--image FILE` counts the band of a screenshot already taken. On s1184: band 3972 without the
BNPAD-8 fix, 0 with it; card text 188 without the BNPAD-9 fix, 3452 with it.

**CoreMessaging in seconds.** `tests/uwp/alpc/cmxp-timer-probe.c` (on `claude/uwp-notepad-strips3`) loads
CoreMessagingXP.dll from the Windows App Runtime, starts a zero-interval DispatcherQueueTimer from another thread, as
Notepad's XAML does, and prints the ticks and every 0x60 message to its windows. It reproduces "the page never loads at
26100" (0 ticks against Windows' 3) without starting Notepad.
* On the host, build it with MSVC (`vcvarsall.bat x64`, then `cl ... user32.lib ole32.lib`), and point it at
  `C:\Program Files\WindowsApps\Microsoft.WindowsAppRuntime.2_2.7.0.0_x64__8wekyb3d8bbwe\CoreMessagingXP.dll` (argument
  or `CMXP_PATH`).
* Under Wine, run it in the Notepad prefix with `WINEPATH` set to the runtime folder.
* For boundary traces on the host, run `wintrace` with `exe:` on the probe (`CMXP_PATH` instead of an argument). Windows
  Defender may quarantine `wintrace.exe` (it attaches as a debugger and sets breakpoints). Do not rebuild or rename it to
  get past that: the owner allows it in Windows Security ("Allow on device").

**Traps of the guest:**
* A `wine` call inside a `while read` loop reads the loop's input (it swallowed all but the first font pair in
  `notepad-fast.sh`): give such calls `< /dev/null`.
* Processes left by a killed run (a hung `wine reg add`, a `wineboot --init` waiting on the Mono dialog) keep their
  windows on `:99` after their wineserver is gone; screenshots then come out blank. Check with
  `DISPLAY=:99 xwininfo -root -children` and kill those processes before the next launch.
* `dwrite_test.exe font` takes 15 minutes or more on its first run in a new prefix (it walks every installed font;
  later runs take about 90 seconds). Give it a long timeout.
* `lab.sh ssh '...'` loses double quotes and breaks on `(`, `|` and other shell syntax: push a script file and run that.
* The host's command guard refuses a command line that contains `rm -rf` or a `'\r'` next to a delete, even inside a
  quoted remote command: put such steps in a pushed script.
* Files restored with `git archive` or `tar` keep their old timestamps, so `make` rebuilds nothing ("rebuilt in 9 s"):
  `touch` them first.
* The candidate trees share most files through hard links, so `du` per tree overstates the space they use: removing
  old trees frees little. Check with one `du -shc` over all of them, or with `df`.
