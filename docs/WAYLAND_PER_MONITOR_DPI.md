<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Per-monitor DPI on Wayland: design note (draft, 2026-12-03)

The next item on the way to Wayland as the default session (`WAYLAND_DEFAULT.md`, item 6, and `KNOWN_BUGS.md` B209's
residual): Win32 sees 96 DPI on every Wayland output, so no program is told about an output's scale. Windows' rules are
measured in `WINDOWS_MONITOR_DPI.md` (rules 1 to 7); this note says what Wine already has, what is missing, and the order
of work. For review by Codex and the reviewer before any code.

## What Wine has today (Wine `development` 49aae6a7)

- **win32u already virtualises per-monitor DPI.** Each display source carries a DPI (`struct source`, `dpi`,
  `sysparams.c` `add_source`), `monitor_get_dpi` uses it, rectangles are mapped between raw (physical) and virtual
  (per-thread DPI) coordinates (`map_monitor_rect_raw_to_virt`, `map_window_rects_virt_to_raw`), each window's monitor DPI
  is kept in its shared data (`get_win_monitor_dpi`, `window.c`), and a top-level window's surface is created with the
  monitor's scale (`create_window_surface( ..., scale, ... )` from `monitor_dpi_from_rect`, `window.c` around 2293 and 2397).
  So an unaware or system-aware window on a 144-DPI monitor would be drawn scaled by win32u, which is Windows' rule 5.
- **The Wayland driver reports the system DPI for every output.** `wayland_add_device_source` (`winewayland.drv/display.c`)
  passes `NtUserGetSystemDpiForProcess( NULL )`, as winex11 does. The output's scale is known to the driver: its current
  mode in physical pixels against its logical size (`wayland_output_state`: `current_mode`, `logical_w`, `logical_h`).
- **Nothing sends `WM_DPICHANGED`.** The name appears only in `spy.c` and in `user32/tests/monitor.c`. A per-monitor-aware
  program is never told (Windows' rule 2).
- **The shell converts normal windows instead** (`wexshell/linux_windows.c`, `scale_window`, B209): on a live scale change
  of an output and on a move to an output of another scale it keeps the top left, scales the **client** area by the ratio
  and keeps the frame's physical metrics (`AdjustWindowRectEx`). Invisible, captionless, minimized, maximized, owned tool
  and screen-filling windows are left alone. This is a client-size policy, not Windows' measured result: Windows'
  suggested rectangle scales the **outer** rectangle (500x400 to 750x600, rule 2), and v1 and v2 programs then differ in
  their non-client area (rule 4). It also gives an unaware program a larger window with 96-DPI contents instead of its
  96-DPI window drawn 1.5 times larger (rule 5).
- **The driver converts too:** for a maximized window whose surface scale changes it posts `WM_WAYLAND_SCALE_RESTORE`
  (`wayland_surface.c`), and `wayland_scale_restore_rect` (`window.c`) scales the stored restore rectangle's client size
  by new/old (B139).
- **Explorer is per-monitor aware v1**: both manifests (`programs/explorer/explorer.manifest`,
  `src/dlls/wexshell/explorer.manifest`) declare `true/pm`, which user32 reads as v1.

## Order of work

0. **Units and owners first.** Write down, for each path, which coordinates are raw (physical), virtual (per-thread DPI)
   and logical (Wayland), and who owns a window's placement during a DPI transition (win32u for `WM_DPICHANGED`, the shell
   only for hosted frames, the driver for none). Every later step is checked against that table.
1. **Driver: report each output's DPI** (`wayland_add_device_source`): `MulDiv( system DPI, current_mode width, logical_w )`.
   Whether to round to quarter steps (120, 144, 168 ...) is Wine's policy, not a measured Windows rule: measure Windows with
   a custom scale first (below) and validate odd logical sizes. Behind a switch at first (`WINE_EXPERIMENTAL` entry
   `waylanddpi`, policy: tested work stays, off until it is the default), because the next steps must land with it.
2. **win32u and server: `WM_DPICHANGED` for per-monitor-aware top-level windows.** The window's DPI is written by the
   server (`server/window.c`, the shared `dpi` set while the window is positioned), not by win32u, and both the server's
   and win32u's monitor choice keep the **first** monitor with the largest overlap, where Windows keeps the current one on
   a tie (rule 1): make both follow rule 1. The old DPI and the requested rectangle must survive until the window's own
   thread sees the change; that thread then gets `WM_DPICHANGED` (sent synchronously there, from an internal message the
   server or the mover queues) with the new DPI in both words of wParam and the suggested rectangle in lParam (the
   requested top left, the **outer** size scaled by new/old; rule 3 for explicit `SetWindowPos` sizes). A monitor whose
   DPI changes while windows stand still needs the same per-window notification (a display change does not rewrite each
   window's stored DPI today). `DefWindowProc` resizes nothing (rule 4); a v2 window's non-client metrics follow the new
   DPI. Unaware and system-aware windows get no message (rule 5). Maximized windows: rule 6 (same size at the new top
   left) and rule 7 (restore scaled by the ratio).
3. **Wayland driver: audit, do not remove, the viewport conversion.** win32u stretches an unaware window's drawing into a
   driver bitmap of the raw (physical) size (`dce.c`, the scaled surface wrapper), and the driver divides the physical
   rectangle by `window.scale` for `wp_viewport`; the compositor then presents the logical size at the output's physical
   size. These compose: there is no second scaling to remove (Codex review). The step is to check that contract with an
   unaware window and fix only a path that fails, starting with the pointer-clip FIXME in `wayland_pointer.c` (clip in
   thread DPI against window rectangles in window DPI), checked against the raw rectangles win32u passes.
4. **Retire the legacy conversions while the switch is on.** The shell's `scale_window` skips per-monitor-aware windows
   (`GetWindowDpiAwarenessContext`; they get `WM_DPICHANGED`) and unaware or system-aware ones (win32u scales their drawing,
   their virtual size stays), and the driver's `WM_WAYLAND_SCALE_RESTORE` is not posted (rule 7 comes from step 2). Hosted
   frames (a Wine frame holding a native Wayland client) are the exception and keep the shell's conversion: the native
   client is scaled by the compositor, and the frame is Explorer's window, per-monitor aware v1, which would otherwise
   resize itself only if Explorer handled `WM_DPICHANGED` for it. Test maximize, move, restore in both directions for
   both kinds.

## Checks

- `CASE=dpimove` (`scripts/dpimove.c`, four awareness variants) against the Windows table of `WINDOWS_MONITOR_DPI.md`: the
  per-monitor v1/v2 variants get `WM_DPICHANGED` with the measured suggested rectangles (APPLY=1 750x600 on the 150% output
  and back to 500x400; APPLY=0 keeps 500x400); the unaware and system-aware variants get no message, keep their virtual
  size and are drawn 1.5 times larger (screenshot: the blue client area of `scale-window-probe.exe` is 1.5 times its 96-DPI
  size on HEADLESS-2).
- `wayland-scale-cycle.sh` (plain and hosted foot) and `CASE=max`, `CASE=move` unchanged with the switch off, and with it on
  for the plain window (expected: drawn scaled, not resized).
- `user32:monitor`'s DPI tests under the Wayland driver with two outputs.
- A tie on the way back (rule 1 in reverse), a system DPI other than 96, a stationary window whose output changes scale,
  and maximize, move, restore for a plain window and a hosted frame.

Review: Codex (2026-12-03) checked the claims above against the code; its corrections are in (the viewport conversion
composes, the DPI is written by the server, ties, the driver's restore conversion, the client-size policy, Explorer v1,
rounding as policy).

## Measured on Windows (2026-12-03, `WINDOWS_MONITOR_DPI.md` rules 8 to 10)

- A live change of one monitor's scale sends a per-monitor v2 window `WM_DPICHANGED` with rule 2's suggested rectangle (top left kept,
  size scaled from the current size); the work area changes with it.
- A mouse drag switches the DPI by rule 1 on the dragged rectangle during the drag, and the suggested rectangle keeps the grab point
  (scaled by the ratio) under the cursor, not the top left.
- 125% is 120 dpi and 175% is 168 dpi; suggested sizes round to the nearest pixel. Step 1's DPI is therefore 96 x scale with no quarter-step
  rounding beyond what the scale itself gives.

## Not in scope

X11 (winex11 keeps one DPI; XRandR gives no per-output scale), and the per-monitor DPI of child windows (v2 children are
in Windows' rules but no program in the test set uses them).
