<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Per-monitor DPI on Wayland: design (2026-12-03, owner's go-ahead the same day)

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

## Design: win32u is the only owner of a window's scale

Today four places decide a window's scale: wexcomp (the fractional-scale hint), the driver (`choose_scale`,
`scale_output_id`, `preferred_scale_overhang`, `WM_WAYLAND_CHOOSE_SCALE`, `WM_WAYLAND_SCALE_RESTORE`, `wex_scale_wait`),
the shell (`linux_windows.c`'s scale worker resizing other processes' windows) and win32u (per-monitor virtualisation,
idle because every output reports the system DPI). Windows has one: the window manager assigns a top-level window its
monitor's DPI, and the window's own thread is told with `WM_DPICHANGED`. We do the same:

| Who | Owns | Does not |
| --- | --- | --- |
| wineserver | A top-level window's monitor and DPI (`set_window_monitor_dpi`, written while the window is positioned), by Windows' rule 1: largest intersection, a tie keeps the current monitor; minimized windows keep theirs | choose by the compositor's hint |
| win32u | `WM_DPICHANGED` to per-monitor-aware windows (rules 2, 3, 6, 7, 8, 9); scaled drawing for unaware and system-aware windows (rule 5); the surface's raw size | resize anything itself (`DefWindowProc` does nothing, rule 4) |
| winewayland.drv | Each output's DPI (`wayland_add_device_source`: 96 x mode / logical size, rule 10); the surface scale = the window's monitor DPI / 96 (`wp_viewport` destination = raw size / scale) | choose an output; convert restore rectangles |
| wexshell | Nothing for ordinary windows. Explorer's own hosted frames (a Wine frame holding a native Wayland client) answer `WM_DPICHANGED` in the frame's window procedure, as any per-monitor-aware program does | resize other processes' windows |
| wexcomp | The native client's scale (fractional scale) and the frame's logical placement | Wine windows' DPI |

What this removes once the switch is the default: the driver's own output choice and its restore conversion (B208's
`choose_scale` machinery, B139's `wayland_scale_restore_rect`), and the shell's scale worker with its hung-window
handling (B209). A hung program can then stall nothing: each window resizes on its own thread, as on Windows.

The switch: `WINE_EXPERIMENTAL=waylanddpi`, set for the whole session (the session environment that starts wexcomp and
Explorer), never per program, because the server, the driver in every process and Explorer must agree. Only the
driver's DPI report reads it: with every output at the system DPI no window's DPI ever changes, so the server and
win32u parts are inert without it and need no switch of their own. Unix code cannot use `wine/experimental.h` (it calls
`GetEnvironmentVariableW`); add a `getenv` twin under `WINE_UNIX_LIB` with the same parsing. The shell reads the PE
helper. Until the switch is the default, the legacy conversions stay and run only when it is off.

### Parts (work orders in `WAYLAND_SCALE_WORKORDERS.md`)

- **D1, driver report (winewayland.drv).** With the switch on, `wayland_add_device_source` passes 96 x current mode
  width / logical width, rounded to the nearest integer (125% is 120, 175% is 168; rule 10), instead of the system DPI.
  Rotated outputs: longer side over longer side, as `display.c` already does for the scale. Without logical sizes
  (no xdg-output) keep the system DPI.
- **D2, server and win32u (core).**
  - Rule 1 in `server/window.c` `get_monitor_from_rect`/`set_window_monitor_dpi` and in win32u's
    `get_monitor_from_rect`: keep the current monitor on a tie. Iconic windows keep their DPI. This is Windows'
    behaviour whatever the switch; it is unconditional.
  - Notification. When a top-level window's stored DPI changes (`set_window_pos` reply carries old and new DPI), the
    mover's thread, if it is the window's thread, sends `WM_DPICHANGED` synchronously before `WM_WINDOWPOSCHANGED`
    returns to the caller; otherwise it posts an internal `WM_WINE_DPICHANGED` (old DPI, the suggested rectangle in a
    small server-free struct copied into the message) that the window's thread turns into the send. wParam: the new
    DPI in both words. lParam: the suggested rectangle in the new DPI's raw coordinates: the requested top left (the
    grab point under the cursor during a move-size loop, rule 9) and the outer size scaled by new/old (rule 2; rule 3
    for an explicit `SetWindowPos` size). Only per-monitor-aware (v1, v2) top-level windows get it (rule 5); a v2
    window's non-client metrics follow the new DPI before the message (rule 4).
  - Maximized windows: rule 6 (same size, new top left) and rule 7 (the restore rectangle scaled by the ratio, done by
    win32u when the placement is stored, not by the driver).
  - A monitor whose DPI changes under standing windows (rule 8): when the display cache is rebuilt with a new DPI for a
    source, the server re-evaluates every top-level window on it and the same notification runs.
- **D3, driver scale (winewayland.drv).** With the switch on, a top-level surface's scale is the window's monitor DPI
  from win32u (`NtUserCallHwndParam( hwnd, MDT_EFFECTIVE_DPI, NtUserCallHwndParam_GetWinMonitorDpi )` / 96, read in
  `WAYLAND_WindowPosChanged`), the
  compositor's hint is ignored for top-level windows (kept for other roles), and `WM_WAYLAND_CHOOSE_SCALE`,
  `WM_WAYLAND_SCALE_RESTORE` and the `wex_scale_wait` hold are not used.
- **D4, shell (wexshell).** With the switch on, `scale_window`/the worker skip every window except Explorer's own hosted
  frames, and the frame's window procedure applies the suggested rectangle from `WM_DPICHANGED` (keeping its
  `AdjustWindowRectEx` frame metrics for the new DPI). Explorer's other windows (taskbar, desktop, Start menu) handle
  `WM_DPICHANGED` like Windows' per-monitor-aware shell: repaint at the new DPI; the taskbar keeps its work-area
  reservation.
- **D5, checks.** Below; run on the merged branches with the switch on and off.
- **D6, hosted frames by serial and scale (B231, 2026-12-04).** See the next section.

### Order

D1 and D2 are independent and land together behind the switch; D3 needs D1; D4 needs D2's message. D5 after all four.
D6 after D5; it replaces the timing patches of `claude/b231-host-wait` (Wine 83ec039d) and `claude/b231-foot-scale`.

## D6: a hosted frame and its native client by serial and scale

**What goes wrong (B231).** A hosted frame (Explorer's Win32 frame around a native Wayland client, foot in the checks)
is placed by two parties. The driver sends the frame's client hole to wexcomp (`configure_foreign`, serial
`wex_group_serial`, answered by `configured_foreign`), and wexcomp sizes the native client into it. The shell reads the
native client's rectangle back (`wex_foreign_window_v1.geometry`, through wexhost's `WEX_WM_EVENT`) and moves the frame
to it (`observe_wayland_window`). The geometry event carries neither the scale it was computed in nor the request it
answers. So the shell guesses both: the scale from a window property that changes at another time than the compositor's
layout, and the request from a size match (`scale_answer`) and timers (the 2- and 10-second holds). Traces of
2026-12-04 show each guess failing. The driver configured the native client from the old hole at the new scale before
WM_DPICHANGED resized the frame. Then a stale answer matched the old held size, and the frame was rebuilt with metrics
of the wrong DPI. Patching the timing moved the failures around without removing them.

**Prior art** (read 2026-12-04; licences compatible: Mutter GPL-2.0+, sway MIT):
- Mutter (`src/wayland/meta-window-wayland.c`, `meta-wayland-window-configuration.h`): every configure is a
  configuration with a serial and the geometry scale it was made in, kept in a pending list. The client's
  `ack_configure(serial)` picks the configuration it answers, and older pending ones are dropped unapplied. On a scale
  change Mutter rescales its own rectangles once, locally (`meta_window_wayland_main_monitor_changed`), in physical
  pixels. A client's answer never rewrites them.
- sway (`sway/desktop/transaction.c`): a layout change is a transaction with one instruction per window. The answers
  are matched by serial (size only as a fallback), with a 200 ms timeout and one transaction in flight; changes that
  come meanwhile merge into one pending transaction. A client that answers another size is centred and clipped in its
  slot, not taken as the new layout.
- mutter-x11-frames: the frame is drawn by a separate process, as ours is by Wine. Core decides the frame's and the
  client's size; the frames process only reports its border extents.

**Rules for D6.**
1. **One owner.** The Win32 frame's placement (physical pixels) is the layout; win32u and WM_DPICHANGED decide it
   across a scale change (D2, rule 2). The native client's answer never moves or resizes the frame. The only exception
   is a change the native client starts itself: a new size hint, a client-side resize, or its own `set_window_geometry`.
   These are adopted as a request to Win32, the way a Win32 program's `SetWindowPos` is.
2. **Serial.** wexcomp tags every geometry event of a hosted native client with the group serial of the
   `configure_foreign` it answers, or 0 when the client started the change. The shell ignores events whose serial is
   neither 0 nor the driver's last one (a recreated surface restarts its serials, so "older" cannot be compared); the
   driver exposes the last one on the frame (`__wine_wayland_group_serial`). An event
   with the current serial is the answer and never moves the frame from the shell. If its size differs, as a terminal
   snapping to whole rows does, wexcomp's reconfigure transaction resizes the frame's own toplevel to follow it
   (`wex-scene.c` `reconfigure_commit`; `docs/D6A_NOTES.md` in wexcomp). That is Windows' behaviour too: a console window
   snaps its own size. The change reaches Win32 as the frame's configure, one path, not as the shell's adoption.
3. **Scale.** The same event carries the scale wexcomp used for its logical coordinates (120ths). The shell maps with
   that scale, never with a window property or the monitor's DPI.
4. **One request in flight.** The driver already sends one `configure_foreign` at a time and re-runs
   `wayland_wex_update_hosting` on `configured_foreign`, which merges what came meanwhile (sway's queued and pending
   transactions). Kept; the 2-second wait of 83ec039d goes. A scale change no longer needs a wait: the request the
   driver makes before WM_DPICHANGED is superseded by the next serial, and its answer is ignored by rule 2.
5. **Frame metrics.** A frame is rebuilt from a client rectangle with the host's own margins (5a15ed9f), only for
   client-started changes.

**Work orders.**
- **D6a, wexcomp (manager v18, on G1b's v17).** A foreign window takes its manager's version (its events are numbered
  by manager version: `controller_handle` since 4, `maximum_size` since 9), so the new event is `since="18"`. The new
  event `geometry_source(serial, scale)`, sent
  before `geometry` and `done`. The serial is the hosting group's last applied `configure_foreign` serial when the
  geometry results from it, otherwise 0; the scale is that of the output the client's logical coordinates use.
  Test in `tests/wex`: a configured group reports its serial, a client-side resize reports 0, a scale change reports
  the new scale.
- **D6b, wexhost.** `got_geometry_source` stores both in the snapshot; `WEX_WM_EVENT` gains `serial` and `scale`
  (appended; zero from older compositors, which keeps today's behaviour).
- **D6c, driver (Wine).** Set the frame's `__wine_wayland_group_serial` property to `wex_group_serial` when sending
  `configure_foreign`. Revert 83ec039d.
- **D6d, shell.** `observe_wayland_window`: with a serial, apply rules 1-3. The scale hold, `scale_answer` and the
  timers stay only for events without a serial (older compositors).
- **D6e, checks.** cycle, max (OUTPUTS=1 and 2), move, dpimove and dragback with the switch on, 10 runs each; the
  switch-off series unchanged.

## Earlier order of work (kept for the review trail)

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
   frames (a Wine frame holding a native Wayland client) are Explorer's windows, per-monitor aware v1: Explorer handles
   `WM_DPICHANGED` for them (applies the suggested rectangle), so with the switch on the shell's conversion skips them too
   (D5 found both running, which resized a frame twice). Test maximize, move, restore in both directions for both kinds.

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
