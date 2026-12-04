<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Work orders: per-monitor DPI and DComp layers (2026-12-03)

Designs: `WAYLAND_PER_MONITOR_DPI.md` (section "Design: win32u is the only owner of a window's scale") and
`WAYLAND_DCOMP_LAYERS.md`. Windows' measured rules: `WINDOWS_MONITOR_DPI.md`. Issued by the bug-fix session, which
builds, tests and merges; agents edit and commit on their branch only, never push, never touch other branches.

Rules for every order (from `CLAUDE.md`):
- Never pass C escapes (`\\`, `\n`) through shell heredocs, `sed` or `python -c`; edit files directly. Grep the touched
  lines after any scripted edit.
- Stock Wine changes stay small; add each to `docs/STOCK_CHANGES.md` in the WineExplorer worktree named below (a
  paragraph under a heading for the order) — or list it in your final report if you have no write access there.
- New files get the GPL-2.0-or-later header; never change Wine's or ReactOS's notices. No Microsoft material.
- Commit after each working step on the named branch with a message ending in a `Co-Authored-By` line for your agent.
- Report: commits, files, what you could not do, and anything in the design you think is wrong.

| Order | Agent | Worktree, branch | Depends on |
| --- | --- | --- | --- |
| D1+D3 driver | Qwen | `D:\DeepThought\Projects\wine-dpi-driver`, `claude/wl-dpi-driver` (Wine `development` 6d382ebe) | none |
| D2 core | bug-fix session (Claude) | `D:\DeepThought\Projects\wine-dpi-core`, `claude/wl-dpi-core` | none |
| D4 shell | Antigravity | `D:\DeepThought\Projects\WE-dpi-shell`, `claude/wl-dpi-shell` (WineExplorer master 4af9a26f) | none to write; D2 to test |
| D5 checks | bug-fix session | merged branches on wexgpo2 | D1-D4 |
| G0 baseline | bug-fix session | wexgpo2 and WineExplorer-FX | none |
| G1 wexcomp | Antigravity, after D4 | `D:\DeepThought\Projects\wexcomp-layer`, `claude/wexcomp-layer-surface` (wexcomp 2fa535c9) | none |
| G2, G3 | bug-fix session, with Qwen for mechanical parts | new Wine branches off D3 | D3, G1 |

## D1+D3: the Wayland driver reports each output's DPI and takes the window's scale from win32u

Files: `dlls/winewayland.drv/display.c`, `wayland_output.c`, `wayland_surface.c`, `window.c`, `waylanddrv.h`,
`include/wine/experimental.h`.

1. `include/wine/experimental.h`: add, under `#ifdef WINE_UNIX_LIB`, `static inline BOOL
   __wine_experimental_enabled_unix( const char *name )` reading `getenv( "WINE_EXPERIMENTAL" )` with the same rules
   as the PE function (tokens split by commas or spaces, case-insensitive, `none` turns all off, `all` turns all on).
   Keep the PE function as it is.
2. D1, `display.c` `wayland_add_device_source`: when `__wine_experimental_enabled_unix( "waylanddpi" )`, pass the
   output's DPI instead of `NtUserGetSystemDpiForProcess( NULL )`: `96 * max( mode width, mode height ) /
   max( logical_w, logical_h )`, rounded to the nearest integer (the same longer-side rule `display.c` uses for the
   scale, so rotated outputs work). If the output has no logical size, keep the system DPI. Read the switch once per
   process (a static).
3. D3, top-level surfaces only, and only with the switch on:
   - the surface's scale is `NtUserCallHwndParam( hwnd, MDT_EFFECTIVE_DPI, NtUserCallHwndParam_GetWinMonitorDpi )` / 96
     (as a double; 120 dpi = 1.25), set where `WAYLAND_WindowPosChanged` handles a moved or resized top-level window and
     when the surface is created;
   - `choose_scale` and `wayland_surfaces_choose_scale` are not used for top-level windows; the compositor's
     preferred-scale hint still applies to other roles;
   - `WM_WAYLAND_CHOOSE_SCALE` and `WM_WAYLAND_SCALE_RESTORE` are not posted and `wex_scale_wait` holds nothing.
   With the switch off, behaviour must be byte-for-byte today's: guard each change with the switch, do not delete
   the legacy code.
4. `wp_viewport` destination stays raw size / scale, as today.
5. STOCK_CHANGES paragraph: "Per-monitor DPI on Wayland, D1+D3 (behind WINE_EXPERIMENTAL=waylanddpi)".

Done when: the branch compiles in your reading (the session builds it), every change is behind the switch, and the
report lists each function touched.

## D4: the shell stops converting other processes' windows; Explorer's frames answer WM_DPICHANGED

Files: `src/dlls/wexshell/linux_windows.c` (`scale_window`, `scale_window_or_queue`, the worker), the hosted frame's
window procedure (find it from `linux_windows.c`'s frame creation), and the taskbar/desktop window procedures
(`taskband.c`, `desktop.c` or where `Shell_TrayWnd` and the desktop window are handled).

1. A helper `wex_dpi_switch()`: `__wine_experimental_enabled( L"waylanddpi" )` (include `wine/experimental.h`; if the
   WineExplorer build cannot see it, copy the 20-line function with a comment naming its source), read once.
2. With the switch on, `scale_window`/`scale_window_or_queue` return at once for every window that is not one of
   Explorer's own hosted frames (the shell already knows which windows are its frames). Off: unchanged.
3. Hosted frame window procedure, `WM_DPICHANGED`: `SetWindowPos( hwnd, NULL, r->left, r->top, r->right - r->left,
   r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE )` with `r = (RECT *)lParam`, then refresh the frame's own metrics
   for the new DPI (`HIWORD(wParam)`) where the frame caches them (`AdjustWindowRectEx` sizes, caption font), then
   repaint. This is what Windows' per-monitor-aware programs do.
4. Taskbar and desktop windows, `WM_DPICHANGED`: re-read DPI-dependent metrics and repaint; the taskbar keeps its
   work-area reservation (re-apply its appbar position at the new size). Do not move them to the suggested rectangle if
   they are docked to a monitor edge; take the size only.
5. Explorer is per-monitor aware v1 (`explorer.manifest`): no change.

Done when: the code builds in your reading, switch off is unchanged, and the report says which window procedures
handle `WM_DPICHANGED` and how a frame finds its cached metrics.

## G1: wexcomp, rounded corners and filter mode for render surfaces

Files: `protocols/wex-window-v1.xml` (wexcomp's copy; the session syncs the copies in `src/dlls/wexhost` and Wine's
driver), `src/protocols/wex-window.c` (`struct wex_render_surface`, `render_impl`), a test in `tests/wex`.

1. `wex_render_surface_v1` version 2 with two requests:
   - `set_corner_radius( uint radius, uint corners )`: radius in surface-local logical units, corners a bit mask
     (top left 1, top right 2, bottom right 4, bottom left 8, matching SceneFX's `enum corner_location`); 0 removes it.
   - `set_filter( uint mode )`: 0 linear, 1 nearest.
   Both are double-buffered state applied on the surface's next commit (store pending, apply in the commit listener).
2. Apply through the surface's `wlr_scene_buffer`: `wlr_scene_buffer_set_corner_radius` (SceneFX builds only; in a
   pixman build accept the request and ignore it) and `wlr_scene_buffer_set_filter_mode`.
3. The manager's advertised version must allow binding render surfaces at version 2; old clients unaffected.
4. Test in `tests/wex` (pattern of the existing effects tests): a client creates a render surface with a solid
   buffer, sets radius 16 on all corners, commits; the corner pixel is background and the centre is the buffer colour
   (SceneFX build, `run-blur.sh` style); without commit nothing changes.

Done when: both builds compile in your reading, the test is added to the SceneFX test script, and the report notes
any SceneFX limitation found (for example per-corner radii).
