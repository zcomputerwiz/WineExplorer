# Windows 11: the shadow and the border of a window, as numbers

Measured on 2026-12-23 on Windows 11 build 26300 at 96 DPI with our own windows on our own backdrop (`scripts/probes/visual-audit-probe.c`, `-host`):
each window over white and over black. Numbers are the opacity 0 to 255, 255 - (white - black); the shadow is pure black. Coordinates are those of the
visible frame (`DWMWA_EXTENDED_FRAME_BOUNDS`), which includes the border of one pixel. A list starts at the first pixel outside.
No picture of Windows is in this repository.

What follows from them:

- **The shadow is one fixed picture whose sides are stretched.** At the middle of a side the lists of a 386x233 and a 1000x700 window are the same number for
  number, and along a side the profile goes with the fraction of the side, not with pixels. Beyond a corner both windows are the same in every pixel; along
  the sides they are the same for about 12 pixels from the corner, so the fixed corner piece reaches about that far inwards.
- **The dark shadow** belongs to `DWMWA_USE_IMMERSIVE_DARK_MODE` alone. A black caption colour without it has the light shadow, dark mode with a white caption
  colour the dark one.
- **The border** is 757575 at 40 % (alpha 102) over the shadow, in every state: total = 102 + 0.6 * shadow. Inferred; it fits every measured value within 1 or 2.
  A border colour set with `DWMWA_BORDER_COLOR` is opaque; with `DWMWA_COLOR_NONE` the pixel shows the shadow alone, at the top the caption.
- **A window with a frame of its own** (`WM_NCCALCSIZE` leaves nothing, margins 0,0,1,0) has the border as the outermost pixel inside its rectangle, in place of
  its own picture there, and the same shadow.

## Programs marked for a Windows before 6.0 (the subsystem version in the PE header)

96 DPI, the same source built with 5.02 and 6.00 (`x-metrics` and `f-fixed` of the probe; "HIDDEN" windows were never shown). **The probe of the audit of 2026-12-22 and of
every list in this file was a 5.02 program** (MinGW's default), so the audit's numbers of windows without a sizing frame hold for such programs only.

- A sizable window is the same in both: frame 8, caption with frame 31, visible bounds 7 px inside left, right and below; maximized too (-8,-8 and 8 px beyond the work area).
- A window without `WS_THICKFRAME` (fixed, dialog): 5.02 has a frame of 3 and 26 px at the top, the visible bounds are 2 px inside; 6.00 has the sizable window's 8 and 31, and 7 px.
- The caption's band is 25 px under the border line for 5.02 and 30 for 6.00; the caption buttons' area is 49x25 at the client's right edge + 1 and 49x30.
- Border, corners and shadow are the same number for number, measured from the visible bounds, active and inactive.
- `SM_CXFRAME` 8, `SM_CXPADDEDBORDER` 0, `iBorderWidth` 5 for 5.02; 4, 4 and 1 for 6.00. The caption height, minimum size, `SM_CXMAXIMIZED` and `SM_CXFULLSCREEN` are the same.

```
METRICS subsystem 5.02 frame 8,8 padded 0 dlgframe 3,3 border 1,1 caption 23 smcaption 23 min 136,39 size 36,22 maximized 1936,1048 full 1920,1009; ncm border 5 padded 0 caption 22
HIDDEN overlapped win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN overlapped maximized win=-8,-8,1928,1040 client=0,23,1920,1032 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN fixed win=180,130,580,330 client=183,156,577,327 frame l3 t26 r3 b3 adjust -3,-26,3,3
HIDDEN dialog win=180,130,580,330 client=183,156,577,327 frame l3 t26 r3 b3 adjust -3,-26,3,3
HIDDEN tool win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN tool maximized win=-8,-8,1928,1088 client=0,23,1920,1080 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN popupthick win=180,130,580,330 client=187,137,573,323 frame l7 t7 r7 b7 adjust -7,-7,7,7
HIDDEN popupthick maximized win=-7,-7,1927,1087 client=0,0,1920,1080 frame l7 t7 r7 b7 adjust -7,-7,7,7
HIDDEN popupwindow win=180,130,580,330 client=181,131,579,329 frame l1 t1 r1 b1 adjust -1,-1,1,1
WIN f-fixed win=180,130,580,370 client=183,156,577,367 efb=00000000:182,130,578,368 btn=00000000:349,0,398,25 fg=0 dpi=96
METRICS subsystem 6.00 frame 4,4 padded 4 dlgframe 3,3 border 1,1 caption 23 smcaption 23 min 136,39 size 36,22 maximized 1936,1048 full 1920,1009; ncm border 1 padded 4 caption 22
HIDDEN overlapped win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN overlapped maximized win=-8,-8,1928,1040 client=0,23,1920,1032 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN fixed win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN dialog win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN tool win=180,130,580,330 client=188,161,572,322 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN tool maximized win=-8,-8,1928,1088 client=0,23,1920,1080 frame l8 t31 r8 b8 adjust -8,-31,8,8
HIDDEN popupthick win=180,130,580,330 client=187,137,573,323 frame l7 t7 r7 b7 adjust -7,-7,7,7
HIDDEN popupthick maximized win=-7,-7,1927,1087 client=0,0,1920,1080 frame l7 t7 r7 b7 adjust -7,-7,7,7
HIDDEN popupwindow win=180,130,580,330 client=181,131,579,329 frame l1 t1 r1 b1 adjust -1,-1,1,1
WIN f-fixed win=180,130,580,370 client=188,161,572,362 efb=00000000:187,130,573,363 btn=00000000:344,0,393,30 fg=0 dpi=96
```

## Light title, 1000x700

```
RUN build=26300 wine=0 screen=1920x1080 dpi=96 backdrop=60,60,1360,960
WIN f-overlapped win=180,130,1194,837 client=188,161,1186,829 efb=00000000:187,130,1187,830 btn=00000000:861,0,1007,30 fg=0 dpi=96
WIN f-overlapped-inactive win=180,130,1194,837 client=188,161,1186,829 efb=00000000:187,130,1187,830 btn=00000000:861,0,1007,30 fg=0 dpi=96
END

== f-overlapped visible 1000 x 700 backdrop white (255, 255, 255) black (0, 0, 0)
left (43) 42 40 38 37 34 32 30 28 26 25 23 21 20 18 17 15 15 13 12 11 10 9 8 8 6 6 6 4 4 4 4 3 2 2 2 1 1 1 1 1 1 1 1
right (43) 42 40 38 36 34 32 30 28 26 24 22 21 20 18 17 15 15 13 12 10 10 9 8 8 6 6 6 5 4 4 3 3 3 2 2 2 1 1 1 1 1 1 1
top (30) 28 25 24 22 20 18 17 16 14 12 11 10 9 9 8 6 5 5 4 4 3 3 2 2 2 1 1 1 1 1
below (79) 78 76 75 74 73 70 70 68 66 65 63 62 60 59 57 55 54 52 51 50 48 47 45 44 42 41 39 38 37 35 34 32 31 30 29 27 26 25 23 22 21 20 19 18 17 16 15 14 13 12 12 11 10 9 9 8 7 7 6 6 5 5 4 4 4 3 3 3 2 2 2 2 2 1 1 1 1 1 1
diagonal (40) 42 41 38 35 32 30 28 27 25 23 21 20 18 17 15 14 13 12 11 9 8 7 7 6 5 5 4 4 3 3 2 2 2 2 1 1 1 1 1 1
left first pixel at y [0, 13, 65, 117, 169, 221, 350, 480, 635, 686] [14, 24, 27, 30, 33, 36, 42, 47, 48, 48]
top at x [0, 24, 96, 192, 288, 360, 500, 640, 808, 904, 976, 998] [14, 21, 23, 25, 27, 27, 28, 27, 24, 23, 21, 14]
below at x [0, 24, 96, 192, 288, 360, 500, 640, 808, 904, 976, 998] [45, 63, 67, 72, 74, 76, 78, 76, 71, 66, 63, 47]
border alpha left/top/right/below 128 119 128 149

== f-overlapped-inactive visible 1000 x 700 backdrop white (255, 255, 255) black (0, 0, 0)
left (41) 29 26 24 22 20 19 16 15 13 12 10 9 9 7 7 6 5 5 5 4 4 4 4 3 3 3 3 2 2 2 2 2 1 1 1 1 1 1 1 1 1
right (41) 29 26 24 22 20 19 16 15 13 12 10 9 9 7 7 7 5 5 5 4 4 4 3 3 3 3 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1
top (13) 17 14 12 11 9 7 6 5 4 3 3 2 2
below (77) 56 54 52 51 48 46 45 44 42 40 39 37 37 36 35 34 33 32 31 30 30 29 28 28 27 26 25 24 24 23 22 21 21 20 19 18 17 17 16 15 14 14 13 12 12 11 10 10 9 8 8 7 7 6 6 5 5 5 4 4 4 3 3 3 2 2 2 2 2 1 1 1 1 1 1 1 1
diagonal (38) 28 26 24 22 20 18 16 16 15 13 12 11 11 10 9 9 8 7 7 6 6 5 5 4 4 3 3 3 2 2 2 1 1 1 1 1 1 1
left first pixel at y [0, 13, 65, 117, 169, 221, 350, 480, 635, 686] [7, 18, 22, 24, 25, 25, 29, 32, 36, 36]
top at x [0, 24, 96, 192, 288, 360, 500, 640, 808, 904, 976, 998] [7, 15, 15, 16, 16, 16, 17, 17, 16, 15, 15, 8]
below at x [0, 24, 96, 192, 288, 360, 500, 640, 808, 904, 976, 998] [30, 48, 50, 53, 54, 55, 56, 55, 52, 49, 48, 32]
border alpha left/top/right/below 121 113 121 137
```

## Dark title, 386x233; which windows have which shadow; a frame of its own

```
== a-dark [187, 130, 573, 363]
left (46) 92 88 83 79 75 71 66 63 58 54 50 47 43 39 37 34 30 28 26 24 22 20 17 16 15 13 12 10 9 8 7 6 5 5 4 3 3 2 2 2 2 1 1 1 1 1
right (46) 92 87 84 79 74 71 66 62 58 54 50 47 44 40 37 34 31 28 26 23 22 20 18 16 15 13 11 11 9 9 7 6 5 5 4 3 3 2 2 2 2 1 1 1 1 1
top (32) 64 60 56 52 48 44 41 38 35 30 28 25 23 20 18 15 14 12 10 9 8 7 6 5 4 3 3 2 2 1 1 1
below (81) 151 149 147 144 141 139 136 134 131 128 125 122 119 117 114 110 108 105 102 99 96 94 90 87 85 82 78 76 73 70 67 65 63 60 57 55 52 49 47 45 42 40 38 36 34 32 30 28 27 25 23 22 20 19 17 16 15 14 13 12 11 10 9 8 7 7 6 5 5 4 4 3 3 3 2 2 2 1 1 1 1
diagonal (45) 87 82 77 72 67 63 59 55 51 47 43 40 37 34 32 29 25 23 21 19 17 16 14 12 11 9 9 8 7 6 5 4 4 3 3 2 2 2 1 1 1 1 1 1 1
inside the corner 97 92
left first y 0 13 65 117 169 221: [34, 58, 77, 92, 100, 100]
top first x (0, 24, 96, 192, 288, 360, 384) [33, 52, 60, 64, 60, 52, 35] below [91, 129, 143, 151, 143, 128, 94]

== a-dark-inactive [187, 130, 573, 363]
left (45) 64 59 53 48 43 38 34 30 26 23 20 19 17 14 13 12 11 10 9 8 8 7 7 6 6 5 5 5 4 4 3 3 3 2 2 2 2 2 1 1 1 1 1 1 1
right (44) 63 58 52 48 42 38 34 30 26 23 20 19 17 15 14 12 11 10 9 8 8 7 7 6 6 5 5 4 4 4 3 3 3 3 2 2 2 2 1 1 1 1 1 1
top (16) 39 34 29 25 20 17 14 11 8 7 5 3 3 2 2 1
below (80) 111 108 104 99 96 92 88 85 81 78 76 74 70 69 68 66 64 62 61 59 58 57 55 54 52 51 49 48 46 45 43 42 40 39 37 36 34 32 31 29 28 26 25 24 22 21 20 19 18 16 15 14 13 12 12 11 10 9 8 8 7 6 6 5 5 4 4 4 3 3 2 2 2 2 2 1 1 1 1 1
diagonal (42) 59 52 48 43 39 36 33 31 28 26 24 22 21 20 18 17 15 14 13 12 11 10 9 8 7 6 6 5 4 4 3 3 3 2 2 2 1 1 1 1 1 1
inside the corner 70 64
left first y 0 13 65 117 169 221: [18, 44, 56, 64, 71, 74]
top first x (0, 24, 96, 192, 288, 360, 384) [18, 35, 38, 39, 38, 35, 20] below [63, 98, 108, 111, 108, 98, 66]

== which shadow (first pixel left, top, right, below; border alpha the same; title over white)
f-overlapped             [42, 28, 42, 78] border [128, 119, 128, 149] title F3F3F6
f-overlapped-inactive    [29, 17, 29, 56] border [121, 113, 121, 137] title F3F3F3
f-custom                 [42, 28, 42, 78] border [128, 119, 128, 149] title FFFFFF
f-custom-inactive        [29, 17, 29, 56] border [121, 113, 121, 137] title FFFFFF
a-dark                   [92, 64, 92, 151] border [160, 143, 160, 194] title 202021
a-dark-inactive          [64, 39, 63, 111] border [143, 128, 143, 171] title 202020
a-capcolor               [42, 28, 42, 78] border [128, 119, 128, 149] title 2060C0
a-capcolor-inactive      [29, 17, 29, 56] border [121, 113, 121, 137] title 2060C0
a-textcolor              [42, 28, 42, 78] border [128, 119, 128, 149] title F3F3F6
a-textcolor-inactive     [29, 17, 29, 56] border [121, 113, 121, 137] title F3F3F3
a-bordercolor            [42, 28, 42, 78] border [255, 255, 255, 255] title F3F3F6
a-bordercolor-inactive   [29, 17, 29, 56] border [255, 255, 255, 255] title F3F3F3
a-bordernone             [42, 28, 42, 78] border [44, 255, 44, 78] title F3F3F6
a-bordernone-inactive    [29, 17, 29, 56] border [31, 255, 31, 58] title F3F3F3
a-mica-dark              [92, 64, 92, 151] border [160, 143, 160, 194] title 202021
a-mica-dark-inactive     [64, 39, 63, 111] border [143, 128, 143, 171] title 202020
a-dark                   [92, 64, 92, 151] border [160, 143, 160, 194] title 202021
a-dark-inactive          [64, 39, 63, 111] border [143, 128, 143, 171] title 202020
a-capblack               [42, 28, 42, 78] border [128, 119, 128, 149] title 000000
a-capblack-inactive      [29, 17, 29, 56] border [121, 113, 121, 137] title 000000
a-darkcapwhite           [92, 64, 92, 151] border [160, 143, 160, 194] title FFFFFF
a-darkcapwhite-inactive  [64, 39, 63, 111] border [143, 128, 143, 171] title FFFFFF

== f-custom [180, 130, 580, 370] (window = client = visible)
  left, x0-3..x0+3     white D9D9D9 D7D7D7 D5D5D5 AEAEAE FFFFFF FFFFFF FFFFFF | black 000000 000000 000000 2F2F2F FFFFFF FFFFFF FFFFFF
  top                  white E7E7E7 E6E6E6 E3E3E3 B7B7B7 FFFFFF FFFFFF FFFFFF | black 000000 000000 000000 2F2F2F FFFFFF FFFFFF FFFFFF
  right, x1-4..x1+2    white FFFFFF FFFFFF FFFFFF AEAEAE D5D5D5 D7D7D7 D9D9D9 | black FFFFFF FFFFFF FFFFFF 2F2F2F 000000 000000 000000
  below                white FFFFFF FFFFFF FFFFFF 999999 B1B1B1 B3B3B3 B4B4B4 | black FFFFFF FFFFFF FFFFFF 2F2F2F 000000 000000 000000

== f-custom-inactive [180, 130, 580, 370] (window = client = visible)
  left, x0-3..x0+3     white E7E7E7 E5E5E5 E2E2E2 B5B5B5 FFFFFF FFFFFF FFFFFF | black 000000 000000 000000 2F2F2F FFFFFF FFFFFF FFFFFF
  top                  white F3F3F3 F1F1F1 EEEEEE BDBDBD FFFFFF FFFFFF FFFFFF | black 000000 000000 000000 2F2F2F FFFFFF FFFFFF FFFFFF
  right, x1-4..x1+2    white FFFFFF FFFFFF FFFFFF B5B5B5 E2E2E2 E5E5E5 E7E7E7 | black FFFFFF FFFFFF FFFFFF 2F2F2F 000000 000000 000000
  below                white FFFFFF FFFFFF FFFFFF A5A5A5 C7C7C7 C9C9C9 CBCBCB | black FFFFFF FFFFFF FFFFFF 2F2F2F 000000 000000 000000
```

## The corners, light title, 386x233

```
f-overlapped LOWER RIGHT: small against large window at most 2 different in the block, 0 beyond the corner; left-right symmetry within 2
  every 2nd pixel, x from 16 inside to 43 outside, one line per y (same steps)
  255 255 255 255 255 255 255 255 48 44 39 36 31 27 23 21 18 15 13 11 9 7 6 5 3 3 2 2 1 1
  255 255 255 255 255 255 255 255 48 44 39 36 31 27 23 21 18 15 13 11 9 7 6 5 3 3 2 2 1 1
  255 255 255 255 255 255 255 255 48 43 39 35 31 27 23 21 18 15 13 11 9 7 6 5 3 3 2 2 1 1
  255 255 255 255 255 255 255 255 48 44 38 35 31 27 23 20 18 15 13 10 9 7 6 5 3 3 2 2 1 1
  255 255 255 255 255 255 255 241 47 42 39 35 30 26 24 21 18 15 13 11 9 7 6 5 3 3 2 2 1 1
  255 255 255 255 255 255 255 194 46 42 38 34 30 27 24 21 18 16 13 11 9 7 6 4 3 3 2 2 1 1
  255 255 255 255 255 255 255 86 45 41 37 33 30 26 24 20 17 15 12 11 8 7 6 4 4 3 2 2 1 1
  255 255 255 255 242 195 88 47 44 40 36 32 29 25 23 20 17 15 12 11 8 7 6 4 4 3 2 2 1 1
  63 62 62 60 57 53 50 47 42 39 35 31 28 25 22 19 16 15 12 11 9 7 6 4 4 3 2 2 1 1
  61 60 60 59 54 52 49 44 41 38 34 30 27 25 22 19 16 14 12 10 9 7 6 4 4 3 2 2 1 1
  59 57 57 55 53 50 46 42 40 36 32 29 27 24 21 18 16 14 12 10 8 7 5 4 4 3 2 2 1 1
  56 55 55 54 51 47 44 42 38 34 31 28 26 23 21 18 15 14 11 10 8 7 5 4 4 3 2 2 1 1
  54 53 53 51 48 45 43 39 36 33 30 28 25 22 19 17 15 13 11 10 8 6 5 4 3 3 2 2 1 1
  51 49 49 48 46 44 41 38 35 31 29 27 24 21 19 16 15 12 11 9 8 6 5 4 3 3 2 2 1 1
  48 47 47 46 44 41 38 36 33 30 28 26 22 20 18 16 13 12 11 9 7 6 5 4 3 3 2 2 1 1
  46 45 45 44 41 39 36 33 31 29 27 24 22 19 17 15 13 12 10 8 7 6 5 4 3 3 2 2 1 1
  44 42 42 41 39 36 34 32 30 27 25 22 20 18 16 14 13 11 9 8 6 5 5 4 3 3 2 1 1 1
  40 40 40 39 37 35 33 31 28 26 23 22 20 17 15 14 12 11 9 7 6 5 4 4 3 2 2 1 1 1
  38 37 37 36 35 33 31 29 26 24 22 21 18 16 15 13 12 9 8 7 6 5 4 3 3 2 2 1 1 1
  36 36 36 35 33 30 29 27 25 23 21 19 17 15 14 12 10 9 8 7 6 5 4 3 3 2 2 1 1 1
  34 33 33 32 31 29 27 26 23 21 19 18 16 15 12 11 10 8 7 6 5 5 4 3 2 2 2 1 1 1
  32 31 31 30 29 26 25 23 22 20 18 17 15 13 12 10 9 8 7 6 5 4 4 3 2 2 1 1 1 1
  29 28 28 28 26 25 23 22 20 19 17 15 13 12 11 10 9 8 7 6 5 4 3 3 2 2 1 1 1 1
  27 26 26 26 25 23 22 20 19 17 15 14 13 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1 1
  25 25 25 24 22 21 19 18 17 15 14 13 12 10 9 8 7 6 6 5 4 3 3 2 2 2 1 1 1 1
  22 22 22 21 20 19 18 17 15 14 13 12 11 10 9 8 7 6 5 4 4 3 3 2 2 1 1 1 1 0
  20 20 20 20 19 18 16 15 14 13 12 11 10 9 8 7 6 5 5 4 3 3 2 2 2 1 1 1 1 0
  19 18 18 18 17 16 15 14 13 12 11 10 9 8 7 7 6 5 4 4 3 3 2 2 1 1 1 1 1 0
  17 17 17 16 15 14 14 13 12 11 10 9 8 7 7 6 5 5 4 3 3 2 2 2 1 1 1 1 0 0
  15 15 15 14 14 13 12 11 10 10 9 8 7 7 6 5 5 4 4 3 2 2 2 1 1 1 1 1 0 0
f-overlapped UPPER RIGHT: small against large window at most 1 different in the block, 0 beyond the corner; left-right symmetry within 2
  every 2nd pixel, x from 16 inside to 43 outside, one line per y (same steps)
  255 255 255 255 255 255 255 255 25 22 20 17 15 13 11 9 7 6 5 4 3 2 2 2 1 0 0 0 0 0
  255 255 255 255 255 255 255 255 25 22 20 17 15 13 11 9 7 6 5 4 3 2 2 2 1 0 0 0 0 0
  255 255 255 255 255 255 255 255 24 22 19 17 15 12 10 9 7 6 5 4 3 2 2 2 0 0 0 0 0 0
  255 255 255 255 255 255 255 255 23 20 18 16 13 12 10 8 7 6 5 3 3 2 2 2 0 0 0 0 0 0
  255 255 255 255 255 255 255 240 21 19 16 14 12 11 9 7 6 5 3 3 2 2 2 1 0 0 0 0 0 0
  255 255 255 255 255 255 255 185 19 17 15 13 11 9 8 7 5 4 3 3 2 2 2 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 62 17 15 13 11 10 8 7 5 4 4 3 3 2 2 1 0 0 0 0 0 0 0
  255 255 255 255 239 185 62 17 15 13 12 10 9 8 6 5 4 3 3 2 2 2 0 0 0 0 0 0 0 0
  21 21 21 20 19 17 16 14 13 12 10 9 7 6 5 4 4 3 3 2 1 1 0 0 0 0 0 0 0 0
  18 18 18 17 16 15 14 13 12 11 8 7 6 5 5 4 3 3 1 1 1 1 0 0 0 0 0 0 0 0
  16 15 15 15 14 13 12 10 9 8 7 6 6 5 4 3 3 1 1 1 1 1 0 0 0 0 0 0 0 0
  14 13 13 12 11 11 10 9 8 7 6 6 5 4 4 2 2 1 1 1 1 0 0 0 0 0 0 0 0 0
  11 11 11 10 10 9 8 7 7 6 6 5 3 3 2 2 1 1 1 1 1 0 0 0 0 0 0 0 0 0
  9 9 9 8 8 7 7 6 6 5 4 3 3 2 2 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0
  8 7 7 7 7 6 6 5 4 3 3 3 2 2 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0
  5 5 5 5 5 4 4 3 3 3 2 2 2 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0
  4 4 4 4 4 3 3 3 2 2 2 2 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0
  3 3 3 3 3 3 2 2 2 2 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  2 2 2 2 2 2 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  1 1 1 1 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  1 1 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  1 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
f-overlapped below, first pixel, from the right corner inwards
  small 44 49 51 55 59 62 62 63 63 63 63 63 65 65 65 65 66 66 66 66 66 66 66 66
  large 44 49 51 55 59 62 62 62 62 62 62 63 63 63 63 63 63 63 63 63 63 63 65 65
f-overlapped right, first pixel, from the lower corner upwards
  small 43 44 46 47 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48
  large 43 44 46 47 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48 48
f-overlapped right, from the upper corner downwards
  small 14 16 18 20 22 24 25 25 25 26 26 27 27 27 28 28 28 28 28 30 30 30 30 30
  large 14 16 18 20 22 24 24 24 24 25 25 25 25 25 25 25 25 26 26 26 26 26 26 26
f-overlapped top, from the right corner inwards
  small 14 15 16 19 20 21 21 21 21 21 21 21 22 22 22 22 22 22 22 22 23 23 23 23
  large 14 15 16 19 20 21 21 21 21 21 21 21 21 21 21 21 21 21 21 21 21 21 22 22
f-overlapped-inactive LOWER RIGHT: small against large window at most 2 different in the block, 0 beyond the corner; left-right symmetry within 2
  every 2nd pixel, x from 16 inside to 43 outside, one line per y (same steps)
  255 255 255 255 255 255 255 255 35 30 25 22 17 14 12 11 8 7 6 6 5 4 3 3 2 2 1 1 1 1
  255 255 255 255 255 255 255 255 35 30 25 22 17 14 12 11 8 7 6 6 5 4 3 3 2 2 1 1 1 1
  255 255 255 255 255 255 255 255 35 30 24 21 17 14 12 11 9 8 7 6 5 4 3 3 2 2 1 1 1 1
  255 255 255 255 255 255 255 255 35 30 24 21 18 14 12 11 9 8 7 6 5 4 3 3 2 2 1 1 1 1
  255 255 255 255 255 255 255 241 34 29 25 21 18 14 12 11 9 8 7 6 5 4 3 3 2 2 2 1 1 1
  255 255 255 255 255 255 255 190 33 29 24 21 17 15 12 11 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  255 255 255 255 255 255 255 76 32 28 24 21 17 15 12 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  255 255 255 255 241 191 77 35 30 26 23 20 17 14 13 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  48 47 47 45 43 39 37 32 28 25 22 19 16 14 13 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  44 43 43 41 40 37 34 30 26 24 21 18 16 14 12 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  41 40 40 39 36 34 30 28 25 23 20 18 15 14 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  37 36 36 35 33 31 28 27 24 21 19 16 15 13 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  34 33 33 32 30 29 27 24 22 20 18 16 15 12 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1
  32 31 31 31 28 27 25 23 21 19 17 16 14 12 11 10 9 8 7 6 5 4 3 3 2 2 1 1 1 1
  29 29 29 28 27 25 23 21 20 18 16 15 13 12 11 10 8 7 6 6 5 4 3 3 2 2 1 1 1 1
  28 27 27 26 25 24 22 21 18 17 16 14 13 12 10 9 8 7 6 5 4 4 3 3 2 2 1 1 1 1
  27 26 26 26 24 22 21 19 18 16 15 14 12 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1 1
  25 24 24 24 22 21 20 18 17 16 14 13 12 11 10 9 8 7 6 5 4 4 3 2 2 2 1 1 1 1
  24 23 23 23 21 20 19 18 16 15 14 13 12 10 9 8 7 6 6 5 4 3 3 2 2 2 1 1 1 1
  23 22 22 22 20 19 18 17 16 14 13 12 11 10 9 8 7 6 5 5 4 3 3 2 2 1 1 1 1 1
  21 21 21 20 19 18 17 16 15 14 13 11 10 9 8 7 7 6 5 4 4 3 3 2 2 1 1 1 1 1
  20 20 20 19 18 17 16 15 14 13 12 11 10 9 8 7 6 5 5 4 3 3 2 2 2 1 1 1 1 1
  19 19 19 18 17 16 15 14 13 12 11 10 9 8 7 7 6 5 4 4 3 3 2 2 1 1 1 1 1 0
  18 17 17 17 16 15 14 13 12 11 10 9 8 8 7 6 5 5 4 4 3 3 2 2 1 1 1 1 1 0
  16 16 16 16 15 14 13 12 11 10 10 9 8 7 6 6 5 4 4 3 3 2 2 2 1 1 1 1 0 0
  15 15 15 14 14 13 12 11 10 10 9 8 7 7 6 5 5 4 4 3 3 2 2 1 1 1 1 1 0 0
  14 14 14 13 13 12 11 10 10 9 8 7 7 6 5 5 4 4 3 3 2 2 2 1 1 1 1 1 0 0
  13 12 12 12 11 11 10 9 9 8 7 7 6 5 5 4 4 3 3 2 2 2 2 1 1 1 1 0 0 0
  12 11 11 11 10 10 9 9 8 7 7 6 6 5 5 4 4 3 3 2 2 2 1 1 1 1 1 0 0 0
  10 10 10 10 9 9 8 8 7 7 6 5 5 5 4 4 3 3 2 2 2 1 1 1 1 1 0 0 0 0
f-overlapped-inactive UPPER RIGHT: small against large window at most 2 different in the block, 0 beyond the corner; left-right symmetry within 2
  every 2nd pixel, x from 16 inside to 43 outside, one line per y (same steps)
  255 255 255 255 255 255 255 255 19 15 12 9 7 4 3 3 2 1 1 1 1 1 1 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 255 19 15 12 9 7 4 3 3 2 1 1 1 1 1 1 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 255 18 14 11 9 6 4 3 3 2 1 1 1 1 1 1 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 255 17 14 11 8 5 4 3 3 1 1 1 1 1 1 1 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 239 16 13 9 7 5 4 3 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 184 13 10 8 6 4 3 2 1 1 1 1 1 1 1 0 0 0 0 0 0 0 0
  255 255 255 255 255 255 255 57 11 9 7 5 3 2 2 1 1 1 1 1 1 0 0 0 0 0 0 0 0 0
  255 255 255 255 239 183 57 11 9 7 5 4 3 2 2 1 1 1 1 0 0 0 0 0 0 0 0 0 0 0
  15 14 14 14 13 12 10 8 6 5 4 3 2 2 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0
  11 11 11 11 9 8 7 6 5 4 3 2 2 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  7 7 7 7 6 6 5 4 3 3 2 2 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  5 5 5 5 4 4 4 3 3 2 2 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  3 3 3 3 3 3 2 2 2 2 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  2 2 2 2 2 2 2 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
  1 1 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
f-overlapped-inactive below, first pixel, from the right corner inwards
  small 30 34 38 41 45 47 47 48 48 48 48 48 49 49 49 49 49 49 49 49 49 49 49 49
  large 30 34 38 41 45 47 47 47 47 47 47 48 48 48 48 48 48 48 48 48 48 48 49 49
f-overlapped-inactive right, first pixel, from the lower corner upwards
  small 29 31 32 34 35 35 35 35 35 35 35 36 36 36 35 35 35 35 35 35 35 35 35 35
  large 29 31 32 34 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35 35
f-overlapped-inactive right, from the upper corner downwards
  small 8 10 12 15 16 18 19 19 19 20 20 20 20 20 22 22 22 22 22 22 22 24 24 24
  large 8 10 12 15 16 18 18 18 18 19 19 19 19 19 19 19 19 20 20 20 20 20 20 20
f-overlapped-inactive top, from the right corner inwards
  small 7 9 11 12 13 14 14 15 15 15 15 15 15 15 15 15 15 15 15 15 15 15 15 15
  large 7 9 11 12 13 14 14 14 14 14 14 15 15 15 15 15 15 15 15 15 15 15 15 15
```
