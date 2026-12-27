# Pictures, fonts and the genuine Windows XP files

The UI is designed against Windows XP, compared side by side with an XP VM. This repository contains **only open
material**: Wine's and ReactOS's art, art drawn for the project, and third-party art under a GPL-compatible licence.
Proprietary Microsoft material (genuine Windows icons, bitmaps, sounds, fonts, themes, art copied or traced from them,
and the reference sources used for comparison) never enters this repository. It lives on the developers' machines
only, in a separate local-only repository (`WineExplorer-local`, next to this checkout, never pushed anywhere),
together with the tools that work with it.

Allowed third-party art, each listed with its licence in the table in `LICENSE.md`:
- Microsoft releases under an open licence: Fluent UI System Icons (MIT).
- Art under CC BY 4.0, CC BY-SA 4.0, MIT, SIL OFL 1.1 or GPL-2.0-or-later, for example Font Awesome Free (icons
  CC BY 4.0, fonts OFL) and `WinSymbols3.ttf` from SymbolIconManager (MIT).
- Art under GPL-3.0, LGPL-3.0 or Apache-2.0, for example the Tela icon theme (GPL-3.0), in art-only icon packs. Our
  GPL-2.0-or-later code may be combined with GPL-3.0 material ("or later"); the combination is then GPL-3.0. Icon pack
  DLLs hold only art and are loaded as data, so they are separate works: a pack with GPL-3.0 art is GPL-3.0 as a
  whole, and the programs are unaffected. Keep such art out of the program modules (`explorer.exe`, the shell DLLs),
  so that program code can still go to Wine or ReactOS.

Not allowed: NonCommercial or NoDerivatives licences; packs derived from Windows art, whatever licence they claim (for
example YlmfOS- or Win2-7-based sets); and brand logos, including the Windows logo.

Checked third-party sets (2026-10-16):
- yeyushengfan258 **Win11-icon-theme** is not allowed. Its folder and Recycle Bin icons embed raster images that
  are pixel-identical (RMSE 0) to Windows 11's own icons, and 612 of its SVGs embed raster images.
- yeyushengfan258 **We10X-icon-theme** is not allowed. The same author and method; 493 SVGs embed raster images,
  including its folder and Recycle Bin, and the empty Recycle Bin image looks like Windows 10's.
- yeyushengfan258 **We10XOS-cursors**, **Win10OS-cursors** and **Win7OS-cursors** (GPL-3.0; based on
  capitaine-cursors) are not used either. They checked clean: vector redrawings, with no embedded images and no
  pixel match with Windows' cursors. The project does not take art from this author, because of the ripped icon
  themes.
- **ReactOS art** (commit `974a446`; GPL-2.0-or-later): checked clean. All 74 shell32 icons pass rip-check
  (lowest RMSE against original Windows XP is 0.1072 at 48 px, 0.1236 at 32 px, 0.1537 at 16 px; no embedded rasters).
  Control Panel and app icons checked clean (lowest RMSE 0.2232). ReactOS cursors checked clean (lowest RMSE 0.0860 at 48 px,
  0.1099 at 32 px). Used in `assets/iconpacks/xp.json` and `assets/cursors/xp.json`.
- **Fluent UI System Icons** (Microsoft; MIT; commit `a347af9`): checked clean. Vector glyphs with no embedded rasters,
  rendered and tinted for Windows 11 and XP look-alike art in `assets/iconpacks/fluent.json` (lowest RMSE 0.0820 at 48 px,
  0.0831 at 32 px, 0.0758 at 16 px), `assets/iconpacks/xp.json`, and `assets/cursors/fluent.json` (lowest RMSE 0.0939 at 48 px,
  0.0922 at 32 px).
- **Tela icon theme** (GPL-3.0; commit `50f51f4`): checked clean for the used Recycle Bin SVGs (no embedded raster images;
  RMSE 0.11 at 48 px). Used in `assets/iconpacks/fluent.json`.

## Open pictures
`scripts/open_assets.py build` writes every picture that stands in for an XP one, and lists each with its source in
`assets/open_assets.json`: a ReactOS file (`references/reactos`, which anyone can clone), a Wine file, or one drawn by
the script.

```
python scripts/open_assets.py build                                  # regenerate all pictures under src/ and wine/
python scripts/open_assets.py build src/dlls/sysdm.cpl/windows.bmp     # regenerate one or more named pictures
python scripts/open_assets.py list                                   # the table
```

Both build forms update `assets/open_assets.json`. A build with named paths leaves the other pictures untouched.

## Local builds with the genuine files
`scripts/vm.sh sync` looks for the local-only repository (`../WineExplorer-local`, or `$WEX_LOCAL`). When it exists, the
genuine files in its `ms-assets/wine/` replace their open counterparts in the copy sent to the build VM, so local builds
look like Windows XP while this repository holds open art only. Nothing is written into this checkout.

Optional runtime extras (resource packs `xpres_*.dll`, themes, cursors, sounds, the Search Companion's pictures) are
also built and installed by the local-only tools: `vm.sh resources xp` / `vm.sh resources open`. Explorer uses them
when present and falls back to the open pictures otherwise; resource packs also feed shell32 (Explorer points the
`Shell Icons` key at the theme's `xpres_shell32.dll`).

## Our mark
The Start button, the Welcome screen, the classic logon dialog, the Turn off / Log Off dialogs and System Properties show a mark of our own (the boat: OS-159). The owner chose the wine glass on 2026-12-26. The sailing boat is to follow it when the user interface gets its last polish; until then
nothing uses it. Its known weak point is the hull at 16 pixels on the Welcome screen's blue.

| Mark | File | Used |
|---|---|---|
| Glass | `assets/art/mark-glass.svg` | yes |
| Boat | `assets/art/mark-boat.svg` | not yet |

Every size is drawn from the one SVG. To change the mark, change `MARK` in `scripts/open_assets.py` and run

```
python3 scripts/open_assets.py mark     # needs Pillow and rsvg-convert, not ReactOS or Wine
```

It writes `src/dlls/wexres/start.ico` (16 to 256 pixels), `src/dlls/wexres/startflag.bmp` (Luna's Start button, 32 bits with alpha), `src/dlls/msgina/res_power/flag.bmp`, `src/programs/logonui/logo.bmp` and `src/dlls/sysdm.cpl/windows.bmp`
(System Properties, with alpha). The classic logon dialog takes `start.ico` from wexres. The names of files and
resources say "start" or "logo", never which mark it is; styles must do the same. Stock Wine's `IDI_WINLOGO` stays Wine's, for programs that ask for it.

## Open artwork status
The five drawn replacements below are original artwork generated by `scripts/open_pictures.py`.

| File | What it shows | Now |
|---|---|---|
| `src/dlls/devmgr/icons/21.ico` | Device Manager: IEEE 1394 controller board with a six-pin socket, 16/32 px | drawn |
| `src/dlls/devmgr/icons/22.ico` | Device Manager: infrared transceiver with a red sensor and signal arcs, 16/32 px | drawn |
| `src/dlls/devmgr/icons/25.ico` | Device Manager: smart card with gold contacts in a reader, 16/32 px | drawn |
| `src/dlls/wexres/net_wireless.ico` | wireless network adapter with an antenna and blue radio waves, 16/32/48 px | drawn |
| `src/dlls/wexsearch/rover.bmp` | Search Companion fallback: an owl with a magnifying glass, 56 x 68 | drawn |
| `src/dlls/main.cpl/mouse.bmp` | Mouse Properties > Buttons picture, 83 x 80 on cyan; the code frames the left and right button at fixed offsets (8 px in, 16 px tall) | ReactOS mouse icon, scaled |

The ICO frames are 32-bit with alpha, drawn separately at each size. System Properties blends its 32-bit bitmap
over the current page background, including the soft shadow under the stand. The two keyed BMPs are 24-bit:
Search Companion keys out magenta (255, 0, 255). The wireless list strip keeps its original teal key (0, 128, 128);
it is packaged in `wexres`, but the current wireless dialog uses separate signal-strength icons instead. Both
keyed BMPs have hard edges that never blend with the key colour.

Not pictures, but also modeled on XP and written by hand: the `.theme` files in `src/resources/themes` (colours and
icon indexes), dialog layouts and UI wording in the `.rc` files, and colour values and metrics in the drawing code.

## Fonts
`assets/font_substitutes.json` is the list of Microsoft fonts the UI expects, with the open replacement, match quality
(`metric` / `approx` / `builtin` / `none`), license and Debian package for each. The genuine files are local only.

```
python scripts/fonts.py list          # table + whether each genuine file is in the local export
python scripts/fonts.py reg           # .reg mapping MS families to the open fonts (HKCU\Software\Wine\Fonts\Replacements)
scripts/vm.sh fonts xp                # copy the genuine fonts into the VM prefix (Wine picks up windows\Fonts)
scripts/vm.sh fonts open              # remove them again and import the replacement mapping
```
The open substitution table is fontconfig's `30-metric-aliases.conf` (Liberation = Arial/Times New Roman/Courier New,
Carlito = Calibri, Caladea = Cambria; all metric-compatible). It has no entry for Tahoma, Verdana, Trebuchet MS or
Segoe UI: Tahoma and Marlett come from `wine/fonts` (Wine's own LGPL fonts), Verdana/Trebuchet fall back to DejaVu
(approximate widths) and Segoe UI maps to Selawik (MIT, `github.com/microsoft/Selawik`, install by hand).
Not yet done: Luna's caption font (Trebuchet MS 10 bold) only applies once the theme engine sets the non-client metrics
from the msstyles `[SysMetrics]` when a theme is applied.

## ReactOS Lunar rip check
Content comparison of `references/reactos/media/themes/Lunar/lunar.msstyles/bitmaps/` against the 558 reference theme bitmaps (matched by identical `WxH` dimensions and lowest normalized RGB RMSE):

- **Bitmaps checked**: 183 source bitmaps (`153` compiled `BITMAP` resources in `lunar.msstyles`: `149` unique files plus `4` `dummy.bmp` aliases; `33` unreferenced files in `bitmaps/`; `168` referenced in `textfiles/*.INI`). `106 / 183` match a reference bitmap at the exact same `WxH`.
- **Simple primitives (`92` bitmaps, not flagged on RMSE alone; lowest RMSE `0.0000` on `6` `NORMAL_*` primitives: `NORMAL_CHEVRON`, `NORMAL_FIELDOUTLINEBLUE`, `NORMAL_GRIPPERVERT`, `NORMAL_STARTGROUPSEPERATOR`, `NORMAL_TOOLBARBUTTONSSPLITDROPDOWNGLYPH`, `NORMAL_TOOLBARGRIPPERVERT`)**:
  - `24` thin 1D gradient or solid strips (`min(W, H) <= 4`, plus `dummy` `64x64` solid fill): `REACTOS_TOOLBARBACKGROUND`, `REACTOS_TABBACKGROUND`, `REACTOS_FRAMESIDES`, `REACTOS_TASKBARSIZINGBARLEFT`, `REACTOS_TASKBARSIZINGBARRIGHT`, `REACTOS_TASKBARSIZINGBARBOTTOM`, `REACTOS_TASKBARSIZINGBARTOP`, `REACTOS_STATUSBACKGROUND`, `REACTOS_TASKBARBACKGROUND`, `REACTOS_TASKBARBACKGROUNDTOP`, `REACTOS_TASKBARBACKGROUNDLEFT`, `REACTOS_TASKBARBACKGROUNDRIGHT`, `REACTOS_TASKBARBACKGROUNDVERTICAL`, `REACTOS_TASKBARTRAY`, `REACTOS_TASKBARTRAYTOP`, `REACTOS_TASKBARTRAYBOTTOM`, `REACTOS_TASKBARTRAYLEFT`, `REACTOS_TASKBARTRAYRIGHT`, `REACTOS_TASKBARTRAYVERTICAL`, `NORMAL_STATUSPANE`, `NORMAL_LISTVIEWHEADERBACKGROUND`, `NORMAL_STARTPROGRAMSSEPARATOR`, `NORMAL_STARTPLACESSEPARATOR`, `NORMAL_STARTGROUPNEWAPPBUTTON`, `dummy`.
  - `19` `1-2 px` border boxes, separators, and grippers: `NORMAL_FIELDOUTLINEBLUE`, `NORMAL_GROUPBOX`, `REACTOS_TABPANEEDGE`, `REACTOS_SLIDERTRACK`, `REACTOS_SLIDERTRACKVERT`, `NORMAL_PLACEBARBACKGROUND`, `REACTOS_SEPARATOR`, `REACTOS_SEPARATORVERT`, `NORMAL_STARTGROUPSEPERATOR`, `NORMAL_GRIPPER`, `NORMAL_GRIPPERVERT`, `NORMAL_TOOLBARGRIPPER`, `NORMAL_TOOLBARGRIPPERVERT`, `NORMAL_TASKBARGRIPPER`, `NORMAL_TASKBARGRIPPERVERTICAL`, `REACTOS_SCROLLTHUMBGRIPPERHORIZONTAL`, `REACTOS_SCROLLTHUMBGRIPPERVERTICAL`, `NORMAL_TASKBANDSCROLLTHUMBGRIPPERHORIZONTAL`, `NORMAL_TASKBANDSCROLLTHUMBGRIPPERVERTICAL`.
  - `49` small glyphs and indicators (`*GLYPH*`, `NORMAL_CHEVRON`, `NORMAL_TASKBARCHEVRONVERT`, `NORMAL_STARTPANELMOREPROGARROW`, `NORMAL_STARTPANELMOREPROGARROWHOT`, `NORMAL_TREEEXPANDCOLLAPSE`).
- **Complex parts (`91` bitmaps; lowest RMSE `0.0000` on `NORMAL_SMALLFRAMECAPTIONSIZING`)**:
  - **Passed (`53` complex bitmaps, RMSE `0.2592`–`0.7841`)**: window captions and frames (`REACTOS_FRAMECAPTION` `0.7841`, `NORMAL_FRAMEMAXIMIZED` `0.7445`, `NORMAL_SMALLFRAMECAPTION` `0.4048`, `NORMAL_FRAMECAPTIONMIN` `0.3476`, `NORMAL_FRAMECAPTIONSIZING` `0.3541`, `REACTOS_CAPTIONBUTTON_BACKGROUND` `0.4945`, `REACTOS_CAPTIONBUTTON_BACKGROUNDSMALL` `0.3176`), Start button (`REACTOS_STARTBUTTON` `0.4515`), Start menu bands (`NORMAL_STARTUSERPANEL` `0.4663`, `NORMAL_STARTPANELLOGOFFBACKGROUND` `0.4681`, `NORMAL_STARTPANELLOGOFFBUTTONS` `0.6067`, `NORMAL_STARTPANELLOGOFFBUTTONSHOT` `0.3777`, `NORMAL_STARTPANELMFUBACKGROUND` `0.4318`, `NORMAL_STARTPANELPLACESBACKGROUND` `0.4023`, `NORMAL_STARTPANELMOREPROGBACKGROUND` `0.5543`, `NORMAL_USERTILEBACKGROUND` `0.4059`), taskbar buttons (`REACTOS_TASKBANDBUTTON` `0.4399`, `REACTOS_TASKBANDBUTTONVERTICAL` `0.4752`, `NORMAL_TASKBANDBACKGROUND` `0.5422`, `NORMAL_TASKBANDHOVER` `0.3103`, `NORMAL_TASKBANDFLASHBUTTON` `0.4446`), push button (`REACTOS_BUTTON` `0.3096`), combo button (`REACTOS_COMBOBUTTON` `0.6422`), main scroll bars (`REACTOS_SCROLLTHUMBHORIZONTAL` `0.3843`, `REACTOS_SCROLLTHUMBVERTICAL` `0.3030`, `REACTOS_SCROLLSHAFTHORIZONTAL` `0.4165`, `REACTOS_SCROLLSHAFTVERTICAL` `0.4757`, `REACTOS_SCROLLARROWS` `0.3602`), checkboxes/radios (`REACTOS_CHECKBOX16` `0.3333`, `REACTOS_CHECKBOX13` `0.3438`, `REACTOS_CHECKBOX25` `0.4595`, `REACTOS_RADIOBUTTON13` `0.4417`), and progress bars (`REACTOS_PROGRESSCHUNK` `0.3609`, `REACTOS_PROGRESSCHUNKVERT` `0.4300`, `REACTOS_PROGRESSTRACK` `0.4505`, `REACTOS_PROGRESSTRACKVERT` `0.5020`).
  - **Failed (`38` complex bitmaps: `27` with RMSE `< 0.25` plus `11` trackbar thumbs at `0.2619`–`0.2869` that are direct recolours at identical dimensions/masks — must be redrawn)**:
    - Tool-window caption sizing mask: `NORMAL_SMALLFRAMECAPTIONSIZING` (`0.0000`).
    - Task-pane group backgrounds and headers: `NORMAL_SPECIALGROUPBACKGROUND` (`0.0402`), `NORMAL_NORMALGROUPBACKGROUND` (`0.0485`), `NORMAL_NORMALGROUPHEAD` (`0.1220`), `NORMAL_SPECIALGROUPHEAD` (`0.1220`).
    - Taskband scroll shafts, thumbs, and arrows: `NORMAL_TASKBANDSCROLLSHAFTHORIZONTAL` (`0.0777`), `NORMAL_TASKBANDSCROLLSHAFTVERTICAL` (`0.0799`), `NORMAL_TASKBANDSCROLLTHUMBVERTICAL` (`0.1615`), `NORMAL_TASKBANDSCROLLTHUMBHORIZONTAL` (`0.1619`), `NORMAL_TASKBANDSCROLLARROWS` (`0.2198`).
    - Explorer-bar toolbar buttons: `REACTOS_EXPLORERBARTOOLBARBUTTONSSPLITDROPDOWN` (`0.0925`), `REACTOS_EXPLORERBARTOOLBARBUTTONS` (`0.0945`), `REACTOS_EXPLORERBARTOOLBARBUTTONSSPLIT` (`0.0949`).
    - ListView header and placebar buttons: `NORMAL_LISTVIEWHEADER` (`0.1233`), `NORMAL_PLACEBARBUTTONS` (`0.1332`).
    - Spin button backgrounds: `NORMAL_SPINBUTTONBACKGROUNDDOWN` (`0.1398`), `NORMAL_SPINBUTTONBACKGROUNDLEFT` (`0.1458`), `NORMAL_SPINBUTTONBACKGROUNDUP` (`0.1463`), `NORMAL_SPINBUTTONBACKGROUNDRIGHT` (`0.1495`).
    - Taskband no-edge button and tab items: `REACTOS_TASKBANDBUTTONNOEDGE` (`0.2123`), `REACTOS_TABITEMTOP` (`0.2206`), `REACTOS_TABITEMLEFT` (`0.2217`), `REACTOS_TABITEMBOTH` (`0.2219`), `REACTOS_TABITEMRIGHT` (`0.2219`), `REACTOS_TABITEM` (`0.2219`).
    - Trackbar thumbs: `REACTOS_TRACKBARHORIZONTAL` (`0.2068`), `REACTOS_TRACKBARVERTICAL` (`0.2068`), `REACTOS_TRACKBARRIGHT16` (`0.2619`), `REACTOS_TRACKBARLEFT16` (`0.2632`), `REACTOS_TRACKBARUP16` (`0.2671`), `REACTOS_TRACKBARDOWN16` (`0.2683`), `REACTOS_TRACKBARDOWN25` (`0.2711`), `REACTOS_TRACKBARRIGHT25` (`0.2754`), `REACTOS_TRACKBARUP25` (`0.2780`), `REACTOS_TRACKBARLEFT25` (`0.2813`), `REACTOS_TRACKBARDOWN13` (`0.2818`), `REACTOS_TRACKBARRIGHT13` (`0.2839`), `REACTOS_TRACKBARLEFT13` (`0.2869`), `REACTOS_TRACKBARUP13` (`0.2869`).
