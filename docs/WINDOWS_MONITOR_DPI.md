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

## Second series: live scale change, mouse drag, fractional scales (Windows 10 22H2, measured 2026-12-03)

Setup: the lab VM (VirtualBox, Windows 10 Pro 22H2, VBoxSVGA, Guest Additions), two monitors: monitor 1 1600x900 at (0,0), 100%;
monitor 2 2560x1600 at (1600,0). Monitor 2's scale set with the display-config calls the Settings app uses, relative to the recommended
100% (allowed steps 100% to 250%). A per-monitor-aware v2 probe (500x400, WS_OVERLAPPEDWINDOW) run in the logged-on user's interactive
session; the steps run on a second thread so the window's thread keeps pumping (the system's messages during a scale change and the
caption drag's modal loop need it).

8. **A live scale change of the window's own monitor sends `WM_DPICHANGED`** (about 150-230 ms after the change), with the same rule as a
   move (rule 2): the window's current top left kept, the size scaled by new DPI / old DPI from the window's current size. With APPLY=1, a
   500x400 window on monitor 2 went 100% -> 150% -> 125% -> 175% -> 100%: suggested 750x600, 625x500, 875x700, 500x400, all at (1700,100).
   With APPLY=0 the window stays 500x400 and the suggestions are computed from that: 750x600 (to 144), 417x333 (144 to 120), 700x560
   (120 to 168), 286x229 (168 to 96). The work area changes with the scale too (the taskbar's height is scaled: bottom 1540 at 150%, 1550
   at 125%, 1530 at 175%, 1560 at 100%).
9. **A mouse drag across the boundary switches the DPI by rule 1 on the dragged rectangle, during the drag**, and the suggested rectangle
   keeps the **grab point** under the cursor, scaled: the caption was grabbed 150 px from the left edge at 96 dpi; the switch to 144 came
   with the cursor at x=1510 (the dragged window at 1360-1860: 240 px on monitor 1, 260 on monitor 2), suggested (1285,100)-(2035,700),
   750x600, so the cursor is 225 px (150 x 1.5) from the new left edge. Dragging back switched to 96 with the cursor at 1440 (the window at
   1215-1965: 385 px on monitor 1, 365 on monitor 2), suggested (1290,100)-(1790,500): 150 px again. The top is kept. Releasing changes
   nothing more; the message comes inside the modal move loop, and the window applies it there.
10. **Fractional scales: 125% is 120 dpi, 175% is 168 dpi** (`GetDpiForMonitor` and `WM_DPICHANGED`'s wParam), and the suggested size is
    rounded to the nearest pixel: 500x400 to 120 is 625x500, to 168 is 875x700; back from 120 an explicit 500x400 (rule 3) is 400x320, from
    168 it is 286x229 (285.7 and 228.6 rounded).

So the per-monitor DPI design's open questions (`WAYLAND_PER_MONITOR_DPI.md`) are answered: a live change follows rule 2; a drag follows
rule 1 continuously and keeps the grab point (scaled) instead of the top left; DPIs are 96 x scale; sizes round to nearest.

## Third series: what unaware and system-aware programs see (Windows 10 22H2, measured 2026-12-04)

Same VM, monitor 1 1600x900 at (0,0) (primary), monitor 2 1920x1440 at (1600,0); system DPI 96. `GetMonitorInfo` and a window's
rectangle read from unaware, system-aware and per-monitor v2 threads.

11. **Virtual coordinates scale each monitor around (0,0), except that a monitor which would then overlap a monitor of another DPI keeps
    its physical top left.**
    - 100% / 150%: unaware and system-aware threads see monitor 2 at (1600,0)-(2880,960) (physical left kept, size x 96/144), the
      virtual screen 2880x960. An unaware window put at (1700,100) is at (1750,150)-(2500,750) physically: scaled around the
      monitor's top left.
    - 150% / 150%: monitor 1 (0,0)-(1067,600), monitor 2 (1067,0)-(2347,960): both scaled around (0,0). An unaware window at
      (1167,100) is at (1750,150) physically.
    - 150% / 100%: monitor 1 (0,0)-(1067,600), monitor 2 (1600,0)-(3520,1440) (its own DPI is 96: unchanged).

Wine scaled every monitor around (0,0), which put a 150% monitor right of a 100% primary over the primary for an unaware program
(win32u `monitor_virt_shift`, 2026-12-04, follows rule 11).

## Fourth series: a window's placement on several monitors (Windows 11, measured 2026-12-25)

`scripts/placement-monitors-probe.c` in a VirtualBox VM (Windows 11 Pro, VBoxVGA, 96 dpi on both monitors, one CPU): a primary monitor of 1400x1050
at (0,0) and a second one of 1024x768 at its right (1400,0) or left (-1024,100), then with a larger second one. The program registers bars
(`SHAppBarMessage`) 50 pixels wide at the left or 40 high at the top of either monitor, or none. Twelve runs, one of them as a 32-bit program;
`scripts/check-placement-monitors.py` finds the rules below in each (48 to 50 checks a run, all pass).

12. **`rcNormalPosition` is in screen coordinates less `rcWork - rcMonitor` of the monitor that the normal rectangle is on**: the monitor's own
    place stays in it. A window at (1600,150) on the second monitor has (1600,150) without bars, (1550,150) with a bar of 50 at that monitor's left,
    (1600,110) with one of 40 at its top; a bar on the primary monitor changes nothing for it. The same for a normal, maximized and minimized
    window, and for one minimized from maximized.
13. **`ptMinPosition` of a minimized window is (-32000,-32000) less the same**, so (-32050,-32000) with the bar at the left. `ptMaxPosition` is
    (-1,-1) for a window maximized as usual.
14. **A tool window (`WS_EX_TOOLWINDOW`) has plain screen coordinates**, bars or not.
15. **`SetWindowPlacement` adds the offset of the monitor that the rectangle, as it is given, is on.** So a window given another one's answer comes to
    the same place, also when it starts maximized or minimized and is restored. The exception is an answer that lies mostly on another monitor
    before the offset is added: a window at (1220,60)-(1620,360), mostly on the second monitor with a bar at its left, has (1170,60)-(1570,360),
    mostly on the first. The second window then comes to (1170,60), and is maximized on the first monitor.
16. **A rectangle that no monitor shows is moved to the nearest one's work area** (`rcNormalPosition` (300,4050) becomes (300,702)).
