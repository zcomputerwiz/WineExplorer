# SceneFX: inventory of our local changes (K1, before any code)

`wexcomp/subprojects/scenefx` is a 10.8k-line copy of SceneFX 0.3 (wexcomp commit 64dbb25e, "Optional SceneFX backdrop
blur"), without `examples/` and tinywl, trimmed in `meson.build`. K1 of `COMPOSITOR_REVIEW.md` proposes a pinned wrap
(`subprojects/scenefx.wrap`) plus patches in place of the copy. This note lists what has to survive, from
`WEXCOMP-NOTES.txt` and the git history of the directory, and where each change goes. No code is changed by this note.

## Our changes, oldest first

| # | Change (files) | Size | Why | After K1 |
|---|----------------|------|-----|----------|
| 1 | Surfaceless EGL: `wlr_egl_create_surfaceless` (`render/egl.c`, `include/render/egl.h`), used by the SceneFX renderer when there is no DRM render node | ~60 lines | VMs, WSL and CI without a render node (software Mesa); noted in the file as an experiment | patch 0001. Upstreamable if the experiment tag is dropped; otherwise ours |
| 2 | `scene_node_invisible` keeps a rect with a backdrop blur when its colour alpha is 0 (`types/scene/wlr_scene.c`) | ~5 lines | an untinted Blur or Gradient (no default tint, as on Windows) must still blur | patch 0002 |
| 3 | Material blend: `wlr_scene_rect_set_backdrop_material`, `material_blend` in `fx_render_texture_options`, luminosity then colour blend in `tex.frag` (gles2, gles3), `fx_pass.c`, `shaders.c/.h`, `wlr_scene.c/.h`, `pass.h` | ~120 lines | Mica and acrylic `set_material` (wex_window_manager_v1 16) | patch 0003; the largest, ours only |
| 4 | Shader source buffers 4096 and 8192 bytes (`render/fx_renderer/shaders.c`) | 3 lines | the material blend made the tex shader longer than the old buffers (truncated on a real GPU) | folded into 0003 (it exists only because of it) |
| 5 | Neutral per-draw blur, then B151 back to the plain shared blur (`wlr_scene.c`) | net +0 | history of 0003: 0fa8290e added, 9a53fcb2 removed most of it | folded into 0003 |
| 6 | A node with a backdrop blur reports no opaque region (`scene_node_opaque_region`, B152) | ~11 lines | a blurred node must not cull what is below it | patch 0004 |
| 7 | Mica's blur node stays dirty until every output has drawn it (`drawn_outputs`, `wlr_scene.c/.h`) | ~40 lines | upstream clears one dirty flag after the first output draws; a second output kept a stale blur | patch 0005. Upstreamable (a real multi-output bug) |
| 8 | Box shadow clip ramp inset 1 px, ends on the window edge (`box_shadow.frag` gles2, gles3, B233) | 16 lines | upstream's 0.75 px leaves the ramp 0.25 px outside the edge | patch 0006, with 7 and 9 as the shader-ramp series. Upstreamable |
| 9 | Corner alpha ramp starts on the box edge (`tex.frag`, `quad_round.frag`, `quad_grad_round.frag`, gles2, gles3, BGFX-1) | 31 lines | same family as 8 | patch 0007. Upstreamable |
| 10 | Trim: `examples/`, tinywl, `meson.build` options | n/a | build only | the wrap needs `-Dexamples=disabled` (check the option exists in 0.3) or a `patch_directory` overlay `meson.build` |

Only 2, 3 and 6 touch the same function families (`scene_node_invisible`, the opaque and backdrop paths of
`wlr_scene.c`); 3, 4 and 5 are one logical change. The rest do not overlap, so the patch order above applies in any order
except that 3 comes after 2.

## Plan

1. Verify the base first: diff the copy against the upstream 0.3 tag with our nine changes reversed; the result must be
   empty apart from the trim. The patch file the notes name (`0001-fx_renderer-surfaceless-egl.patch`) is in no
   repository, so item 1 is regenerated from the diff.
2. Add `subprojects/scenefx.wrap` (`wrap-git`, pinned to the 0.3 revision) and `subprojects/packagefiles/scenefx/` with
   the patches as `diff_files`, one per row above (rows 3 to 5 as one). The `meson.build` keeps
   `dependency('scenefx-0.3', fallback: ['scenefx', 'scenefx_dep'])`, so the `-Dscenefx` option and its call sites do not change.
3. Delete the copy. Net: about -10.7k lines, +400 lines of patches.
4. Check: a SceneFX build, the blur and material cases (`tests/wex`), the B233 and BGFX-1 edge cases, and a two-output
   mica case (row 7). A shader or scene change in the patches must give the same screenshots as the copy.
5. Offline builds: the wrap needs a package cache (`subprojects/packagecache/`); the image build must fetch it once, or
   the tarball (`source_url`, `source_hash`) goes into the cache. Needs meson 0.63 (`diff_files`).

## Risks

- Local patches are the cost of the pin: each SceneFX update needs the series re-applied (nine patches, three of them
  shader-only). Sending 7, 8, 9 and 1 upstream would shrink the series to our own features (2, 3, 6); the SceneFX project
  allows contributions, but nothing is sent from here without the owner's decision.
- Patch rot is silent in a vendored copy and loud in a wrap (a failed apply), which is the point.
- The copy builds offline today; the wrap does not unless the cache is seeded.
