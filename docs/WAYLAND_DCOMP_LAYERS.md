<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# DirectComposition layers on Wayland: the compositor composes (G4B design, 2026-12-03)

G4B (`CHROMIUM_GRAPHICS_G4_WORKORDER.md`) asks for real image sharing instead of mandatory full-frame CPU copies,
older hardware first, with a correct CPU fallback. This note says where the copies are today and how a DirectComposition
(DComp) scene reaches the screen without them on Wayland. The owner's rule: be like Windows where that helps. On
Windows, DWM composes the DComp visual tree from the swapchains' shared surfaces; the application never reads its own
frames back. Here, wexcomp takes DWM's place.

## Today (Wine `development` 6d382ebe)

A DComp target's scene is a flat list of layers (`include/wine/wined3d.h`, `struct wined3d_dcomp_layer`): a swapchain or
a retained frame, a 2D affine matrix, a clip rectangle with four corner radii, opacity, interpolation mode, soft border.
`dxgi/swapchain.c` `dcomp_binding_target_scene` hands it to `wined3d_swapchain_set_target_scene` on the target's
swapchain, which presents it in `swapchain_gl_present`:

1. **Narrow GL route** (`dcomp_gpu_scene`): opaque layers, opacity 1, no clips, unit scale, whole-pixel offsets. GPU
   only, then `wglSwapBuffers` into the window's client surface (a `wl_subsurface`, zero copy to wexcomp).
2. **Reference compositor**, everything else: `swapchain_capture_frame` reads every layer's frame back to memory,
   `dcomp_render_pixel` blends on the CPU, the result is uploaded and blitted. Counted by
   `wined3d_swapchain_get_dcomp_stats` (`cpu_readbacks`, `cpu_compositions`).
3. **Transparent targets** (`dcomp_alpha_window`): the CPU result goes through `SetDIBitsToDevice` into the window's
   GDI surface, a `wl_shm` buffer, which wexcomp uploads again.

wexcomp then composes the window once more. So a typical Chromium frame (clips, opacity, a video or overlay layer) costs
a GPU-to-CPU readback, a CPU blend and a CPU-to-GPU upload, twice for transparent windows.

## Design

On Wayland each DComp layer that the compositor can express becomes a **layer surface**: a `wl_surface` made a
synchronized `wl_subsurface` of the target window's surface, with no input region. The layer's swapchain back buffers
are exported once as dmabufs and attached to it; wexcomp composes them with the rest of the desktop.

| DComp property | Layer surface |
| --- | --- |
| Offset (m31, m32) | `wl_subsurface_set_position` (logical units: raw / the window's scale, as client surfaces do) |
| Scale (m11, m22), clip rectangle | `wp_viewport` source crop and destination size |
| Opacity | `wp_alpha_modifier_v1` (wexcomp offers it, `server.c` `wlr_alpha_modifier_v1_create`) |
| Rounded clip | new request on wex-window's render surface: one radius and a corner mask (SceneFX's `wlr_scene_buffer_set_corner_radius`) |
| Interpolation mode | same request: nearest or linear (`wlr_scene_buffer_set_filter_mode`) |
| Z order | subsurface stacking (`place_above`/`place_below`), in scene order |
| Atomic Commit | synchronized subsurfaces: the parent's commit applies every layer at once, as DComp's Commit does |
| Buffer content | the swapchain's back buffers as `zwp_linux_dmabuf_v1` buffers (wexcomp offers it); flip by attaching the next |

A scene goes to layer surfaces only if **every** layer can be expressed: matrices with no rotation or skew (m12 = m21
= 0, positive scale), equal circular radii (rx = ry, all rounded corners the same), no soft border, a swapchain (not a
retained frame) with an exportable format, and either a topmost target or a window without GDI content
(`WS_EX_NOREDIRECTIONBITMAP`; a layer under ordinary GDI content would be hidden by the opaque window surface).
Otherwise the scene uses today's routes, unchanged. X11 and builds without the extension also keep today's routes.

### Pieces

- **win32u (Unix side, `opengl.c`): a private WGL extension, `WGL_WINE_layer`**, as Wine already has
  (`WGL_WINE_pixel_format_passthrough`, `WGL_WINE_query_renderer`). Calls, made on wined3d's command-stream thread with
  its context current:
  - create a layer for a target HWND;
  - export a set of GL textures (the back buffers) through `EGL_MESA_image_dma_buf_export`, once per buffer set;
  - set the layer's properties (the table above) as one record;
  - show buffer i;
  - destroy.

  The extension is advertised only when the driver supports layers and EGL can export; wined3d checks for it.
- **winewayland.drv: layer surfaces.** A new driver entry behind the extension: create the `wl_surface`,
  `wl_subsurface` (sync), `wp_viewport`, alpha modifier and wex render-surface object, and import each dmabuf as a
  `wl_buffer`. Positions convert from raw client coordinates with the window's scale (one scale per window, from the
  per-monitor DPI design, `WAYLAND_PER_MONITOR_DPI.md`). Layer state is applied at the parent surface's next commit.
- **wexcomp: the corner and filter request** on `wex_render_surface_v1` (protocol version bump; old peers get no
  rounded layers and the scene falls back). Compositor sign-off: reviewer plus orchestrator while Integration is
  offline.
- **wined3d: routing.** In `wined3d_swapchain_set_target_scene`, a scene that qualifies is applied to layers instead of
  being composed; the target swapchain then presents nothing itself. Each layer's swapchain presents by showing its next
  buffer (flip model), not by blitting.
- **Synchronisation.** Implicit dmabuf sync first (Mesa drivers attach fences to exported buffers on flush);
  `linux-drm-syncobj` later if measurements show stalls. `glFlush` before showing a buffer; no `glFinish`.
- **Timing.** `wp_presentation` feedback on the parent surface feeds the frame clock and `DwmFlush` (presented, not
  just committed), and frame statistics (`GetFrameStatistics`) count displayed frames, not loop iterations.

### Older hardware

GL-only older Intel (i965/crocus/iris) and VMs (VMSVGA) have `EGL_MESA_image_dma_buf_export`; the route needs no
Vulkan. Where export fails (no extension, a format the compositor does not list, a modifier it cannot import), the
scene falls back to today's routes for the life of that swapchain, logged once.

### Out of scope here

DXVK swapchains (native d3d11/dxgi do not use wined3d's scene; a separate interop decision), rotation and 3D
transforms, effect brushes, retained frames (iconic previews), and X11 (keeps the CPU reference path).

## Order (work orders in `WAYLAND_SCALE_WORKORDERS.md`)

- **G0, baseline.** Measure today: per-frame `cpu_readbacks`/`cpu_compositions`, CPU time per frame, frame times, for the
  probe scenes on llvmpipe (wexgpo2) and VMSVGA (WineExplorer-FX). Gives the numbers G4B must beat.
- **G1, wexcomp.** The corner and filter request, its test in `tests/wex`.
- **G2, win32u + driver.** `WGL_WINE_layer` and layer surfaces, with a Wine test (a layer shows a dmabuf-backed frame;
  properties apply only at the parent's commit).
- **G3, wined3d.** Routing and flip presentation; the qualification rule; fallbacks.
- **G4, checks.** The DComp probes (`scripts/test_g2_dcomp_probe.cpp`, `scripts/dwm-dcomp-alpha-visual-probe.cpp`,
  `scripts/check-dcomp-surface-screen.sh`) on both routes, Chromium in the lab, the counters
  at zero readbacks for qualifying scenes, 32-bit and 64-bit.

G2 builds on D3 of the per-monitor DPI work (one scale per window); G0 and G1 can start now.
