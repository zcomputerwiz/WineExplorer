<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# UI and graphics designs against prior art (audit, 2026-12-04)

Owner's request (2026-12-04): audit the custom UI and graphics designs against other open-source work and take the best
solution; keep the work arranged as shared structures and objects with thin X11 or Wayland shims where possible.

Prior art read: Mutter (`MetaWindow` with `MetaWindowX11`/`MetaWindowWayland`, `MetaWaylandWindowConfiguration`,
`ClutterFrameClock`, mutter-x11-frames), KWin (one scene and effect set for both sessions, `RenderLoop`, the blur effect),
sway/wlroots (transactions, `wlr_scene`, presentation feedback), SceneFX (wlroots scene effects), Chromium's Ozone/Wayland
overlay delegation (subsurfaces, `wp_viewporter`, `wp_alpha_modifier_v1`, the surface-augmenter rounded clip), and Windows
itself (DWM composes, applications never read their own frames back).

## Summary

| Area | Our design | Prior art | Verdict |
| --- | --- | --- | --- |
| Native WM operations | `wm.c` dispatch over `x11wm.c`/`waylandwm.c`, one `WEX_WM_EVENT` | Mutter `MetaWindow` + per-backend subclasses | Shared core with thin shims. Keep. |
| Hosted frame geometry on scale change (B231) | D6: configure serial + scale on each native geometry, the frame owns layout | Mutter configurations, sway transactions | Taken over in D6. Extend to X11 (A1). |
| Shell's hosted-window code | `linux_windows.c`, about 30 `wayland_mode` branches, logical-to-physical conversion in the shell | Mutter: backend converts, core sees one coordinate space and backend vfuncs | Partly shared. Refactor (A2). |
| Effect requests (materials, corners, shadow) | `WEX_WINDOW_EFFECT` + `WexWmApplyEffects(Ex)`, one material table (`wex_material_default_blend`) | KWin effect plugins over one scene | Shared request and parameters. Keep. |
| Renderers | X11: `compose.c` (XRender + small CPU blend); Wayland: wexcomp (wlroots + SceneFX GL) | KWin and Mutter: one renderer for both sessions | Two renderers. X11 is maintenance only (A3). |
| Blur | X11: halving downsample/upsample chain; wexcomp: SceneFX dual Kawase | KWin dual Kawase | Same family, parity rows hold. Keep. |
| Frame clock (`DwmFlush`) | `clock.c` shared; X11 ticks at the X Present blank after a paint (the paint without Present), Wayland on page-flip time | Mutter `ClutterFrameClock`, KWin `RenderLoop`: presentation feedback | Matches on both (A4, to test). |
| Thumbnails and Peek | One HWND API, backend ops; wexcomp renders offscreen | KWin thumbnails in the scene | Keep. |
| DComp layers (G4B) | Layer = synchronized `wl_subsurface` + viewport + alpha modifier + dmabuf, rounded clip via `wex_surface_effects_v1` | Chromium Ozone/Wayland overlay delegation; wlroots direct scanout | Same shape. Keep; use upstream protocols first (A5). |
| Shell keys, session lock | `shellkeys.c` table + X11 grab / Wayland `set_shell_keys` adapters; one D-Bus lock | KWin global shortcuts per backend | Shared core with thin shims. Keep. |
| Tray | `tray.c` (StatusNotifierItem, D-Bus) + `tray_x11.c` (XEmbed) | KDE/GNOME: SNI host, XEmbed via xembed-sni-proxy | Keep. |
| Per-monitor DPI | win32u D5 (shared), the Wayland driver supplies each output's scale | Mutter/KWin per-output scale; X11 has none | Shared core. X11 stays one global DPI (A6). |

## Actions

### A1. One pending-configure object for both backends (after D6 lands)

D6 gives the shell a configure serial on Wayland (`WEX_WM_EVENT.serial`, `scale`). Mutter and KWin use the same
idea on X11 through `_NET_WM_SYNC_REQUEST` and the XSync counter: the WM sends a serial with the configure, the client
sets the counter after drawing at that size, and the WM applies the frame only then. GTK, Qt, Firefox and Chromium support
it. `x11wm.c` does not use it today, so an X11 drag resize can show the frame and the client out of step for a frame.

Work: `x11wm.c` advertises `_NET_WM_SYNC_REQUEST` in `_NET_SUPPORTED`. For clients that list the protocol it sends the
request with each configure and reports the counter as `WEX_WM_EVENT.serial` (0 for other clients). `scale` stays 0 on
X11. The shell's D6 rule 2 (accept serial 0 or the current serial) then serves both backends without a branch.
Priority: low. X11 is the fallback session and has no per-window scale race.

Status (2026-12-04, wexhost side done, not lab-tested): `x11wm.c` loads XSync from libXext (optional; without it, or
without the server's SYNC extension, nothing changes) and lists `_NET_WM_SYNC_REQUEST` in `_NET_SUPPORTED`. A client
that lists the protocol in `WM_PROTOCOLS` and has `_NET_WM_SYNC_REQUEST_COUNTER` when it is managed gets a request before
each resize (`x11_wm_configure` when the size changes, and the initial size in `x11_wm_manage`), as Mutter does. Moves and
the ICCCM answer to a request that changes nothing carry none: a client draws nothing for them and would not answer. The
number is the counter's value at manage time plus a per-window count from 1 (low 32 bits never 0). An XSync alarm
watches the counter. When it reaches the last number, wexhost sends `WEX_WM_OBSERVED` with the geometry of that configure
and `serial` = the count. An answer to a superseded request is dropped. Client-made changes (ConfigureRequest) stay
`WEX_WM_CONFIGURE` with serial 0. `scale` is 0. `OBSERVED` and not `CONFIGURE`: the shell's X11 path handles
`CONFIGURE` by placing the frame again (`fit_dialog`), and ignores `OBSERVED` today. So the shell sees no change until it
uses the serial. Clients without the protocol get no new events. `WexWmGetCapabilities` reports
`WEX_WM_CAP_SYNC_SERIAL` while the X11 backend runs with SYNC. Hosted delivery (A2b) keeps the X11 `OBSERVED` as the
frame's last event and passes it on unmapped, as X11 coordinates are already Wine pixels.

Open for the shell: on Wayland the current serial is on the frame (`__wine_wayland_group_serial`). On X11 the shell does
not learn it yet: `WexWmConfigure` returns only an error code. Rule 2 needs it returned or published on the host window.

Lab test: on an X11 session, drag-resize a GTK window (gtk3-demo) and foot under Xwayland. Frame and client must stay in
step, with no frame drawn ahead of the client. `WINEDEBUG=+wexhost` shows `drew serial N` once per settled resize, with N
rising. `xprop -root _NET_SUPPORTED` lists `_NET_WM_SYNC_REQUEST`. A client without the protocol (xterm) resizes as
before and produces no `drew serial` lines. Include a 32-bit Win32 program in the same session as the regression check.

### A2. Shell sees one coordinate space and backend capabilities, not `wayland_mode`

`linux_windows.c` branches on `wayland_mode` about 30 times. `native_event_to_wine` turns logical Wayland coordinates
into Wine pixels in the shell, including the frame-hole rounding. In Mutter the backend converts and the core works in one
space. Per-backend behaviour lives in a small set of vfuncs (`move_resize_internal`, `update_main_monitor`, ...).

Work, behaviour-neutral:

1. Move `native_event_to_wine` into wexhost's PE event adapter (`wexhost.c`, the callback path of `WexWmStartEx`). The
   shell then receives Wine pixels from both backends; X11 stays the identity. The hole rounding needs the host HWND's
   margins: wexhost already resolves HWNDs on the PE side for effects.
2. Replace `wayland_mode` tests with the capability bits wexhost already reports (`WexWmGetCapabilities`):
   `WEX_WM_CAP_X11_PARENT` (the shell reparents and configures: X11) and `WEX_WM_CAP_OBSERVE`/`WEX_WM_CAP_FOREIGN_FRAME`
   (the compositor owns the toplevel, the shell observes and frames: Wayland). Each branch then states which ability it
   depends on.
3. Group what remains into a few backend-shaped helpers (map, configure, release) instead of tests spread through
   `host_proc`.

Check: hosted-window suite rows on both sessions, unchanged traces of `observe`/`configure`.
Priority: medium. Do it after D6, because D6 touches the same functions.

Work order (written 2026-12-04, to start once D6 and B232 are on master):

- Base: WineExplorer `master` with D6 (`claude/b231-foot-scale`) merged; branch `claude/a2-shell-caps`. Wine and wexcomp are not
  touched.
- Files: `src/dlls/wexshell/linux_windows.c` (32 `wayland_mode` tests on 2026-12-04), `src/dlls/wexhost/wexhost.c` (the PE
  event adapter), `src/include/wexhost.h` only if a capability bit is missing.
- Trap: the shell re-maps the last native event at `WM_DPICHANGED` (`native_event_to_wine( &lw->native_snapshot, hwnd )`),
  with the frame's new DPI. If wexhost converts, the event the shell keeps must still be re-mappable: keep the logical event
  next to the mapped one, or give the shell a wexhost call that maps a stored event again. The D6 fields (`serial`, `scale`)
  pass through unchanged.
- No behaviour change: the switch-on set (`wayland-scale-cycle.sh`, `wayland-placement-cases.sh` cycle, max OUTPUTS=1/2, move,
  dpimove, dragback with `WINE_EXPERIMENTAL=waylanddpi`), the same set with the switch off, and the X11 hosted-window rows
  pass as before. One commit per step above, each built for WoW64.

### A3. X11 compositor: maintenance only

KWin and Mutter draw both sessions with one renderer. We have two: `compose.c` (XRender) and wexcomp (GL). Shared
already: the effect request, the material table, `clock.c`, the thumbnail and Peek API, and the parity scripts that hold
X11 and Wayland to the same measured pixels.

Merging the renderers would mean running wexcomp nested on X11 with Wine on Xwayland. That would remove the fallback that
the X11 session exists for (no GL, Xvfb/VNC, broken KMS). Therefore:

- New effects land in wexcomp first.
- On X11 a new effect either gets a cheap XRender approximation that passes its parity row, or it is reported as not
  supported (`ERROR_NOT_SUPPORTED`). The control that sets it is grayed out there, as for other things that do not
  apply.
- Material parameters stay in the shared table and are never duplicated in a renderer.

### A4. X11 frame clock tick

`compose.c` ticks the clock when the paint is composed, not when it is shown. Adding X Present (`DWM_ARCHITECTURE.md`
4.1) would give the flip time, as on Wayland. Low priority, X11 fallback only.

Written 2026-12-04 (branch `claude/a4-x11-present-1f1da7`, not yet built or tested): after a composed paint
`compose.c` asks for `PresentNotifyMSC` on the root at the next MSC and ticks `clock.c` with the
`PresentCompleteNotify` UST, converted by `wex_clock_qpc` (moved from `waylandwm.c`, shared). Paints before that
blank are one frame. Without libX11-xcb, libxcb-present or the server's Present extension (Xvnc) the tick stays at
the paint, with one WARN.

### A5. Upstream protocols before `wex_*` ones

The G4B layer design already uses `wp_viewporter`, `wp_alpha_modifier_v1`, `zwp_linux_dmabuf_v1` and synchronized
subsurfaces, as Chromium does. Keep this rule for every new compositor feature: use an upstream or staging protocol when
one exists, and add a `wex_*` request only for what has none. Rounded clips and Windows materials have none.
`scripts/check-wex-protocol.py` already keeps our copies in step.

### A6. Per-monitor DPI on X11

X11 has no per-output scale (RandR has none; `Xft.dpi` is global). The D5 win32u work is shared, and the X11 driver
reports one DPI for every monitor. That matches a Windows system with one scale. No work.

## Already in line with prior art (no change)

- `wm.c` dispatch: `wm_backend_ops` per backend, optional operations return `ERROR_NOT_SUPPORTED`, and no lock is held
  across backend calls.
- Effects: one neutral description, size-versioned (`WexWmApplyEffectsEx`), with backend conversion in the adapter.
- Shell keys: one table (`shellkeys.c`), with an X11 passive grab and the Wayland `set_shell_keys` adapter.
- Frame clock on Wayland: frame events follow `wlr_output` present events (`output_present_notify`), with the commit time
  only until the first present, as `ClutterFrameClock` does.
- D6 itself: Mutter's configuration list and sway's serial match, with a single owner of the layout (the Win32 frame) as
  in mutter-x11-frames.
