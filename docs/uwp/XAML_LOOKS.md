# How XAML's popups and acrylic look, measured (2026-12-22)

The visual audit of the same day (`docs/VISUAL_AUDIT_2026-12-22.md`) covers Win32 programs. This is the part for XAML
applications: the looks session of `tests/uwp/xaml/cx-probe` (`LooksProbe.cpp`), recorded from outside by `looks-rec.c` and
read by `looks-read.py`; acrylic on a computer with a graphics card by `looks-host.c` and `looks-host-read.py`.

| Side | What ran |
| --- | --- |
| Windows 10 | Lab VM, 19045, 1024x768, no graphics card: a picture every 17 ms (median), 36 ms (95 %) |
| Windows 11 | 26300, 96 DPI, a graphics card, dark application theme: acrylic only |
| Ours | U1 guest (X11, software), XamlShim lab builds after 0.3.31; light theme |

## Popups

Times from the call to the first and the last picture that changed, first round / second round.

| | Windows 10 opens | closes | Ours opens | closes |
| --- | --- | --- | --- | --- |
| Flyout | 99 to 451 / 58 to 389 ms | 53 to 241 / 52 to 148 ms | one picture, at 212 / 43 ms | one picture, 56 ms / two, 101 to 165 ms |
| Menu | 67 to 596 / 67 to 610 ms | 5 to 38 / 21 ms | one picture, at 497 ms / two, 110 to 147 ms | one picture, 60 / 48 ms |
| Combo box list | 52 to 87 / 65 to 126 ms | 25 to 56 / 21 to 66 ms | 40 to 155 / 76 to 145 ms | 68 to 119 / 57 to 84 ms |
| Tooltip | 52 to 228 / 80 to 219 ms | 52 to 197 / 81 to 256 ms | one picture, at 105 / 39 ms | one picture, 51 / 35 ms |
| Dialog | 69 to 551 / 51 to 548 ms | 67 to 166 / 82 to 175 ms | 89 to 174 / 37 to 68 ms | one picture, 45 / 28 ms |

- **Ours has no opening or closing animation** of flyouts, menus and tooltips (BXAML-82).
- **Places and sizes.** The dialog and its parts are the same to the pixel. Flyouts and menus are 1 px lower in ours (297, Windows 296;
  BXAML-83).
  A tooltip opened with `IsOpen` went to 0,20 in ours; fixed (BXAML-80), 560,292 on both sides now.
- **Menu height: the same.** 104x106 for three items on both sides when a key or a click came before (ours: tbr1280, tbr1281;
  Windows after a key). Ours was 130 px high in the first runs, which had no input at all; Windows was not run that way.
- **Shadow: open.** Ours draws one around menus (18 px at the sides, 25 below, at most 17 of 255). The VM shows none around any
  popup, but it has no graphics card, which may be why.
- **Open popups.** `GetOpenPopups` names the one in front first, on both sides. A dialog counts as two on Windows (the second
  is the layer that dims the page), one in ours. A null window ends the program on Windows 10; ours answers E_INVALIDARG.
- A popup opened before `Window.Content` is set shows with the content on Windows; fixed in ours (BXAML-79).

## Acrylic

Mean colour of a patch over black and white stripes of 40 px, tint FFFF0000 or FF0000FF, fallback FF00A000.

| Patch | Windows 11, active | inactive | Ours, active |
| --- | --- | --- | --- |
| Backdrop, tint opacity 0.5 | 167,66,66 | the same | 165,68,68 |
| Backdrop, 0 | 120,120,120 | the same | 120,120,120 |
| Backdrop, 1 | 228,10,10 | the same | 228,10,10 |
| HostBackdrop, 0.5 | 60,60,152 over stripes behind the window | **the fallback, 0,160,0** | 60,60,152 over the page's stripes |

- The recipe is right: Windows' columns are averaged over the middle of the patch, ours over the whole patch, which can
  explain the 2 levels in the first row.
- **HostBackdrop shows the fallback in an inactive window, Backdrop does not.** Ours kept the acrylic; fixed (BXAML-81),
  0,160,0 too now.
- HostBackdrop over a white and a black window behind gave 21,21,130 and 12,12,76. The white one is darker than the stripes,
  which cannot be right: the picture was probably taken before the blur had caught up. Do not build on these two.
- Ours blurs the page for HostBackdrop, not what is behind the window. Same numbers above only because both had stripes.
- Without a graphics card Windows 10 shows the fallback for all of them.
- A new `AcrylicBrush`: tint CCFFFFFF, opacity 1, fallback 00FFFFFF, source Backdrop, transition 500 ms, on Windows 10 and 11.
  Ours had 00000000, 0.5, 00000000 (BXAML-81).
