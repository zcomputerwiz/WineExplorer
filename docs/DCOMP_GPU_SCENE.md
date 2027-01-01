<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# D: a GPU route for the general DirectComposition scene (design note, 2026-12-10)

Status: signed off by the Orchestrator (2026-12-10) with four amendments, all included here: the exactness bound,
the shader compile timing, the conflation test set, and why the edge bound is exact. D-GPU 1a (whole-pixel scenes)
is built; the rest is not (see the last sections). This is option D of `DCOMP_SURFACE_FRAMES.md`: "replace the CPU reference compositor, where the renderer
allows, with a GL pass". It comes after B+A (GPU snapshots of composition surfaces), C (publication without drains),
E (the d2d1 shader cache) and F (the cheaper CPU compositor). The facts below are from Wine
`claude/dcomp-cpu-fast` 4ce52880.

## Why

- **Most scenes still use the CPU compositor.** It composes every scene the narrow GL route (`dcomp_gpu_scene`) turns
  down. That route takes only opaque layers at opacity 1, with no clip, unit scale and whole-pixel offsets. XAML's
  island scenes are premultiplied and use soft borders, so Notepad's scenes, and by the same rule most WinUI 3 scenes,
  go to the CPU.
- **F made the CPU compositor cheaper, but its cost still grows with the window size.** With F, Notepad's
  composition takes about 72 ms of CPU per launch on 2 CPUs (315-345 ms without F). Each composition:
  - walks every pixel of the client area in float;
  - downloads every GPU snapshot (`dcomp_prepare_layers` -> `dcomp_read_texture`);
  - uploads the whole composite (`composite_texture`, SYSMEM -> TEXTURE_RGB);
  - blits it to the drawable.
- **On a real GPU, the CPU route is the slow part.** The downloads and the upload are bus transfers, and each
  download waits for the GPU to finish the snapshot. B+A and C removed the waits on the application's threads; the
  command stream still has them.
- **Every other system composes on the GPU.** DWM, the Wayland compositors (SceneFX's rounded corners included) and
  Chromium viz all compose retained layers as textures (table in `DCOMP_SURFACE_FRAMES.md`).

## What the CPU compositor does (the reference D must match)

The scene is a flat array of layers in tree order. `subtree_end` gives each layer's children. A layer holds:

- a frame (CPU pixels, a GPU texture, or both), or a swapchain;
- an absolute 2x3 transform (`m11..m32`, screen from layer);
- the frame size;
- an optional clip rectangle in layer space, with four elliptical corner radii;
- `opacity` and `opacity_mode`;
- `interpolation_mode` (nearest or bilinear);
- `ignore_alpha`;
- `soft_border`.

Per output pixel, `dcomp_render_pixel` walks the tree:

1. Map the pixel centre to layer space with the inverse transform. A layer with `|det| < 1e-7` draws nothing,
   children included.
2. **Clip.** Outside the clip, the layer and its whole subtree draw nothing. Every ancestor's clip applies to its
   descendants, each in its own layer's space.
3. **Opacity groups.** `opacity_mode` 0 (LAYER) composes the subtree into an isolated buffer at opacity 1, then blends
   that buffer once with the layer's opacity. Mode 1 (MULTIPLY) passes the product of the opacities down to each
   descendant.
4. **Content.** The frame is sampled at the pixel centre, clamped to `[0, size - 0.5]`. Nearest uses `(unsigned)u`;
   bilinear interpolates the premultiplied components, with taps clamped to the bitmap. `ignore_alpha` makes alpha 1.
5. **Blend.** Premultiplied source-over: `dst = src * o + dst * (1 - src.a * o)`.
6. **Soft borders.** Where `dcomp_pixel_needs_aa` says a pixel crosses a soft layer's frame or clip edge, the whole
   tree is rendered at 8x8 sub-sample positions and averaged. The clip and frame-bounds tests use the sub-sample
   position; colour still comes from the centre. HARD layers test only the pixel centre, even under a SOFT ancestor.
7. **Underlay.** It is the GDI capture: `dcomp_capture_background` BitBlts the window, or its parent for islands,
   into `background->bitmap`. Without a background, the start is transparent black.
8. **Quantization.** The result is quantized once, at the end, to BGRA8 (`* 255 + 0.5`, clamped to 1).

The composite then goes to one of these outputs:

- the GL drawable (a blit, then SwapBuffers);
- GDI `SetDIBitsToDevice`, for DwmAlpha top-level targets (`dcomp_alpha_window`; since OS-211 only those without a drawable that has alpha);
- the Vulkan swapchain (the same CPU composite).

`dcomp_update_shape` / `dcomp_shape_region` evaluate `dcomp_render_pixel` again, at pixel centres, for glass sheet
targets (`dcomp_shape_root`). That is a second CPU walk, and it needs CPU pixels for every frame.

## Design

A new function, `swapchain_gl_composite_scene` (GL renderer, on the command stream), sits in `swapchain_gl_present`
between `swapchain_gl_composite_opaque` and `swapchain_composite_layers`. It takes every scene the GL route can
express (the qualification rule below). Everything else stays on the CPU compositor, unchanged, and that compositor
remains the reference for tests.

**Target.** The scene is composed into an offscreen colour texture the size of the client area: RGBA16F where the
context can render to and blend into a float target, otherwise RGBA8. That needs GL 3.0, or ARB_texture_float plus
ARB_color_buffer_float with ARB_framebuffer_object. The float target keeps one quantization at the end, as the CPU
compositor does. It is not exact: half floats have an 11-bit significand and the CPU uses float32, so a value near a
.5 rounding boundary can round the other way. The bound is ±1 per channel with RGBA16F. With RGBA8 every blend
rounds, so the bound is ±1 per overlapping layer. A final pass writes the drawable through the existing
blitter, so the drawable path stays the same as today.

**Underlay.** The GDI capture stays as it is: it is GDI, so it is CPU work. Its bitmap is uploaded into a texture
only when the capture changes, and it is the first draw into the target. Without an underlay the target is cleared
to transparent black, as the CPU compositor starts (opaque black in 24-bit drawables, as the GL route does today).

**Layers.** One textured quad per layer that has content, drawn in tree order. The vertex shader maps the frame
rectangle through the layer's transform. If the layer or any ancestor is SOFT, the quad is grown by 1 px in screen
space so edge coverage can be drawn. The fragment shader computes, in this order:

1. **Layer-space position** from the inverse transform (uniforms), the same algebra as `dcomp_render_pixel`.
2. **Clip coverage, for the layer and every clipping ancestor.**
   - The ancestors' inverse transforms, clip rectangles and radii are a uniform array. Its size is fixed
     (`WINED3D_DCOMP_GPU_CLIPS`, 8). A deeper chain of clipping ancestors sends the scene to the CPU.
   - A HARD test is the CPU's `dcomp_inside_clip` at the pixel centre: rectangle, then each corner's ellipse.
   - A SOFT test is the fraction of the 64 sub-sample positions inside, as on the CPU. A pixel takes the 64-sample
     loop only where a signed-distance bound puts the clip or frame edge within 1.5 px of the pixel centre. Elsewhere
     coverage is exactly 0 or 1. This is the GPU form of F's row mask.
   - Why the 1.5 px bound is exact: every sub-sample lies within 0.71 px (half the pixel diagonal) of the pixel
     centre. If the edge is farther than that from the centre, all 64 sub-samples are on the same side as the
     centre, so the 64-sample average equals the centre test: 0 or 1. The distance is measured in screen pixels. A
     layer-space distance is divided by the inverse transform's largest stretch, and an elliptical corner uses a
     lower bound of its distance. Both can only underestimate, which sends more pixels to the loop, never fewer.
     So the GPU's choice of pixels never changes a result, even where it differs from the CPU's
     `dcomp_pixel_needs_aa` (the CPU's sampled pixels with every sub-sample inside also average to the centre test).
3. **Content.**
   - Nearest uses `texelFetch` at `(int)clamp(u)`, which is exact.
   - Bilinear uses four `texelFetch` taps, weighted in the shader with the CPU's formula and clamping. Not
     `GL_LINEAR`: llvmpipe and many GPUs use 8-bit filter weights, and the result would depend on the driver.
   - `ignore_alpha` makes alpha 1.
4. **Output.** The colour (premultiplied) times opacity times coverage. Fixed-function blending does the source-over:
   `glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA)`, with the alpha channel blended the same way.

**Opacity groups.**

- MULTIPLY: each layer draws with the product of its ancestors' opacities, as on the CPU.
- LAYER with opacity 1 is the same as MULTIPLY, so it is drawn the same way.
- LAYER with opacity < 1 needs isolation:
  - When the subtree has one content layer and no children, the group is the same as that layer with the group
    opacity. It is drawn directly.
  - Otherwise the subtree is drawn into a temporary target (the bounding box of the subtree, clipped to the client
    area; same format as the main target), then drawn into its parent with the group's opacity and clip coverage.
  - Temporaries come from a small pool per swap chain, which keeps the last sizes.
  - Nesting is bounded by `WINED3D_DCOMP_MAX_LAYERS`. More than 4 live temporaries sends the scene to the CPU.

**Soft borders and sub-sample conflation.** The CPU renders the whole tree per sub-sample. D multiplies each layer
by its own coverage. These are equal except where two soft edges of different layers fall in the same pixel. There,
coverage times colour differs from the true sub-sample average (the conflation artifact every per-layer
antialiasing compositor has; SceneFX has it too). The difference is limited to those pixels. The test bound below
allows for it. A full-scene 8x8 pass, kept for those pixels only, is rejected: two passes for an artifact that
DWM itself has.

**Frames.**

- A frame with `gpu_valid` is sampled from `gpu_texture` directly. That covers B's snapshots and swapchain captures,
  so there is no download.
- A frame with CPU pixels only (another device's surface read back by Map, `create_from_pixels`) is uploaded once
  into a texture kept with the frame. It is re-uploaded when the frame is refilled; the frame's generation tells.
- No frame is downloaded on the GL route.

**Shaders.** A handful of GLSL programs, keyed by: SOFT or HARD, nearest or bilinear, the number of clips (0, 1-2,
3-8), and the group pass. They are compiled once per GL context, the first time a scene needs them.

- On llvmpipe a link costs about 25 ms (measured for D1).
- A compile on the command stream delays every present queued behind it, including a CPU-route frame. So the
  programs are compiled one per present, starting only after the first frame of the swap chain's scene has been
  presented. Each present compiles at most the next missing program after it has presented its frame. Frames go to
  the CPU until the programs the scene needs are ready; the switch is per frame.
- D-GPU 1 measures this: the time to the first and the second frame, D on and off, on 8 and 2 CPUs. If the second
  frame is later with D, compiling on a context of its own (a shared GL context on a worker thread) is the next
  step.

**Qualification (the CPU compositor keeps these).**

- Not the GL renderer: Vulkan and no-3D. Vulkan gets the same design later, as its own item.
- No FBOs, or no GLSL 1.30 (`texelFetch`).
- `dcomp_alpha_window` targets. Their output goes through GDI, so a download of the composed frame would be needed
  anyway. They could take D plus one download later; that is not in the first step.
- Glass sheet targets that compute a shape (`dcomp_shape_root`). `dcomp_shape_region` needs CPU pixels for every
  frame. A GPU shape (the composed alpha read back at half coverage) is a later item. Since 2027-01-01 (BGFX-74) the
  GPU says first whether any pixel is less than half covered; an opaque sheet, which a main window mostly is, is not read back.
- More than 8 clipping ancestors on one layer, or more than 4 live group temporaries.
- A layer whose transform is not finite.
- `WINE_DCOMP_GPU=0` turns D off for one batch, as F's switch does.

`dcomp_has_opaque_cover` and the existing narrow route stay. The narrow route is a subset of D and is removed once
D has run clean in one batch.

**Ordering and threads.** D runs entirely inside the present on the command stream. It reads only `cs_scene` (C's
invariant), its frames and the swap chain's pool. Nothing changes on the application's threads, in the publication
order, or in the app_scene/cs_scene rule. It adds no win32u calls; it removes the per-pixel work, not the
`GetClientRect` that is already there. Releasing the pool's textures and the frames' upload textures goes through
`wined3d_texture_decref` on the application thread, queued as C does today (scene release). The pool belongs to the
swap chain and is released with it.

## Tests

- **Reference comparison, in the dcomp tests.** Each scene is composed twice, in the same process where possible,
  by GPU and by CPU (`WINE_DCOMP_GPU=0` in a child, as F's test does), and the screen pixels are compared.
  - The scenes: rotated (27°) and scaled layers; nearest and bilinear; rounded clips HARD and SOFT; a nested clip
    chain; LAYER groups at opacity 0.5 with overlapping children; MULTIPLY; `ignore_alpha`; an underlay.
  - The conflation set: the CPU side marks every pixel where two or more layers have fractional coverage (some but
    not all of the 64 sub-samples inside). Only these pixels may show the conflation difference.
  - Outside the set, every pixel stays within the bound: ±1 per channel with RGBA16F, ±1 per overlapping layer with
    RGBA8.
  - Inside the set, pixels are exempt but counted. The count, and the largest difference there, are traced.
- **Counters.** `gpu_compositions` counts D's compositions, and `cpu_compositions` must stay 0 for qualifying scenes
  after warm-up. A new counter, `gpu_scene_fallbacks`, carries a reason code (traced under `+dcomplayers`), so the
  tests check that a scene does not fall back.
- The dcomp tests at 64 and 32 bits, D on and off. The B+A, C and F tests keep passing unchanged.
- The probes (`scripts/test_g2_dcomp_probe.cpp`, `scripts/dwm-dcomp-alpha-visual-probe.cpp`,
  `scripts/check-dcomp-surface-screen.sh`) on X11 and Wayland, composition default on.
- Notepad startup timing on U1: 8 and 2 CPUs, interleaved, D on and off. Plus composition CPU per launch with perf,
  as for F.

## Expected effect, and what is not known

- **On the lab's llvmpipe**, D moves the composition from scalar C to llvmpipe's JIT, which is vectorised and runs
  on its own threads. It also removes the downloads and the composite upload. How that nets out on 2 CPUs is not
  known, because llvmpipe's threads compete with the application's. It must be measured before anyone claims a
  gain. If D is slower than F on llvmpipe with 2 CPUs, the qualification gets a "software renderer" rule and D stays
  for hardware.
- **On a real GPU**, the composition becomes a few draws, and the transfers per frame (snapshot downloads, composite
  upload) go away. The lab cannot measure this: it has no GPU. The owner's host can run the Windows side only. The
  claim stays unverified until a hardware run (the "Not covered" item of `DCOMP_SURFACE_FRAMES.md`).
- The first frame keeps the CPU route while the shaders compile, so D does not shorten the time to the first frame.
  It shortens every later frame.

## Steps (each its own branch and batch item)

1. **D0, a census.** A `+dcomplayers` dump of each composed scene's features (layer count, soft/hard, clip depth,
   group count, interpolation). Run it on Notepad, the Calculator and a Chromium popup. It decides whether the first
   step needs groups. Small, trace only.
2. **D1, the route without groups.**
   - Layers, clips at any depth up to 8, SOFT and HARD, MULTIPLY and single-leaf LAYER groups.
   - The float target, the shaders compiled one per present after the first frame, the qualification and fallback
     counter, the tests above, and the first- and second-frame timing.
   - `WINE_DCOMP_GPU=0` off switch.
   - This item's name collides with the parked d2d warm-up "D1". It goes into KNOWN_BUGS/STOCK_CHANGES as
     "D-GPU 1" to tell them apart.
3. **D-GPU 2: isolated groups**, with the temporary pool. Only if the census shows LAYER groups with opacity < 1 over
   more than one layer.
4. **D-GPU 3: the alpha-window output** (one download for `SetDIBitsToDevice`) and the GPU shape for glass sheets.
   That takes Chromium's popups off the CPU.
5. **Vulkan**, the same design in a Vulkan pipeline, as a separate item.

## D0: the census (2026-12-10)

Wine `claude/dcomp-scene-census` ad63f2a0, on F: `+dcomplayers` prints, for each scene the command stream takes
(`dcomp_scene_apply`), the layer features above. It reads plain scene data and makes no win32u call. Run on U1 (s1184):
Notepad twice, once as it starts and once while typing into the editor, plus the dcomp tests at 64 bits. Calculator
and Chromium are not installed in that prefix, so they are not counted yet.

| Source | Scenes | Feature set |
| --- | --- | --- |
| Notepad, both runs | 36 | all identical: 7 layers, 1 with content (a GPU snapshot), 5 SOFT, 5 bilinear, no clip, no group, no fade, no transform, whole-pixel offsets, premultiplied (not `ignore_alpha`) |
| dcomp tests | 2696 | 2693 with no clip, no SOFT, no fade, no transform; 2 with a rotated, rounded-clip SOFT layer (F's test); 1 with a fade |

Notepad's three island scenes (287x32, 1268x33, 1268x32) go to the CPU only because they are premultiplied: the narrow
route requires `ignore_alpha`. Their other features are exact without sub-samples or filtering:

- **SOFT at whole-pixel translation, without a clip.** Every pixel footprint maps to a whole texel square, so it is
  either inside the frame or outside it. `dcomp_pixel_needs_aa` never says yes, and SOFT equals HARD.
- **Bilinear at whole-pixel translation.** Every pixel centre maps to a texel centre, so the weights are 1 and 0, and
  bilinear equals nearest.

**Consequence for the steps.** D-GPU 1 starts with the subset that the census shows in use. Its scenes have only
whole-pixel translations, any number of layers, MULTIPLY opacity or single-leaf LAYER groups, and no clip. SOFT and
bilinear are allowed there, by the two arguments above. One GLSL program does it: a texel fetch, times opacity, with
premultiplied blending over the underlay. It needs no float target: one blend per pixel with opacity 1 is exact in
RGBA8, and with fades the bound is ±1 per overlapping layer as written. This takes all of Notepad's scenes and nearly
all of the dcomp tests' scenes off the CPU. Clips, transforms, sub-pixel offsets and isolated groups follow as
D-GPU 1b, with the float target and the full shader set as designed above. The census is repeated on Calculator and
a Chromium popup before D-GPU 1b, when a prefix has them.

**Calculator and Chromium (2026-12-10).** The same trace was run on U1, s1184 with ad63f2a0:

- **Calculator** (11.2607 on XamlShim 0.3.5) makes no scene. It draws through Uno's Skia Win32 backend, which creates
  no DirectComposition device: a traced launch has no `dcomp` or `dcomplayers` line.
- **Chromium** (156, `--no-sandbox`) was run in app mode with a `<select>` opened by a click, and in a normal window
  with the app menu open. Its 7 scenes all have one feature set: 6 layers, 1 with content, all bilinear, whole-pixel
  offsets, no clip, no SOFT, no fade, no group, no transform. These are the main window (opaque, `ignore_alpha`,
  792x596) and the popups (premultiplied; the select list is 500x226).
  - Every one is inside D-GPU 1a's features.
  - The main window falls back only when its content frame exists only on the CPU ("gpu 0 cpu 1" in the census;
    reason `frame`).
  - The select list was composed (CPU, 500x226) and draws correctly. It looked black only in `xwd -root` grabs, the
    lab capture artifact of B136: a plain whole-root XGetImage of the same screen shows the list, and the popup's X
    window is on top, unshaped and not redirected.
- **Notepad, typing.** The earlier Notepad "typing" run did not type: `xdotool` was missing on U1, and the script
  discarded its errors. Installed and run again: 60 scenes with the same single feature set.

**Consequence for D-GPU 1b.** None of the three applications uses a clip, a transform, a sub-pixel offset, SOFT at a
fractional position, or an isolated group. 1b's features appear only in the dcomp tests: 2 rotated rounded-clip
scenes. What keeps an application's scene off the GPU is a CPU-only content frame. Uploading that frame is the
smaller next step.

On llvmpipe the gain for Notepad is bounded by what F left: about 72 ms of composition CPU per launch on 2 CPUs, plus
one snapshot download per composition. The measurement in D-GPU 1 decides whether the software-renderer rule applies.

## D-GPU 1a: whole-pixel scenes (2026-12-10)

Wine `claude/dcomp-gpu-scene` a1c8b3b1 (94b1ed97, then the underlay test c5c204e7 and the style read a1c8b3b1), on F
(4ce52880). `swapchain_gl_composite_scene` runs in the GL present after
the WGL layer route and the narrow opaque blit, and before the CPU compositor.

**Qualification** (`dcomp_gpu_scene_qualify`, on the scene itself; reason codes `WINED3D_DCOMP_GPU_*` in
`include/wine/wined3d.h`). The route takes a scene only when all of these hold:

- every layer is `m11 = m22 = 1`, `m12 = m21 = 0`, with finite whole-number `m31`/`m32` (`floorf(m) == m`, the
  rounding the CPU's whole-pixel arguments rely on);
- no layer has a clip;
- every LAYER group (opacity mode 0) whose effective opacity is below 1 holds at most one content layer; MULTIPLY
  passes its opacity down;
- at most 8 content layers draw (layers at effective opacity 0, and their subtrees, are skipped as the CPU skips
  them);
- each frame is valid on the GPU, B8G8R8A8 or R8G8B8A8 UNORM without a colour fixup, and its texture is at least the
  frame's size;
- the window is not layered, GLSL is 1.30 or later, and the program for that layer count is compiled.

  The layered style is read once per Commit, on the application thread (`dcomp_scene_publish`), so the CS makes
  no win32u call. A window that becomes `WS_EX_LAYERED` without a later Commit keeps the GPU route until the next
  Commit. That limit is accepted.

Anything else composes on the CPU: `gpu_scene_fallbacks` counts it and `gpu_scene_reason` keeps the last reason (in
the private dxgi stats). `WINE_DCOMP_GPU=0` turns the route off (reason 1).

**The pass.** One fragment program per content-layer count (1 to 8), unrolled. It starts from the CPU's underlay:
`dcomp_capture_background` into the composite texture when there is a background and no opaque cover, else
transparent black. Then, per layer and in drawing order, `texelFetch` at the pixel minus the layer offset, alpha
forced to 1 for `ignore_alpha`, and `c = s*o + c*(1 - s.a*o)` in float, as `dcomp_blend`. The result is written once,
without GL blending, to the drawable. SOFT and bilinear need no special case at whole-pixel offsets (D0).

**Compile timing.** A program is compiled on the CS after a CPU-composed present, at most one per present, so the
first frame never waits for it. Programs live in `wined3d_device_gl` and are deleted with the blitter.

**Tests** (`dlls/dcomp/tests/dcomp.c`, `test_gpu_scene`):

- Two scenes are composed with the route and in a `WINE_DCOMP_GPU=0` child, then compared on screen at 200x200:
  - plain: a premultiplied, half-transparent swap chain under an opaque SOFT, bilinear surface;
  - fade: the same scene, with the root MULTIPLY at 0.75 and the surface a single-leaf LAYER at 0.6;
  - underlay: the plain scene in a window with a painted GDI background and no opaque cover. The window is filled
    with one colour first, then with two colours (top and bottom halves). Pixel checks confirm the current
    background, not a stale capture, with its halves the right way up and A blended over it.
- All three scenes differ by 0 pixels at 64 and 32 bits. The bound would allow ±1 per layer with fades.
- Four scenes must fall back, each with its reason: a clip, a 60.5 offset, a 1.5 scale, and a LAYER group at 0.5 with
  two layers.
- dcomp tests at both widths, route on and off: 0 failures. With the route on, 4094 tests at 64 bits and 4086 at 32
  bits.

**Startup timing.** Notepad on U1 (s1184, llvmpipe), 11 interleaved launches each way. "Frame" is the first grab with
the tab strip drawn, "text" is the first with the editor text drawn, and "gap" is the time between them. The figures
are medians. On 2 CPUs, 8 of 22 launches showed no window within 12 s (3 with the route on, 5 off): this is the known
lab quirk, and those launches are left out.

| | Route on | Route off |
| --- | --- | --- |
| 8 CPUs: frame / text / gap (ms) | 2580 / 2730 / 150 | 2560 / 2730 / 140 |
| 2 CPUs: frame / gap (ms), n | 2655 / 120, 8 | 2680 / 180, 6 |
| `wined3d_cs` threads' CPU in the first 10 s (ms, 6 launches each) | median 455 (230-790) | median 380 (270-690) |

Notepad's scenes take the route: a traced launch compiles one program (1 layer), and no fallback follows. Startup does
not change measurably on 8 CPUs. On 2 CPUs the second frame comes about 60 ms sooner, but there are too few launches
to claim it. The CS threads' CPU is dominated by the application's own rendering, and its spread is wider than the
composition's share (F left about 72 ms per launch). So the per-launch saving is under what this measurement can
resolve, and there is no regression.

## D-GPU 1d: clips at whole pixels (2026-12-28)

Wine `claude/dcomp-gpu-clip` 0de0f7c4. A clip, and those of the ancestors, become one rectangle per content layer in whole target pixels (`dcomp_gpu_clip_edge`: the first pixel whose
centre is inside, as `dcomp_inside_clip` tests). A SOFT edge has to be at a whole pixel; radii go to the CPU. The rule for a scene is now separate from that for its frames, because a
present has to know it too: only the narrow route's scenes kept their frame on the GPU, so that the target's own swapchain, presenting into any other scene, had a CPU frame (reason
`frame`). That was every present of Copilot, whose scenes are never opaque, and of Edge while it is resized. Numbers: `STOCK_CHANGES.md`, BGFX-17.

## D-GPU 1b: scales, round and soft clips, CPU frames (2027-01-01, BGFX-84)

Wine `claude/gpu-scene-clips`. The census was repeated on Notepad with its menus open: a WinUI menu is two content layers, a 1x1 plain colour (a CPU frame of another device) scaled by 4096 below a SOFT rounded clip, and the
entries over it. Instead of coverage computed for each layer, as designed above, the program does what the CPU compositor does: where an edge goes through a pixel it composes the scene at 64 places. So there is no conflation
difference, and the test bound is 1. Only the pixels on an edge pay for it. The shape of a glass sheet is read from a mask that the same program draws (the "GPU shape" of step 4). Programs are made when they are needed first:
WinUI has a Direct3D device for each menu, so "after the first frame" meant after the first frame of every menu. Left for the CPU: rotations, and groups of several layers below opacity 1 (no program seen that has either), and Vulkan.

## D-GPU 1c: dropped after its diagnosis (2026-12-10)

1c was to upload Chromium's CPU-only main-window frame. Its trace (folded into Wine `claude/dcomp-narrow-layered`
38b88be5) showed that both of Chromium's bound producers keep their frames on the GPU on every present, and that no
dxgi staging readback happens. Both routes turn the scenes down for another reason: the target windows are
`WS_EX_LAYERED` (1a's reason `window`).

That is Windows' behaviour too. On the host, Edge's DirectComposition target is the GPU process's child
`Intermediate D3D Window` with ex-style 0x00280024 (`NOREDIRECTIONBITMAP | LAYERED | TRANSPARENT | NOPARENTNOTIFY`),
which is what Chromium creates under Wine. The top-level browser window is not layered on either system. A layered
window that has no redirection bitmap and never sets layered attributes shows its DirectComposition tree like a
plain window. Taking such targets onto the GPU is a smaller first part of D-GPU 3 ("3a"), scoped separately.

## D-GPU 3a: layered targets without a redirection bitmap (2026-12-10)

Wine `claude/dcomp-gpu-noredir-layered` d1988811 (the test 323a1a40, then the change), on 38b88be5.

**Windows (host probe, Windows 11 26300).** A white `WS_POPUP` parent with a 200x150 child as the DirectComposition
target, showing a red premultiplied surface; after the Commit and `DwmFlush`, the screen pixel and
`PrintWindow(PW_RENDERFULLCONTENT)` at the child's centre agree in every case. The probe is our own C++ (MSVC; the
SDK's `dcomp.h` is C++ only) with a manifest declaring Windows 8, which a layered child needs; it is kept off the
repository and described here. Pixels are `COLORREF` values (0xBBGGRR): 0x0000ff is red.

| Child ex-style | Layered call | GetLayeredWindowAttributes | Pixel at the child |
| --- | --- | --- | --- |
| `NOREDIRECTIONBITMAP` | none | fails (87) | 0x0000ff: the tree |
| `NOREDIRECTIONBITMAP \| LAYERED` | none | fails (0) | 0x0000ff: the tree, as plain |
| `NOREDIRECTIONBITMAP \| LAYERED` | SLWA, `LWA_ALPHA` 128 | succeeds | 0x7f7fff: red at 0.5 over the white parent |
| `NOREDIRECTIONBITMAP \| LAYERED` | ULW (opaque green) before the target | fails (0) | 0x0000ff: the tree; the ULW bitmap is not shown |
| `NOREDIRECTIONBITMAP \| LAYERED` | ULW after the Commit | fails (0) | 0x0000ff: the tree |
| `NOREDIRECTIONBITMAP \| LAYERED`, no target | ULW | fails (0) | 0x00ff00: the ULW bitmap |
| `LAYERED`, no target | ULW | fails (0) | 0x00ff00: the ULW bitmap |

So, for a layered target without a redirection bitmap, no attributes and ULW behave like a plain window, and SLWA's
constant alpha multiplies the tree. It is the target that hides the ULW bitmap: without one, the bitmap shows.

**What changed.** One helper, `dcomp_window_layered`, read once per Commit on the application thread
(`dcomp_scene_publish`, as 1a's style read), decides whether a target counts as layered: `WS_EX_LAYERED`, except a
`WS_EX_NOREDIRECTIONBITMAP` window that has no colour key and no alpha below 255 from SetLayeredWindowAttributes. The
server's layered info, which `GetLayeredWindowAttributes` reads, is set only by SetLayeredWindowAttributes;
UpdateLayeredWindow never sets it (and fails once it is set), so ULW and none both read as "not layered". The same
helper decides the GPU route (1a and the narrow route; reason `window` otherwise) and the CPU path's underlay
(`dcomp_background_for_window`): such a target now takes its parent's pixels, as a plain `NOREDIRECTIONBITMAP` child
does, instead of black (BNPAD-18). That changes CPU-path pixels too, with the route off.

Limit, as for 1a: an SLWA call after the last Commit is seen at the next Commit.

**Wine before and after** (dcomp test `test_gpu_scene_layered`: the test_gpu_scene pair, a translucent swap chain A
and an opaque surface B, on a `NOREDIRECTIONBITMAP | LAYERED` child covering a white parent; 0xRRGGBB screen pixels,
the same at 64 and 32 bits, route on and off):

| Case | Windows | Wine before | Wine after | Reason after |
| --- | --- | --- | --- | --- |
| none | A 0xbf80ff, outside white | A 0x400080, outside black | as Windows | 0 (GPU) |
| ULW before the target | the tree | the green bitmap everywhere | the green bitmap (BNPAD-19, todo_wine) | 0 (GPU) |
| SLWA 128 | tree at 0.5 over white | no alpha, over black | unchanged (BNPAD-20, todo_wine) | 9 `window` |
| SLWA 255 | as none | as none | as Windows | 0 (GPU) |

Tests: dcomp at 64 and 32 bits, route on and off, 0 failures (4267 and 4265 tests with the route on), 10 todo. Not
in 3a: BNPAD-19 needs win32u's layered surface to give way to a DirectComposition target (its own batch), and
BNPAD-20 is child window alpha, low priority.

**BNPAD-19, after 3a** (Wine `claude/bnpad19-ulw-target` 1ed563dc: fix 396599d3, review nit, test a46ce6eb). Where the bitmap came from:
UpdateLayeredWindow gives a layered child its own layered surface, and winex11 gives it an X window of its own; the
composition of a child target is copied onto its top-level X window (`X11DRV_client_surface_present`), under that
window. While such a child is a target (dcomp's top or bottom underlay property), win32u now gives it no surface of its
own and UpdateLayeredWindow draws nothing; winex11 destroys its X window. A target arriving after the call triggers the
same through `update_window_state`, which then does not copy the layered bits onto the parent's surface (it did at
first: A over green). The test adds UpdateLayeredWindow after the first Commit, the probe's other case, which already
showed the tree.

| Case | Windows | Wine before | Wine after |
| --- | --- | --- | --- |
| ULW before the target | the tree | the green bitmap everywhere | the tree, as Windows |
| ULW after the first Commit | the tree | the tree | the tree |

Tests on U1 (s1184): dcomp at 64 and 32 bits, route on and off, 0 failures (4331 and 4383 tests with the route on),
7 todo (BNPAD-20).

**BNPAD-20, after BNPAD-19** (Wine `claude/bnpad20-child-alpha` ae57f7b7). A child target with
SetLayeredWindowAttributes alpha and no colour key now counts as plain, so its underlay is the parent's pixels, and
the scene gets an isolated root group at the window alpha, read once per Commit. With A and B overlapping that is a
group of several layers, which the GPU route leaves to the CPU (reason 5).

| Case | Windows | Wine before | Wine after | Reason after |
| --- | --- | --- | --- | --- |
| SLWA 128 | tree at 0.5 over white (A 0xdfc0ff, B 0x80c0ff) | no alpha, over black | as Windows | 5 (group) |

Tests on U1 (s1184, with BNPAD-19): dcomp at 64 and 32 bits, route on and off, 0 failures (4280 and 4287 tests with
the route on), 4 todo; plain, fade and underlay GPU/CPU comparisons 0 pixels apart.

## Prior art

- SceneFX 0.3 (wexcomp's base): rounded corners and per-layer opacity in fragment shaders. `corner_alpha.frag` uses a
  signed-distance corner test; D's HARD test and the SOFT edge bound use the same idea.
- Chromium viz (`SkiaRenderer`, and the older `GLRenderer`): draw quads with per-quad opacity and rounded-corner clips
  (`RRectF` mask filters), and render passes for isolated groups (opacity on a subtree).
- Mutter and KWin: per-window opacity and rounded clips in shaders; offscreen effects for groups.
- WebRender: picture caching and clip masks; per-primitive antialiasing by coverage in the shader. It has the same
  conflation artifact at shared edges, which it accepts.

## Sources

- `IDCompositionVisual::SetOpacityMode`, `SetBorderMode`, `SetClip` (Microsoft Learn, dcomp.h): LAYER versus MULTIPLY,
  SOFT versus HARD.
- SceneFX 0.3 `corner_alpha.frag` (as cited in `DCOMP_SURFACE_FRAMES.md`).
- Chromium `components/viz/service/display/skia_renderer.cc` (render passes, rounded-corner masks).
