<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Visual audit against Windows 10 and Windows 11 (2026-12-22)

> Correction, 2026-12-23: the probe was marked as a program for Windows 5.02 (MinGW's default). On Windows 10 and 11 such programs get a narrower frame on windows without
> a sizing frame (dialogs): 3 and 26 px instead of 8 and 31. Those numbers hold for old programs only; everything else is the same. See `probe-results/WINDOWS11_SHADOW.md`.

The question: what still needs work on the DWM, the compositors and the themes, seen from what a user sees on Windows 10 and
11. This is an inspection; no product code was changed. The base is batch 1263 (`bda71bc7`, Wine `69087b5c`, wexcomp
`b8b5c5ef`), and for the installed system the images of batch 1261.

## Summary

- **Luna and Classic are in good shape.** What is missing for users is concentrated in Fluent and Aero, and in motion.
- **"Fluent (Windows 11 style)" is icons and cursors only.** It has no visual style: its controls, fonts, colours, menus and
  taskbar are Windows Classic's. Its windows have no shadow, square corners and 18 px caption buttons, also with every DWM
  setting turned on.
- **Nothing moves.** No window, menu, tooltip or shell surface has an animation, on X11 or Wayland. Windows 10 and 11 animate
  all of them, in 130 to 300 ms.
- **Three real faults, not only missing polish:** Alt+Tab shows no icon for other programs (in the default image too); under
  Aero on X11 every live thumbnail is empty; under Aero the text of menu bars is a hole through which the desktop shows.
- **The look is not tied to the theme.** The settings that draw Aero and Fluent frames are registry values without a user
  interface, off in both images. Turned on, they also replace Luna's and Classic's frames with the flat one.
- **What already matches:** Acrylic's colour, glass, caption, text and border colours, dark title bars, the content of
  thumbnails outside Aero on X11, and the shadow of popups over a full-screen window.

## How it was measured

The same programs ran on every side (`scripts/probes/`): `visual-audit-probe` shows about 90 scenes over a backdrop of its own,
`shell-drive` drives the shell of a lab machine, `visual-audit.py` measures the pictures. A scene is photographed over white and
over black, which gives the colour and the opacity of every pixel. "Alpha" below is that opacity, 0 to 255.

| Side | What ran | Rendering |
| --- | --- | --- |
| Windows 10 | Lab VM, 19045 (22H2), 1024x768, also at 125, 150 and 200 % | software: the VM has no GPU, so about 13 to 16 pictures a second; four to five runs were merged for the timings |
| Windows 11 | The owner's computer, 26300, 96 DPI; only the probe's own windows on its own backdrop | real GPU; pictures about every 33 ms |
| Ours, X11 | Xvfb, our shell and composer, build of 1263 | software (XRender) |
| Ours, Wayland | headless `wexcomp`, the plain build, build of 1263 | software (pixman); no real blur in this build |
| Ours, installed | b1261b.iso (composition on) and b1261a.iso (default) in QEMU | software |

"All settings on" means `Composition`, `DwmService`, `DwmAlpha`, `DwmMaterials`, `DwmFrameEffects` = 1, and for the shell also
`TaskbarThumbnails`, `AltTabThumbnails`, `TaskbarPeek`. **None of our pictures shows a real GPU.**

Each row says where it comes from: **M** measured here, **R** read in our code or documents, **I** inferred.

The pictures are local only (`WineExplorer-local/visual-audit-20261222/`, never pushed). The numbers in the column "Evidence"
are the file names there: 01 is `01-frame-active.png`. The folder `single/` holds every single picture with its log.

## Ranked gaps

Visible: how much a user of that theme notices (high, medium, low). Size: S up to a day, M a few days, L more.

| # | Gap | Windows 10 / 11 | Ours | Session, theme | Visible | Size | Module | Row | Evidence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | Fluent has no visual style (done on `claude/fluent-style` to `claude/fluent-style-4`, 2026-12-24; `docs/FLUENT_THEME.md`) | Themed controls, Segoe UI 12 px, button face F0F0F0, highlight 0078D7; Windows 11 adds rounded checks and buttons and thin scroll bars (M) | `Fluent.theme` has an empty `Path=` and Classic's colours: theme not active, Tahoma 11 px, caption bold, face D4D0C8, highlight 0A246A (M) | both, Fluent | high | L | `src/resources/themes`, `scripts/build_msstyles.py`, `assets/iconpacks/fluent.json` | – | 10, 12, 13, 22 |
| 2 | Ordinary windows have no DWM frame under Fluent | Caption 31 px, three buttons 146x30; shadow; 1 px border half transparent; Windows 11 corners 8 px (M, table below) | Caption 23 px, buttons 54x23, opaque border B4B4B4, no shadow, square corners. Only windows that ask for glass get a shadow (M; `dwm_bridge.c`: shadow only for a frame kind) | both, Fluent; Luna and Classic with composition have no window shadow either, as in XP | high | M | `uxtheme/window.c`, `dwmapi`, `dwm_bridge.c`, `win32u` metrics | – | 01, 02, 03 |
| 3 | No motion at all | Open, close, minimize, restore, maximize, menus, tooltips, combo lists, Start, Alt+Tab, Peek, snap (M, table below) | Windows change within one or two frames of 16 ms on X11; the Start menu is only painted, in three steps, by 93 ms (M). There is no animation code in the shell, the X11 composer or wexcomp (R) | both, Aero and Fluent; menus and combo lists also in Luna (XP had them, I) | high | L | `compose.c`, wexcomp, `win32u` menus, `comctl32` | – | 40 to 45 |
| 4 | Alt+Tab shows no icon for other programs | Icon and title above each preview (M) | An empty square for every program but Explorer itself: Notepad too, in the default image with composition off (M; both images, X11 and Wayland). The icon handle belongs to another process and `CopyIcon` gives nothing to draw (I) | both, all themes | high | S | `wexshell/alttab.c` (`window_icon`) | none found | 20 |
| 5 | Aero on X11: live thumbnails are empty | The window's picture (M) | The caption is drawn, the client area is missing: taskbar preview, Alt+Tab preview and `DwmRegisterThumbnail`, also on the installed image. A thumbnail inside an Aero window is hidden by that window's client. Fluent on X11 and Aero on Wayland are right (M) | X11, Aero | high | S to M | `wexhost/compose.c` (`paint_thumbnails`: the client's alpha) | – | 21, 28 |
| 6 | Aero: menu bar text is see-through | Black text (M) | GDI text in the menu bar has no opacity, so the desktop shows through the letters: 528DCA over the lab's desktop, almost white over another (M) | X11; Aero, all windows with a menu bar | high | S | `uxtheme/window.c`, `win32u` menu bar on a glass sheet | – | 26 |
| 7 | Aero and Fluent taskbar | Dark, about 85 % opaque: 00101E over the wallpaper's 016DCF; a light and an accent variant (M). Windows 7's is glass (I) | Aero: opaque 0D1A25, the clock's text is black on it and cannot be read, Start and the task buttons are white boxes in Classic style. Fluent: Classic's bar (M) | both, Aero and Fluent | high | M | `wexshell` taskbar, `aero-open` (`TASKBAR`, `STARTPANEL` classes) | – | 27, 21 |
| 8 | The DWM look is not bound to the theme | A theme switches the whole look | The composition image turns on `Composition`, `DwmService`, `DwmAlpha` only, so Aero and Fluent get no DWM frame there (R). `DwmFrameEffects` = 1 replaces Luna's and Classic's frames by the flat one (M). No page in Display Properties (R) | both, all | high | M | `themeui/theme_engine.c`, `desk.cpl`, `uxtheme` | – | 04 |
| 9 | `DWMWA_CLOAK` does nothing visible | The window disappears; the call succeeds (M, both) | The call succeeds, the window stays fully visible, X11 and Wayland (M) | both, all | high where used: programs that hide a window until it is painted | S to M | `dwmapi`, `dwm_bridge.c`, `compose.c`, wexcomp | – | 07 |
| 10 | Glass without a material is a hole | Extended margins without a backdrop are the plain frame colour: FFFFFF light, 000000 dark, opaque (M, both) | Fully transparent: only icon, border and letters stand over what is behind (M). Right for Windows 7's look only together with blur and tint | both, Fluent | high where used | S | `dwm_bridge.c`, `compose.c`, wexcomp | – | 08 |
| 11 | Wayland: materials without blur are see-through | Without a GPU Windows draws a solid colour, Mica F3F3F3 and 202020 (`DWM_MEASUREMENTS.md`, R) | The plain wexcomp draws the thin tint: Mica 7A7A7A over black, F9F9F9 over white; stripes behind Acrylic stay sharp (M) | Wayland, all | high until blur is on | S for the solid fallback | wexcomp `effects_backdrop`; the real blur is B150, B152 and the default of `WEX_BLUR` | B150, B152 | 08, 09 |
| 12 | Wayland at 150 %: windows grow, their content does not | Frame, text and controls grow together: caption 45 px, buttons 220x44 at 150 % (M) | A window of 400x240 becomes 596x343, but the program sees 96 DPI: caption 30 px, controls, menus and fonts stay at 100 % in a window half empty (M) | Wayland, output scale | high at that scale | L | `winewayland.drv`, `win32u`, shell; `WINE_EXPERIMENTAL=waylanddpi` | B234, B209 | 34 |
| 13 | Shell functions of Aero and Fluent | Snap with keys and assist, Task View, taskbar progress and badges, group previews side by side, jump lists, Peek with glass outlines, search in Start (M) | Win+Left and Win+Tab do nothing. `SetProgressValue` and `SetOverlayIcon` succeed and draw nothing. One preview card per button in tooltip style (yellow); Peek hides the other windows instead of outlining them (M) | both, Aero and Fluent | medium to high | L together, S to M each | `wexshell` | – | 21, 23, 24, 25 |
| 13b | Thumbnails land in the wrong place | `rcDestination` counts from the destination's client area: a picture at 20,20 starts 20 px inside the client (M, both) | It counts from the window's corner, so the picture sits too high and too far left by the caption and the border (23 and 4 px in Fluent) and covers the caption (M). The shell's own previews have no caption and are not affected | both, all | medium, in programs that show thumbnails | S | `dwmapi` or `dwm_bridge.c` | – | 28 |
| 14 | Shape of the window shadow | See the table: wide, darker below, darker when active | 10 px on every side, alpha 54 falling in a straight line, the same active and inactive (X11); 12 px, alpha 34 (Wayland) (M) | both, Aero and glass windows | medium | M | `compose.c` `paint_frame_shadow`, wexcomp `effects_shadow` | – | 01, 02 |
| 15 | Rounded corners | Smooth, 24 grey levels; the border follows the arc (M) | On or off per pixel. The border is cut off at the corner, and the shadow leaves a white notch there (M) | both, Aero, Fluent | medium | M | `compose.c` `round_corners`, wexcomp, `uxtheme` border | – | 03 |
| 16 | Windows with a frame of their own (Chromium's and Electron's style) | Full shadow, Windows 11 also border and corners (M) | X11: nothing. Wayland: a shadow, no corners. The frame bounds we report are 3 px inside the window; Windows reports the whole window (M) | both, all settings on | medium to high | M, with 2 | `dwmapi` bounds, `compose.c` | – | 05 |
| 17 | Acrylic blurs too little | Stripes of 32 px vanish: swing 1 to 2 of 162, a sigma of about 30 px (M, both) | X11: swing 32, a sigma of about 11 px after the tint is taken out: stripes clearly seen (M) | X11 | medium | S | `compose.c` `ACRYLIC_STEPS` | – | 09 |
| 18 | `DwmEnableBlurBehindWindow` | No blur in either Windows; the caption stays solid, only the client is see-through (M) | Blurs, and makes the caption glass too (M). Right for Windows 7's look | X11 | low | S | `dwmapi`, bridge | – | 09 |
| 19 | Dark controls (Fluent: done on `claude/fluent-style-4`, 2026-12-24; Aero still falls back to the light parts) | `DarkMode_Explorer` and `DarkMode_CFD` themes: buttons, edits, combos, scroll bars, lists (M) | Aero falls back to the light parts, Fluent has none: white controls on a dark window (M) | both, Aero, Fluent | medium | L, with 1 | `aero-open`, a new Fluent style, `uxtheme` | – | 11 |
| 20 | Aero's style is incomplete | – | No `MENU`, `TOOLTIP`, `SPIN`, `STATUS`, `TOOLBAR`, `TREEVIEW` class, no `EDIT` border part, no combo parts 4 to 6 (M). So Classic glyphs and sunken edges beside Aero's buttons; track bar ticks red; tooltips FFFFE1 where Windows has FFFFFF. No change of progress bar colour for error and paused (M, all themes) | both, Aero | medium | M | `aero-open`, `comctl32` progress | – | 10, 12, 13 |
| 21 | Aero's caption buttons do not scale | Windows 10: 146, 185, 220, 292 px for three buttons at 100, 125, 150, 200 % (M) | The close button is 43x18 at every scale; at 200 % its cross is taller than the button and cut off (M) | X11, Aero | high above 100 % | S | `uxtheme/window.c` `paint_aero_nc` (part size not scaled) | – | 30 |
| 22 | High contrast | A theme of its own: solid borders, black, white and cyan (M); the shadow stays (measured 2026-12-24) | No high contrast theme; `SPI_GETHIGHCONTRAST` always says off (R). Since 2026-12-24 two themes and the flag (`FLUENT_THEME.md`) | both, all | high for those who need it | M | `win32u/sysparams.c`, themes | BXAML-21 | 33, 31 |
| 23 | The taskbar stays over a full-screen window | Not visible with a dialog, menu or tooltip in front of the full-screen window (M) | X11: right. Wayland: the taskbar is in front in all 7 scenes of one run (M) | Wayland | medium | S to M | `wexshell` full-screen rule, wexcomp layers | near BINT-37 | 32 |
| 24 | Two Wayland outputs, 100 % and 150 %: the desktop | – (Windows with two screens not inspected) | The desktop is a 1024x768 picture on the second output, the first output is black; the taskbar is right. In 3 of 3 runs, one layout; needs a second look by someone who knows these cases (M) | Wayland, two outputs | high if confirmed | M | `wexshell` desktop, `winewayland.drv` | near B208 | 35 |
| 25 | Changing from Aero to Fluent keeps Aero's colour (fixed in batch 1268) | – | The caption is Aero's light blue with black bold text, because a theme without `ColorizationColor` leaves the old value (M; R `theme_engine.c`) | both | medium | S | `themeui/theme_engine.c`, `Fluent.theme` | – | 29 |
| 26 | Caption button colours of Windows 10 | Hover E5E5E5, pressed CCCCCC, close E81123, pressed F1707A; dark 1A1A1A, 333333, close pressed 8B0A14 (M) | Close hover C42B1C is Windows 11's, right for Fluent; the dark close pressed is CD5448, an estimate (M) | both, Fluent | low | S | `uxtheme` `draw_modern_button` | – | 14 |
| 27 | Caption buttons cut the border | The border runs above the buttons (M) | The buttons are painted from row 0 and erase 54 px of the top border and the right border beside them (M) | both, Fluent | medium | S | `uxtheme` `paint_modern_nc` | – | 01, 14 |
| 28 | Shadow of menus, tooltips and lists | Right and below, 5 px: alpha 113, 84, 43, 14, 3; Windows 11's menu is rounded with a soft shadow of 6 px at the sides and 15 px below (M) | 8 px: 46, 46, 46, 33, 22, 13, 6, 2: wider and lighter (M) | both, all with composition | low | S | `compose.c` `paint_shadow`, wexcomp `class_shadow` | – | 13 |
| 29 | Materials of inactive windows | Windows 11: solid, Mica F3F3F3, Acrylic D3D3D3 (M) | Unchanged from active (M; known in `DWM_ARCHITECTURE.md`) | both, Fluent | low | S | bridge | – | 08 |
| 30 | System settings say that nothing is animated | Minimize animation, menu animation and fade, combo box animation, tooltip animation and fade, smooth list scrolling, hot tracking: on (M) | All off; only client area animation, drop shadow and UI effects are on (M) | both, all | low, but programs read them | S, with 3 | `win32u/sysparams.c` | – | logs |
| 31 | Answers of `DwmGetWindowAttribute` and the metrics | Caption button bounds fit the window: one button 49 px, none 0. `SM_CXPADDEDBORDER` 4 (M) | Three buttons (54 px) for every kind of window, also tool windows, dialogs and bordered popups. Padded border 0. `SM_CXMINTRACK` does not grow with DPI (M) | both, all | low | S | `dwmapi`, `win32u` | – | logs |
| 32 | `DWMNCRP_DISABLED` | The window gets the old basic frame, no shadow (M, both) | No effect (M) | both | low | S | `uxtheme`, `dwmapi` | – | 07 |

Small things seen on the way, not ranked:

- The third button of the probe's tool bar ("Off", disabled) is missing; the second is too wide (`comctl32`, sheet 10).
- The preview of a minimized window has a white bar over the left part of its caption (X11, sheet 36).
- Display Properties' preview shows Classic for Fluent, and black text on a black caption for Aero (single pictures `b-aero-display`, `we-display`).
- Twice, directly after Alt+Tab on the installed Aero image, a press of the Windows key did not open Start. Not looked into.

## Numbers to build from

### Frames at 100 %

"Reach" is the last pixel with an alpha above 2, counted from the visible frame; "first" is the pixel beside the border. The
columns are left, top, right, below.

| Frame | Border alpha | Reach | First | Corners |
| --- | --- | --- | --- | --- |
| Windows 10 active | 168 | 14, 13, 18, 19 | 42, 39, 56, 60 | square |
| Windows 10 inactive | 128 | 11, 11, 11, 11 | 30, 28, 50, 54 | square |
| Windows 11 active, light | 131 sides, 118 top | 34, 21, 34, 68 | 47, 25, 47, 73 | 8 px, smooth |
| Windows 11 inactive, light | 124 sides, 113 top | 30, 11, 30, 64 | 34, 16, 33, 54 | 8 px |
| Windows 11 active, dark title | 165 sides, 141 top | 40, 27, 40, 73 | 100, 60, 101, 143 | 8 px |
| Windows 11 small corners or tool window | 108 sides, 103 top | 6, 0, 6, 15 | 8, 2, 8, 26 | 4 px |
| Ours, Aero or glass, X11 | 255 | 10, 8, 10, 12 | 54, 44, 54, 54 | 8 px (Aero 6), on or off |
| Ours, Aero or glass, Wayland | 220 to 255 | 12, 10, 12, 14 | 34, 29, 34, 34 | on or off |

- Windows 10's shadow, in full, active: left 42 34 28 23 19 16 15 13 11 9 7 5 4 3 2 1 1; right 56 48 42 36 31 28 25 22 20 17
  15 13 11 9 7 5 4 3 2 1 1; top 39 32 26 20 16 14 13 11 9 7 5 4 3 2 1 1; below 60 52 46 40 36 32 28 25 22 20 17 15 13 11 9 7
  5 4 3 2 1 1.
- **On Windows 10 neither the shadow nor the popup shadow grows with DPI:** the numbers are the same at 100, 125, 150 and
  200 %. The border grows only at 200 %. So "DPI-scaled shadow", which `DWM_ARCHITECTURE.md` lists as missing, is no gap for
  the Windows 10 look. Windows 11 above 100 % was not inspected.
- Windows 10's inactive title is the same white as the active one; text and glyphs are grey. Its dark title bar is 000000
  active and 2B2B2B inactive. With "accent on title bars": 0078D7, inactive white.
- `CAPTION_BUTTONS.md` marks Windows 10's E81123 as unverified: it is right.
- Windows 10 refuses the attributes 33 to 38 and 1029 (E_INVALIDARG); Windows 11 refuses 1029. Ours accepts all.
- One caution about sheet 14: the probe asks `WM_NCHITTEST`, which in Windows 10 still answers with the old button widths, so
  "min" there is a pointer over the drawn maximize button. The colours are not affected.

### Motion

| Change | Windows 10 (VM, software) | Windows 11 (GPU, own windows) |
| --- | --- | --- |
| Open | Client from 370 to 384 px wide, so from 96 %, and from clear to opaque; done at about 300 to 360 ms, slowing down | From 85 %; opaque at 130 ms, full size at about 265 ms, slowing down |
| Close, hide | To 96 %, clear at about 200 to 250 ms | To 95 %, opacity falls evenly, clear at about 165 to 190 ms |
| Minimize | Shrinks and fades towards the task button; done at about 250 ms | The same, about 165 ms, stays opaque longer |
| Restore from minimized | Grows from 76 % and fades in; about 285 ms | About 200 ms, opaque from the first picture |
| Maximize | Jumps near the full size, then grows the last 3 %; about 270 to 320 ms | Not inspected |
| Dialog | As open and close | As open and close |
| Popup without caption | None | None |
| Tool window | None | None |
| Menu | Fades in, about 125 to 190 ms; no fade out | Complete in the first picture (63 ms) |
| Combo box list | Slides down evenly, about 170 to 190 ms | Slides down, about 190 ms |
| Tooltip | There at about 130 ms | Fades and slides up 5 px in about 130 ms |
| Start | Slides up about 50 px and fades, from about 300 to 610 ms after the key | – |
| Task View | From about 320 to 610 ms | – |
| Snap with assist | From about 150 to 570 ms | – |
| Taskbar preview | Comes 500 ms after the pointer, slides up 12 px | – |
| Peek at a window | Fades in within about 290 ms | – |
| Alt+Tab | At once, no fade seen | – |
| Notification | Slides in for about 550 ms, stays 5.5 s, slides out for about 390 ms | – |

The times count from the call or the key. A picture every 60 to 78 ms in the VM and every 33 ms on Windows 11 is the limit of
their precision.

### Theme parts

Windows' state changes in the push button, check box, radio button, edit, combo box, scroll bar and spin parts take 225 ms, tabs
750 ms, tool bar buttons 250 ms (`GetThemeTransitionDuration`, the same on both). Ours are 0. The parts' natural sizes and
margins on both Windows versions, and ours, are in `single/win10/info/probe.log`, `single/win11/scenes/probe.log` and
`single/ours/*/probe.log`.

## What matches already

- **Attributes on Fluent's flat frame:** dark title bar 202020 (Windows 11: 202021), caption colour, text colour, border colour and
  "no border" (M).
- **Acrylic on X11:** E3E3E3 light and 929292 dark over white, the same as Windows 11 (M). Mica is a wallpaper colour under a
  tint on X11 as on Windows 11; the wallpapers differed, so its exact colour was not compared here.
- **What thumbnails show** (live, half transparent, client only, minimized): right for Fluent on X11 and for Aero on Wayland (M),
  except their place (row 13b) and the white bar noted above.
- **`DwmExtendFrameIntoClientArea`**, layered windows at half opacity, blur through the accent policy (6 px sigma on Windows 10,
  5 px on X11): right or close (M).
- **Popups over a full-screen window:** dialogs, menus, tooltips and combo lists have the same shadow as elsewhere, on X11 and
  Wayland, as on Windows 10 (M). This was an open question.
- **BINT-59** (a minimized window keeps its place in the z-order) **is not visible in Alt+Tab** (M). Windows 10 lists the last used
  windows: after minimizing window 3 the order is 2, 3, 1. Ours has the same order. Sheet 36.
- **Luna and Classic** without composition, the XP Start menu, the taskbar, menus and the Welcome design: the XP look is the
  target, so their difference from Windows 10 is not a gap. With only composition on, Luna's frame is identical (M).
- **125, 150 and 200 % on X11:** captions, text, icons, menus and tooltips grow for Fluent and Aero (M), except row 21.

## Not inspected

| What | Why | Suggestion |
| --- | --- | --- |
| Windows 11's shell (taskbar, Start, Alt+Tab, Task View, snap layouts, notifications), maximizing, hover states, scaling above 100 % | The owner's own computer: only the probe's windows were allowed | A Windows 11 lab VM; the scripts here run on it unchanged |
| Anything of ours on a real GPU, including wexcomp's real blur (`wexcomp-fx`) | The labs have no DRM render node; the build needs one | One physical machine, or a VM with a virtual GPU, together with B150 and B152 |
| Windows with two screens of different scale | One screen in the VM | The same Windows 11 VM with two displays |
| Aero Shake, the preview while dragging a window to an edge, Windows 10's Welcome animation | The scripted drag did not reach the edge pixel; time | Small; needed only when snap is built |
| Windows 7 | No reference machine | Aero's sizes and colours stay estimates |
| Our logon and lock screens, high contrast in our themes | XP design by intent; no such theme | – |

**Covered elsewhere (XAML, the UWP agent's):** Mica in XAML programs (a solid colour on purpose), opaque XAML islands, the title
bar that slides in over a full-screen view, `AcrylicBrush` in a page, and shadows and animations of XAML flyouts, dialogs and
tooltips.

## Proposed order of work

Each package is for one agent. A comes first because users of the current images meet it.

| Package | Rows | Size | Depends on |
| --- | --- | --- | --- |
| **A. Faults** | 4 (icons in Alt+Tab), 5 and 13b (thumbnails), 6 (menu bar text), 21 and 27 (caption buttons), 25 (old colour) | S to M | – |
| **B. The theme decides the look** | 8, and the settings page | M | A |
| **C. One DWM frame for every window** | 2, 14, 15, 16, 28, 31: Windows 10 and 11 metrics, shadows from the tables above, smooth corners with the border on the arc, custom frames; the same numbers for `compose.c` and wexcomp | L | B |
| **D. A Fluent style** | 1, 19, 20, 22: an open visual style built like `aero-open`, light, then dark, then high contrast; fill the classes Aero lacks | L | – (beside C) |
| **E. Attributes and materials** | 9 (cloak), 10, 11 (solid fallback), 17, 18, 29, 32 | M | – (beside C and D) |
| **F. Motion** | 3, 30: open and close first (scale and opacity in the composers), then minimize, restore and maximize, then menus, lists and tooltips; off when the system setting says so | L | C |
| **G. Aero and Fluent taskbar and shell** | 7 first (the clock cannot be read), then previews, progress and badges, snap, Peek outlines, Task View | L | B |
| **H. Wayland scale and outputs** | 12, 23, 24 | L | the owner of B234 |

Row 7's clock colour is a matter of an hour and could go with A.

## State of the machines afterwards

- **Windows 10 VM:** settings changed during the session (DPI, transparency, accent, dark and light mode, high contrast) are gone:
  the VM is off and its checkpoint `hyperv-ready` was restored at the end.
- **Windows 11 host:** nothing changed, nothing activated, no input sent. The probe ran while the owner had been away for more than
  five hours; every picture was checked for foreign windows before and after, and none was dropped.
- **Lab distributions:** the audit's prefixes, themes and VM overlays are removed. The disks and images of the test runs were
  only read.
