<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Repro: transparency of Notepad's popup windows (menu flyout, key tips)

For a run under a real compositor (wexcomp on Wayland, or the project's X11 composer). In the UWP lab (bare Xvfb, no
compositing manager) the transparent parts of these windows are black; with xcompmgr they turn opaque white. Neither shows
per-pixel alpha, so the lab cannot judge them. Nothing of the packages or a prefix is in this repository.

## What to build

- Wine: development f2a7ddac plus `claude/system-compositor-downlevel` 4f85c9c0 (the system compositor paints the flyout's
  surface; without it the flyout's body is black too and hides what is to be seen). `claude/system-compositor-tidy` 3ff45060 on
  top is fine. WoW64 build as always (`--enable-archs=i386,x86_64`).
- WineExplorer: master d2c63f94 or later (the overlay `scripts/assemble.py` puts into the Wine tree, `wexappx` included).

## Packages (official Microsoft, never in a repository)

| Package | Version | Where it comes from |
|---|---|---|
| Microsoft.WindowsNotepad | 11.2609.11.0 x64 | Microsoft Store (Windows Notepad); on a Windows 11 machine with it installed, the folder `C:\Program Files\WindowsApps\Microsoft.WindowsNotepad_11.2609.11.0_x64__8wekyb3d8bbwe` |
| Microsoft.WindowsAppRuntime.2 | 2.7.0.0 x64 | installed with Notepad from the Store (its framework); folder `Microsoft.WindowsAppRuntime.2_2.7.0.0_x64__8wekyb3d8bbwe` |
| Microsoft.UI.Xaml.2.8, Microsoft.VCLibs.140.00, Microsoft.VCLibs.140.00.UWPDesktop, Microsoft.NET.Native.Framework.2.2, Microsoft.NET.Native.Runtime.2.2 | lab: UI.Xaml 8.2501.31001.0, VCLibs 14.0.33519.0 and UWPDesktop 14.0.33728.0, NET.Native Framework 2.2.29512.0 and Runtime 2.2.28604.0 | the Store's framework packages, same folder (a newer UI.Xaml, such as 8.2511, is untested) |

The UWP lab's copies were made from the installed folders (`docs/uwp/WINAPPSDK.md`): remove the
`microsoft.system.package.metadata` directory the system adds, zip each folder as an `.appx` (file names URL-encoded, as
`tests/uwp/lab-helpers/wasdk-run.sh` does), and install them unsigned with `--development`. Another version of Notepad may
behave differently; this one is the one measured.

## Steps

`tests/uwp/lab-helpers/wasdk-run.sh` does steps 1 to 5 in the UWP lab (its framework installer is lab-only; install the
framework packages with `wexappx` instead):

1. A fresh prefix: `WINEDLLOVERRIDES=mscoree,mshtml= wine wineboot -i` (the lab's environment: `LANG=C.UTF-8`, so the
   keyboard layout is 00000409 in `HKCU\Keyboard Layout\Preload`; light app theme)
2. `wine reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f`
3. The framework packages, then the runtime for every user, then Notepad:
   `wine wexappx install --development --all-users <framework>.appx` (each),
   `wine wexappx install --development --all-users Microsoft.WindowsAppRuntime.2_2.7.0.0_x64__8wekyb3d8bbwe.appx`,
   `wine wexappx install --development Microsoft.WindowsNotepad_11.2609.11.0_x64__8wekyb3d8bbwe.appx`
4. The version the lab runs with (no per-application override; the shipped wine.inf has none for Notepad since batch 1149):
   `wine winecfg /v win11`, then in `HKLM\Software\Microsoft\Windows NT\CurrentVersion` set `CurrentBuild` and
   `CurrentBuildNumber` (REG_SZ) to `19045`. With a per-application `win11_23h2` (build 22631) Notepad takes another path and
   ends in an `unordered_map::at` on the keyboard layout (std::out_of_range, fail-fast) before a window shows (Integration,
   2026-11-29); that is a separate bug, not part of this repro.
5. Launch by AUMID: `wine applaunch.exe 'Microsoft.WindowsNotepad_8wekyb3d8bbwe!App'` (`tests/uwp/lab-helpers/applaunch.c`),
   or `wine explorer.exe shell:AppsFolder\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App`. The page needs about 40 s.
6. Click into the editor, type `hello`, press Alt (key tips appear over the menu bar and toolbar), then F (the File flyout opens,
   with key tips on its items). Screenshots while it is open; Escape twice closes it. Alt, E and Alt, V for the other menus.

Logs that help: `+dcomp` shows `CreateTargetForHwnd` per popup window and the shared visual handles; `trace+ui` shows the
system compositor's target and colour per flyout (`target_create`, `target_update`).

## Expected alpha layout (Windows 11)

- **Key tips:** each is a top-level window of class `PopupHost`, about 38x45 pixels, holding a small opaque rounded badge
  (dark grey, white letter) in its middle; the rest of the window is alpha 0. Only the badge shows over the menu bar or editor.
- **Flyout:** a `PopupHost` window larger than the menu by its shadow insets (about 16 px on each side). Inside it, the opaque
  flyout surface (under Wine Notepad's fallback colour, #F9F9F9 light; Windows 11 shows acrylic, about 233 light / 47 dark over
  a mid-grey wall) with the items; around it a soft shadow over alpha 0, so Notepad shows through the margin. No black frame.
- **Under Wine today:** the margins show black on a display without composition. Whether wexcomp or the X11 composer shows them
  transparent is the question this repro answers.

## Known crashes that may end a run

B168 (render-thread page fault after `wglSetPixelFormatWINE ... device context 0`) and B169 (Microsoft.UI.Input fail-fast at
Alt+E) hit about 2 runs in 5, mostly after the menus have opened, so the screenshots usually come first (`docs/KNOWN_BUGS.md`).
