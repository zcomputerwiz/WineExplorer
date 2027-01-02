# License

WineExplorer as a whole is distributed under the **GNU General Public License, version 2 or (at your option) any
later version** (GPL-2.0-or-later). The full text is in [`COPYING`](COPYING).

The tree combines code under several compatible licenses. Every file keeps the notice it came with:

| Code | License | Notes |
|---|---|---|
| Wine (`wine/`, everything not listed below) | LGPL-2.1-or-later (`wine/LICENSE`, `wine/COPYING.LIB`) | Unmodified and modified upstream files keep Wine's header. The LGPL (section 3) allows these copies to be distributed under the GPL, which is what happens where they are combined with GPL code. |
| Code ported from ReactOS (for example `wine/programs/wmplayer`, `src/dlls/wexshell/alttab.c`) | GPL-2.0-or-later, as stated in each file | Kept with its original header and copyright lines. |
| ReactOS code under the LGPL (for example `src/programs/calc`) | LGPL-2.1-or-later, as stated in each file | |
| ReactOS art (icons and bitmaps, listed in `assets/`, including `assets/iconpacks/xp.json` and `assets/cursors/xp.json`) | as in the ReactOS tree (GPL-2.0-or-later, or the license noted next to the art, such as Tango's) | Used for shell32, CPL modules, and cursor scheme in the XP pack. |
| Fluent UI System Icons (Microsoft), the glyphs of the Fluent icon and cursor packs (`assets/iconpacks/fluent.json`, `assets/cursors/fluent.json`, built by `scripts/build_iconpack.py` and `scripts/build_cursors.py`) | MIT, Copyright (c) 2020 Microsoft Corporation | The licence text ships beside the pack (`Icons/LICENSE-fluent`). Tinted and rendered here. |
| Tela icon theme (Ubuntu Budgie fork of vinceliuice/Tela-icon-theme), the Recycle Bin of the Fluent icon pack | GPL-3.0 | Edited as listed in `docs/iconpacks/fluent.md`; the licence text ships beside the pack (`Icons/LICENSE-tela`). Because of it the built Fluent pack is GPL-3.0 as a whole. |
| Font Awesome Free 7.3.1 (Fonticons, Inc.), the Americas earth used in the globes of the XP and Fluent icon packs (`assets/iconpacks/src/fontawesome/`) | CC BY 4.0 | Recoloured and scaled; attribution in `assets/iconpacks/src/fontawesome/LICENSE.txt` and in the packs' provenance (`docs/iconpacks/`). |
| Project code written for WineExplorer | GPL-2.0-or-later for new files (`scripts/add-license.py` adds the header). Older project files carry an LGPL-2.1-or-later header, which is compatible and may stay. | |
| Selawik 1.01 (Microsoft), optional open font payload | SIL Open Font License 1.1 | Full pinned OFL notice installed beside the fonts. Not Windows font binaries. |
| Seagull Fluent Icons (davidxuang/FluentIcons, commit 314a8a5f), the replacement for Segoe MDL2 Assets and Segoe Fluent Icons: Microsoft's Fluent UI System Icons at the Segoe icon fonts' code points | MIT, Copyright (c) 2022 davidxuang (ISC in its package metadata); the code-point table: MIT, robloo/SymbolIconManager; the glyphs: MIT, Copyright (c) 2020 Microsoft Corporation (Fluent UI System Icons). As installed it also holds one glyph of Noto Sans Math (next row), so the installed font is under the SIL Open Font License 1.1, which MIT allows | Fetched by hash at image build (`installer/runtime-assets.json`), never committed. The image build adds the Windows-key notation ⊞ at U+F23F (`scripts/seagull_key_notation.py`). Installed in `/usr/local/share/fonts/seagull-icons/` with all three licence texts beside it. Provenance of its overrides: `docs/fonts/SEAGULL_PROVENANCE.md`. |
| Noto Sans Math 3.000 (notofonts, commit 55773c3e), its glyph U+229E SQUARED PLUS as the Windows-key notation ⊞ at U+F23F of Seagull Fluent Icons | SIL Open Font License 1.1, Copyright 2022 The Noto Project Authors (no Reserved Font Name) | Fetched by hash at image build (`installer/runtime-assets.json`), never committed; scaled into Seagull's icon box, not drawn or traced from any Windows art. Its `OFL.txt` (notofonts/math 9a787713) is installed as `OFL-noto-sans-math.txt` beside the font; recorded in `assets/open_assets.json`. |
| Gelasio (SorkinType, commit 7ab20e7e), the replacement for Georgia | SIL Open Font License 1.1 | Fetched by hash at image build (`installer/runtime-assets.json`), never committed. Installed in `/usr/local/share/fonts/gelasio/` with its `OFL.txt` beside it. |
| Open fonts installed into the image from Debian packages (`installer/package-wine.sh`, the live-build package list), which replace Windows fonts by name (`src/resources/fonts/font-substitutes.reg`, `assets/font_substitutes.json`) | SIL Open Font License 1.1 (Liberation, Carlito, Noto, Noto CJK, Noto Color Emoji, Cascadia Code, Comic Neue); Apache 2.0 (Caladea); GUST Font License (TeX Gyre); IPA Font License 1.0 (IPA fonts); GPL-2.0-only (Un fonts); GPL-2 with a font exception (Liberation Sans Narrow); Bitstream Vera (DejaVu) | Not part of this repository: only their names are, in the tables above. None asks the user to accept terms. Each package installs its full licence text as `/usr/share/doc/<package>/copyright`. |
| Wine Gecko 2.47.4, offline runtime | MPL 2.0 and upstream third-party licenses | Complete embedded `license.html` and OpenH264 notice copied beside both MSI files. |
| `wex-bkrp` (`src/wex-bkrp/wex-bkrp.py` and its test `test-bkrp.py`), the helper for a domain's DPAPI backup key | GPL-3.0-or-later (`src/wex-bkrp/LICENSE`) | It uses Samba's Python bindings (GPL-3.0-or-later). A program of its own: others start it and speak to it through a pipe, nothing imports it, and it contains no GPL-2.0-only code. Only for computers in a domain |
| Wine Mono 11.3.0, offline runtime | MIT, LGPL, GPL and dependency-specific open licenses | Upstream COPYING, Mono's complete LICENSE and full copyleft terms installed beside the MSI. Audit dependency notices before distribution. |
| WebView2 loader (`WebView2Loader.dll` from Microsoft's WebView2 SDK 1.0.4258.31), the token broker's sign-in window | BSD-3-Clause, Copyright (C) Microsoft Corporation | Binary only, fetched by hash at image build (`installer/runtime-assets.json`), never committed. Installed in `/usr/local/share/wineexplorer/webview2/` with the SDK's `LICENSE.txt` and `NOTICE.txt` beside it. `tokenbroker.exe` carries a linking exception for this library (`src/programs/tokenbroker/webview.c`). The WebView2 runtime itself is not shipped. |
| NanoSVG (memononen/nanosvg, commit 239e102e) in Wine, `dlls/d2d1/nanosvg.h`, for SVG documents in Direct2D | zlib | Copyright (c) 2013-14 Mikko Mononen. The file is unchanged and has its licence text. Compatible with LGPL-2.1-or-later. |
| DXVK 2.4.1 and vkd3d-proton 2.13, optional separate runtime DLLs | zlib/libpng and LGPL-2.1-or-later respectively | Full pinned upstream notices shipped beside the DLLs; off by default. |
| `src/dlls/mi/MI.h`, the layout of the function tables of `mi.dll` (OMI, Open Management Infrastructure, Microsoft) | MIT (`src/dlls/mi/LICENSE-omi`) | Copyright (c) Microsoft Corporation. Compatible with GPL-2.0-or-later. |
| Code and skins ported from Open-Shell (`src/dlls/wexshell/startskin.*`, `src/resources/startskins/`) | MIT (`src/resources/startskins/LICENSE`) | Copyright (c) 2009-2017 Ivo Beltchev, Copyright (c) 2017-2018 Open-Shell Team. Compatible with GPL-2.0-or-later. |
| `wexcomp/` (submodule), the Wayland compositor, a fork of labwc | GPL-2.0-only (`wexcomp/LICENSE`) | A separate program shipped beside WineExplorer, not linked with it; its files keep labwc's headers. Its vendored SceneFX renderer (`wexcomp/subprojects/scenefx`) is MIT. |
| `vintner/` (submodule), boot integration | GPL-2.0 (`vintner/LICENSE`) | A separate program shipped beside WineExplorer. |
| SceneFX 0.3 (`wexcomp/subprojects/scenefx/`, vendored in the compositor submodule), the backdrop-blur renderer of `/usr/local/bin/wexcomp-fx` | MIT (`wexcomp/subprojects/scenefx/LICENSE`) | Copyright (c) 2017, 2018 Drew DeVault, Copyright (c) 2014 Jari Vetoniemi, with the changes listed in `wexcomp/subprojects/scenefx/WEXCOMP-NOTES.txt`. Built only into `wexcomp-fx`; the licence text is installed as `/usr/share/doc/wexcomp/scenefx-LICENSE`. |

A module that contains GPL code (for example `explorer.exe`, because of `alttab.c`) is distributed under the GPL as a
whole. GPL-2.0-or-later material may be combined with GPL-3.0, LGPL-3.0 or Apache-2.0 material; the combined module is
then distributed under GPL-3.0. Program modules avoid that so their code can still be shared with Wine and ReactOS.
Icon packs (`xpres_*.dll`, art only, loaded as data) are separate works and may contain GPL-3.0 art; such a pack is
GPL-3.0 as a whole, and a `LICENSE` file inside the pack says so.

The project does not aim to contribute to Wine or ReactOS. Anyone may port parts of it back under their own terms,
provided they respect the licenses above. Note that Wine only accepts LGPL code, so files containing GPL code cannot
go to Wine.

## Not part of this repository

Microsoft material (genuine Windows XP resources, fonts and the reference sources used for comparison) is not
distributed with WineExplorer and is never committed to this repository. It is kept on the developers' machines only.
WineExplorer builds and runs with the open replacements; the genuine files are optional, local-only extras.
