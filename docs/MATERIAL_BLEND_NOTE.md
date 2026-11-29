<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Material blend: luminosity, then colour (design note)

Status: design only, nothing implemented. Written 2026-11-28 after the Windows 11 measurements in
`DWM_MEASUREMENTS.md` ("Second run, transparency effects on").

## Source used

The recipe is read from the MIT-licensed microsoft-ui-xaml, commit 7e4b0c2096be402f51cc8f7d203ebf67cff183d0, file
`controls/dev/Materials/Acrylic/AcrylicBrush.cpp`: `GetTintOpacityModifier`, `GetLuminosityColor`,
`CombineNoiseWithTintEffect_Luminosity` and the recipe comment after it. Only the structure and the constants are used here
(no code is copied). FerroUI (MIT) was the map to find it. The DWM backdrop types (Mica, Mica Alt, Acrylic) are not
WinUI brushes, so the constants below are fitted to our measurements; the WinUI recipe only supplies the *form* of the model.

## The model

Two blends over the blurred backdrop B:

1. **Luminosity blend.** Take the hue and saturation of B and the lightness of a solid colour of lightness Y, weighted by a
   luminosity opacity L: `X = lerp(B, SetLum(B, Y), L)`, with `SetLum` the usual non-separable one (luma weights
   0.30, 0.59, 0.11, then clip toward the new luma).
2. **Colour blend.** Take hue and saturation of the tint colour T and the luma of X, weighted by the tint alpha a:
   `out = lerp(X, SetLum(T, Lum(X)), a)`. For a neutral T (all the measured tints) this is `lerp(X, gray(Lum(X)), a)`:
   **the tint alpha only removes saturation, and a neutral tint adds no lightness.**

## Fit to the 24 measured states (Windows 11 build 26300, VBoxSVGA + 3D)

| Material | Y (light / dark) | L | a (light / dark) | Predicted over red (light / dark) | Measured |
| --- | --- | --- | --- | --- | --- |
| Mica | 243 / 32 | 1.0 | 0.5 / 0.8 | 249,240,240 / 47,26,26 | 249,240,240 / 47,26,26 |
| Mica Alt | 218 / 10 | 1.0 | 0.5 / **0** | 236,210,210 / 33,0,0 | 236,210,210 / 33,0,0 |
| Acrylic | about 211 / 84 | 0.64 | about 0 | 255,123,123 / 255,7,7 | 255,123,123 / 255,7,7 |

- Neutral wallpapers: Mica and Mica Alt give Y whatever the wallpaper is (L = 1); Acrylic is `(1 - L) B + L Y`, i.e. slope
  0.36 and base 135 / 54, which gives Y = 211 and 84 (the straight-line fit in the measurements).
- Red wallpaper: the predicted values equal the measured ones to within 1 level for all six rows (Mica light G computed
  240.5, Mica dark R 46.8 and G 25.6, Mica Alt dark exactly 33,0,0, Acrylic G 123 and 7). The earlier puzzle (chroma leaking
  through red; Acrylic not on the neutral line) is this model, not a different opacity.
- The tint alpha is what the table's 50 % and 80 % mean: how much of the saturation is removed (Mica: half of it in light
  mode, four fifths in dark mode). That also explains why Mica looks flat over neutrals at those values.
- **Consequence for the table:** Mica Alt dark has alpha 0 (a tint of 0A0A0A at 0, as the FerroUI notes say), not Mica's 80 %:
  the red wallpaper keeps all its saturation (33,0,0). The shared row still has `0xcc0a0a0a` for it (provisional); it should
  become alpha 0 once the blend itself exists, because in the present "tint over the backdrop" painter an alpha of 0 would
  show no tint at all. In this model the *lightness* comes from Y, not from the tint; the table needs Y and a as separate
  numbers (the tint colour only supplies hue and saturation, which for the neutral tints is none).
- Only Acrylic's Y was derived from two points (slope and base) and the red check; its tint alpha is about 0 in this fit, but
  one coloured wallpaper cannot separate a small a from noise. Blur radius and noise are not measured.

Open: whether the real DWM blends in sRGB or linear space (the fit above is in sRGB values and reproduces the screenshots
exactly), Acrylic's behaviour for inactive windows, and Y over very different accent colours.

## Where it goes

- **X11 (`src/dlls/wexhost/compose.c`, `fill_tint`, the Mica and Acrylic painters).** XRender has the separable PDF blend
  operators and, from Render 0.11, the non-separable `PictOpHSLLuminosity` and `PictOpHSLColor`; if the server lacks them the
  blend is computed on the CPU for the small cached backdrop (the Mica backdrop is already a cached, pre-blurred picture, so
  one per-pixel pass per rebuild is affordable). The Acrylic path needs the pass per frame on the blurred copy.
- **Wayland (wexcomp, SceneFX backdrop shader in `subprojects/scenefx/types/scene/wlr_scene.c` and the blur renderer).** The
  blurred backdrop texture goes through a small fragment shader: `SetLum`, the two lerps, the tint alpha. One shader serves all
  three materials; Y, L, a and the tint colour are uniforms.
- **Protocol.** `WEX_WINDOW_EFFECT` already carries kind, tint and radius, and the shared table
  (`wex_material_default_tint`) the defaults. The blend needs Y and L in addition to the tint, so either the table row grows
  to a struct (`{ tint, lum_y, lum_opacity }` per light/dark) with the shell sending the resolved values, or the compositor
  keeps the table. It changes the wire format, so it waits for the protocol-version process (placeholder 999, the
  Orchestrator assigns the number).
- **Check.** `scripts/check-material-defaults.py` gains the new fields, and `wayland-material-parity.sh` /
  `x11-material-parity.sh` compare the painted pixels over black, white, gray and red against the 24 measured values above
  (they are the acceptance test: all six red rows within 1 level).

## Not in scope

The WinUI fallback policy (energy saver, transparency effects off, high contrast, inactive window, 167 ms cross-fade) and the
section 9 "Windows checks" list come after the blend.
