<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The taskbar and the Start menu with Fluent (OS-41): numbers and design

With Fluent the windows, controls and menus look like Windows 11's, but the taskbar and the Start menu like Windows Classic's: the style had
no parts for them, and the shell then drew as without a style. This document has what Windows 11 shows, measured, and the design of
ours. Steps 1 and 2 are done: the bar is as here, in light. "Step 2 as it was built" in section 5 says where it differs.

In short:

- The taskbar and the Start menu keep Windows XP's arrangement and every function. They take their colours, shapes, sizes and text from Windows 11. Where Windows 11's way would be much more work, Windows 10's is taken.
- The style draws all surfaces. The shell gets its sizes from the style instead of from constants.
- Luna, Royale, Aero, Classic and high contrast stay as they are, to the pixel.
- Five steps, one batch each: the sizes alone, which must change nothing; the light bar; the light Start menu (with the bar if both are ready); dark; the rest.
- The owner's decisions are in section 6.

## 1. What Windows 11 shows

Windows 11 Pro 26300, 1920x1200, `scripts/probes/taskbar-probe.cs`. The machine has no 3D graphics, so the surfaces are plain colours there; with 3D
graphics the bar and the Start menu are partly see-through, which is **not measured**. Windows 10 is at the end of this section.

### The bar, at 100, 150 and 200 %

| | 100 % | 150 % | 200 % |
|---|---|---|---|
| Height; the work area ends there | 48 | 72 | 96 |
| Line at the upper edge, inside the height | 1 | 1 and a paler one | 2 and a paler one |
| Plate of a button (what is painted under the mouse), height | 40 | 60 | 80 |
| Plate: distance from the bar's upper edge, line included, and from its lower edge | 4 | 6 | 8 |
| Plate: distance from the button's sides | 2 | 3 | 4 |
| Start button, centred; at the left edge it has 10 pixels (15 at 150 %) before it | 45 | 68 | 90 |
| A program that is not running, or running without a label; task view | 44 | 66 | 88 |
| Search box | 220x32 | 330x48 | no room |
| Picture of a program | 24 | 36 | 48 |
| Running programs with labels: "Beta window", "Alpha window", "Gamma window", a long title | 122, 129, 140, 180 | narrower, no room | narrower, no room |
| Arrow for hidden icons; an icon of the notification area; its picture | 32, 32, 16 | 48, 48, 24 | 64, 64, 32 |
| Network, volume, battery | 24, 24, 28 | 36, 36, 42 | 48, 48, 56 |
| Clock, two lines | 70 | 105 | 139 |
| Show desktop, at the right edge | 12 | 18 | 24 |

- Where the buttons need more room than there is, all of them get narrower, the longest titles most; at 200 % Start, task view and the pictures too (64 instead of 88).
- The corners of a plate are round, by about 4 pixels at 100 %. Its border is one pixel (two at 150 and 200 %).
- In a button with a label the picture starts 8 to 10 pixels from the button's side and the text at about 40. Font: Segoe UI, 12 pixels at 100 %. A long title is cut off, without dots.
- The active program's text is neither bold nor shifted. While a button is held down its picture gets smaller, Start's too.
- The clock: time above date, to the right. While it is held down its text is paler.

### Colours of the bar

| | Light | Dark |
|---|---|---|
| Bar | EEEEEE | 1C1C1C |
| Line at the upper edge (the paler one at 150, 200 %) | BEBEBE (D6D6D6, CFCFCF) | 404040 (not read) |
| Text | 191919 | FFFFFF |
| Text of the clock, held down | 5C5C5C | CDCDCD |
| Plate under the mouse: fill, border, lower border | F7F7F7, E9E9E9, E0E0E0 | 292929, 333333 above, 292929 |
| Plate held down: fill, border | F3F3F3, E9E9E9 | 252525, none |
| Active program: fill, border, lower border | F7F7F7, E7E7E7, D9D9D9 | 292929, 383838 above and 2F2F2F, 2F2F2F |
| Active program under the mouse: fill, border, lower border | FAFAFA, E9E9E9, E0E0E0 | 2F2F2F, 333333 above, 292929 |
| Active program held down | as held down | as held down |
| Start button while its menu is open | as the active program | as the active program |

### The mark under a program

Three pixels high, with round ends, from 40 pixels below the bar's upper edge on, in the middle under the picture.

| | Width at 100 % | Light | Dark |
|---|---|---|---|
| Active | 16 | 0078D4 | 4CC2FF |
| Running or minimized | 6 | 848484 (898989 under the mouse, 868686 held down) | 989898 |
| Wants attention | 32 | C42B1C | FF99A4 |

### A program that wants attention

- The plate goes back and forth between the bar's colour and E9AFAA (dark: 7F434A), about every 1.6 seconds, and stays at that colour from about the sixth second on.
- Under the mouse: F8E7E5 (dark: 8A5259). Held down, dark: 4C302F.
- The text keeps its colour. The mark is as in the table above.

### The Start menu, at 100 %

| | Light | Dark |
|---|---|---|
| Size; distance from the bar and from the screen's edge | 832x864; 12 and 12 | the same |
| Middle part | F2F2F2 | 242424 |
| Upper part (63 high, with the search box) and lower part (63 high, with user and power) | EEEEEE | 1C1C1C |
| Lines between them | E0E0E0 | 191919 |
| Text | 1A1A1A | FFFFFF |
| Program under the mouse (96x84, picture 32) | FBFBFB, no border | 313131, no border |
| Group under the mouse (156 wide): fill, border | F5F5F5, E4E4E4 | 2C2C2C, 202020 |
| User and power button under the mouse (40 high) | FAFAFA | 292929 |
| Menu of the power button: fill, border | F9F9F9, E4E4E4 | 2C2C2C, 1D1D1D |

The menu has round corners and a dark, see-through line around it. The text of the middle part is Segoe UI, 12 pixels.

### Windows 10, for comparison

Windows 10 19045, 1920x1080, buttons with labels (files on `claude/win10-taskbar-numbers`, 2026-12-27).

| | 100 % | 150 % |
|---|---|---|
| Height of the bar, and of every button in it; no line above | 40 | 60 |
| Start; Action Center | 48; 48 | 72; 72 |
| Program with a label, from one to the next | 160 | 171 |
| Program without a label | 49 | 68 or 69 |
| Icon of the notification area; the arrow | 24; 24 | 36; 36 |
| Clock | 64 | 104 |
| Show desktop | 5 | 8 |
| Line under a running program | 2 | 3 |

- The bar was see-through and shows the wallpaper: its colour changes from left to right (CBE5EF to CBD4E5; dark 001A24 to 000B1B). So the colours are no fixed values. What lies over the bar is white; its strength follows from the numbers:

| White over the bar | Light | Dark |
|---|---|---|
| Under the mouse, also the active program with a label | 40 % | 10 % |
| Held down, also the active program with a label | 20 % | 5 % |
| Active program | 60 % | 20 % |

- The line under a program is 0078D7 (dark 76B9ED), FF7200 for one that wants attention. Flashing goes back and forth between the bar's colour and F7A663 about once a second (dark AD6020) and stays at F4B37F at the end.
- Not measured: the clock under the mouse (the program looked for a button, but it is a pane there), a bar with two rows, the width of the Start menu's list (the whole menu, with the tiles of that machine: 648, at 150 % 972).
- For us: everything but the labelled button grows with the scale, as planned in section 3. The notification area keeps Windows 11's 32 for an icon, which leaves room for the round plate; 24 is the width to fall back on
  where the bar has no room. The see-through values are a start for step 5.

## 2. What stays from Windows XP, and what changes

| | Stays as on Windows XP | From Windows 11 |
|---|---|---|
| Start button | At the left edge; opens our Start menu; named "Start" for screen readers and UI Automation. Luna and Classic keep the word | The picture alone, 24 pixels, never a Windows logo; plate, pressed and open look; the tool tip "Start"; 55 wide, of which the first 10 belong to it too, so that the screen's corner opens the menu |
| Quick Launch and the other toolbars | All of them, with their menus, handles when the taskbar is unlocked, and the arrow when there is no room | Plates of the same kind, pictures of 24 pixels where a program has them |
| Programs | One button for each window with its title, similar ones grouped when there is no room, all menus, the list of a group, the previews | Plate, mark, flashing, picture of 24 pixels, text neither bold nor shifted |
| Width of a button | All alike, narrower when there is no room, as now | 180 instead of 160 |
| A title that is too long | Ends in dots, as now | nothing |
| Several rows, auto-hide, always on top, lock | All | Row height; no handles and no 4 extra pixels above an unlocked bar, which Windows 11 does not have. Toolbars can still be dragged at their left end |
| Notification area | "Hide inactive icons", its arrow, balloons, the clock's three lines in a tall bar | Icons 32 apart, plates, clock with time above date |
| Show desktop | In Quick Launch | Also the narrow strip at the right edge (step 5, can be left out) |
| Start menu | Two columns, user above, "All Programs", "Log Off" and "Turn Off Computer" below, pinning, dragging, the classic menu as a choice | Surfaces, lines, text, hover, round corners, 12 pixels above the bar |
| Not taken over | | Centred buttons, the search box in the bar, widgets, the page of tiles |

### Where Windows 10 is followed instead of Windows 11

By the owner's decision (2026-12-26) Fluent may be a mixture of the two where Windows 11's way is much more work. One rule keeps it from looking like one: surfaces, colours, plates, marks and round corners are Windows 11's
**everywhere**, also in parts whose arrangement is Windows 10's; two looks never meet in one window.

| Part | Taken | Why not Windows 11's |
|---|---|---|
| Place of the buttons | At the left | They would move with every program that starts; our toolbars and several rows have no place in a centred bar. A later step at most |
| Buttons of programs | With text, one for each window, grouped when full | It is what we have; the same buttons as in section 1, "with labels" |
| Notification area | One icon each for network, volume and battery, each with its own window and menu | The three in one button with quick settings needs a new window that repeats what ours do |
| Clock | Time above date in the bar; a click does what it does now | Windows 11's calendar is one window with the notifications, which would have to be built first |
| Start menu | Our panel: a list of programs at the left, user and power in it, no search box above | A page of pinned pictures with groups is a new window with its own dragging, keyboard and storage; our panel has all that already |
| Menus of a program's button | Our menus, in Fluent's look | Jump lists need the lists of recent files of every program first |

Two sizes of these parts stay open, because Windows 10's are not measured: a second row and the width of the Start menu's list. They concern step 2 and step 3; step 1 does not need them.

## 3. Who draws what

Today `theme_is_visual_styles_active()` asks whether the style has a taskbar background. With one, the shell draws with the style; without, as Classic. When Fluent
gets that part, three things follow, and all belong to step 2:

- `Start::Button` has to come with it. The shell opens that class itself, and a style without it gives an ordinary push button.
- The Start menu falls back by itself: without `StartPanel` it is drawn as Classic. Only `theme_reload()` decides by the taskbar whether the panel or the single column is the default; it will ask for the `StartPanel` part instead.
- The "Cancel" button of the Turn Off dialog (`msgina/power_mgmt.c`) becomes Fluent's. That is wanted, and the test has a row for it.

| Drawn by the style (`src/resources/themes/fluent-open`: `parts.py`, `NormalFluent.INI`) | Drawn by the shell (`src/dlls/wexshell`) |
|---|---|
| `TaskBar`: background with its line, for the bottom edge, the only one our bar knows today | Pictures, text, the order of the buttons |
| `Start::Button`: normal, hot, pressed; the open menu shows as pressed | Start's picture; the word, where the style asks for it |
| `TaskBand::Toolbar` button: normal, hot, pressed, active, active and hot. `TaskBand`: flash button and its entry in a group's list, group count | The course of the flashing: today two looks in turn, then a fade between them |
| The mark: its sizes, and the grey and the red. Styles without them get no mark | The mark itself, in the middle under the picture. For the active program in the accent colour, as on Windows, so the style has no blue picture of it |
| `TrayNotify`: background (the bar's own), clock text; hover plate for icons | Icons, arrow, layout |
| `StartPanel`: user, programs, "All Programs", places, log off; separators; arrow | Rows, pictures, round corners of the window |
| `Toolbar`, `Rebar` for the toolbars in the bar, with the bar's own names, so that Explorer's toolbars do not change | |
| **Every colour of text**: buttons, clock, toolbars, Start menu | Only fallbacks for a style that names none |

The last row belongs to step 2 and 3, not to step 4: today `taskband.c`, `tray_clock.c`, `toolbars.c` and `startmenu_view.c` use the system's button text or a fixed white in places, and dark would have to touch all of them again.

**The sizes.** Today they are constants: rows of 30 and 28, pictures of 16, text 4 pixels beside them, buttons of 160, a menu of 380 pixels. With the screen at 150 % the bar is as tall as
at 100 %: only the notification area can be scaled, and only with the experimental switch for scales on Wayland. The sizes go into one table in `themeui`, filled in this order: high contrast and Classic; the numbers in the style; Luna's
numbers. The style carries them as ordinary properties of its `TaskBar` class. The table is filled at the start and at `WM_THEMECHANGED`, not at every question. Everything that lays out the bar or the menu reads it.

**One way of scaling.** One function, in place of `tray_scale()` and its own idea of the scale, takes the DPI of the bar's window. The table says whether a style is scaled:

- Fluent is. Classic and Luna are **not** at first: what Windows XP does at 120 and 144 DPI has to be measured before that changes. The experimental switch scales everything, as now.
- Each size is scaled once, from its number at 96 DPI. Positions are sums of scaled sizes, never scaled sums, so that nothing overlaps or gapes by a pixel at 125 %.
- Windows of programs that do not know the scale need nothing here; win32u converts their places.

**Pictures of programs** are 24, 30, 36 or 48 pixels. The shell takes the size itself or the next larger one from the program's icon resource, and what the window gives otherwise. It enlarges only when there is nothing larger.

**The Start menu's height** has no limit today. At 150 % the smallest content is 660 pixels tall; with the bar (72) and the gap (18) that is 750 of 768. The limit is the work area less the gap. What gives way: first the programs used
recently, one after the other, then the list scrolls. User, "All Programs", "Log Off" and "Turn Off Computer" always stay.

| | Classic | Luna, Royale, Aero | Fluent |
|---|---|---|---|
| First row, further rows | 28, 26 | 30, 30 | 48, 44 |
| Plate in a row: above, below | 3, 3 | 0, 0 (the picture has margins) | 4, 4 |
| Picture of a program | 16 | 16 | 24 |
| Text of the active program | bold, shifted by 1 | bold, shifted by 1 | plain |
| Mark | none | none | 3 high, from 40 below the row's upper edge on |
| Start menu above the bar | 0 | 0 | 12 |
| Word on the Start button | yes | yes | no |

The row for Luna repeats what the code does today; step 1 has to prove it with pictures. "44" is ours: Windows 11 has no second row.

## 4. Light, dark, high contrast, without composition

- **Light and dark.** On Windows the bar and the Start menu follow `SystemUsesLightTheme`, programs follow `AppsUseLightTheme`, both under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`, and a change is announced with `WM_SETTINGCHANGE` and "ImmersiveColorSet". The shell reads the first one, listens for the
  message, and paints anew. The dark parts are in the same style file under another name before the class, as its dark controls are already. The bar's classes have such a name, so it is replaced, not doubled: `TaskBand::Toolbar` becomes
  `DarkMode_TaskBand::Toolbar`. `theme_open()` is the one place that does this, with the light class to fall back on, so a style without dark parts stays light; the Start button's own `OpenThemeData` and the toolbars' `SetWindowTheme` go through
  it too. `parts.py` has one function for each shape and a table with both columns of colours. The style's own menus, lists of a group and
  tool tips that the shell opens follow the same value. There is no box for the setting yet: Display Properties gets one with step 4.
- **High contrast** is untouched. It has no style, so the shell takes the way it takes now. The table's first line keeps its sizes.
- **Without composition** (the X11 session, or composition switched off) everything above looks the same: plain colours, no part is see-through. The menu's round corners are cut with a window region there, without
  smoothing, and it has no shadow of its own beyond the one the session gives its windows. That is also what Windows 11 itself shows without 3D graphics, colours included.
- **With composition** a see-through bar and menu are possible later (step 5). They come from the compositor, need the colours of step 4 with an alpha value, and fall back to the plain ones. What they look like on
  Windows 11 has to be measured on a machine with 3D graphics first.

## 5. The steps

The sizes are estimates of changed lines, without pictures and tests.

| Step | What | Where, how much | How it is tested |
|---|---|---|---|
| 1, done | One table of sizes, read everywhere, able to scale. **Nothing looks different yet**, at any scale | `themeui` 120, `taskband.c`, `toolbars.c`, `systray.c`, `startmenu_view.c` 350 | Pictures of bar and menu before and after, equal to the pixel at 100 and 150 %: Luna, Royale, Aero, Classic, high contrast; one and three rows; locked and unlocked. At 125 % the rounding is compared with today's, not with an ideal |
| 2, done | The bar in light Fluent: surfaces, colours of text, marks, flashing, clock, Start button; "Cancel" in the Turn Off dialog | Style 250, shell 350 | New test: each state is brought about, and colours and places are compared with section 1, at 100, 125 and 150 %. The table of section 1 is the test's data, both columns from the start. Luna and Classic again as in step 1. A program that does not know the scale |
| 3 | The Start menu in light Fluent, 12 pixels above the bar, round corners, its largest height. [FLUENT_START_MENU.md](FLUENT_START_MENU.md) replaces this row: five steps, the first without need of step 2 | Style 150, shell 250 | The same for the menu; keyboard, dragging, pinning, "All Programs" as before; 1024x768 at 150 % with a full list |
| 4 | Dark, the box in Display Properties, the messages; dark menus and tips of the shell | Style 150 (the same shapes in other colours), shell 200, Display Properties 80 | Tests of 2 and 3 with the dark column; changing while programs, menu and previews are open |
| 5 | The rest, each on its own: the bar at the other three edges, a fade for the flashing and the hover, smaller pictures when held down, the strip for "Show desktop", previews and the small pictures in "Taskbar and Start Menu Properties" in Fluent, see-through surfaces, Luna and Classic at other scales as on Windows XP | 50 to 250 each | Each its own |

### Step 2 as it was built

Branch `claude/fluent-bar`, 2026-12-28. Test: `scripts/wexbuild-root/x11-fluent-taskbar.sh`, with section 1's light column as data. What differs from sections 2 to 4:

- **Sizes.** The style names one size, the bar's height (`Height` of `TaskBar.BackgroundBottom`); uxtheme has no names for most of the others. A style that names a height from 32 to 96 gets the sizes of the modern bar, a second
  table in `theme_engine.c` that follows this height; any other style keeps Luna's, and no style Classic's.
- **Start while its menu is open** is a fourth state of `Start::Button`, because Windows shows it like the active program and not as held down.
- **The Start menu** was drawn as with Classic until step 3 (`claude/fluent-start`), because the style had no `StartPanel`. Which menu is the default follows `StartPanel` only for a style with the modern bar: Aero has no `StartPanel` either and keeps the menu it had.
- **Attention.** The button changes between the two colours in steps, every 0.8 seconds, six times, then it keeps the colour. A program that flashes again meanwhile does not start it anew. The other styles still change with every flash
  of the program.
- **Held down.** The picture keeps its size (step 5). What a button that wants attention looks like held down is not measured in light; it looks as under the mouse.
- **Font.** The bar takes the style's own font for messages. A program that is running keeps the system fonts from its start (BINT-173), and so would the shell.
- **The clock** is as wide as the longest time and date of the user's format, at least 70.
- **Several rows.** The buttons keep 180 as long as the rows have room for all of them. With the other styles they can get wider than one row allows (BINT-174).
- **Pictures** are the window's large one made smaller. At 150 % and more a program that does not know the scale gives 32 pixels, and these are enlarged; taking them from the program's file is left for step 5.
- **The dark column** is not in the test yet; it comes with step 4.

- **The other styles** are the same to the pixel (`x11-shell-pictures.sh`, one and three rows, twelve programs, the classic menu; 144 DPI with one row), with one exception: Aero's clock stood in a faintly lighter box, because the notification
  area's own tint was missing under it. It is painted into a buffer now, and its ground is that of the area around it.
  That is a side effect of the buffer and was not planned; how Windows 7 looks there was not compared. The box was a fault of ours, not a part of the style: nothing in the style draws it.

`x11-fluent-taskbar.sh` passes in the Wayland session too (`WAYLAND=1`, 100 and 150 %), with two things that are not the style's: a program's own icon does not reach the bar there (BINT-176), and the bar can be made higher with the mouse only with the driver's fix for BINT-79 (Wine `claude/input-and-theme`, ee14308e). The programs' left end is dragged by the test, in both sessions.

- Step 1 ships alone: it touches every layout and must change nothing, so a difference in Luna or Classic has one cause. Steps 2 and 3 go together only if both are ready. Step 5 is optional.
- No change to stock Wine is expected. If the previews or tips need one, it goes to `STOCK_CHANGES.md`.
- Step 1 starts from 1276, which changes `appbar.c` and `startmenu_view.c`. Several changes for 1277 touch `systray.c` or the menu as well; which of them are in is settled at the start.
- The new picture for Start comes before step 1, on its own branch. It shows in Luna and Classic too, so step 1's pictures "before" are taken with it.

What can go wrong:

- **Programs that dock to an edge, and maximized windows:** the bar gets 18 pixels taller when the theme changes. The work area changes with it, while programs run. The tests for maximized windows, docked bars and full-screen programs
  (`x11-work-area.sh`, `x11-two-monitors.sh`, the placement cases) have to pass once with a bar of 48. New: borders and work area change at the same time
  while a maximized program answers slowly.
- **Tests with fixed numbers:** some look for the bar at 28 or 30 pixels. They only run with Classic or Luna today; a search for such numbers is part of step 1.
- **Icons:** a window gives 16 and 32 at 100 %. 32 made smaller does for 24 and 30, not for 36 and 48; hence the program's icon resource. Tested with a program that has only a 16 one, and with one that does not know the scale.
- **Narrow screens:** at 1024 pixels there is room for four buttons of 180 beside Start, Quick Launch and clock. They get narrower and group as they do now.

## 6. Decided, and open

- Decided (2026-12-26): the bar is 48 pixels tall, and light unless the user chooses dark, as Windows 11 does it. The Start button shows the picture alone; one property of the style's `Start::Button` says so. The buttons stay
  at the left. Windows 10's way may be taken where Windows 11's is much more work (section 2).
- Decided (2026-12-26): the picture is our own mark, a white glass on a round burgundy ground (OS-4, branch `claude/start-mark`; "Our mark" in `ASSETS.md`). `start.ico` has every size from 16 to 256 that the bar asks for, and one version
  does for the light and the dark bar. A sailing boat follows it when the user interface gets its last polish, so the style and the resources never name the glass: the part is "mark" or "start" everywhere.

## 7. Measuring Windows 10 and Windows XP

### Windows 10

For a lab machine only: the program moves the mouse, clicks on the taskbar, opens windows of its own and Start, and changes two settings (light or dark; how buttons are combined). It writes both back at the end. It
writes numbers, and pictures only when a folder is given as the last argument: leave that away.

Build, on the machine itself (the compiler is part of Windows):

```
C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /target:winexe /platform:x64 /out:taskbar-probe.exe /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\UIAutomationClient.dll /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\UIAutomationTypes.dll /r:C:\Windows\Microsoft.NET\Framework64\v4.0.30319\WPF\WindowsBase.dll taskbar-probe.cs
```

Run in the signed-in user's own session, not as a service, with nothing else open and no hand on the mouse. The folder for the file has to exist. A run takes one to two minutes; the program shows nothing and ends by itself.

```
taskbar-probe.exe C:\probe\100-light-labels.txt light labels
taskbar-probe.exe C:\probe\100-dark-labels.txt dark labels
taskbar-probe.exe C:\probe\100-dark-combined.txt dark combined
```

Then, with the screen at 150 % and after signing out and in again:

```
taskbar-probe.exe C:\probe\150-light-labels.txt light labels
```

What each file has:

| Lines | Meaning |
|---|---|
| `windows`, `taskbar`, `window` | Version, scale, screen, work area; the bar's place; the windows inside it |
| `Pane`, `Button`, `Text` ... | The elements with their places. Names are cut to their first word |
| `state NAME`, then `top row`, `mark row`, `side col` | Runs of equal pixels through the plate, the mark and the button's side: `EEEEEEx6 F7F7F7` are six pixels of EEEEEE, then one of F7F7F7. "row 1160 539" starts at y 1160, x 539, "col 551 1150" at x 551, y 1150 |
| `ink darkest`, `lightest` | The extremes in the button: the text's colour |
| `NNN ms` | The colour of a flashing button over time |
| `state start-...` | The same through the open Start menu. The places are Windows 11's; on Windows 10 these lines may miss, which does no harm |
| `DONE` | The program came to its end, the settings are written back |

The four text files are the result. Of interest beyond them on Windows 10: the bar with two rows (its height, and the distance between the rows).

### Windows XP at 120 and 144 DPI

For Luna and Classic at other scales. `scripts/probes/taskbar-sizes-probe.c` changes no settings; it opens four windows and the Start menu, writes numbers and ends after about ten seconds. The build line is in its first
comment. The taskbar unlocked or locked as it is, Quick Launch on, one row, at 1024x768 or more. The scale is in Display Properties, Settings, Advanced, "DPI setting", and needs a restart.

```
taskbar-sizes-probe.exe C:\xp-96-luna.txt
taskbar-sizes-probe.exe C:\xp-96-classic.txt
taskbar-sizes-probe.exe C:\xp-120-luna.txt
taskbar-sizes-probe.exe C:\xp-120-classic.txt
taskbar-sizes-probe.exe C:\xp-144-luna.txt
taskbar-sizes-probe.exe C:\xp-144-classic.txt
```

| Lines | Meaning |
|---|---|
| `dpi`, `caption` | Scale, screen, work area; the system's sizes and fonts |
| Under `taskbar` | Each window in the bar with its place; for toolbars the buttons: number, size, place |
| Under `windows of the shell` | The Start menu's windows with their places |
| `DONE` | The program came to its end |

By eye, at 144 DPI in both themes: are the pictures in the buttons, in Quick Launch and in the notification area larger than 16 pixels, and is the text of the bar larger? Of interest too, once at 144 DPI: the heights with two rows.
