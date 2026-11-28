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
