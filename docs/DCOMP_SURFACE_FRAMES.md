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

**C: publication without drains (release-ordering argument, for sign-off before coding).**

*Why the drains exist today.* The command-stream (CS) thread reads the published scene straight out of the swap chain
when a present runs, not when it was queued: `swapchain->target_scene` (layers and their frames),
`composite_texture`, `dcomp_background` (`swapchain_composite_layers`, `dcomp_render_pixel`, `dcomp_update_shape`,
the GL and Vulkan present paths). The application thread replaces and frees those fields in
`wined3d_swapchain_set_target_scene`. Each drain makes the CS idle while that happens:

| # | Drain | What it protects today |
| --- | --- | --- |
| 1 | `wined3d_cs_finish` at the top of `wined3d_swapchain_set_target_scene` with `prepare` | the lazy creation of a producer's `dcomp_frame` (the CS reads that pointer in the producer's presents), and the frame and background reference counts (plain integers) |
| 2 | the same `wined3d_cs_finish` on the publish call (`prepare` FALSE) | the swap of `target_scene`, `composite_texture`, `dcomp_background` and the release of the old ones (`dcomp_scene_cleanup`): no queued present may read a freed frame, its `pixels`, or a freed background |
| 3 | `wined3d_cs_finish` after the `CLEAR_ONLY` present in `wined3d_swapchain_present` (dxgi's publish, and the revoke inside `set_target_scene`) | the revoke trick: `target_scene.layer_count` is set to 0 for the clear-only present and restored after, and the old scene is freed right after the present returns |

*Design.* The published scene becomes an immutable object: `struct wined3d_dcomp_scene` holding the layers (with
their frame references), the composite texture and the background, with a reference count that only the application
thread changes, under `wined3d_mutex` (as the frame counts are today). The swap chain keeps two pointers:
`app_scene`, which the application thread reads (`has_target_scene`, `dcomp_gpu_scene`, the resize check in
`wined3d_swapchain_present`), and `cs_scene`, which only the CS thread reads and writes. Publishing creates the
object, sets `app_scene`, and queues a CS operation `set_scene(swapchain, scene)` carrying one reference. That
operation runs in queue order: it swaps `cs_scene` and puts the old object on the swap chain's retired list (a lock
shared by the two threads, nothing else under it). The application thread empties the retired list at its next entry
under `wined3d_mutex` (prepare, publish, present, the frame refill in dxgi, swap chain destruction) and drops those
references there. Revoking publishes an empty scene the same way; the clear-only present composes `cs_scene` (just
the underlay), so the `layer_count` trick goes.

*Why ordering holds without the drains.*

1. **Every present sees exactly the scene published before it was queued.** `set_scene` and presents are on the same
   queue of the same device, so a present queued after a Commit runs after that Commit's `set_scene`, and one queued
   before runs before it. That is the order the application issued them, which is what the drains guaranteed, minus
   the wait.
2. **Nothing the CS reads is freed before the CS is done with it.** The CS reads only `cs_scene` and what it
   references. An object leaves `cs_scene` only on the CS thread, in `set_scene`; once it is on the retired list, no
   CS operation can reach it (later ones see the new pointer). Its last reference is then dropped on the application
   thread, which is the only thread that frees frames, backgrounds and scene objects.
3. **GPU objects are released in queue order, as WineD3D does for every resource.** Dropping the last reference to a
   frame's `gpu_texture` or the composite texture calls `wined3d_texture_decref` on the application thread, which
   queues the texture's destruction (`wined3d_cs_destroy_object`) behind everything queued before it. No GL call is
   made outside the CS (the rule in the frame comment stays).
4. **B+A's frame refill stays safe.** `wined3d_dcomp_frame_is_free` (reference count 1: only dxgi's cache holds the
   frame) now also means that no scene holds it, whether published, still queued, or retired and not yet collected.
   So the CS will not read that frame's CPU fields (`pixels`, size, `gpu_valid`) again, and the application thread
   may rewrite them. The refill's copy is queued, so it runs after every earlier present that sampled the old
   contents.
5. **Producer frames.** A producer's `dcomp_frame` is created the first time a scene names the producer. The pointer
   is written with a release store after the frame is fully set up (`InterlockedExchangePointer`). A producer present
   that is already queued either sees NULL (no capture, as today before the first Commit) or the finished frame.
   The CS writes only `presented` and the GPU contents; the application thread writes neither.
6. **Shape updates.** `dcomp_update_shape` runs inside the present on the CS and hands the region to the shape
   worker, which keeps the latest request per window. It reads `cs_scene`, so a region always belongs to the scene of
   the present that computed it; the queue order of presents gives the order of regions. Revoke (Integration's
   point): today the revoke's clear-only present runs with zero layers while the scene is still marked active, so
   `dcomp_update_shape` recomputes, and replaces or removes, the region for the empty scene. Only after that is the
   scene cleared. C keeps that order. The revoke publishes a real scene object with zero layers, and its clear-only
   present takes the composed path and updates the shape. A second `set_scene(NULL)` behind it marks the swap chain
   unbound, so no later present leaves the last region in place. As built, the stress context revokes the swap
   chain's binding halfway through and checks the screen afterwards. A region check needs a glass sheet target
   (DwmAlpha), which the dcomp tests do not set up; that is covered by the alpha probe runs.
7. **No new calls into win32u from the CS.** `set_scene` only swaps a pointer and appends to the retired list. The
   CS already calls user32/win32u inside presents (`GetClientRect`, `GetWindowRect`, `GetPropW`, `GetWindowRgn`,
   `CreateRectRgn`, `SetDIBitsToDevice` for transparent targets). C neither adds nor moves any. `SetWindowRgn` stays
   on the shape worker thread.

*What still waits, and why.*
- Allocation and resize keep their drains: a new composite size in `wined3d_swapchain_present`, and
  `dcomp_prepare_gpu_frame`. That is once per size, not per Commit.
- `WaitForCommitCompletion` keeps today's meaning, as built: it waits for the device lock, so the Commit's
  publication is queued and the next present on the command stream shows it. A fence there would need dcomp to keep
  the last Commit's bindings. That is a follow-up, if an application turns out to need the shown pixels at that
  call; the dcomp tests poll the screen and pass without one.
- Destroying a swap chain still drains, as WineD3D always does.
- Memory, condition 1 of B+A: if neither of a surface's two frames is free (the CS is more than one Commit behind),
  the refill waits for the oldest retired scene of that swap chain. That is a per-scene fence, not a whole-queue
  drain, and it limits the lag the same way frame latency limits presents. Frames stay at two per surface.

*Conditions of the Orchestrator's sign-off (2026-12-09), part of the design.*

1. **Queue bound.** Commits without presents could queue `set_scene` operations, and retire scenes, faster than the
   CS runs them. Each swap chain allows at most 3 scene objects that are queued, current on the CS, or retired and
   not yet collected. A publish that would make a fourth first collects the retired list. If that is still not
   enough, it waits on the fence of the oldest queued `set_scene` (signalled when the CS runs it), not on a drain.
   The bound covers composite textures and backgrounds as well as frames.
2. **Collection when idle.** Retired scenes are collected at every application entry: prepare, publish, present,
   dxgi's frame refill, `get_dcomp_stats`, and swap chain and device destruction. An application that commits once
   and never calls again keeps at most the scene it replaced, plus its textures and frames, until the swap chain
   goes. Condition 1 bounds that, and it is the same hold as today's `prepared_scene`.
3. **Producer frames, both sides.** The application side publishes a producer's `dcomp_frame` with a release store.
   The CS side reads it with an acquire load (`ReadAcquire` on the pointer, once per present). If a producer is
   destroyed while one of its presents is queued, its swap chain's final release already drains
   (`wined3d_swapchain_decref`), so the queued present runs first. Its `dcomp_frame` stays alive through the
   references of the scenes that name it, with `owner` cleared to NULL, as today. The last scene to drop it frees it
   on the application side.
4. **"Application thread" means any thread that holds `wined3d_mutex`.** dcomp's Commit and the surface draws run on
   different threads, and both enter WineD3D only under `wined3d_mutex`. Scene and frame reference counts change
   only under it. Lock order: `wined3d_mutex`, then the retired-list lock. Nothing else is ever taken while the
   retired-list lock is held: no `wined3d_mutex`, no other lock, no allocation, no call out. The CS thread takes
   only the retired-list lock, to append.
5. **The tests fail, not print.** `scene_drains` greater than 0 per Commit after warm-up fails the dcomp test. The
   200-Commit stress context runs at 64 and 32 bits.
6. **Rollback switch for one batch.** `WINE_DCOMP_DRAIN=1` restores the three drains, with the new objects still in
   place, so a field regression can be told apart from the rest of C. It is removed after C has run clean in one
   batch.

*C as built and measured (Wine `claude/dcomp-scene-publish` da8d5dc1, on B+A; 2026-12-09, U1, s1184, 10 launches
each, WSL VM load under 1.5 at each start, grabs 11-12 ms apart).* Tab strip to text:

| Build | Gap | Median | Mean |
| --- | --- | --- | --- |
| B+A | 330-450 ms, one launch 920 | 370 ms | 434 ms (374 without the 920) |
| C | 60-270 ms | 180 ms | 164 ms |

One launch of each set gave no reading (no frame or text found) and is left out. In the traced launches, from frame
to text:

| Thread | B+A | C |
| --- | --- | --- |
| UI thread | 147 ms in 35 stalls | 24 ms in 1 |
| Compositor | 101 ms | 16 ms |
| Editor GDI thread (`dxgi_surface_GetDC` readbacks) | 2 ms | 52 ms |

The GDI thread now takes the command-stream wait the others no longer take. That readback is the next item ("Not
covered"). The dcomp tests: no drain per Commit after warm-up. The stress context runs at 64 and 32 bits, also under
`warn+heap`: about 186 waits for a queued scene in 200 Commits, which shows the queue bound at work.

*Cross-device.* Two devices have two queues; neither the drains nor `set_scene` order them against each other. That
is unchanged.

*Tests C adds.*
- The dcomp tests at both widths, including the B+A snapshot and thread contexts.
- A stress context: 200 Commits with draws on a second thread and a revoke in the middle. Wine's heap checking is
  on (`WINEDEBUG=warn+heap`); the screen check runs after each tenth Commit.
- Releasing a swap chain with Commits still queued.
- A counter `scene_drains` in the private stats: 0 per Commit after warm-up.
- The probes on X11 and Wayland, composition on and off.
- The startup timing: the three stalls per Commit in the traced launch should be gone, and the gap should shrink.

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

A real-GPU measurement of the gap (the lab has software rendering only) should come with step 1, so the improvement
is known on hardware too.

## The 180 ms broken down, and E (2026-12-09)

Traces of the C build: `cposttr`, `cwait` (`+msg,+sync`) and `ccomp` (`+d3dcompiler`). Traced times run 10-40% long.

**What the text waits for.** The text shows when the editor thread finishes its first RichEdit `WM_PAINT`. When that
paint starts, the XAML UI thread sends the RichEdit `EM_GETTEXTLENGTHEX` (0x45F) from another thread, and it waits for
the whole paint: 114 ms in `cwait`. The text shows 0-2 ms after the paint ends.

| Part | Untraced | What it is |
| --- | --- | --- |
| Frame to paint start | 70-90 ms | XAML layout (with 18 + 13 ms gaps after DWrite calls, 16 ms of CS map stalls); the composition thread's swap-chain creation drain (24 ms) runs alongside. Not split further yet. |
| a. D2D's D3D10.1 device | 27 ms | CS initialisation drain |
| b. d2d1 shader compile | ~24 ms | `d2d_device_init` compiles the 5 shape vertex shaders and the pixel shader from HLSL source with `D3DCompile`, in every device |
| c. GDI paint into the DC | 6 ms | |
| d. First D2D draw | 25 ms | GLSL link on llvmpipe, seen as `GetDC(discard 0)` (D1) |
| e. BitBlt, rest of the paint | ~12 ms | |

Notepad creates three D2D devices in one process: two before the frame, one in the editor's paint. Each of them
compiled the same shaders.

**E, as built (Wine `claude/d2d-shader-cache` 3dde584d, on C).** d2d1 compiles the shape shaders once per process:
- One cache slot per shader, filled under an `INIT_ONCE`. A second device on another thread waits for the first
  device's result.
- The key is the whole compile input (source pointer, size and FNV-1a hash, entry point, profile, flags), checked on
  every use.
- A failed compile is not cached.
- The blobs are freed at DLL detach.
- `WINE_D2D_NO_SHADER_CACHE=1` turns the cache off.
- Test: two devices on two threads draw identical pixels. The d2d1 tests pass at 64 and 32 bits with the cache on and
  off.

**E, measured (U1, under the lock).**
- *Notepad*, 10 launches each, tab strip to text: C 110-230 ms (median 185), E 90-280 ms (median 160). The sets
  overlap; this is not a resolved gain.
- *Traced Notepad*: E takes the compile out of the editor's paint (device to render target: 36-54 ms before, 28 ms
  after). The paint total moved little (66 → 62 ms), because the draw's link and CPU work now overlap differently.
- *Second D2D program* (the d2d1 test with `--single`, hundreds of devices), 3 runs each: cache on 13.0/15.4/16.9 s,
  cache off 25.2/26.8/47.7 s. No regression in creation time, and a large gain where devices are created repeatedly.
- What E certainly saves in Notepad: two of three compiles per launch (CPU), one of them before the first frame.

All of these numbers are llvmpipe. On a real GPU the GLSL link (D1) costs a few ms. The HLSL compile (E) runs on the
CPU and costs the same there.

## Next: the editor thread (D, proposed 2026-12-09)

With C, the editor's GDI thread waited 52 ms between frame and text. The traced launches (`cposttr`, and `cshtr`,
the same with `+d3d_shader`) split it into two parts, neither of which is a readback stall:

1. **27 ms: D2D creates its own D3D device.** A D2D DC render target (`ID2D1DCRenderTarget`, d2d1
   `dc_render_target.c`) creates a D3D10.1 device (`DXGID3D10CreateDevice`) for itself. This is the first device on
   that thread, separate from the composition device.
2. **25 ms: one `GetDC` waits for D2D's first draw.** There are only two `GetDC` calls in the whole launch:
   - `GetDC(discard 1)` after D2D creates the GDI-compatible target. It returns at once.
   - The GDI paint into that DC takes about 6 ms, then `ReleaseDC`.
   - D2D's first draw is queued, and `GetDC(discard 0)` waits for it. During that wait the command stream compiles
     and links the GLSL program for D2D's draw on llvmpipe (47 ms with the trace on, 25 ms without). The copy itself
     is small.

   Mesa's on-disk shader cache is in use (Mesa 25.0.7, `~/.cache/mesa_shader_cache_db`). Turning it off
   (`MESA_SHADER_CACHE_DISABLE`) slowed the whole launch: first frame at 5.3 s against 3.5 s. So what is left is the
   GLSL front end and the link, which run on every launch anyway.

Both parts are on the critical path: in `cshtr` the `GetDC` ends about 35 ms before the text shows.

**Proposal D1 (d2d1 only, small):** when a D2D device context is created, queue one warm-up draw for each shape type
D2D uses first (a 1×1 target, the same state as a real fill), without waiting for it. The command stream compiles
and links those programs while the editor thread does other work: in `cposttr`, about 30 ms pass between the end of
the device creation and the first real draw, enough for the untraced 25 ms compile. The first real `GetDC` then finds the programs ready.
- Cost: one small texture and a few queued draws per device context.
- Nothing on the application thread waits.
- `WINE_D2D_NO_WARMUP=1` turns it off for one batch.
- Test: a d2d1 test that the first `GetDC` after a draw still returns the drawn pixels.
- Measure: the editor thread's stall per launch and the tab-strip-to-text gap. 10 launches each, under the timing
  lock.

**Not proposed:**
- *Honouring `GetDC`'s `discard`.* wined3d ignores it, but the call that passes 1 costs nothing here.
- *Removing the drains in `GetDC`/`ReleaseDC`.* The DC needs the bits now (the copy mode).
- *A GL program binary cache in wined3d.* It duplicates Mesa's, and the link would still run.
- *Sharing the composition device with D2D's DC target.* The application chooses the device.

The 27 ms device creation (part 1) is a later item, once D1 is measured. It needs a trace of the device creation on
its own.

**D1, as built and parked (Wine `claude/d2d-warmup` 6ba07dca, on F, 2026-12-10; not for a batch).** A new device
context queues one degenerate draw each for the triangle and curve shapes into a 1×1 target, without waiting
(`WINE_D2D_NO_WARMUP=1` turns it off). Test `test_first_draw_get_dc`. The d2d1 tests pass at 64 and 32 bits with and
without it. Two traced launches each (`+d3d_shader`, `+d3d_perf`):
- The warm-up links the right programs: with it, nothing new links at the editor's draw.
- It gains nothing. The editor calls `GetDC(discard 1)` about 2 ms after `DXGID3D10CreateDevice` returns, and that
  `GetDC` drains the command stream, so it now waits for the warm-up links (18-26 ms instead of 3-4 ms). The 30 ms
  window assumed above does not exist on this path: the GDI paint comes after that `GetDC`. The editor thread's
  stalls: 55 and 65 ms with D1, 50 and 66 ms without.
- Correction to part 2: with D1, `GetDC(discard 0)` still waits 17 ms with no link in it (23 ms without D1). Most
  of that wait is D2D's draw and the readback on llvmpipe; the link is about 6 ms of it, not 25.

**Later item: `GetDC(discard 1)` without a drain (wined3d, estimated 4-20 ms).** The first `GetDC` passes discard
but wined3d ignores it and waits for the command stream before creating the DC. Creating the DC without loading the
contents, or without waiting for the queued work, would take that wait off the editor thread. It is a stock wined3d
change: it needs a STOCK_CHANGES entry and tests like the other wined3d items. It comes after the device creation
item and the G note.

## F: a cheaper CPU compositor (2026-12-10)

Wine `claude/dcomp-cpu-fast` 4ce52880, on E. In the C/E traces, the CPU compositor (`swapchain_composite_layers`) was
the busiest command-stream work. Most of it was the antialiasing test for soft-border layers, which ran on every pixel,
and the `fminf`/`fmaxf` calls. The PE build does not inline those: every call goes into ucrtbase.

**As built.**
- Inline `fminf`/`fmaxf` helpers with the same results as ucrtbase's, NaN and signed zeros included. Identical output
  holds by construction.
- A per-row mask for the antialiasing test. For each soft layer it finds, from the layer's inverse transform, the x
  ranges where a pixel's footprint crosses the frame or clip edge (the inner rectangle leaves out the corner radii),
  padded by 2 px. Pixels outside the mask cannot need antialiasing. Pixels inside it get the full, unchanged test.
  Any non-finite value marks the whole row. The mask is conservative under any transform.
- `WINE_DCOMP_CPU_FAST=0` restores the old path. A `+dcomplayers` trace prints a hash of each composite.
- Test `test_cpu_composition_fast`: a rotated (27°), rounded-clip, soft-border visual. A child process composes the
  same scene with `WINE_DCOMP_CPU_FAST=0`, and the screen hashes must be equal.
- The dcomp tests pass at 64 and 32 bits with F on and off. The `+dcomplayers` hash sets of the whole dcomp test run
  are the same with F on and off, apart from one frame whose timing varies between runs (it shows in both
  configurations across repeated runs).

**Measured (U1, under the lock, one build, F switched by the variable, the four configurations interleaved, 11 rounds).**
Notepad, tab strip to text, median:

| | F on | F off |
| --- | --- | --- |
| 8 CPUs | 150 ms (11 launches) | 160 ms (11) |
| 2 CPUs (`taskset -c 0,1`) | 180 ms (10; 1 miss) | 255 ms (8; 3 misses) |

A miss is a launch where the frame or text was not found in the grabs.

Composition CPU per launch (perf, 2 CPUs, all `wined3d_cs` samples in the compositor's functions plus ucrtbase):
about 72 ms with F, 315-345 ms without (two launches). With F the ucrtbase share falls from 356-381 samples to 11 and
the antialiasing test from 122-141 to 7. On 8 CPUs the compositor runs beside the other work, so the gain shows
mostly when CPUs are scarce.

**The yield loop (BNPAD-17).** In the same perf launches, the threads waiting on the command stream spin in
`wined3d_pause`, `NtDelayExecution(0)` = `NtYieldExecution` (`getrusage`, `sched_yield`, `getrusage`). The spin never
blocks. In the frame-to-text window it took 47-95 ms of CPU, 9-17% of the pinned Wine threads' samples. Most of it is
in the thread pool, Notepad's UI thread and the DWM compositor thread. A blocking wait (an event the command stream
signals when idle) is the candidate fix; it is a separate item.

**BNPAD-17, as built (Wine `claude/wined3d-cs-block` 0f6df4a2, on F, 2026-12-10).** After the unchanged spin, a
waiting thread blocks on the queue's tail (`RtlWaitOnAddress`); the command stream wakes it after each tail change
while anyone waits, and at teardown. Measured on one build, the old loop switched back on with
`WINE_D3D_CS_CLIENT_YIELD=1`, 11 interleaved rounds:

| Frame to text, median | Blocking | Yield loop |
| --- | --- | --- |
| 8 CPUs | 150 ms (11) | 150 ms (11) |
| 2 CPUs | 150 ms (11) | 180 ms (9; 2 misses) |

In the 2-CPU perf launches (two each), the yield-loop samples between frame and text fell from 112-121 to 5-10, and
the Wine threads' samples in that window from about 730 to 460. Notepad's UI thread: 74-97 against 119-165.

## E, slice 2: several composition surfaces per target (design note, 2026-12-13)

Slice 1 (`claude/g4b-slice1`) shows a scene as compositor layers when it holds exactly one composition surface (a pair
of snapshot frames, one layer) beside swap chains; any other scene keeps the CPU route. This note sizes the next step
against what Notepad 11.2609 x64 does under Wine (UWP lab, startup, typing, menus, Ctrl+S; composition on and off
nearly identical).

### What the numbers ask for

- Surfaces per scene: typical 0 or 1, maximum 2, all portal surfaces; no swap chain or other content layers.
- About 455 redraws and 30 committed scenes per run: 208 with 7 layers / 1 surface, 182 with 7 / 0, 33 with 13 / 0,
  2 with 13 / 1, 21 with 14 / 2 (bursts while typing and in menus), 9 with 2 / 0. Peak about 90 redraws a second.
- Up to 9 targets per device, 3 of them in nearly every scene; the 13- and 14-layer scenes are popups and menus.

Slice 1 serves the 1-surface scenes only if the other 6 of their 7 layers are something the layer route can express.
**Open question, to answer first (a census, no code):** what are the other layers? `dcomp_layers_plan` accepts
swap chain frames and (slice 1) one surface pair; every other visual with content (a solid colour, a bitmap or
retained frame that is not a surface, an effect) sends the whole scene to the CPU route with the reason traced. If the
6 are solid or empty visuals, slice 2 is the surface count; if they are other content, slice 2 first needs those
content kinds as layers (a solid colour is a 1x1 buffer stretched, or a wexcomp rectangle; a clip or transform that
only moves and clips is already expressible). `+dcomplayers` reasons on a Notepad run answer it: count them per
reason before writing any slice 2 code.

### Mechanism

1. **N pairs per scene.** The restriction in `dcomp_layers_plan` ("more than one composition surface") goes. Each
   surface already owns its own frame ring in dxgi (`struct dcomp_surface_frames`), so each gets its own pair and layer;
   the scene's order gives the z order, as for swap chains. The ceiling is `WINED3D_DCOMP_MAX_LAYERS` (128), far above
   the 14 measured. Layers a scene no longer holds are hidden (the shown-id list of slice 1 already does this).
2. **A pair belongs to a target, not to a swap chain.** Slice 1 requires the two frames' home swap chain to be the
   one that shows them. With up to 9 targets on one device a surface visual can sit in any of them (and, rarely, in
   two). The layer lives on the target window's DC, so the pair record moves from the swap chain's list to a
   per-(surface, target) entry made at plan time, owned by the target's presenting swap chain and found from the
   frame (the pair pointer already is the lookup). A surface shown by two targets gets two layers over the same two
   dmabufs: export the textures once, import them per layer, and track release per layer, since a buffer is free only
   when every layer that imports it has released it. Rare enough to get the correct slow answer first (fall back to
   the CPU route when a surface is shown by more than one target).
3. **Buffer reuse stays as in slice 1:** before a frame is refilled, its buffer must have been released by every layer
   that holds it; otherwise a fresh frame (CPU route for that Commit). With N surfaces the chance that at least one
   buffer is still held at a Commit is N times higher; the counter that measures it is `cpu_compositions` per Commit
   with a reason (`buffer not released`, to add), and a third buffer per pair is the remedy if it shows.
4. **Per-Commit cost.** Each surface layer costs one `glFlush` and one `show` only when its shown buffer changed
   (slice 1 already skips an unchanged one). Scenes of 7 to 14 layers with 1 to 2 changed surfaces should cost
   2 compositor commits, not 14; measure with `layers_shown` against `layer_scenes`.

### Order of work

1. Census of the non-surface layers on Notepad (`+dcomplayers` reasons per scene); report the split.
2. Per-(surface, target) pairs and N pairs per scene behind the same flag; test: two surfaces in one scene (both
   shown, both snapshot rule, one released while shown), and the compositor-output check of
   `scripts/check-wayland-dcomp-layers.sh` extended to two surfaces.
3. A surface in two targets: the CPU route, then per-layer release if the census shows it matters.
4. Only then default on; until then each step stays behind `WINE_EXPERIMENTAL=dcomplayers` and the default route stays
   byte-identical (x11fx MAXDIFF 0, dcomp 0 failures).

### Not covered

Surfaces with a transform other than offset and positive scale, soft clips, or effects (same limits as swap chain
layers); virtual surfaces (their tiles are the CPU route's); anything X11 (the fallback keeps working untouched).

## Sources

- `IDCompositionSurface::BeginDraw`, `EndDraw` (Microsoft Learn, dcomp.h).
- Mozilla bug 1617498 (WebRender native compositor on Linux/Wayland) and `gfx/layers/NativeLayerWayland.cpp`.
- M. Sisov, "Delegated compositing utilizing Wayland protocols for Chromium on ChromeOS", FOSDEM 2024.
- SceneFX 0.3 `corner_alpha.frag` and `wlr_scene_buffer_set_corner_radius` (as used by wexcomp, `WAYLAND_DCOMP_LAYERS.md`).
