# Provenance Audit: Seagull Fluent Icons Overrides

Why Seagull Fluent Icons may ship (`LICENSE.md`): the project's own glyph overrides are edits of Microsoft's MIT
Fluent UI System Icons, not art traced from the Segoe icon fonts. Audit done 2026-11-30 by an agent working only from the two
public repositories below; no Windows font or image of Segoe glyphs was opened.

- **What ships:** the pinned `SeagullFluentIcons.otf` (`installer/runtime-assets.json`) is the prebuilt binary in
  `davidxuang/FluentIcons` at commit 314a8a5f. This audit covered the source SVGs and build scripts at that commit, not a
  rebuild of the binary; rebuilding it there and comparing hashes is optional and left for later.
- **Code-point table:** which icon goes at which Segoe private-use code point comes from
  `robloo/SymbolIconManager` (MIT, `License.txt`), its `Source/Data/Mappings/SegoeFluent.json`, as modified by Seagull
  (`seagull-icons/generate.toml`). It is a table of names and code points, not glyph art.
- **Licences:** the repository's `LICENSE` is MIT; `seagull-icons/package.json` says ISC. Both are permissive, and
  `LICENSE.md` records both.

- **Target repository:** `davidxuang/FluentIcons`, folder `seagull-icons/override/seagull/`, commit `314a8a5f0237fd02ba79e66af327b6e99b21da85`
- **Upstream reference:** `microsoft/fluentui-system-icons` (MIT), commit `6c2c9075cf8952ef48369b2475233b6e9761efed` (v1.1.347), plus spot-check of upstream commit `a17e130261cd9cd2f5097d9fba1e0e3b66c6e4ab` (Seagull's initial upstream submodule commit in `9c96cbd`, Feb 2024)
- **Constraint respected:** No Windows font file (`Segoe MDL2 Assets`, `Segoe Fluent Icons`, `segmdl2.ttf`, `SegoeIcons.ttf`) or image of Segoe glyphs (including `seagull-icons/images/comparison.png`) was downloaded, opened, or inspected.

---

## Verdict

**Edits of Fluent.**

Across the 40 sampled overrides (25 from `common/` and 15 from `cmpt/`, intentionally including the lowest-similarity and largest-contour-difference outliers from an automated geometry/IoU sweep of all 532 exact matches) and the build pipeline (`lib/collect.ts`, `lib/transform.ts`, `transform.toml`, `test.ts`), the override SVGs are geometric adaptations and component extractions of Microsoft's MIT-licensed `fluentui-system-icons`, not redrawn copies of proprietary Segoe glyphs:

1. **Why `common/` overrides exist (490 files):** `lib/transform.ts` shifts every upstream 20×20 icon by `(-2, -2)` into a 16×16 viewBox (and 32×32 `light` icons into 28×28) to strip Fluent's 2 px outer padding, and `test.ts` flags any glyph overflowing `[0, 16]` (or `[0, 28]`) by `>= 1/16 px`. In our full sweep of all 532 exact-matched overrides, **487 / 532 (91.5%)** overflow the live area upstream, while **530 / 532 (99.6%)** fit cleanly inside it after the override (the only 2 exceptions are `store_microsoft.{regular,filled}.svg`, which are verbatim upstream copies shifted down 1 px by `transform.toml`). The overrides shrink, tighten, or slightly reposition upstream Fluent shapes to fit the trimmed grid.
2. **Why `cmpt/` overrides exist (116 files):** `lib/transform.ts` loads `override/seagull/cmpt/` **only** as `SRC_OVERRIDES` (never `DEST_OVERRIDES`), meaning files in `cmpt/` are never emitted as standalone glyphs. They are unbadged base shapes extracted from upstream Fluent icons (or badge-stripped/shifted variants like `clock__2`, `keyboard_alt`, `drawer`, `paint_brush`) so `transform.toml` can re-apply badges inside the 16×16 / 28×28 grid without clipping.
3. **Apparent discrepancies resolved to upstream Fluent:**
   - `common/people_community.regular.svg` differs in layout from upstream at `6c2c9075`, but checking upstream commit `a17e1302` (Feb 2024, when the override was added in `9c96cbd`) confirms it is an inward-scaled edit (`[1, 19]` → `[2.14, 17.86]`) of Microsoft's earlier MIT Fluent `People Community` artwork before an upstream redesign.
   - `cmpt/drawer.regular.svg` and `cmpt/paint_brush.regular.svg` differ from standalone upstream `Drawer` and `Paint Brush`, but match pixel-for-pixel the base shapes of upstream badged Fluent icons (`Drawer Add`, `Paint Brush Arrow Down`) with the badges removed, which is what `transform.toml` uses them to compose.

---

## Total Override & Unmatched Counterpart Counts

Automated mapping using the exact naming rules in `seagull-icons/lib/collect.ts` and `lib/utils.ts` across all **606** SVG files in `seagull-icons/override/seagull/` (`490` in `common/`, `116` in `cmpt/`):

| Category | Count | Details |
| --- | ---: | --- |
| Total SVGs in `override/seagull/` | **606** | `490` in `common/`, `116` in `cmpt/` |
| Exact 1-to-1 resizable upstream match (20 px `regular`/`filled` or 32 px `light`, same name, direction, locale) | **532** | `488` in `common/`, `44` in `cmpt/` |
| **No exact 1-to-1 upstream counterpart (total)** | **74** | `2` in `common/`, `72` in `cmpt/` |
| — `common/` without exact same-direction upstream SVG | 2 | `common/RTL/arrow_redo.filled.svg` and `common/RTL/arrow_undo.filled.svg`: horizontally mirrored copies of `common/arrow_redo.filled.svg` and `common/arrow_undo.filled.svg` (upstream `Arrow Redo` / `Arrow Undo` ship only LTR SVGs with `"directionType": "mirror"` in `metadata.json`; fixed in commit `65c7a88`). |
| — `cmpt/` `_alt` / `_empty` / `__2` / `__3` / `__4` variants of existing upstream icons | 32 | E.g., `book_alt`, `call_alt`, `chat_alt`, `chat__4`, `clock__2`, `clock__3`, `cube_alt`, `data_pie_alt`, `document_one_page_alt`, `keyboard_alt`, `keyboard_empty`, `note_alt`, `pen_alt`, `phone_empty`, `settings_empty`, `vehicle_trailer_alt`. |
| — `cmpt/` `.light.svg` bases whose upstream icon lacks a standalone `32_light` SVG | 3 | `book_open.light.svg`, `door.light.svg`, `folder.light.svg` (used in `transform.toml` to compose upstream badged `32_light` icons such as `Folder Arrow Right`). |
| — `cmpt/` unbadged base stems of upstream badged icon families | 37 | E.g., `arrow_forward_down`, `card_ui_portrait`, `chart`, `content`, `credit_card`, `decimal`, `hand_open`, `mail_open`, `sidebar` (+ `RTL/sidebar`), `share_screen_overlay`, `share_screen_p`, `slide_topic`, `square_text`, `table_cell`, `tag_accent`, `text_a12`, `text_grammar`, `window_dev`. |
| Unmatched `cmpt/` files unused in `transform.toml` or composing non-upstream icon names | **0** | All 72 unmatched `cmpt/` files are referenced by `transform.toml` and exclusively produce icons whose names exist in upstream `fluentui-system-icons`. |

*(Separately, `seagull-icons/override/mono/` contains 24 monochrome overrides for upstream Pride flag icons, outside the 606 files in `override/seagull/`.)*

---

## Sample Comparison (40 Overrides)

All 40 samples were rasterized and visually inspected side-by-side and in pixel overlay against upstream `fluentui-system-icons` at `6c2c9075` (and, where noted, against related upstream badged icons or upstream `a17e1302`).

| # | Override Path (`seagull-icons/override/seagull/...`) | Upstream Path (`fluentui-system-icons/...`) | Same Construction? | One-Line Note |
| ---: | --- | --- | :---: | --- |
| 1 | `common/add_starburst.regular.svg` | `assets/Add Starburst/SVG/ic_fluent_add_starburst_20_regular.svg` | Yes | Same 12-point starburst and plus sign, scaled inward ~11% from `[1, 19]` to fit `[2, 18]`. |
| 2 | `common/agents.regular.svg` | `assets/Agents/SVG/ic_fluent_agents_20_regular.svg` | Yes | Same rounded hexagon with diagonal divider, shrunk ~11% to stay inside `[2, 18]`. |
| 3 | `common/arrow_sync.regular.svg` | `assets/Arrow Sync/SVG/ic_fluent_arrow_sync_20_regular.svg` | Yes | Same two circular arrows, radius reduced ~1 px and arrowheads slightly tightened to fit `[2, 18]`. |
| 4 | `common/battery_5.regular.svg` | `assets/Battery 5/SVG/ic_fluent_battery_5_20_regular.svg` | Yes | 16×16 viewBox; same rounded battery body, right terminal, and fill bar, narrowed ~2 px horizontally to fit 16 px width. |
| 5 | `common/arrow_between_down.filled.svg` | `assets/Arrow Between Down/SVG/ic_fluent_arrow_between_down_20_filled.svg` | Yes | Same top/bottom brackets and down arrow, pulled ~0.5–1 px vertically into `[2, 18]`. |
| 6 | `common/code.regular.svg` | `assets/Code/SVG/ic_fluent_code_20_regular.svg` | Yes | Same `</>` strokes, compressed ~1 px horizontally and vertically into `[2, 18]`. |
| 7 | `common/color.regular.svg` | `assets/Color/SVG/ic_fluent_color_20_regular.svg` | Yes | Same painter's palette with four dots, slightly shifted and tightened (upstream overflowed `[1.9, 18.34]` in Feb 2024 `a17e1302`). |
| 8 | `common/diamond.regular.svg` | `assets/Diamond/SVG/ic_fluent_diamond_20_regular.svg` | Yes | Same rounded-corner diamond outline, scaled inward ~1 px on all four tips to fit `[2, 18]`. |
| 9 | `common/emoji_meme.filled.svg` | `assets/Emoji Meme/SVG/ic_fluent_emoji_meme_20_filled.svg` | Yes | Same smiley with pixelated sunglasses, scaled down so the overhanging left/right temple arms fit inside `[2, 18]`. |
| 10 | `common/fingerprint.regular.svg` | `assets/Fingerprint/SVG/ic_fluent_fingerprint_20_regular.svg` | Yes | Same 8 concentric fingerprint ridge arcs, compressed ~0.5 px vertically to avoid bottom-edge clipping. |
| 11 | `common/globe_stand.filled.svg` | `assets/Globe Stand/SVG/ic_fluent_globe_stand_20_filled.svg` | Yes | Same meridian globe on stand, shortened ~1 px vertically and slightly narrowed to fit `[2, 18]`. |
| 12 | `common/lasso.light.svg` | `assets/Lasso/SVG/ic_fluent_lasso_32_light.svg` | Yes | 32×32 light; same dashed circle and knotted rope loop, shrunk ~1 px inward into `[2, 30]`. |
| 13 | `common/lock_closed.light.svg` | `assets/Lock Closed/SVG/ic_fluent_lock_closed_32_light.svg` | Yes | 32×32 light; same padlock with center keyhole dot, body widened ~2 px and shackle shortened slightly for 28×28 grid/badge alignment. |
| 14 | `common/meet_now.regular.svg` | `assets/Meet Now/SVG/ic_fluent_meet_now_20_regular.svg` | Yes | Same video camera between top/bottom signal arcs, compressed ~0.5 px vertically and camera body slightly narrowed. |
| 15 | `common/people_community.regular.svg` | `assets/People Community/SVG/ic_fluent_people_community_20_regular.svg` | No (at `6c2c9075`) / Yes (at `a17e1302`) | Different layout vs `6c2c9075` (2 heads above 1 vs 1 tall center + 2 side), but exact inward-scaled edit (`[1, 19]` → `[2.14, 17.86]`) of upstream Fluent `People Community` at `a17e1302` (Feb 2024) before Microsoft's upstream redesign. |
| 16 | `common/search.filled.svg` | `assets/Search/SVG/ic_fluent_search_20_filled.svg` | Yes | Nearly identical magnifying glass (IoU 0.992), handle tip trimmed ~0.25 px so it does not cross `18.0`. |
| 17 | `common/store_microsoft.regular.svg` | `assets/Store Microsoft/SVG/ic_fluent_store_microsoft_20_regular.svg` | Yes | Byte-for-byte identical to upstream at `6c2c9075` (`transform.toml` shifts it `[0, 1]` during transform). |
| 18 | `common/surface_earbuds.regular.svg` | `assets/Surface Earbuds/SVG/ic_fluent_surface_earbuds_20_regular.svg` | Yes | Same pair of diagonal earbuds, tucked ~1 px closer together to eliminate `[1, 19]` overflow. |
| 19 | `common/text_color.regular.ko.svg` | `assets/Text Color/ko/SVG/ic_fluent_text_color_20_regular.svg` | Yes | Same Korean "가" glyph over rounded bar, nudged ~0.25 px horizontally with minor bar adjustment. |
| 20 | `common/text_number_list.regular.svg` | `assets/Text Number List/SVG/ic_fluent_text_number_list_20_regular.svg` | Yes | Same `1 / 2 / 3` list with three lines, tightened vertically ~1 px so top of `1` and bottom of `3` fit inside `[2, 18]`. |
| 21 | `common/thumb_like_dislike.regular.svg` | `assets/Thumb Like Dislike/SVG/ic_fluent_thumb_like_dislike_20_regular.svg` | Yes | Same opposing thumbs-up/thumbs-down pair, scaled down ~15% so outer edges fit inside `[2, 18]` (upstream spanned `[0.5, 19.5]`). |
| 22 | `common/vehicle_car.regular.svg` | `assets/Vehicle Car/SVG/ic_fluent_vehicle_car_20_regular.svg` | Yes | Same front-view car with two round headlights and wheels, roof lowered ~0.5 px and hood height adjusted. |
| 23 | `common/warning.regular.svg` | `assets/Warning/SVG/ic_fluent_warning_20_regular.svg` | Yes | Same rounded exclamation triangle, narrowed slightly at the base and pulled ~0.5 px inward from `[1.5, 18.5]` to `[2, 18]`. |
| 24 | `common/zoom_fit.regular.svg` | `assets/Zoom Fit/SVG/ic_fluent_zoom_fit_20_regular.svg` | Yes | Same center rounded square surrounded by four outward chevrons, chevrons pulled ~1 px inward into `[2, 18]`. |
| 25 | `common/RTL/arrow_redo.filled.svg` | `none` *(LTR: `assets/Arrow Redo/SVG/ic_fluent_arrow_redo_20_filled.svg`)* | Yes *(vs mirrored LTR)* | No separate RTL file upstream (`metadata.json` sets `"directionType": "mirror"`); horizontally mirrored Seagull-adjusted `arrow_redo.filled` (commit `65c7a88`). |
| 26 | `cmpt/clear_formatting.regular.svg` | `assets/Clear Formatting/SVG/ic_fluent_clear_formatting_20_regular.svg` | Yes | Same slanted `T` and underline with the bottom-right `×` badge stripped so `transform.toml` can re-apply the Seagull-aligned badge. |
| 27 | `cmpt/delete.regular.svg` | `assets/Delete/SVG/ic_fluent_delete_20_regular.svg` | Yes | Same trash can silhouette with the two interior vertical lines removed (base for badged `delete_*` icons; standalone `delete` re-adds lines via `transform.toml`). |
| 28 | `cmpt/drawer.regular.svg` | `assets/Drawer/SVG/ic_fluent_drawer_20_regular.svg` | No *(vs standalone)* / Yes *(vs `Drawer Add`)* | Different from standalone `Drawer`, but matches pixel-for-pixel the inbox-style drawer base of upstream `Drawer Add` (`ic_fluent_drawer_add_20_regular.svg`) with the `+` badge removed; used only to compose `drawer_{add,arrow_download,dismiss,play,subtract}`. |
| 29 | `cmpt/paint_brush.regular.svg` | `assets/Paint Brush/SVG/ic_fluent_paint_brush_20_regular.svg` | No *(vs standalone)* / Yes *(vs `Paint Brush Arrow Down`)* | Handle points up instead of down vs standalone `Paint Brush`, matching pixel-for-pixel the handle-up brush base of upstream `Paint Brush Arrow Down` (`ic_fluent_paint_brush_arrow_down_20_regular.svg`) with the arrow removed; used only to compose badged `paint_brush_*` icons. |
| 30 | `cmpt/resize.filled.svg` | `assets/Resize/SVG/ic_fluent_resize_20_filled.svg` | Yes | Exact same three outer corner brackets as upstream `Resize`, with the bottom-left filled square removed to compose `resize_image` and `resize_video`. |
| 31 | `cmpt/shield_badge.regular.svg` | `assets/Shield Badge/SVG/ic_fluent_shield_badge_20_regular.svg` | Yes | Exact same rounded rectangle frame as upstream `Shield Badge`, with the bottom-right shield removed and corner completed so `transform.toml` can re-apply the shield badge. |
| 32 | `cmpt/arrow_forward_down.regular.svg` | `none` *(composed from `Arrow Forward Down Person/Lightning`)* | Yes *(vs upstream badged icons)* | Base curved right-pointing arrow extracted verbatim from upstream `Arrow Forward Down Person` (`ic_fluent_arrow_forward_down_person_20_regular.svg`) with the person badge removed. |
| 33 | `cmpt/chart.filled.svg` | `none` *(composed from `Chart Person`)* | Yes *(vs upstream badged icon)* | Base presentation board with three bar lines and stand leg extracted from upstream `Chart Person` (`ic_fluent_chart_person_20_filled.svg`) with the person badge removed and bottom-right corner completed. |
| 34 | `cmpt/clock__2.regular.svg` | `none` *(variant of `Clock`)* | Yes *(vs `Clock`)* | Same circle and L-shaped clock hands as upstream `Clock` (`ic_fluent_clock_20_regular.svg`), with hands shifted up-left to clear quadrant-2 (bottom-right) badges via `[redirect] clock`. |
| 35 | `cmpt/credit_card.regular.svg` | `none` *(composed from `Credit Card Clock/Person/Toolbox`)* | Yes *(vs upstream badged icons)* | Base rounded credit card with magnetic stripe extracted from upstream `Credit Card Clock` (`ic_fluent_credit_card_clock_20_regular.svg`) with the bottom-right badge area opened for composition. |
| 36 | `cmpt/folder.light.svg` | `none` *(composed from `Folder Arrow Right/Mail` 32 light)* | Yes *(vs upstream badged light icons)* | 32×32 light folder outline matching pixel-for-pixel the folder body of upstream `Folder Arrow Right` (`ic_fluent_folder_arrow_right_32_light.svg`) with the arrow badge removed and corner closed. |
| 37 | `cmpt/keyboard_alt.regular.svg` | `none` *(composed from `Keyboard Mouse`)* | Yes *(vs `Keyboard Mouse`)* | Base keyboard outline with keys/spacebar extracted verbatim from upstream `Keyboard Mouse` (`ic_fluent_keyboard_mouse_20_regular.svg`) with the top-right mouse removed. |
| 38 | `cmpt/mail_open.regular.svg` | `none` *(composed from `Mail Open Person`)* | Yes *(vs `Mail Open Person`)* | Open-envelope base extracted from upstream `Mail Open Person` (`ic_fluent_mail_open_person_20_regular.svg`), slightly raised ~0.5 px at bottom edge with the person badge removed. |
| 39 | `cmpt/settings_empty.regular.svg` | `none` *(composed from `Launcher Settings`)* | Yes *(vs `Launcher Settings`)* | Outer 8-tooth gear outline matching upstream `Launcher Settings` (`ic_fluent_launcher_settings_20_regular.svg`) with the interior launcher mark removed and teeth slightly tightened into `[2, 18]`. |
| 40 | `cmpt/text_a12.regular.svg` | `none` *(composed from `Draw Text`)* | Yes *(vs `Draw Text`)* | Capital letter `A` extracted verbatim from upstream `Draw Text` (`ic_fluent_draw_text_20_regular.svg`) with the pen and squiggle removed. |

---

## Statements in Repo History, Docs, and Code (Step 3)

No commit message, README, code comment, or SVG metadata in `davidxuang/FluentIcons` states that overrides were traced, copied from Segoe, or based on Segoe outlines. Every provenance statement describes Seagull as a modified/derived version of Microsoft's open `fluentui-system-icons` adjusted to match Segoe's geometric metrics:

1. **Root `README.md`, lines 73–76** (introduced in commit `3bb30edd2968b1a41ec3270bf1dea1c56da90ce2`, *"Update documentations (#50)"*, 2026-07-04):
   > "The _Fluent_ variant provides all sizes of icons untouched compared to upstream, while the _Symbol_ variant mimics the APIs and appearances of `SymbolIcon` and [Segoe Fluent Icons](https://learn.microsoft.com/en-us/windows/apps/design/style/segoe-fluent-icons-font) from WinUI, where the borders of the icons are trimmed and some overflowed shapes are rearranged, to match the geometric metrics of Segoe (read more at the child project [Seagull Icons](./seagull-icons/README.md))."

2. **`seagull-icons/README.md`, line 3** (present since initial Seagull commit `9c96cbdc3823b8ccb64928845674cf088d0c71c0`, *"v1.1.228-preview.1"*, 2024-02-22):
   > "Seagull Icons is a modified icon set based on [fluentui-system-icons](https://github.com/microsoft/fluentui-system-icons). It provides similar appearance to [Segoe MDL2 Assets](https://learn.microsoft.com/en-us/windows/apps/design/style/segoe-ui-symbol-font) and [Segoe Fluent Icons](https://learn.microsoft.com/en-us/windows/apps/design/style/segoe-fluent-icons-font), and displays color icons properly by using COLR/CPAL format."

3. **Earlier root `README.md` wording** (commit `9c96cbdc3823b8ccb64928845674cf088d0c71c0`, 2024-02-22):
   > "New feature since 1.1.229: match the metrics of [Segoe Fluent Icons](https://learn.microsoft.com/en-us/windows/apps/design/style/segoe-fluent-icons-font). see also: [Seagull Icons](./seagull-icons/README.md)"

4. **`seagull-icons/generate.toml`, line 15** (explaining provenance of the PUA code-point mapping table):
   > `[segoe] # modified based on https://github.com/robloo/SymbolIconManager/blob/main/Source/Data/Mappings/SegoeFluent.json`

5. **`seagull-icons/lib/collect.ts`, line 238**:
   > `// reserve BMP PUA for Segoe compatibility`

6. **`git log -- seagull-icons/override` (46 commits total; 27 touching `override/seagull/` after rename in `1cd831a`, 2025-03-06):**
   - Commit messages are almost exclusively upstream-tracking version tags (`v1.1.228-preview.1` through `v2.1.345`, `Update Seagull to revision 316`, `Update Seagull to revision 317`) plus short technical descriptions:
     - `ccac628` (2024-04-08): `Fix \`run\` icon`
     - `ffa1d34` (2024-07-02): `Implement \`directionType\``
     - `c0d90dc` (2025-10-28): `Fix minor errors`
     - `3cc1c63` (2025-11-19): `Fix minor issues`
     - `600d62f` (2025-12-05): `Introduce Seagull \`transform\` to light icons`
     - `65c7a88` (2025-12-23): `Fix \`arrow_redo-filled\` and \`arrow_undo-filled\` for RTL (#40)`
     - `c5ed298` (2026-04-09): `Enable \`locl\` and subroutinize`
   - None of the 46 commits mention tracing, copying, or referencing Segoe glyphs.
   - Zero of the 606 override SVGs contain XML comments or vector-editor/font-extraction metadata.

---

## Limitations / What Could Not Be Determined

1. **No direct comparison with proprietary Segoe glyphs:** Per audit policy (Step 4), no Windows Segoe font binary or glyph image was opened or compared, and `seagull-icons/images/comparison.png` was intentionally not opened. This audit therefore establishes positive derivation from open MIT `fluentui-system-icons` rather than directly comparing outlines against Segoe.
2. **Visual inspection coverage:** 40 of the 606 override SVGs were inspected visually side-by-side and in overlay (prioritizing the lowest-IoU and highest-contour-diff pairs from an automated 64×64 raster IoU sweep of all 532 exact matches, plus 10 unmatched overrides). The remaining 566 files were not individually inspected by eye, although every one of the 532 exact matches had shift-aligned pixel IoU `>= 0.22` and all 72 unmatched `cmpt/` files were verified to compose only existing upstream Fluent icon names.
3. **External GitHub discussion threads:** Individual GitHub issue/PR comment bodies (e.g., `#14`, `#40`, `#50` referenced in commit subjects) were not fetched directly via the GitHub API; only repository contents, full git history, and web-indexed summaries were examined.
4. **Minor license metadata note:** The root `LICENSE` of `davidxuang/FluentIcons` is MIT, while `seagull-icons/package.json` specifies `"license": "ISC"`. Both are permissive open-source licenses, though packagers may want to record both in distribution license metadata.
