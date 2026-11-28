<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# DWM measurements on Windows 11 (numbers only)

Recorded 2026-11-02 on Windows 11 build 26300, composition on, one 1920x1080 monitor at 96 DPI, by the clean-room probes in
`scripts/dwm-*-probe.c` (`scripts/dwm-probes-README.md`). Only numbers are kept here; nothing from Microsoft files is copied.
Raw outputs are local lab files (`ChromiumLab/dwm-host-out/`). These numbers are inputs for D6 and D12 in `DWM_PLAN.md`, not
yet verified against a second machine.

## Frame geometry at 96 DPI (`dwm-frame-metrics-probe`)

`WS_OVERLAPPEDWINDOW` created at (80,80)-(480,380):

| Quantity | Value |
| --- | --- |
| `GetWindowRect` | 80,80 - 480,380 |
| Client rect (screen) | 88,111 - 472,372 (borders: left 8, right 8, bottom 8, top 31 = caption 23 + frame 8) |
| `DWMWA_EXTENDED_FRAME_BOUNDS` | 87,80 - 473,373: the visible frame is inset by 7 on the left, right and bottom and 0 on top |
| `DWMWA_CAPTION_BUTTON_BOUNDS` (window coordinates) | left 247, top 0, right 393, bottom 30 (three buttons, 146 wide total; the right edge is 7 short of the window width: the invisible border) |
| System metrics | `SM_CXSIZEFRAME` 4, `SM_CXPADDEDBORDER` 4, `SM_CYCAPTION` 23, `SM_CYSMCAPTION` 23, `SM_CXSIZE` 36, `SM_CYSIZE` 22, `SM_CXMINTRACK` 136 |

Other window kinds (same position): `WS_POPUPWINDOW` and `WS_POPUP|WS_BORDER`: extended bounds equal the window rect (no invisible
border) and the caption button bounds are empty. `WS_EX_TOOLWINDOW` overlapped: same frame as the normal window, caption
button bounds 344 to 393 (one button, 49 wide). Maximized overlapped window: window rect -8,-8 - 1928,1040, client 0,23 -
1920,1032, extended bounds 0,0 - 1920,1032 (work area), caption buttons 1781 to 1927, height 30.

System metrics at other DPI values (from `GetSystemMetricsForDpi`; per-window DPI could not be reached, so these are metrics only):

| DPI | `SM_CXSIZEFRAME` | `SM_CXPADDEDBORDER` | `SM_CYCAPTION` | `SM_CXSIZE` x `SM_CYSIZE` |
| --- | --- | --- | --- | --- |
| 96 | 4 | 4 | 23 | 36 x 22 |
| 120 | 4 | 5 | 29 | 46 x 28 |
| 144 | 5 | 6 | 34 | 54 x 33 |
| 192 | 5 | 8 | 45 | 72 x 44 |

## Corners and shadow (`dwm-corner-shadow-probe`)

Black 400x300 window over a white backdrop at 96 DPI; the visible frame is 307,300 - 693,593. The probe's definitions: corner
radius = distance along the diagonal to the first pixel below 50% coverage; shadow extent = distance to the first pixel within 2
levels of white (this includes the 7 px invisible border); offset estimate = (bottom - top) / 2.

| Corner preference | Radius by probe | First corner pixels' coverage (0-255) |
| --- | --- | --- |
| DEFAULT (0) and ROUND (2) | 3 | 92, 98, 213, 255 (active); 65, 71, 206, 255 (inactive) |
| DONOTROUND (1) | 0 | 255 |
| ROUNDSMALL (3) | 1 | 16, 248, 255 |

| State | Shadow left / right / top / bottom (px) | Darkest value (distance) |
| --- | --- | --- |
| Active, default corners | 38 / 38 / 28 / 75 | 104 (1 px) |
| Inactive, default corners | 34 / 35 / 14 / 71 | 144 (1 px) |
| Active or inactive, ROUNDSMALL | 7 / 7 / 1 / 16 | 229 (1 px) |

The probe's radius is a coverage threshold, not the nominal 8 px; a fit of the full arc is still to be done. The shadow differs
clearly between active and inactive (darker and taller when active) and is much smaller for small corners.

## Timing and thumbnails (`dwm-timing-iconic-probe`)

- `DwmGetCompositionTimingInfo`: `cbSize` 292, refresh and compose rate 10000000/166667 (60 Hz), counters advance by one per refresh.
- `DwmFlush`: 30 calls, min 6.1 ms, mean 16.3 ms, max 16.7 ms.
- `DwmQueryThumbnailSourceSize` returns the same size (306x233 for a 320x240 test window) for a normal, a minimized and a cloaked window.
- Iconic messages (`WM_DWMSENDICONICTHUMBNAIL`, `WM_DWMSENDICONICLIVEPREVIEWBITMAP`): none arrive without a real taskbar hover (0 in 3 s);
  `DwmSetIconicThumbnail` calls were accepted.

## Backdrop (`dwm-backdrop-color-probe`)

A test window with the frame extended into the whole client area (margins -1) and the client painted black, over a calibrated
window (left half RGB 255,0,0, right half RGB 0,0,255). Values are screen pixels at 9 points across the window (left, middle,
right shown); `ColorizationColor` on this machine is 0xE3BC000B with opaque blend on.

| Backdrop type | Light mode (left / middle / right) | Dark mode (left / middle / right) |
| --- | --- | --- |
| None (1) | 255,255,255 everywhere | 0,0,0 everywhere |
| Main window, Mica (2) | 249,241,236 / 249,241,236 / 249,241,237 | 35,31,28 / 36,31,27 / 37,31,27 |
| Tabbed, Mica Alt (4) | 227,216,208 / 229,215,206 / 229,214,206 | 19,8,0 / 19,7,0 / 20,7,0 |
| Transient, Acrylic (3) | 255,123,123 / 207,116,210 / 132,132,255 | 255,7,7 / 146,20,149 / 40,40,255 |

What this shows:
- Mica (2) and tabbed (4) do not depend on the windows behind (the red and blue halves give the same colour): they take the
  desktop wallpaper, strongly blurred, with a tint. Tabbed is darker than Mica in light mode and nearly black in dark mode.
  The colour is slightly warm, from the wallpaper and the accent colour.
- Acrylic (3) does follow what is behind: red behind gives 255,123,123 in light mode, which is red mixed with about 48% white,
  and blue gives 132,132,255. In dark mode the tint is much weaker (255,7,7 over red), i.e. a dark overlay of a few percent.
  The middle point (207,116,210) is the blurred red-to-blue transition, so the blur radius is at least several pixels.
- Without a backdrop the extended client area is the plain frame colour (white or black by the dark-mode setting).

Not measured: the blur radius in pixels (the checkerboard strip is in the data; a fit is still to be done), noise or luminosity
layers, and how the tint depends on `ColorizationColor` and the wallpaper.

## Mica and Mica Alt over flat wallpapers, in the Windows 11 reference VM (2026-11-28; `dwm-material-measure-probe`)

Goal: a table row for Mica Alt (`docs/EFFECT_POLICY_NOTE.md`). A probe sets a flat 16x16 wallpaper (black, white, gray, red or
blue), shows one 320x220 window whose whole client area is the backdrop (frame extended with margins -1, active, light or dark,
Mica 2 or Mica Alt 4), and the host reads the pixel at the middle of the window from the VM's own framebuffer
(`VBoxManage controlvm screenshotpng`; the guest's BitBlt gave the same value for the first window, the host read is what is
displayed). One process per state; the wallpaper is put back afterwards.

Result, ten of the twenty states (the run stopped when VirtualBox's guest control wedged; the rest was not needed):

| Window | Black wallpaper | White wallpaper | Gray wallpaper |
| --- | --- | --- | --- |
| Mica light | 243,243,243 | 243,243,243 | 243,243,243 |
| Mica Alt light | 232,232,232 | 232,232,232 | 243,243,243 (a stale window, not trusted) |
| Mica dark | 32,32,32 | 32,32,32 | not recorded |
| Mica Alt dark | 32,32,32 | 32,32,32 | not recorded |

**The colour does not depend on the wallpaper at all, and is flat across the window.** This VM has no GPU (VirtualBox VGA), so
Windows draws the backdrop's solid fallback colour instead of the blurred wallpaper under a tint: Mica light 0xF3F3F3 and dark
0x202020, which are the colours of the shared tint table (`wex_material_default_tint`) and of the X11 painter, and Mica Alt
light 0xE8E8E8 (232), dark 0x202020. **What this does not give:** the alpha of the real material (a row needs the tint colour
and its opacity over the wallpaper, which only a machine with hardware composition shows). Since the Mica row's colours are
exactly the fallbacks measured here, the table now has a **provisional Mica Alt row**: tint E8E8E8 (light) and 202020 (dark)
with Mica's opacities (50 % light, 80 % dark), until a GPU measurement gives Mica Alt's own (WineExplorer
`claude/material-colours` 9522272d, `wex_material_default_tint`, key `WEX_EFFECT_MICA_ALT`; Mica Alt stays Mica on the wire,
with the tint explicit). On X11 over a 3a6ea5 desktop, light Mica Alt now draws 145,171,198 (before: Mica's 151,177,204).
The new fact here is the solid fallback of Mica Alt in light mode, 232 against Mica's 243. Acrylic (3) was not
measured: its window hung this VM's compositor. A real measurement needs a physical Windows machine with transparency effects
on, or a VM with a GPU.
### Second run, transparency effects on (VBoxSVGA with 3D, 2026-11-28)

Same probe, 24 states (four flat wallpapers, light and dark, Mica, Mica Alt, Acrylic), pixel at the middle of the window
from the host's screenshot. Over black, gray and white wallpapers the Mica values do not change, but over red they do, so
this is no longer a solid fallback:

| Window | Black / gray / white | Red wallpaper |
| --- | --- | --- |
| Mica light | 243,243,243 | 249,240,240 |
| Mica dark | 32,32,32 | 47,26,26 |
| Mica Alt light | 218,218,218 | 236,210,210 |
| Mica Alt dark | 10,10,10 | 33,0,0 |
| Acrylic light | 135 / 181 / 227 (black, gray, white) | 255,123,123 |
| Acrylic dark | 54 / 100 / 146 | 255,7,7 |

- Mica Alt's own neutral colours are 218 (light) and 10 (dark); the 232 of the no-GPU run was only the fallback.
- Over neutrals Acrylic is linear in the wallpaper value: out = base + 0.36 x wallpaper, base 135 (light) or 54 (dark). The
  red wallpaper does not follow that line (G and B fall below the base in dark mode), so the effect is not a plain blend
  of tint and wallpaper; it also changes saturation. Not fitted further.
- Mica and Mica Alt are nearly opaque over neutral wallpapers (no dependence), which suggests the table's 50 % and 80 %
  opacities for Mica are too low for neutral desktops; not changed here, left to the Orchestrator.
- Method traps: a console window left by a `.cmd` launcher sat behind the probe window (the probe now reads
  `C:\probe\args.txt` when started without arguments); stopping a background task does not stop the shell script it
  started, and two drivers running together interleave their screenshots.

Comparison with a published lead (not a source of our numbers): the FerroUI porting notes (MIT, reconstructed from public
documentation, marked there as unpublished guesses) give Mica Alt ("BaseAlt") a light tint DADADA at 0.5 with fallback E8E8E8,
and a dark tint 0A0A0A at 0 with fallback 202020. Our two runs agree with that picture: the no-GPU run drew E8E8E8 (light) and
202020 (dark), the transparency-on run drew DADADA and 0A0A0A over neutral wallpapers. So for Mica Alt the fallback is not
the tint (unlike Mica, where both are F3F3F3 and 202020). The opacities are not measured by either: they stay an open item for
a measurement over a wallpaper that is not flat (the red wallpaper here shows the tint is mixed with some wallpaper chroma).

Method notes: use one probe process per state (a second window in one process stalled the VM's message pump); keep the log
file open with shared access when the host copies it out; `guestcontrol` needs the account's password file (never opened or
printed) and the VM needs its user logged in (it logs in by itself since 2026-11-28).
