<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Material blend: implementation plan (the v13 branch)

The design and the fit are in `MATERIAL_BLEND_NOTE.md` (on `claude/wex-protocol-check`, 33bea804); this file is the work list
for the branch that implements it. Approved by the Orchestrator 2026-11-28; order: frame clock, Mica Alt checked row, then this.

## Numbering

The Orchestrator called this "v13". In the tree `wex_window_manager_v1` is at version 15 and `set_effects` is `since="13"`, so a
new request cannot be 13. The plan: `wex_window_manager_v1` goes to **16** with a new request `set_material` (the existing
`set_effects` stays, so an old compositor or shell keeps today's tint-over look). The number is a placeholder until the
Orchestrator assigns it at merge, as with the server protocol.

## Stages (each its own commit, the order is the dependency order)

1. **Table and types (`src/include/wexhost.h`).** `wex_material_default_tint` stays (the tint-over look, old peers). Add
   `wex_material_default_blend( kind, dark, &blend )` with `struct { BYTE lum_y, lum_opacity; BYTE tint_alpha; }` and the fitted
   rows: Mica Y 243/32, L 255, a 0.5/0.8; Mica Alt Y 218/10, L 255, a 0.5/**0**; Acrylic Y 211/84, L 163 (0.64), a 0. The tint
   *colour* of the three is neutral, so it stays the table's tint colour; with the blend the tint's alpha means the colour-blend
   alpha, not a tint over. `scripts/check-material-defaults.py` learns the new function.
2. **X11 path.** `_WEX_DWM_BACKDROP` gets two values (`lum_y`, `lum_opacity`) and the flag `WEX_BACKDROP_BLEND`
   (`x11wm.c`/`wexhost.c` write it, `compose.c` reads it). `compose.c`: `paint_mica` blends the cached, blurred desktop once per
   rebuild (CPU, XGetImage/XPutImage on the cached picture, no per-frame cost); `paint_accent` blends the blurred copy of the
   window's back picture per frame (a CPU pass over the window area; measure it, a repaint cap is the fallback). The blend is the
   note's two formulas with the luma weights 0.30/0.59/0.11 and the clip, in integer or float per pixel. XRender's HSL
   operators are not used (the server may lack them; Xvfb does).
3. **Shell (`wexshell/dwm_bridge.c`, `WexWmApplyEffects`, `WEX_WINDOW_EFFECT`).** The effect struct's layout is fixed by static
   asserts, so the blend travels as a new struct `WEX_WINDOW_BLEND` and a new call `WexWmApplyMaterial`, applied after the
   effects (X11: the extra property values; Wayland: `set_material`). The shell resolves kind and dark to the blend with the
   shared function; an explicit app tint (ACCENT_POLICY, Mica with the tint flag) keeps the tint-over path.
4. **Protocol XML (`wex-window-v1.xml`) and the wexhost client (`waylandwm.c`).** `set_material(handle, lum_y, lum_opacity,
   flags)`, version 16 (placeholder), same privilege rule and no-op rule as `set_effects`. `scripts/check-wex-protocol.py` checks
   the XML subset against wexcomp's; the shell's XML goes first, then wexcomp, then the Wine subset if it carries the request.
5. **wexcomp.** `src/protocols/wex-window.c` takes the request into the window's effect state; the SceneFX backdrop shader gets
   the two blends (a fragment shader step after the blur: `SetLum`, two lerps; Y, L, a, tint colour as uniforms). The
   renderer-less fallback (pixman) does the same per pixel on the blurred copy, or keeps the tint-over look (decide by cost).
6. **Checks.** `material-parity-check.py` gains a mode against the 24 measured pixels (black, white, gray and red wallpapers,
   light and dark, Mica, Mica Alt, Acrylic: `DWM_MEASUREMENTS.md`), run through the existing X11 and Wayland parity scripts
   (the desktop colour is set per run, so one run per wallpaper); the c4 sections of `test_sysrun_server.sh` run both ways;
   `scripts/material-blend-model.py` stays the reference. The Mica Alt dark alpha goes to 0 here, and Mica Alt dark becomes a
   checked row (the probe gets a dark Mica Alt window).
7. **Records.** `docs/STOCK_CHANGES.md`: microsoft-ui-xaml commit 7e4b0c2096be402f51cc8f7d203ebf67cff183d0,
   `controls/dev/Materials/Acrylic/AcrylicBrush.cpp`, structure only, constants fitted to our own measurements; no code
   copied. If a FerroUI file is used, its MIT notice and commit go there too.

## Risks

- The X11 per-frame Acrylic pass costs CPU; the first version may limit it to the blurred area and skip it while the window is
  being dragged.
- Linear against sRGB: the fit reproduces the screenshots in sRGB values, so the blend is computed in sRGB.
- An old wexcomp without `set_material` draws the tint-over look: acceptable (no regression), and `check-wex-protocol.py` must
  not fail on a newer shell XML until wexcomp has it.

## Orchestrator conditions, answered (2026-11-28)

1. **Pixel layout.** `blend_pixmap` takes the layout from the XRender format the pixmap's picture was made with (an image of a
   pixmap carries no masks): a direct format with 8-bit red, green and blue masks, distinct byte shifts, a 32-bit pixel, either
   byte order (read and written byte by byte). Anything else returns FALSE and the caller draws the old tint-over look
   (a warning is also traced). Mica falls back after the blend attempt, Acrylic keeps the plain blur copy and the tint.
2. **Performance** (`scripts/wexbuild-root/acrylic-bench.sh`, `scripts/dwm-acrylic-bench-probe.c`: Xvfb 1920x1080, an Acrylic
   window with a window behind it repainted with a new colour about every 16 ms, 20 s, WSL2 on the lab machine):

   | Version | 1920x1080 Acrylic | 220x150 Acrylic | explorer CPU, 20 s (big / small) |
   | --- | --- | --- | --- |
   | float blend of the full-size blurred copy | 61 ms per frame | 1.4 ms | not measured |
   | integer blend (luma 77/151/28 >> 8) of the full-size copy | 50 ms (get 12, blend 34, put 3) | 1.1 ms | 14.2 s / 1.05 s |
   | **integer blend of the smallest blurred level, then scaled up** | **3.4 ms (get 3.4, blend 0.035, put 0.002)** | **0.2 ms** | **0.45 s / 0.33 s** |
   | old tint-over path (no blend) | not timed | not timed | 0.44 s / 0.30 s |

   The blend is done where the backdrop is already blurred down by 32 (Acrylic: the last halving level of `blur_into`; Mica:
   the window's box of the cached desktop sampled down to a 32nd), so it touches about 2000 pixels for a maximized window, not
   2 million; the scaled-up result matches the full-size blend on flat and smooth backdrops (the parity rows pass at tolerance 1
   over black, white, gray, red and 3a6ea5). The remaining cost is the synchronous `XGetImage` of the small image: it waits for
   the server to finish the blur chain that the old path left running asynchronously, so a maximized Acrylic window pays about
   3.4 ms of stall per frame (0.2 ms for a small window), with no extra CPU in the compositor (0.45 s against 0.44 s). If that
   stall matters, the next step is XRender-only blending (not available for the clip case) or reading the small image
   one frame late; not done.
3. **Struct sizes.** `WEX_WINDOW_EFFECT` (52 to 56 bytes) crosses from the shell (`wexshell.dll`, PE) to `wexhost.dll` (PE)
   through `WexWmApplyEffects`. Both are separately loaded modules, so the call is now versioned: `wexhost.dll` exports
   `WexWmApplyEffectsEx( hwnd, effect, size, result )`, which copies `min(size, sizeof)` bytes into a zeroed struct (a field
   past the caller's size is zero, so no blend), and the original `WexWmApplyEffects` stays and means size 52. The shell
   resolves the Ex export with `GetProcAddress` at run time: new shell with old wexhost uses the original export (the tint is
   drawn over); old shell with new wexhost uses the original export (size 52, no blend). `wm_apply_effects_params` (112 to 120
   bytes) and `composition_backdrop_params` cross only from `wexhost.dll` to `wexhost.so` through the unixlib call table, so
   they are always one build: the pair is updated together (as for every change of those structs); no D-Bus message and no
   other process carries either struct. The X window property `_WEX_DWM_BACKDROP` went from 6 to 7 values: the reader accepts
   6 or 7, so an old writer (6) and a new compositor, or the reverse (an old compositor ignores the seventh value, and
   the flag bit 0x800 would be rejected by its writer-side check but is never sent by an old shell), both work.

### Tested module mixes (2026-11-28, lab, X11 parity at tolerance 1, desktop 3a6ea5; `D:\WSL\wex-iso\pc\mix.sh`)

OLD is the tint-over build (no blend field, no `WexWmApplyEffectsEx`), NEW the blend build; a mix swaps `wexshell.dll`, or the
`wexhost.dll` + `wexhost.so` pair, in the build tree.

| wexshell | wexhost | Check | Result |
| --- | --- | --- | --- |
| NEW | NEW | blend values | 8 PASS |
| NEW | OLD | tint-over values (the blend must not be applied) | 8 PASS: the shell finds no Ex export and uses the original call |
| OLD | NEW | tint-over values | 8 PASS: 52 bytes arrive, the blend field is zero |
| OLD | OLD | tint-over values (control) | 8 PASS |

No crash or error line in the shell log of the last run. A blend would have given different pixels (Mica over 3a6ea5:
239,244,249 against the tint-over 151,177,204), so the mixed runs show the blend really stayed off.

### Later items

- The synchronous `XGetImage` of the small image (about 3.4 ms of stall per frame for a maximized Acrylic window, 0.2 ms for a
  small one) waits for the server's blur chain. Options: a one-frame-late readback, or XShm. It is not new to this branch (the
  old path drew the same blur); logged here for later, not done.

## Status of stages 4 and 5 (2026-11-28)

- **Stage 4, protocol and client:** `wex_window_manager_v1` is 16 with `set_material(handle, lum_y, lum_opacity, tint_alpha)`
  in both XML copies (the shell's and wexcomp's, identical); `waylandwm.c` binds up to 16 and sends it after `set_effects`
  for Mica and Acrylic windows that carry a blend (an older compositor: no request, the tint over the blur as before).
- **Stage 5, wexcomp (`claude/material-blend`):** the request is stored per window (`effects_blend`, cleared by
  `set_effects`); SceneFX's `tex.frag` (GLES2 and GLES3) has the two blends behind `material_blend`;
  `wlr_scene_rect_set_backdrop_material` and the `material_*` fields of `fx_render_texture_options` carry the parameters;
  a mica or acrylic backdrop rect with a blurred backdrop sets them and a transparent colour.
- **Verified:** the real `tex.frag` of both shader sets, run offscreen on llvmpipe by `scripts/glsl-material-blend-test.c`,
  gives the measured Windows values over red (all six rows within 1 level) and over black, white and gray; the wexcomp build
  links with the change.
- **Verified end to end on a GPU (2026-11-28):** a linked clone of the B136 template (VirtualBox, vmwgfx render node, GLES2)
  with wexcomp built with SceneFX (`-Dscenefx=enabled`, started with `WEX_BLUR=1`, which wexcomp needs for the SceneFX
  renderer). `scripts/wex-material-client.c` connects as the shell, puts a fullscreen wall of a flat colour behind a
  transparent window and sends `set_effects` + `set_material` for each material; `scripts/wexbuild-root/gpu-blend-test.sh`
  grabs the output with grim and compares the middle pixel with the model: **all 24 states pass** (mica, micaalt, acrylic,
  light and dark, black, white, gray and red walls, tolerance 2), equal to the Windows values (Acrylic over white 227 light and
  146 dark, Mica over red 249,240,240, and so on).
  Found and fixed by that test (none was visible at shader level): (1) wexcomp advertised the manager at version 15, so the
  client never got `set_material`; (2) SceneFX's tex shader source buffers (2048 and 4096 bytes) were too small for the
  longer shader: a truncated shader on a real GPU (`shaders.c`, now 4096 and 8192); (3) the shared blur's post effects of
  wexcomp (brightness 0.85, saturation 1.25, noise 0.03) darkened the backdrop before the blend (white came out 13 levels low),
  so the shared blur is now neutral (B151, below). The history of that fix: first the shared blur was made neutral while an
  Acrylic window had the blend (which changed every other blurred surface, since SceneFX keeps ONE blur setting for the
  scene), then a per-draw copy for the material rect, and finally, once the Glass numbers showed the 15 % dimming is wrong for
  every surface (X11 shows the backdrop itself), the shared blur neutral for everything; the per-draw copy is gone again.
  A plain blur-behind window reads the wall's own colour alone and with an Acrylic or Mica window above it
  (`gpu-blend-test.sh`; the first run after a compositor start can show one black frame, B150).
- **Mica's cached blur: explained, not a bug (2026-11-28, `gpu/dirty.sh`, `WALLPAPER` and `DIRTY` options of the client).**
  wexcomp's Mica draws `wlr_scene_optimized_blur`, the blur of `desktop_tree` only (the wallpaper and desktop-layer windows):
  as on Windows, Mica sees the wallpaper, not the windows. The cache is rendered when it is marked dirty, and before its
  first render (the first frames, "Failed to use optimized blur" once in the log) Mica shows the live blur of everything
  behind it. My test wall was an ordinary toplevel, so a refreshed cache is right to show nothing of it: Mica over a red
  plain wall reads 249,240,240 until a refresh and 243 flat (a black wallpaper) after it; over a red **wallpaper** (the
  wall in the desktop layer) it reads 249,240,240 before and after, with the old blur values and with neutral ones. The
  earlier "dependence on the exact blur values" was only this: changing the shared blur data marks the cache dirty
  (`wlr_scene_set_blur_data`), which refreshed it. Open, minor: the live-blur look of the first frames (windows behind
  Mica show for an instant until the cache exists).
- **Wayland lab (WSL2):** broken separately, with and without this change and with master's own wexcomp pin: native foot
  windows show but Wine windows do not appear (`wayland-scale-cycle.sh`); the cause is not found. The Wine shell path of the
  Wayland client (`waylandwm.c`, `set_material` after `set_effects`) is therefore not tested end to end; the protocol and
  compositor halves are, by the test client above.
- **A black first frame (GPU test) is not from v13, it is on master too (measured 2026-11-28, GPU clone, `frames.sh`,
  `frames2.sh`, `gpu-blend-test.sh` in `D:\WSL\wex-iso\pc\gpu\`).** In one of four full matrix runs of the branch, two early
  states gave an all-black screenshot (the wall's corner included). The same matrix run four times against master's wexcomp
  (e206ca79) gave one such all-black state too (run 2, mica light over the white wall); the other masters runs and all other
  states had a white wall. The frame-by-frame look (a screenshot about every 200 ms for 7 s of a client on a freshly started
  compositor, 5 starts for each of master and 0fa8290e, with and without a blurred window: 20 starts, about 270 frames; and 8
  clients one after another on one compositor, 4 combinations, 32 clients, about 300 frames) never saw a non-white wall frame
  after the first white one in either build. So it is rare (about 1 in 4 full runs, in a state taken three seconds after a
  client opened while the previous one had just been killed), it is not specific to the blend, a material or a blurred window,
  and it is not reproduced by the timed frames. Whether it is the test (grim capturing at the wrong moment) or a compositor
  fault on a new window's first frame is open; to be logged as its own bug, not fixed here.
- **Glass (plain blur behind) on the GPU: what moved it, measured (2026-11-28, `glass.sh`, three fresh compositors per
  cell, pixel at (390, 360) outside the 320x220 window over a white wall):**

  | wexcomp | Glass alone | with an Acrylic window above (tint over) | with a Mica window above (tint over) |
  | --- | --- | --- | --- |
  | e206ca79 (master) | 225, 225, 225 | 200, 225, 200 | 225, 225, 200 |
  | 9fa2e486 (master + material defaults + shadow strips, batch 1155's pin) | 215, 215, 215 | 181, 181, 215 | 181, 181, 181 |
  | 0fa8290e (v13) | 215 (9 of 9) | 215 (the Acrylic window sends the blend) | 215 |

  1. **Alone, 225 to 215 is not v13: it is 9fa2e486**, where `compute_backdrop_color` stopped giving Blur a default 25 %
     white tint ("as on Windows: blur behind has no tint of its own; the X11 compositor does the same", the shell's table
     has no Glass row). The numbers say it: SceneFX's shared blur darkens a white backdrop to 217 (brightness 0.85), and
     0.75 x 217 + 0.25 x 255 = 226 (master: 225), without the tint 217 less the static noise (215). Between 9fa2e486 and
     0fa8290e nothing changes a plain Glass window (the same 215), as the code says (`material_blend` is off for it).
  2. **215 is right against the tint spec (no tint) but not against the X11 composer and the parity script, which read the
     backdrop itself (255 over white, the `Glass only` row of `material-parity-check.py`).** The 15 % is SceneFX's shared blur
     effects (brightness 0.85, saturation 1.25, noise 0.03 in `wex-window.c`), which dim every blurred surface of the
     Wayland compositor. That is on master too and independent of v13; it is why a Glass window is dimmer on the GPU path than
     on X11. Not changed here: with the renderer-less (pixman) path the row passes, so only a GPU run sees it.
  3. **A second, older bug (master and 9fa2e486):** a Glass window is darkened a second time (225 to 200, 215 to 181) while a
     tint-over Acrylic or Mica window is open above part of it, although the point read is outside that window: 200 is
     0.75 x (217 x 0.85) + 0.25 x 255 and 181 is about 217 x 0.85, i.e. the brightness is applied twice. The effects pass of the
     other window's blur reaches the neighbouring region (the blur padding), and it is not constant (one run in three
     shows the plain value). With v13 the window with a blend draws its blur with neutral parameters, so for it this is
     gone (215 in 9 of 9); an older shell's tint-over Acrylic still has it.
  Rows for `KNOWN_BUGS.md` (kept by the Orchestrator, so not edited here): **B150** a whole-output black screenshot a few seconds
  after a client opened, about 1 in 4 matrix runs, on master and on 0fa8290e, not caught by frame-by-frame screenshots (see
  above); **B151** Wayland (SceneFX) blurred surfaces are dimmed by the shared blur effects (Glass over white 215, not 255, as
  on X11 and in the parity script); **B152** a blurred surface is darkened a second time next to a tint-over Acrylic or Mica
  window (neighbouring blur effects leak, intermittent).

## B151 and what is left (2026-11-28, later)

- **B151 done in wexcomp (`wex-window.c`):** the shared blur is the plain blur (brightness, contrast, saturation 1, noise 0;
  radius 12, 4 passes, as before). A Glass window over a white wall reads 255 and over a red wall 255,0,0, the wall itself,
  as the X11 composer draws it and as the `Glass only` row of `material-parity-check.py` expects (it was 215 and 225 before). Acrylic
  with the blend is unchanged (the blend was fitted to the plain backdrop; the per-draw neutral copy of the previous version is
  removed). `gpu-blend-test.sh`: 28 of 28 checks (the 24 states, Glass identical alone and under Acrylic and Mica, and the new
  check that Glass alone equals the wall). Not kept: SceneFX's noise 0.03 and saturation 1.25 look; Windows Acrylic has a
  noise layer of 0.02, which X11 does not draw either; to add it later it has to be a per-material setting, not the shared blur.
- **B152 found and fixed (2026-11-28, wexcomp `claude/b152-blur-damage`, `gpu/b152.sh`):** a Glass window under a tint-over Acrylic
  window showed, in about two runs in three, a blurred copy of the Acrylic window with a dark halo around it (viewed in the
  frames: the halo has the shape of the 192 px padding ring around the Acrylic window). It is SceneFX's partial-redraw
  machinery with two blurred surfaces: before a partial redraw it saves the padding pixels around the blur and draws them back
  over the blur artifacts afterwards, and those saved pixels were stale. Evidence: with `WLR_SCENE_DEBUG_DAMAGE=rerender` (the
  whole output redrawn, the path that does not save padding) 7 of 8 runs were right (the eighth was the all-black frame of
  B150); redrawing all blurred surfaces as a unit did not help (8 of 10 still wrong); damaging the whole output while a
  blurred surface is visible (the whole-output path of `wlr_scene.c` always taken) gives 12 of 12 right (the Glass window
  reads 254, the wall, no halo), and `gpu-blend-test.sh` 28 of 28 twice and the Mica cache test unchanged. Not the shared
  blur values, not brightness, not my client's handles (those were checked first and ruled out).
  **Cost:** every frame redraws the whole output while a blurred surface is visible (any change anywhere, a moving cursor
  included, causes a frame); the blur itself is still computed only for the blurred surfaces' own regions. Not measured; the
  cheaper alternative would be to find why the saved padding is stale (the buffer age of the headless backend's swapchain is a
  suspect) and keep partial redraws.
- **B150 is not a damage problem:** the all-black screenshot also appeared under `WLR_SCENE_DEBUG_DAMAGE=rerender` (1 of 8)
  and once in 6 runs of the pin base with neutral blur (and none in 12 runs with whole-output damage), so redrawing the
  whole output does not explain it; still open, own investigation (a first frame not presented yet when grim copies?).
