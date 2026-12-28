<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The Start menu with Fluent: numbers and design

This continues [FLUENT_TASKBAR.md](FLUENT_TASKBAR.md) (OS-41). Its step 3 was one line, "the Start menu in light Fluent". Here is what that line needs. Steps 1 and 2
are done; "Step 2 as it was built" in section 4 says where the light look differs from the design.

In short:

- The menu keeps Windows XP's two columns, all its entries and their names. Surfaces, plates, lines, text and round corners are Windows 11's. The list of all programs opens inside the menu, with letters, as on Windows 10 and 11.
- Two things are missing in **every** style today: the menu with two columns has no names for programs that read the screen, and it does not care whether it fits on the screen. That is step 1, and it needs nothing from the taskbar.
  Menus that Wine draws stay without names: the submenus, the menus of the right button and the whole classic menu.
- Luna, Royale, Aero, Classic and the skins stay as they are, to the pixel, where everything has room.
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
| Room for entries | 48 (`PANEL_MAX_ITEMS`); `panel_add()` gives the last one again when all are used. That cannot happen today, because the column ends before. `g_dyn` holds 48 pinned and most used programs together | **Missing**: as many as are needed, as soon as the column can grow |
| Stored pinned programs | Up to 100, none is lost by pinning or unpinning another (BINT-154, `claude/pinned-programs`). `g_dyn` still takes 48 of them | **Missing**: the menu shows as many as are stored; with step 1 |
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
- No search box in the menu. As today, typing goes to the search box in the taskbar if there is one; otherwise it goes to the entry with that letter (step 1).
- "All Programs" changes the left column into the list, and its row into "Back". The right column stays, so nothing moves under the mouse. Luna, Classic and the skins keep the cascade.

### Sizes

One more table beside the taskbar's, in the same place and by the same rule: `THEME_START_SIZES` in `wextheme.h`, filled in `themeui` where `theme_taskbar_sizes()` is, chosen in `theme_reload()`, pixels at 96 DPI, scaled once in the
shell by the one function for that. The names below are the table's.

| | Classic, Luna, Royale, Aero | Fluent | From |
|---|---|---|---|
| `left_width`, `right_width`, at least | 190, 190 (or the style's) | 320, 256 | ours: Windows' numbers belong to one column. How they grow and shrink: "Width" below |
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

**Width.** 576 is the least where there is room, not a fixed number. The right column gets as wide as its longest name needs (`text_width()` measures it already): "Set Program Access and Defaults" takes nearly all of the 192 pixels that 256
leave for text, and larger fonts and translations need more. Only names of programs are cut, with dots. Rows are as high as the table says or as the font needs, whichever is more. On a screen that is too narrow (800x600 at 150 % is 533
wide) the left column gives way first, down to 200, then the names in the right one are cut; the menu never leaves the screen. The other styles keep their width.

With all 13 places the middle part is 8 + 13 x 36 + 2 x 9 + 8 = 502, the menu 566. The left column has room for Internet, E-mail, eight more programs and "All Programs" then.

### Height and scrolling

One rule for all styles, in the shell. The **room** goes from the upper edge of the work area to the upper edge of the taskbar, on the monitor of the Start button, less `room_above` and `gap`. The work area alone is the wrong measure: a bar that
hides itself, or that is not kept on top, reserves nothing, and the work area then reaches down behind it. The place of the menu comes from the button already; the height does too.

1. The middle part is as tall as the style or the table says, at least as tall as the places need.
2. It **grows** with what may not be left out: Internet, E-mail and the pinned programs, up to the room. Programs of the most used list only fill what is free.
3. What is still too tall scrolls, **each column for itself**. The wheel moves the column under the mouse; the keyboard brings its item into view; each has its scroll bar at its right edge while the mouse is over it. In the left column "All
   Programs", later "Back", stays at the foot and does not scroll. User, "Log Off" and "Turn Off Computer" always stay.

On Windows 11 the whole middle moves together, but it has one column. Ours will have the list of all programs at the left, always longer than the room, beside places that must not move; so the two are apart from step 1 on.

| Screen at 100 % | Room for the menu | |
|---|---|---|
| 1366x768 | 658 | all of it, 566 |
| 1280x720 (1920x1080 at 150 %) | 610 | all of it |
| 800x600 | 490 | 426 of the 502 in the middle, scrolls |
| 683x512 (1024x768 at 150 %) | 402 | 338 of 502, scrolls |

In Luna and Classic the rule only shows where something is cut off or left out today. Windows XP does this (Professional, Luna, 2026-12-28):

- The menu grows upwards with each pinned program, up to the top of the screen, and the right column with it, empty below. When there is no more room, the most used programs give way, one after the other, then their separator. Six pinned
  programs beside Internet and E-mail left two of five on 800x600.
- When the pinned ones do not fit either, the last ones are left out: 8 of 30 are shown on 800x600, 12 on 1024x768; at 144 DPI 4 and 8. Nothing scrolls. A balloon at "All Programs" says so: the first time that something had to go, and again after
  another size of the screen or a new logon, not at each opening.
- At 144 DPI on 800x600 the right column is cut off below without a word: Help and Support, Search and Run are missing.

So the order is the same as above, and these styles get it. Where XP leaves something out, ours scrolls, which takes nothing away. Because everything can be reached then, no balloon is needed.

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
  (`oleacc` in Wine has what it takes), and sends `EVENT_SYSTEM_MENUPOPUPSTART`, `EVENT_OBJECT_FOCUS` and `EVENT_SYSTEM_MENUPOPUPEND`.
- **What UI Automation makes of it in Wine:** name, kind, place, enabled, focus and "off screen", and the event for the focus. The only pattern is `LegacyIAccessible`, and "has a submenu" is only there; no `Invoke`, no `ExpandCollapse`. The two
  popup events reach MSAA programs only. MSAA has no kind for headings, so a letter is a group with the letter as its name. A provider of our own could give more later.
- **Letters:** as on Windows XP, a letter with which one entry begins starts it at once. If there are several, the next one is marked and not started. In the right column, "All Programs", "Log Off" and "Turn Off Computer" the underlined letter
  counts, which is shown from the start.
- **What stays silent:** the menus that Wine draws. `oleacc` has nothing for the contents of a popup menu, and `win32u` sends no popup events: the cascade of "All Programs", the submenus, the menus of the right button, the classic menu. Step 3
  takes "All Programs" out of that list for Fluent. The rest is work on Wine (with OS-180).
- **Rules for the object:** it answers `IOleWindow`, which `WindowFromAccessibleObject()` asks for first. The number of an entry stays the same while the menu is open, also when it is scrolled out; then it says "off screen". The default action
  is posted and not run inside the call, because Turn Off and the submenus wait for the user. While the menu is closed it has no entries and does nothing: the window lives on, hidden.
- **Whom it helps today:** Windows programs that read the screen, and our tests, which can then ask for an entry instead of clicking at numbers. Wine has no connection to Linux's screen readers (AT-SPI); that is a task of its own (OS-180).
- **Focus and mouse** are two values from step 1 on. In Luna and Classic both are drawn with the style's one mark, and the mouse takes the focus along, so that nothing looks different. Only a mouse
  that moves does so: when the keyboard scrolls, another entry comes under a mouse at rest, and Windows sends `WM_MOUSEMOVE` for that too. The shell compares the place on the screen with the last one.
- **High contrast** has no style, so the menu keeps Classic's arrangement and the system's colours, with three things from the measurement: a line of 2 pixels around the menu, the frame of the focus, and no pale text except for what is
  grayed. No colour in the shell may be a fixed one.
- **Contrast:** the plate under the mouse is only slightly lighter than the ground (F2F2F2 to FBFBFB), as on Windows. It must never be the only mark of the keyboard's item.
- **Motion:** none where "animations" are switched off (`SPI_GETCLIENTAREAANIMATION`), and none in high contrast.

## 4. The steps

The sizes are estimates of changed lines, without tests.

| Step | What the user sees | How much | Names, keyboard, high contrast | Needs |
|---|---|---|---|---|
| 1. Reachable, never too tall (done) | On a small screen or at a large scale the whole menu can be used. Pinned programs do not vanish. The menu key, Home, End and first letters work. All styles; nothing else looks different | Shell 650, in three commits | All of "what is told" for the menu; focus and mouse apart; the line and the frame in high contrast | 1276 and `claude/shell-dpi` (BINT-143) |
| 2. The light look (done) | With Fluent the menu is light, with round corners, 12 pixels above the bar, with user and "Turn Off Computer" at the bottom | Style 150, `themeui` 40, shell 250 | The frame of the focus in Fluent; high contrast compared with step 1, pixel by pixel | Step 1; the taskbar's steps 1 and 2 |
| 3. All programs in the menu | "All Programs" opens the list in the left column: letters, folders that open in place, a click on a letter shows all letters. Programs can be pinned from there with the right button | Shell 450 | Letters as groups with their name, folders with "open" and "closed"; every row by keyboard; the list in high contrast | Step 2 |
| 4. Dark | The menu follows the dark setting, also while it is open | Style 60, shell 60 | High contrast goes before dark; contrast of all pairs of colours counted in the test | Step 2, the taskbar's step 4 |
| 5. Motion and depth | It comes up from the taskbar and goes down again, fast (about 150 and 100 ms). A shadow; with composition a see-through surface, once that is measured | Shell 150 | Switched off with "animations", and in high contrast | Step 2 |

- Steps 1 and 2 are the ones that matter for a first Fluent. 3 helps most with many programs. 4 goes with the taskbar's step 4, or one of them would be light beside a dark one. 5 can be left out.
- Step 1 does not wait for the taskbar at all and is worth having for Luna. Its commits: focus and mouse apart, with nothing to see (120); names and events (300; `claude/start-menu-names`); height, scrolling and the keys (230). The tests of the
  third ask for entries by the names of the second.
- No change to stock Wine is expected. If `oleacc` or `uiautomationcore` lacks something, it goes to `STOCK_CHANGES.md`.
- `copilot/linux-start-menu` sorts "Linux Applications" into groups inside the cascade; the list shows them as folders and takes its data, not its menus.

### Step 2 as it was built

Branch `claude/fluent-start`, 2026-12-28. Test: `scripts/wexbuild-root/x11-fluent-start.sh`, with the light column of section 1 and the table of section 3 as data.

- **Sizes.** `theme_start_sizes()` gives one table for all styles until now and one for a style that has the modern bar and draws `StartPanel` itself. With a skin the first one counts, also in Fluent. A style with the modern bar and no
  `StartPanel` gets the first table and the system's colours.
- **The keyboard's frame is a picture of the style,** the fifth state of `StartPanel.MoreProgramsTab`, not drawn by the shell: its corners are smooth that way. The first states of the same part are the plate of a row. So the table has no
  `focus_width`.
- **Mouse and keyboard.** With the modern menu the mouse no longer takes the focus along, as on Windows 11: Enter runs the entry with the frame, not the one under the mouse. The frame and the underlined letters appear with the first key
  and go with the next click. The entry whose submenu is open keeps its plate.
- **"All Programs"** has a line above it and no picture; its text stands where the pictures of the others begin.
- **The line between the two columns** is ours; Windows has one column.
- **The line around the menu** has one colour, C0C0C0: 757575 at 40 % on the menu's own ground. What lies behind the menu does not shine through it.
- **Corners** are cut by the window's region, without smoothing, with and without composition. Smooth ones come with the see-through surface (step 5).
- **The user's picture** is a circle, as on Windows 11. Without a picture there is the icon for users.
- **Width.** The longest name, "Set Program Access and Defaults", needs 276 for its column with the test's font, so the menu is 596 wide there. It counts only while that entry is shown.
- **The scroll bar** is there as long as a column scrolls, with its own ground (step 1's way), not only while the mouse is over it.
- **Larger text.** The font is the one for messages, as it is set now (`shell_nonclient_metrics()`). A row is as high as its lines with 8 more, when that is higher than its own height. The clock of the bar leaves the date out when two lines do not fit.
- **The preview** in "Taskbar and Start Menu Properties" still shows the menu of Windows XP.

`x11-fluent-start.sh` passes at 100, 125 and 150 % in the X11 session, and at 100 and 150 % in the Wayland session. Pictures of the shell before and after (`x11-shell-pictures.sh`, at 100 and 150 %) are the same with Classic, Luna, Aero and High Contrast Black; with Fluent only those of the menu differ.

### Tests

- **Step 1:** a program that reads the menu, 64 and 32 bit: every entry with name, kind, place and state, compared with the settings, through MSAA. Through UI Automation only what Wine's bridge gives (section 3): name, kind, place, enabled,
  focus, off screen, and the event for the focus. The events in their order through MSAA. The menu closed again: no entries, no action. Screens of 800x600, 1024x768 and 1366x768 at
  100, 125, 150 and 175 %: each entry can be reached with keys and lies inside the menu, the menu inside the room (section 3). Twenty and sixty pinned programs. The taskbar hidden automatically, and not kept on top. Two monitors of
  different height. The mouse at rest over the menu while the keyboard scrolls. Pictures of `x11-shell-pictures.sh` before and after, equal where the menu fits.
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

1. The width of 576 is ours. Checked in step 2 with all thirteen places, on narrow screens and with text of 19 and 26 pixels (at 100 %); not yet with a translation. With 26 the longest program's name in the left column is cut.
2. Windows XP: answered on 2026-12-28, see "Height and scrolling" and "Letters" in section 3.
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
