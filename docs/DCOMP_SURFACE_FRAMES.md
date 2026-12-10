<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Composition surfaces without CPU readbacks (design note, 2026-12-09)

Status: proposal for compositor sign-off (reviewer plus orchestrator while Integration is offline). Nothing here is
implemented. It extends G4B (`WAYLAND_DCOMP_LAYERS.md`), which leaves composition surfaces ("retained frames") out of
scope, and replaces item C2 of `COMPOSITOR_REVIEW.md` (done: one readback per surface per Commit) with no readback at
all on the application's threads.

## Why

Notepad (WinUI 3) shows its editor text about 450 ms after its tab strip in the lab (s1184, Xvfb, llvmpipe); Windows 11
shows it about 120 ms after the window appears (10 launches each, 11-15 ms resolution; method in the session notes).
Traces of the lab launches (`+d3d_perf`, per-thread CPU from `/proc`) put most of the difference here:

- Every DComp Commit reads every valid composition surface back to the CPU: `dxgi/swapchain.c` `dcomp_surface_frame`
  (staging texture, `CopyResource`, `Map(D3D11_MAP_READ)`). The Map waits until WineD3D's command stream has executed
  everything queued before it (`wined3d_cs_mt_finish`).
- XAML's frames are three small surfaces (287x32, 1268x33, 1268x32), so the copies are cheap; the waits are not. Between
  the tab strip and the text the compositor thread waited 290 ms and the UI thread 100 ms in such stalls, in sets of
  three (about 6 + 25 + 25 ms per Commit). The frame cadence was ~50 ms instead of the 60 Hz clock's 16.7 ms.
- The surfaces were unchanged in many of those Commits, and the surface textures and the target's producer swapchain
  are on the same D3D11 device (`dcomp_target_ensure_aux_producer` creates the producer on the composition device's
  rendering device): the pixels never needed to leave the GPU queue.

The remaining stages were the first D2D DC render target's D3D10 device (~60 ms, once per factory), the editor's
draw plus GDI readback (`dxgi_surface_GetDC`, ~55-85 ms), and paint to screen (~45 ms). They are not covered here.

On a real GPU the waits are shorter, but the structure stays: each Commit serializes the CPU (XAML layout) with the GPU
(rendering) instead of overlapping them, and a Map for read is also a GPU pipeline drain and a bus transfer.

## Today (Wine `development` b4c2ce74)

Per Commit, for a target whose scene holds composition surfaces:

1. dcomp collects the scene; dxgi `dcomp_binding_target_scene` (prepare) turns each valid surface into a CPU frame
   (`wined3d_dcomp_frame_create_from_pixels`), on the committing thread, blocking.
2. `wined3d_swapchain_set_target_scene` drains the command stream (`wined3d_cs_finish`) at prepare and again at
   publish; the clear-only present that publishes drains once more.
3. The command-stream thread composes: the narrow GL route (`dcomp_gpu_scene`: opaque, opacity 1, no clip, unit
   scale, whole-pixel offset) or the CPU reference compositor (`swapchain_composite_layers`: per-pixel float blending,
   8x8 supersampling at soft borders, GDI underlay capture). XAML's island scenes are premultiplied-alpha surfaces, so
   they take the CPU route. Transparent targets go out through `SetDIBitsToDevice`.

WineD3D already has GPU-held frames: `struct wined3d_dcomp_frame` has `gpu_texture`/`gpu_valid`;
`swapchain_capture_frame` fills them with a blit in command-stream order (no CPU wait), the GL route composes them, and
the CPU route downloads them on the command-stream thread when it needs pixels (`dcomp_prepare_layers` ->
`dcomp_read_texture`). Swapchain layers use this; composition surfaces do not.

## Prior art

| System | How a retained surface reaches the screen | Sync |
| --- | --- | --- |
| Windows DWM / DirectComposition | `BeginDraw` hands the application a surface and an offset to draw at; content shows after `EndDraw` and the device's `Commit`. The application never reads its frames back; DWM composes on the GPU. | GPU-side; Commit carries metadata |
| Wayland compositors (wlroots/SceneFX, Mutter, KWin) | Client buffers as dmabufs imported as textures; layer trees as (synchronized) subsurfaces; opacity, crop/scale, rounded clips in compositor shaders | implicit dmabuf fences, `linux-drm-syncobj-v1` |
| Firefox WebRender, native compositor on Wayland | Picture-cache tiles rendered into dmabufs, each on a `wl_subsurface`, clipped by the compositor | buffer release events |
| Chromium delegated compositing (ChromeOS/Lacros, Igalia, FOSDEM 2024) | Each overlay quad sent as its own subsurface instead of compositing twice; clip rects per subsurface | explicit sync in the protocol |
| Chromium viz / Android SurfaceFlinger | GPU composition of layer trees; overlay promotion when the display can show a layer itself | fences |
| X11 compositors (Mutter X11, picom) | `GLX_EXT_texture_from_pixmap`: window pixmaps as textures, no copy | X damage |

Common to all: the producer's pixels stay in GPU memory; the compositor composes them as textures; waiting is done
with fences on the GPU or in the compositor, never by the producer reading back. Our design already does this for
swapchains (G4B layers on Wayland, the GL route elsewhere); composition surfaces are the exception.

## Options

**A. Skip unchanged surfaces.** A draw generation per surface (bumped by `EndDraw`, `Scroll`, resize, and a dropped
or suspended draw); the binding keeps the last frame per surface and reuses it when the generation is unchanged.
Small, dcomp/dxgi only. Removes the readbacks of Commits that only move or fade visuals (hover, animations, caret);
does nothing for a Commit after a draw, which is the startup case.

**B. GPU snapshots in command-stream order (recommended first).** For a surface whose texture is on the target
producer's device, the binding asks WineD3D for a frame made from the texture
(`wined3d_dcomp_frame_create_from_texture`, new export): WineD3D allocates the frame's `gpu_texture` and queues a copy
on the command stream, the same way `swapchain_capture_frame` does for swapchains. No Map, no wait on the committing
thread. The copy is a snapshot, so a `BeginDraw` that overwrites the physical texture after the Commit cannot change
what is shown, as on Windows. Surfaces on another device keep today's Map (logged once). With A, an unchanged surface
reuses its snapshot. Effect: the application's threads no longer wait for rendering; the command stream still does
the work, but in parallel with the next frame's layout. The CPU route downloads a snapshot only when it composes,
on the command-stream thread.

**C. Fewer command-stream drains at publication.** `wined3d_swapchain_set_target_scene` drains the queue so that no
queued operation still uses a frame it is about to release. Release old scenes in queue order instead
(`wined3d_cs_destroy_object`, WineD3D's pattern for resources), and drop the drain after the clear-only present where
nothing reads its result. Removes one to three waits per Commit. Needs care: the "no GL outside the command stream"
rule of the frame comment stays, and so must the ordering of shape/region updates that read the composed frame
(`dcomp_update_shape`).

**D. A GPU route for the general scene.** Replace the CPU reference compositor, where the renderer allows, with a GL
pass: premultiplied blending, layer opacity, affine transforms, rectangle clips by scissor or geometry, rounded clips
and soft borders by a signed-distance test in the fragment shader (SceneFX's `corner_alpha.frag` does the same). The
CPU compositor stays as the reference for tests and the fallback. Removes the per-pixel CPU work and, with B, every
download on the GL route; transparent X11 targets still need one download of the composed frame for
`SetDIBitsToDevice`.

**E. Surfaces as compositor layers on Wayland (G4B extended).** Composition surfaces become layer surfaces like
swapchains: each surface keeps two or three textures exported as dmabufs (`WGL_WINE_layer`); `EndDraw` plus Commit
attaches the drawn one, flip-style, so the next `BeginDraw` draws into a free buffer (the dirty rectangle copied
forward). wexcomp composes them; nothing is composed in the application at all, which is the Windows model. Limits
are G4B's (SceneFX radii, no rotation, the qualification rule), so B and D remain the fallback. Larger: buffer
rotation per surface, many subsurfaces per window (XAML can have dozens of surfaces), a rule for virtual surfaces.

**B+A as built (Wine `claude/dcomp-surface-snapshots`).** dxgi keeps, per producer swapchain, an entry for each
composition surface of the scene it last prepared: the surface's physical texture (a reference, so the pair stays
unique), the draw generation of the last copy, and at most two frames, the one the published scene shows and the one
being prepared. A Commit with an unchanged generation reuses the shown frame (no copy). Otherwise the other frame is
refilled when no scene holds it, else a new one replaces it. Entries of surfaces that left the scene are dropped at
the next successful prepare; all are dropped when the scene is revoked or the swapchain released. Memory bound: two
surface-sized textures per surface per target, plus the CPU copy the reference compositor downloads on its route.
That is at most 2 x (sum of the scene's surface sizes) of GPU memory. A surface's generation changes on BeginDraw,
EndDraw, Scroll, Resize and virtual Resize/Trim, under the dcomp device lock that Commit also holds. Surfaces of
another device keep the Map readback (logged once). New counters in the private stats: `surface_snapshots`,
`surface_reuses`, `surface_map_readbacks`, `surface_downloads`.

**B+A measured (2026-12-09, U1 guest, s1184 at Wine b4c2ce74, 10 launches each, WSL VM load under 1.5 at each
start, grabs 11-16 ms apart).** Tab strip to text: before 320-550 ms (median 410, mean 416); with B+A 320-740 ms
(median 415, mean 433; the five quietest 378). No measurable change. A traced launch shows why: the readback stalls
are gone (no stall follows an Unmap any more), but the threads wait as long as before (frame to text: 149, 104 and
23 ms against 156, 132 and 35 ms), in the same three stalls per Commit (about 6 + 22 + 20 ms). These are the
command-stream drains that remain per Commit: `wined3d_swapchain_set_target_scene` at prepare and at publish, and
the drain after the clear-only present. On software GL the command stream is the bottleneck (it runs at 100% around
the frame), so every drain costs the full queue. B+A is a prerequisite: without it, removing the drains (C) would
still leave the Map waits. C is where the gain is.

**Rejected.** Mapping with `D3D11_MAP_FLAG_DO_NOT_WAIT` and a staging ring (a pipelined readback): still a CPU copy and
a CPU compositor per Commit, with a frame of latency; B is simpler and faster. Sharing the physical texture without a
snapshot: a `BeginDraw` after Commit would tear the shown frame. Making surfaces swapchains: changes the DComp object
model the application sees.

## Recommendation

1. **B + A** (dcomp, dxgi, one WineD3D export; X11 and Wayland alike). Measure with the startup script
   (`startup2.sh`) and `+d3d_perf`: expect the stall time on the compositor and UI threads in the tab-strip-to-text
   window to fall from ~390 ms to near zero, and the gap to shrink by the overlap gained (lab estimate 100-200 ms,
   unverified). Counters: `cpu_readbacks` per Commit should drop to zero for same-device surfaces.
2. **C**, measured separately (it touches the release ordering, the riskiest part).
3. **D**, after B shows what the CPU compositor still costs; also the route that makes X11 fast.
4. **E**, as G4B's next step on Wayland, once G4B's swapchain layers are in.

Each step is a separate branch and batch item; each keeps the CPU path as fallback and adds to the dcomp tests:

- a Commit after a draw shows the new content; a `BeginDraw` after Commit does not change the shown frame until the
  next Commit (snapshot rule);
- an unchanged surface is not copied again (generation rule; counter-based test via `wined3d_swapchain_get_dcomp_stats`);
- a surface on another device still composes (fallback);
- the existing probes on both routes (`scripts/test_g2_dcomp_probe.cpp`, `scripts/dwm-dcomp-alpha-visual-probe.cpp`,
  `scripts/check-dcomp-surface-screen.sh`), 32-bit and 64-bit, X11 and Wayland, composition default on.

## Not covered

The D2D DC render target's first-device cost and the editor's GDI readback (`dxgi_surface_GetDC`): separate items
after this one. A real-GPU measurement of the gap (the lab has software rendering only) should come with step 1, so
the improvement is known on hardware too.

## Sources

- `IDCompositionSurface::BeginDraw`, `EndDraw` (Microsoft Learn, dcomp.h).
- Mozilla bug 1617498 (WebRender native compositor on Linux/Wayland) and `gfx/layers/NativeLayerWayland.cpp`.
- M. Sisov, "Delegated compositing utilizing Wayland protocols for Chromium on ChromeOS", FOSDEM 2024.
- SceneFX 0.3 `corner_alpha.frag` and `wlr_scene_buffer_set_corner_radius` (as used by wexcomp, `WAYLAND_DCOMP_LAYERS.md`).
