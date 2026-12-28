<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The Start menu with Fluent: numbers and design

This continues [FLUENT_TASKBAR.md](FLUENT_TASKBAR.md) (OS-41). Its step 3 was one line, "the Start menu in light Fluent". Here is what that line needs. No code yet.

In short:

- The menu keeps Windows XP's two columns, all its entries and their names. Surfaces, plates, lines, text and round corners are Windows 11's. The list of all programs opens inside the menu, with letters, as on Windows 10 and 11.
- Two things are missing in **every** style today: the menu has no names for programs that read the screen, and it does not care whether it fits on the screen. That is step 1, and it needs nothing from the taskbar.
- Luna, Royale, Aero, Classic and the skins stay as they are, to the pixel, where the menu fits.
- Five steps, each can ship alone: reachable and never too tall; the light look; the list of all programs; dark; motion and shadow.
- No search on the internet, no advertising, no "recommended" part.

## 1. What Windows 11 shows

Windows 11 Pro 26300, 2026-12-27, a virtual machine without 3D graphics, `scripts/probes/startmenu-probe.cs`. The surfaces are plain colours there. **Not measured** because of that: the see-through surface, the shadow, and
how smooth the motion is.

### Size and place

Sizes in pixels at 100 %. The size on the screen is that number times the scale, up to a pixel.

| Screen, in pixels at 100 % | Menu | Free above it |
|---|---|---|
| 1920x1200 | 832x864 | 275 |
| 1680x1050 | 832x864 | 125 |
| 1600x900 | 832x790 | 50 |
| 1536x960 (1920x1200 at 125 %) | 640x725 | 174 |
| 1280x1024 | 640x724 | 240 |
| 1280x800 (1920x1200 at 150 %) | 640x689 | 50 |
| 1366x768 | 640x658 | 50 |
| 1024x768 | 640x658 | 50 |
| 800x600 | 640x490 | 50 |

- So there are two widths, 832 and 640. A screen of 1600 gets the wide one, one of 1536 does not. The most it gets in height is 864 or 724. It always leaves 50 above and 12 below; then it gets lower, down to 490 on 800x600.
- Only the middle part gives way, and it scrolls: programs that are pinned and all programs are one surface that moves together. The upper part with the search box and the lower part with user and power stay, 63 high each.
- The scroll bar is there only while the mouse is near the right edge: 12 wide, F9F9F9.
- The corners are round, 8 pixels at every scale's 100 %, smoothed. Around the menu is a line, one pixel (two at 150 %), 757575 at 40 % strength, the same in light and dark.

### Parts

| | 100 % | 125 % | 150 % |
|---|---|---|---|
| Upper and lower part; the line that parts them from the middle | 63; 1 | 79; 1 | 94 or 95; 2 |
| Search box, from the menu's edge | 32 high, 32 | 39, 40 | 48, 48 |
| Pinned program: place, picture, text | 96x84, 32, 12 | 120x105, 40, 15 | 144x126, 48, 18 |
| Picture from the upper edge of its place; text from there | 12; 48 | 15; 60 | 18; 72 |
| Program in the list: height; picture; its place from the left | 40; 24; 12 | 50; 30; 15 | 60; 36; 18 |
| Text in the list, from the left | 56 | 70 | 84 |
| A second line under the name ("New", "System") | the two lines are 16 apart | 20 | 24 |
| Letter: height; free above; free below | 40; 9; 4 | 50; 11; 5 | 60; 14; 6 |
| User: height; picture; name from the left | 40; 32; 56 | 50; 40; 69 | 60; 48; 84 |
| Power button; its picture | 40x40; 16 | 50x50; 20 | 60x60; 24 |
| Entry in a small menu: height; from one to the next; picture; text from the left | 28; 32; 16; 39 | 35; 40; 20; 49 | 41; 47; 24; 59 |

- Names are 12 pixels, headings and the entries of small menus 14, headings half bold. A name that is too long takes two lines among the pinned programs.
- The small menu of the power button stands 4 pixels above it. It has "Lock", "Shut down" and "Restart". The user's has "Sign out", "Manage my account" and the kind of account.
- All programs can be shown in three ways: in groups, in a grid, as a list. The list has a letter before each group, folders among the programs, each opening in its place. A click on a letter shows all letters: 4 beside each other, 48x48 each, 52
  from one to the next, in the middle of the menu. Letters without programs are among them.

### Colours

The colours of the surfaces are in FLUENT_TASKBAR.md, section 1. Also:

| | Light | Dark | High contrast (one scheme, see below) |
|---|---|---|---|
| Menu; lines between its parts | F2F2F2, EEEEEE; E0E0E0 | 242424, 1C1C1C; 191919 | window colour; window text |
| Line around the menu | 757575 at 40 % | the same | 2 pixels, window text |
| Under the mouse: pinned program, program in the list, letter | FBFBFB, no border | 313131, no border | highlighted text's colour as the ground |
| Held down | F9F9F9 | 2D2D2D | as under the mouse |
| User and power under the mouse | FAFAFA | 292929 | not read |
| **Keyboard focus** | frame of 2 pixels, 1A1A1A | FFFFFF | 2 pixels, window text |
| Small menu: ground, line | F9F9F9, E4E4E4 | 2C2C2C, 1D1D1D | not read |
| Button "View": text, line | as text | as text | highlight, highlight |

High contrast was measured with the light scheme whose window is FFFAEF and whose text is 3D3D3D. The black one did not get active in this run. Pictures of programs that have a black and white version show it then. Sizes stay the same.

### Keyboard

- The menu opens with the focus in the search box; typing searches. Tab goes: first pinned program, "View", first letter of the list, user, power, search box, and around.
- The frame of the focus is on the item's own edge for programs, and 3 pixels outside for buttons, letters, user and power. It is only there after a key was used.
- **Mouse and focus are two things:** the plate goes with the mouse, the frame stays where the keyboard was. An item can have both.
- Arrow keys move among the pinned programs. Home and End go to the first and the last.

### Motion

The upper edge of the menu over time, three times each. The machine could look about every 27 ms, so these are rough.

| | First change after the key | Then |
|---|---|---|
| Opening | 260 to 285 ms | the menu comes up from behind the taskbar, fast first and then slower, in 130 to 170 ms |
| Closing | 325 to 360 ms | it goes down behind the taskbar, slow first, in 90 to 110 ms |

It has its full colour in the first picture: it moves, it does not fade. How long the machine took before the first change says nothing about a real one.

### Windows 10

From the files on `claude/win10-taskbar-numbers` (19045, 1920x1080):

| | 100 % | 150 % |
|---|---|---|
| Width of the menu with that machine's tiles; it touches the taskbar and the screen's edge | 648 | 972 |
| Row in the list of programs | 36 | 54 |
| Ground; row under the mouse, light | E4E4E4; EFEFEF | the same |
| Ground; row under the mouse, dark | 1F1F1F; 353535 | not measured |
| User under the mouse, light and dark | F4F4F4; 353535 | not read |

**Not measured yet:** the width of the list alone, the letters, the column with user and power, the smallest height, the motion, the focus. The first program looked for all of that at Windows 11's places. The new one asks Windows for the
places; section 7 has the four runs. None of steps 1 and 2 waits for them; step 3 uses the row and the letters of Windows 11 unless the numbers give a reason not to.

## 2. What our menu has today

From 1275 (`src/dlls/wexshell/startmenu_view.c`), looked at with the Fluent theme. The style has no `StartPanel`, so the menu is drawn as with Windows Classic: blue bars above and below, square, on the taskbar without a
gap. BINT-143 scales it with the screen.

| Part | Today | For Fluent |
|---|---|---|
| Entries, their rules and restrictions, "Customize Start Menu", pinned and most used programs, counting of starts | There | **Stays** |
| Menus of the right mouse button, "My Recent Documents", "Connect To", Log Off and Turn Off dialogs | There; the menus have Fluent's look already | **Stays** |
| Reading the program folders and their pictures in the background | There | **Stays**; the list in step 3 takes it as it is |
| Opening, closing, giving the front back, following the mouse into a submenu | There, with tests | **Stays** |
| Width 380, columns 190 and 190, user 64, bar below 40; rows 38, 36, 26 and 24; pictures 32 and 16; gaps 4 and 6 | Constants in `panel_layout()` and `panel_paint()`; a style can replace the size of the five parts, not the rows | **Other numbers**, from a table (section 3) |
| Colours of ground, text and the item under the mouse | From the style's `StartPanel`, otherwise the system's | **Other numbers**, in the style |
| Round corners | A region that the style gives, for the upper part only | **Other numbers**, for all four corners |
| Text | Bold in the left column | **Other numbers**: plain, as on Windows 11 |
| User above, "Log Off" and "Turn Off Computer" below | There | **Moved**: all three in the lower part |
| "All Programs" | A cascade of menus beside the menu | **Missing**: a list in the menu, with letters |
| A frame for the keyboard's item | None: mouse and keyboard share one mark, and the mouse takes it away from the keyboard | **Missing** |
| A plate with round corners under the mouse, pressed look | Filled rectangle, nothing for pressed | **Missing** |
| A limit for the height, scrolling | None. The height comes from the parts, whatever the screen; an entry that has no room in the left column is left out without a sign, **pinned programs too** | **Missing** |
| Names, kinds and focus for programs that read the screen (MSAA, UI Automation) | None: one window without a title, no `WM_GETOBJECT`, no event | **Missing** |
| The menu key and Shift+F10 on an item, Home, End, a first letter | None | **Missing** |
| Pinning a program from "All Programs" | Not possible: the cascade has no menu for the right button | **Missing** |
| Dark, motion, shadow of our own | None | **Missing** |

What a limit is worth: at 150 % the menu is 660 tall. A screen of 1024x768 leaves 696 above a bar of 72, so the gap of 18 fits, and at 175 % nothing does.

## 3. The design

### Arrangement

```
+-----------------------------+------------------------+
|  Internet                   |  My Documents          |
|  E-mail                     |  My Recent Documents > |
|  -------------------------  |  My Pictures           |
|  pinned and most used       |  ...                   |
|  programs                   |  Control Panel         |
|                             |  ...                   |
|  -------------------------  |  Search                |
|  All Programs             > |  Run...                |
+-----------------------------+------------------------+
|  (o) User            Log Off     Turn Off Computer   |
+------------------------------------------------------+
```

- The user moves from the upper to the lower part, because both Windows 10 and 11 have account and power together at the bottom, and it gives the programs 64 more pixels on small screens. A click does what it does today.
- "Log Off" and "Turn Off Computer" keep their words, as decided for the taskbar's design. A small menu with a picture alone would hide them and saves no room here.
- No search box in the menu. As today, typing goes to the search box in the taskbar if there is one; otherwise it selects the entry with that letter (step 1).
- "All Programs" changes the left column into the list, and its row into "Back". The right column stays, so nothing moves under the mouse. Luna, Classic and the skins keep the cascade.

### Sizes

One more table beside the taskbar's, in the same place and by the same rule: `THEME_START_SIZES` in `wextheme.h`, filled in `themeui` where `theme_taskbar_sizes()` is, chosen in `theme_reload()`, pixels at 96 DPI, scaled once in the
shell by the one function for that. The names below are the table's.

| | Classic, Luna, Royale, Aero | Fluent | From |
|---|---|---|---|
| `width`, `left_width` | 380, 190 (or the style's) | 576, 320 | ours: Windows' numbers belong to one column; the longest name in the right column has to fit |
| `gap` to the taskbar and the screen's edge | 0, 0 | 12, 12 | 11 |
| `room_above`, at least | 0 | 50 | 11 |
| `user_height`, `footer_height` | 64, 40 | 0, 63 and a line of 1 | 11 |
| `client_row` (Internet, E-mail) | 38 | 40 | 11 |
| `program_row`, large and small pictures | 36, 26 | 40, 36 | 11, 10 |
| `place_row` | 24 | 36 | 10 |
| `separator` | 6 | 9 | ours |
| `program_icon`, `place_icon` | 32 or 16, 16 | 24, 24 | 11 |
| `icon_left`, `text_left` | 4, picture + 10 | 12, 56 (places: 12, 48) | 11, ours |
| `margin` round the rows | the style's | 8 | ours |
| `corner` | the style's region | 8 | 11 |
| `focus_width` | 0 | 2 | 11 |
| `bold_programs` | yes | no | 11 |
| `list_in_menu` | no | yes | 10, 11 |

With all 13 places the middle part is 8 + 13 x 36 + 2 x 9 + 8 = 502, the menu 566. The left column has room for Internet, E-mail, eight more programs and "All Programs" then.

### Height and scrolling

One rule for all styles, in the shell: **the menu is never taller than the work area less the gaps.** In this order:

1. Programs of the most used list that have no room are left out, as today. Pinned ones never are.
2. If it is still too tall, the middle part scrolls, both columns together, by mouse wheel, by keyboard, and with a scroll bar at the right edge. User, "Log Off" and "Turn Off Computer" always stay.

| Screen at 100 % | Room for the menu | |
|---|---|---|
| 1366x768 | 658 | all of it, 566 |
| 1280x720 (1920x1080 at 150 %) | 610 | all of it |
| 800x600 | 490 | 426 of the 502 in the middle, scrolls |
| 683x512 (1024x768 at 150 %) | 402 | 338 of 502, scrolls |

In Luna and Classic the rule only shows where the menu is cut off today. What Windows XP itself does then has to be looked at in the VM before step 1; if it does something else, that is what these styles get.

### Who draws what

As in the taskbar's design: the style draws surfaces and names all colours of text, the shell places rows, pictures and text.

| Style (`fluent-open`) | Shell |
|---|---|
| `StartPanel`: programs, "All Programs", places, lower part, both separators, arrow: the parts that Luna has, so other styles need nothing | Layout from the table, scrolling, clipping |
| A plate for the item under the mouse and held down: `SPP_LOGOFFBUTTONS` has these states already; the rows get the same picture | Which item has which state |
| Colours: text, second line, grayed, focus | The frame of the focus, 2 pixels, on the plate's edge, at every scale a whole number |
| Letters: text only | The table of letters |

The list of all programs is our own drawing with the menu's rows, not a list control: it has the same plates, pictures and tips, and the same code tells screen readers about it.

### Names, focus and high contrast

They are part of every step, not a step of their own.

- **What is told:** the menu is a menu named "Start menu"; every entry has its name, the kind "menu item", its place, "has a submenu", "grayed", "selected", and its default action. The shell answers `WM_GETOBJECT` with an `IAccessible`
  (`oleacc` in Wine has what it takes), and sends `EVENT_SYSTEM_MENUPOPUPSTART`, `EVENT_OBJECT_FOCUS` and `EVENT_SYSTEM_MENUPOPUPEND`. UI Automation makes its own elements from that. Letters are headings with their name.
- **Whom it helps today:** Windows programs that read the screen, and our tests, which can then ask for an entry instead of clicking at numbers. Wine has no connection to Linux's screen readers (AT-SPI); that is a task of its own (OS-180).
- **Focus and mouse** are two values from step 1 on. In Luna and Classic both are drawn with the style's one mark, and the mouse takes the focus along, so that nothing looks different.
- **High contrast** has no style, so the menu keeps Classic's arrangement and the system's colours, with three things from the measurement: a line of 2 pixels around the menu, the frame of the focus, and no pale text except for what is
  grayed. No colour in the shell may be a fixed one.
- **Contrast:** the plate under the mouse is only slightly lighter than the ground (F2F2F2 to FBFBFB), as on Windows. It must never be the only mark of the keyboard's item.
- **Motion:** none where "animations" are switched off (`SPI_GETCLIENTAREAANIMATION`), and none in high contrast.

## 4. The steps

The sizes are estimates of changed lines, without tests.

| Step | What the user sees | How much | Names, keyboard, high contrast | Needs |
|---|---|---|---|---|
| 1. Reachable, never too tall | On a small screen or at a large scale the whole menu can be used. Pinned programs do not vanish. The menu key, Home, End and first letters work. All styles; nothing else looks different | Shell 350 | All of "what is told" for the menu; focus and mouse apart; the line and the frame in high contrast | 1276 |
| 2. The light look | With Fluent the menu is light, with round corners, 12 pixels above the bar, with user and "Turn Off Computer" at the bottom | Style 150, `themeui` 40, shell 250 | The frame of the focus in Fluent; high contrast compared with step 1, pixel by pixel | Step 1; the taskbar's steps 1 and 2 |
| 3. All programs in the menu | "All Programs" opens the list in the left column: letters, folders that open in place, a click on a letter shows all letters. Programs can be pinned from there with the right button | Shell 450 | Letters as headings, folders with "open" and "closed"; every row by keyboard; the list in high contrast | Step 2 |
| 4. Dark | The menu follows the dark setting, also while it is open | Style 60, shell 60 | High contrast goes before dark; contrast of all pairs of colours counted in the test | Step 2, the taskbar's step 4 |
| 5. Motion and depth | It comes up from the taskbar and goes down again, fast (about 150 and 100 ms). A shadow; with composition a see-through surface, once that is measured | Shell 150 | Switched off with "animations", and in high contrast | Step 2 |

- Steps 1 and 2 are the ones that matter for a first Fluent. 3 is the largest and helps most with many programs. 4 goes with the taskbar's step 4, or one of them would be light beside a dark one. 5 can be left out.
- Step 1 does not wait for the taskbar at all and is worth having for Luna.
- No change to stock Wine is expected. If `oleacc` or `uiautomationcore` lacks something, it goes to `STOCK_CHANGES.md`.
- `claude/shell-dpi` (BINT-143) goes before step 1: both change every number in the layout. `copilot/linux-start-menu` sorts "Linux Applications" into groups inside the cascade; the list shows them as folders and takes its data, not its menus.

### Tests

- **Step 1:** a program that reads the menu through MSAA and UI Automation, 64 and 32 bit: every entry with name, kind, place and state, compared with the settings; the events in their order. Screens of 800x600, 1024x768 and 1366x768 at
  100, 125, 150 and 175 %: each entry can be reached with keys and lies inside the menu, the menu inside the work area. Twenty pinned programs. Pictures of `x11-shell-pictures.sh` before and after, equal where the menu fits.
- **Step 2:** the table of section 3 and the colours of section 1 as the test's data, at 100, 125 and 150 %. Mouse on one item, focus on another. The other styles as in step 1.
- **Step 3:** 600 programs in 80 folders, one with 100; names with other scripts and digits (they stand under "#"); a program installed while the list is open. Time from the click to the list no longer than the cascade's today.
- **Step 4:** the same with the dark column; the setting changed while the menu is open.
- **Step 5:** the picture at the end is step 2's, to the pixel; a click during the motion hits what is there at the end; Start pressed twice quickly; without composition no trace is left on the desktop.
- In every step: X11 first, then Wayland; opened by mouse, by the Windows key and by Ctrl+Esc; closed by Escape, by a click elsewhere, by a program coming to the front.

### What can go wrong

- **The gap under the menu:** a click there closes the menu today only if the window below takes it. The space of 12 pixels between bar and menu is on every way from Start into the menu; moving the mouse over it must not close a submenu.
- **Two answers to "which item":** the code that follows the mouse into submenus uses the same number as the keyboard. Step 1 separates them everywhere, or a submenu opens for the wrong item.
- **Tests that click at places** in the menu (`x11-start-looks.sh`, `x11-high-contrast.sh`, the tests with "All Programs"): they should ask for the entry by its name after step 1.
- **Skins** bring their own sizes. They keep the way through the skin's numbers and get only the limit for the height.

## 5. Decided, and left out

- Decided by the owner (2026-12-26 and 27): the buttons stay at the left and Start is the picture alone; a mixture of Windows 10 and 11 is fine where 11 costs more; the menu scrolls on small screens.
- Not taken over: search on the internet, advertising, suggested programs, a "recommended" part that reads the user's files. "My Recent Documents" stays what it is on Windows XP: one entry, opened by the user, with its box in "Customize
  Start Menu".
- Not planned: tiles, a page of pinned pictures, groups by category, the menu in the middle of the screen, resizing the menu by its edge.

## 6. Open

1. The width of 576 is ours. It is checked in step 2 with the longest names and with larger text.
2. Windows XP: what does its menu do when it does not fit, and what do letters do in it? One look at the VM, before step 1.
3. Windows 10: the numbers of section 7, before step 3.
4. The see-through surface and the shadow on a machine with 3D graphics, before step 5.

## 7. Measuring

For a lab machine only. The program covers the screen with one colour, opens Start several times, moves the mouse and presses keys. It starts nothing and takes no pictures; the names of the installed programs are in the file. On Windows
11 the part `list` changes the view of all programs to the list. Build and run it as FLUENT_TASKBAR.md, section 7, says for `taskbar-probe.cs`, with nothing else open and no hand on the mouse. A run takes one to two minutes.

```
C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /target:winexe /platform:x64 /out:startmenu-probe.exe /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\UIAutomationClient.dll /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\UIAutomationTypes.dll /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\WindowsBase.dll startmenu-probe.cs
startmenu-probe.exe C:\probe\start-100-light.txt
startmenu-probe.exe C:\probe\start-100-dark.txt edge focus hover menus
startmenu-probe.exe C:\probe\start-100-1366x768.txt edge tree
startmenu-probe.exe C:\probe\start-150-light.txt edge tree focus
```

Light, dark, scale and the size of the screen are set by hand before each run. On Windows 10 it has not run yet: if a part finds nothing, the line says "no ...", and the lines under `tree` show the names to look for.

| Lines | Meaning |
|---|---|
| `menu` | The menu by its pixels, to 2 pixels |
| `left edge`, `corner, row 3` ... | Runs of equal pixels: `EEEEEEx6 F7F7F7` are six of EEEEEE, then one of F7F7F7. FF00FF is the cover; what shines through is mixed with it |
| Lines with a kind, a name and a place | The elements: left, top, width x height. What is scrolled out is left out |
| `tab N`, `key N` | Where the focus went, and the pixels at the edges of that item. The last number is the key's code |
| `mouse over`, `menu of` | The same with the mouse there; the small menu after a click |
| `animation` | Time after the key, the menu's upper edge, the colour 50 pixels below it |
| `DONE` | The program came to its end |
