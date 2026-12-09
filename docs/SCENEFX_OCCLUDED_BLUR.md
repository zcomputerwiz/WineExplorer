<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# SceneFX: a blurred node below an opaque blur node shows the culled pixels (B152)

Found 2026-11-30 in WineExplorer's compositor (wexcomp, a labwc fork with the vendored SceneFX 0.3, MIT). The change is
wexcomp 061de1e4 (`wexcomp/subprojects/scenefx/types/scene/wlr_scene.c`, `scene_node_opaque_region`, listed in
`WEXCOMP-NOTES.txt` and in [STOCK_CHANGES.md](STOCK_CHANGES.md)). KNOWN_BUGS row B152.

## What was seen

A Glass window (600x400, a blur-behind node, no tint) under a tinted Acrylic window (320x220, a blur node with an opaque tint),
both over a white wall: in some runs the Glass window showed a dark radial halo around the Acrylic window (pixel (640,215)
about 150 to 173 instead of 255). It came and went between fresh compositors with the same inputs: 4 of 12 and 10 of 24 runs.
Earlier explanations did not hold: not the saved padding of a partial redraw (the first frame of a stale run has whole-output
damage, and a conditional or always-full redraw did not remove it: 12 of 24 stale), not the render order (the render list of
stale and good runs is identical, including each node's visible and opaque regions).

## Cause

The Acrylic window's blur rect has an opaque tint, so `scene_node_opaque_region` reports its box as opaque and the scene's
occlusion culling leaves what is below it undrawn: the wall's visible region is the output minus that box (4 rects), and the
black clear is not drawn there either. The Glass window is below the Acrylic window. Its blur samples the buffer around and under
the Acrylic window (the blur reaches in about 100 px), so the undrawn pixels are blurred into the Glass window. What those
pixels hold is whatever the swapchain buffer held (black, or old content of an earlier frame), which is why it varies between
runs of the same scene.

## Probes (each cell 12 to 16 fresh compositors, headless, GLES2, the vmwgfx GPU of a VirtualBox guest)

| probe | stale |
|---|---|
| none | 4 of 12 (10 of 24 earlier) |
| the buffer filled black before drawing | 12 of 12, halo 173 |
| filled red | 12 of 12, halo (255,173,173): the halo takes the colour |
| filled gray 0.5 | 12 of 12, halo 214 |
| filled white | 0 of 12 |
| the Acrylic's tint alpha 0xf0 (its node is not opaque, nothing is culled) | 0 of 12 |
| fix (a backdrop-blur node reports no opaque region), no fill | no halo in 16, and none in 30 in a later run of the committed fix (one run in each was a whole-output black screenshot, B150) |
| fix, filled black, red, gray | 0 of 48 (before: 12 of 12 each) |

The 28-check material matrix (`scripts/wex-material-client.c`, 4 walls x 3 materials x light and dark, plus the Glass
checks) passes 28 of 28 with and without the fix. The fill is a lab-only probe (an environment variable in an uncommitted
patch of `wlr_scene_output_build_state`); `TINT_ALPHA=hex` in the test client sets the tint's alpha.

## Fix

A RECT or BUFFER node with `backdrop_blur` reports no opaque region, so nothing below it is culled. A blur node's backdrop is
then always drawn. The cost is overdraw under tinted blur windows. In the VM the compositor's CPU time and context switches
were the same with and without the culling (the VM cannot tell: 0% at idle, about 75% of one CPU with a 30 Hz small damage in
every variant); a real GPU is not measured.

### Why it is the right rule, and what else it changes (Session 0 review, 2026-11-30)

A backdrop-blur node's output depends on what is below it: with the material blend (a luminosity and then a colour blend over
the blurred backdrop) even a tint alpha of 1 still shows the backdrop, so such a node never truly occludes, and upstream's test,
which only looks at the colour's alpha, is wrong for it on its own terms. A rule "only when a lower blur reaches in" would still
be wrong for the node's own material blend. The one case where culling is valid is a blur with an opaque tint and no material
blend: there the blur itself is invisible, so the better optimisation is to skip that node's blur pass, not to restore the
culling (a possible follow-up; the overdraw is left for a measurement on a real GPU).

The opaque region has two other users in `wlr_scene.c`, and both are right with the change:

- scene visibility (`scene_node_visibility`, about line 577): surfaces under a blur node now count as visible, so they get frame
  callbacks, presentation feedback and output enter (correct: they are visible through the blur), and direct scanout is not
  chosen under them;
- the render split (about line 1590): the node is drawn blended over its whole box, and with alpha 1 the pixels are the same.

Nothing else uses it, input regions included.

## For upstream (wlrfx/scenefx, MIT)

Reproduced outside wexcomp with a standalone program that uses only SceneFX's public API
(`scripts/scenefx-opaque-blur-repro.c`: a headless wlroots 0.18 output, scene rects, the SceneFX renderer, one pixel read back).
On SceneFX with the original `scene_node_opaque_region` the glass node reads (121,121,255) at (640,215), (105,105,255) at
(640,245) and (175,175,255) in its corner, where (179,179,255) is expected, with 0 black frames before and with 8 (a fresh
buffer is already black on this GPU); with the change all read (179,179,255). It needs a GPU render node (the SceneFX renderer
is made from the backend's DRM device; not tried on surfaceless Mesa), and was run on the vmwgfx GPU of a VirtualBox guest. The scene, in
words, for a tinywl-style compositor: a full-screen opaque white node;
a lower node with `backdrop_blur` (translucent, or an untinted blur) larger than the node above it; above that a node with
`backdrop_blur` and an opaque colour (alpha 1) inside the lower one's box; render into a freshly allocated, not cleared buffer.
Expected: the lower node's blur shows the white wall. Seen: a halo of the buffer's old content (black on a zeroed buffer)
around the upper node. Suggested change: `scene_node_opaque_region` counts no opaque region for a node with `backdrop_blur`
(or, finer, only when a blurred node below it reaches into its box). The same applies to `scene_output_has_blur`, which
leaves an opaque blur node out of the blur region (`apply_blur_region` skips nodes with an opaque region), so the padding of a
partial redraw does not know about it either.

## Open

- B150 (a whole-output black screenshot) is a different fault: one run in about 46 on the same VM with `--paravirt-provider none`,
  also with the fix.
- No real-GPU run (the VM's GPU only); the standalone repro was run in the VM and not on other drivers.
- Not filed upstream yet. The owner will decide when and how (2026-12-09). Status of what is known:
  - SceneFX (github.com/wlrfx/scenefx, MIT) has no CONTRIBUTING file, no issue templates and no published policy on
    AI-written reports or patches (checked 2026-12-09: README, repository root, `.github`). Bugs go to its GitHub issues; its
    README also links a Discord. Wiki, Discord and existing issues were not read, so a rule could be there. Ask the
    maintainers before filing an AI-drafted report, or file it as a human-reviewed one.
  - A second driver was tried in the wexbuild lab (WSL, llvmpipe on the `vgem` kernel module, `WLR_RENDERER_ALLOW_SOFTWARE=1`)
    and does not work: every swapchain buffer fails with `DRM_IOCTL_MODE_CREATE_DUMB failed: Permission denied` (on both the
    render node and card0), so the repro never ran. Another driver needs a real GPU render node or a VM with a different
    GPU; untried: llvmpipe on `vgem` inside the B136 VM.
