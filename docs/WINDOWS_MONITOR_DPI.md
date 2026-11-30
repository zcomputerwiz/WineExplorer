<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Windows 11: a top-level window moved between monitors of different DPI (measured 2026-11-30)

What Windows does with a window's position, size and DPI when it is moved from a 100% monitor to a 150% monitor and back. The
reference for the Wayland live-scaling and multi-output work (KNOWN_BUGS B208, `docs/WAYLAND_DEFAULT.md` "Restored live scaling").

## Setup

The reference VM (VirtualBox, Windows 11 Pro build 26300, VBoxSVGA with 3D, Guest Additions): two monitors of 1600x900, monitor 1 at
(0,0) at 100% (96 dpi) and monitor 2 at (1600,0) at 150% (144 dpi); the scale set with the display-config calls the Settings app
uses. A probe program (local only, `D:\WSL\wex-iso\pc\mon\dpimove.c`) creates a window (WS_OVERLAPPEDWINDOW, 500x400 at (100,100)) and
runs one step every 1.2 s: it logs the outer and client rectangles, the DPI (`GetDpiForWindow`) and the normal rectangle before each
action and every `WM_DPICHANGED` (the new DPI and the suggested rectangle), then moves the window with `SetWindowPos`. Variants of the
process: per-monitor-aware v2, per-monitor-aware v1, system-aware, unaware; and for the aware ones whether the window applies the
suggested rectangle in `WM_DPICHANGED` (APPLY=1) or leaves it to `DefWindowProc` (APPLY=0). One run of each; the v1 APPLY=0 run did not
finish (62 lines, no end) and is not used; the other v1 run and the v2 runs agree on the DPI and the suggested rectangles.

## Rules

1. **The window's DPI is the DPI of the monitor with the largest overlap with its rectangle**; a tie keeps the current one. A 500x400
   window at x=1350 (250 px on each monitor) stays at 96; at x=1500 (100 px on monitor 1, 400 px on monitor 2) it takes 144; at
   x=1200 (400 px on monitor 1) it goes back to 96.
2. **`WM_DPICHANGED` comes after the move**, with the new DPI and a suggested rectangle that keeps the **requested top left** and scales the
   **size** by new DPI / old DPI from the window's current size:
   500x400 at 96, moved to (1700,100): suggested (1700,100)-(2450,700), 750x600; back to (100,100) from 750x600: (100,100)-(600,500), 500x400.
   A window that was not resized when it got 144 (it is still 500x400) is suggested 333x267 on the way back (500 x 96 / 144).
2b. **A per-monitor-aware process (v1 or v2) is not resized by the system; it resizes itself.** The suggested rectangle of rule 2 is a
   suggestion: the window is resized only when the program applies it in `WM_DPICHANGED` (APPLY=1: 500x400 became 750x600 on the 150%
   monitor, and 500x400 again on the way back). A program that leaves the message to `DefWindowProc` (APPLY=0) keeps the requested top
   left and its pixel size (500x400 at (1700,100) on the 150% monitor); only a v2 process's non-client area re-scales (rule 4). An unaware
   or system-aware process is never resized by itself or by the system's rectangle: Windows draws it scaled (rule 5). So a conversion of
   a window's size by the shell is the Windows behaviour for an unaware or system-aware window, and for a per-monitor-aware one it
   would resize a window that Windows leaves to the program (and, if the program applied a `WM_DPICHANGED` as well, twice).
3. **An explicit size in `SetWindowPos` is in the pixels of the window's current DPI.** `SetWindowPos(1700,100, 500,400)` from monitor 1
   suggests 750x600 (the size is scaled); `SetWindowPos(100,100, 500,400)` from the 144 monitor suggests 333x267.
4. **Without `WM_DPICHANGED` handling (`DefWindowProc`) nothing is resized**: the window keeps the requested top left and the same
   physical size (500x400 at (1700,100)); only the non-client area changes with the DPI in a v2 process (the client area of the same
   outer size is 478x344 at 144, 484x361 at 96, as the caption and borders are 144-dpi metrics). A per-monitor v1 process does not scale
   its non-client area (client 734x561 inside 750x600 at 144, as at 96 plus the size).
5. **System-aware and unaware processes get no `WM_DPICHANGED`**: the position and size are kept as requested in their own (virtualised)
   coordinates, the DPI stays 96, nothing is converted.
6. **A maximized window moved by `SetWindowPos`** is not re-maximized: the rectangle goes where it was asked (maximized at monitor 1
   it is (-8,-8)-(1608,860), 1616x868, the 8 px overhang), and it still counts as maximized; `WM_DPICHANGED` suggests the same size
   (1616x868) at the new top left, not a scaled one.
7. **Restoring after that moves the normal rectangle's size by the DPI ratio again**: the stored normal rectangle was (100,100)-(433,367)
   at 96; the window had been moved to the 144 monitor while maximized; `SW_RESTORE` gave (100,100)-(322,278), 222x178 (= 333x267 x 96 / 144,
   the top left kept). With APPLY=0 the stored 500x400 was suggested as 333x267 the same way. So a window that changes monitor while
   maximized comes back smaller by the ratio, which is Windows' behaviour here (not a device-independent restore).

## What it says for the Wayland work

- The rule used by the shell for a scale change of an output ("keep the top left and the device-independent size", `wex_scale_changed`)
  is Windows' rule for a move to another monitor too (rule 2), for the programmatic move; a window that does not apply the suggested
  rectangle keeps its pixel size (rule 4).
- The B208 move case (a plain window `SetWindowPos`ed to (1340,60) on the 150% output) must end with the top left at the requested place
  and 1.5 times the size (the probe applies the suggestion); the window must be on that output only. The observed Wayland result, (397,18)
  on the first output, is not any of these.
- The maximize-while-moved case (rules 6 and 7) is not a case the Wayland session should "fix" to a device-independent restore: the
  measured restore is smaller by the ratio.
- Not measured: a drag with the mouse (the suggested rectangle follows the cursor, a different path), a window with a fixed client size,
  per-monitor v2 child windows, a monitor to the left or above, and monitors with the primary at the 150% side.

## What Wine does on the same path today (2026-11-30)

The same program (`scripts/dpimove.c`, `CASE=dpimove` of `wayland-placement-cases.sh`) under Wine on the Wayland driver, two headless
outputs, HEADLESS-2 at 150% to the right of HEADLESS-1 (Wine `2f580fd1` + the B141 and B208 fixes):

- **No `WM_DPICHANGED` in any of the four variants**, and the window's DPI reads 96 at every step: `UpdateDisplayDevices` gives every
  source the system DPI (`add_source(..., dpi)`), so win32u sees no monitor with another DPI. A per-monitor-aware program is never told.
- **The top left is kept exactly** at every step (monitor 2 at (1380,100), straddling at (1180,100), back at (100,100)) and **the size
  never changes** (500x400 throughout, the client area 492x366 at 96 dpi throughout): it is what a per-monitor-aware window that
  ignores the message gets on Windows (APPLY=0), without the non-client rescale.
- A maximized window moved with `SetWindowPos` stays maximized with its size unchanged, as on Windows (rule 6); `SW_RESTORE` returns the
  stored normal rectangle unchanged (rule 7's ratio does not apply: nothing was scaled).
- Before the second B208 commit a window across both outputs thrashed between the two scales (14,000 position messages in 30 s); the
  check `CASE=dpimove` stops that coming back.

So the size of a window moved to the 150% output (B209) can only come from the shell's conversion today; per Windows (rule 2b) that
conversion belongs to unaware and system-aware windows, and a per-monitor-aware one would need the driver to report each output's DPI (96
times its scale) so that win32u sends `WM_DPICHANGED` and the program resizes itself: a larger change of its own, not part of B209.

Until that row lands the shell converts every window (win32u reports 96 DPI on every output and sends no WM_DPICHANGED, so every program is effectively system-aware); once the driver reports per-output DPI, `scale_window` must skip per-monitor-aware windows, or a program that applies WM_DPICHANGED is resized twice.
