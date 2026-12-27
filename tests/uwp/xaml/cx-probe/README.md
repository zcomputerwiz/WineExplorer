<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# XAML probe: the smallest compiled XAML application (XAML experiment step 2b)

C++/CX, `Windows.UI.Xaml`: `App.xaml`, `MainPage.xaml` with a `TextBlock` (`Title`) and a `Button` (`Go`), and
`SecondPage.xaml`. The application logs to `LocalState\xamlprobe.txt` what XAML laid out 1.5 s after the page loaded,
navigates to `SecondPage` (after dropping its timer), which reports the back stack depth and, 3 s later, whether
`MainPage`'s destructor has run, then exits. On Windows it has not: `MainPage`'s `Loaded` lambda and `Click` handler
capture `this`, a reference cycle through the XAML objects that a C++ application has no collector for. (Output lines
"clicked" appear only if someone presses the button during the run.) Design notes and results: `docs/uwp/PLAN_XAML.md` (2b).

Windows oracle run (the U1 oracle certificate, publisher `CN=WineExplorer U1 Oracle`, must be trusted already; since
2026-11-14 the 10-year one, thumbprint `E0F4CA62442CBDFD948AD938739BEE8B2932C233`, in the owner's `CurrentUser\My`
and trusted in `LocalMachine\TrustedPeople`):

    .\build.ps1 -Thumbprint <oracle certificate>      (VS 2022 Build Tools with the UWP workload)
    Add-AppxPackage build\package\XamlProbe_1.0.0.0_x64_Test\XamlProbe_1.0.0.0_x64.msix
    start shell:AppsFolder\WineExplorer.XamlProbe_neb1jjyzpw9ht!App

Expected output on Windows 11: `expected-windows.txt`. `Assets\` (blank logos) and `build\` are made by `build.ps1`.

## Title bar session

With a file `LocalState\titlebar.txt` the probe runs `TitleBarProbe.cpp` instead of the pages: a view extended into
the title bar before it is shown, restored, extended again, resized and made full screen. Windows 10 19045 at 96 dpi:
`expected-windows-titlebar.txt` (the `titlebar` lines of `xamlprobe.txt`; its full screen size is the lab VM's
1024x768). Differences on Wine (x64 and x86 alike): the default window is larger, the client area grows by the standard
frame's 8x34 and not only by the strip's height, `TryResizeView` gives 700x500 and not 700x499, and the content's
layout comes after the events.

With `LocalState\fullscreen.txt` it runs the full screen session instead: full screen mode entered before the window is
shown, twice, resized, with and without the standard title bar; then a tooltip and a popup of the application's over the
caption buttons, for a picture. Windows 10 19045 at 96 dpi: `expected-windows-fullscreen.txt`. On Windows the tooltip is
a window of its own above the caption buttons and may leave the view; a popup is drawn below them. Differences on Wine
besides those above: one change of size where Windows reports the steps of its animation, and the tooltip opens at the
pointer instead of at its element (KNOWN_BUGS BXAML-5).

## Layers session

With `LocalState\layers.txt` it runs `LayersProbe.cpp`: who gets a press in the extended title bar where a button, a border, a text and so on
lies over, under or in the element given to `Window.SetTitleBar`; three kinds of that element. The presses come from outside, at 22 + 60 n, 20 of the
window (n from 0 to 8), then one at 60,130 for the next pass. Windows 10 19045 at 96 dpi: `expected-windows-layers.txt` (the `layers` lines).
The ordinary hit test decides: a press is the title bar's when it finds the element or something in it. So what lies over it gets its own
presses, a button inside it or a disabled one over it does not, and a rectangle without a fill moves nothing. Wine with XamlShim 0.3.36: the same
27 places (a pixel's difference in the positions).

## Items session

With `LocalState\items.txt` it runs `ItemsPage` instead: the data contexts that the elements of an item template see while
items are added, replaced and removed, in an `ItemsControl`, a `ListView` and a `ContentPresenter` alone. The `items` lines
of `xamlprobe.txt`, the same on Windows 10 19045 and Windows 11: `expected-windows-items.txt`. Only the elements of the items that change are told anything, and none ever sees the page's
data context. Differences on Wine (x64 and x86 alike, with item by item changes, KNOWN_BUGS BXAML-10): the elements of an
item removed from an `ItemsControl` see the page's data context and then null (BXAML-11), and the `ListView` sets null
when an item is removed and not also before a new one.

## Lists session

With `LocalState\lists.txt` it runs `ListProbe.cpp`: the selection, the containers and the scroll position of a `ListView`
while its list changes (6 items, then 200), a grouped list, a multiple selection, and a list with two equal items. Windows 10 19045:
`expected-windows-lists.txt` (the `lists` lines). Four steps then give the scrolled list new sources:
it starts at the top (BXAML-16; on Windows only after the next layout), and one sets the source it has, which changes
nothing. After "scroll to 1000" Windows stops at 1000 in one run and at 960 in another, and the steps after it follow.
The steps "several" change a plain and a grouped list with several selected items; an event line then names the first item and
the number of items; with several selected items a line also gives the indices of the rows marked as selected. The steps
"several, neighbours" select two items next to each other and add or remove items before them. At the last one, which removes a group with selected items, the probe itself ends on Windows 10, and the
recording with it; on Wine it goes on to "lists exit". What is still different is listed at BXAML-14.

## Groups session

With `LocalState\groups.txt` it runs `GroupsPage`: a grouped `ListView`, first with a `CollectionViewSource` declared in the
page's XAML, then with one made in code. Groups and items are added, removed, replaced and cleared, also before the selected
item, after a reset, in an empty source and in a group that has left; then the view's own methods, the selection modes, a
view without a list, a source bound to the data context, an empty first group, an application that selects in its handler, and groups replaced as a whole. Each step logs the view, its current item, the sizes of its
groups, the list's selection and the texts it shows, and from "three groups" on the rows marked as selected, at once ("now")
and after the next layout ("then"). Windows 10 19045: `expected-windows-groups.txt` (the `groups` lines). The headers are in
brackets; only the list of the first part has them. Compare the "then" lines: right after a change the list may show nothing
on Wine. Differences there (x64 and x86 alike): those listed at BXAML-13 (and before the Uno.UI change for BXAML-19 no headers).

## Sticky header sessions

`StickyProbe.cpp`, a `ListView` of six groups (the third empty) made in code. With `LocalState\groupsticky.txt` it scrolls to a
row of offsets and brings items into view, first with `AreStickyGroupHeadersEnabled` as it is (on), then off; each step
logs the offset, the visible range the panel reports and the place of every header (`[a]@top+height`) and row text. At
"picture ready" it waits 3 seconds. On Windows the header of the group at the top stays there until the next one pushes it
out, and the rows are cut off at the end of its margin (its background is transparent). Compare the places without headers
that are out of view: Windows keeps the one pushed out last.

With `groupstickykeys.txt`, `groupstickyup.txt` or `groupstickydown.txt` keys come from outside after "input ready: KEYS"
(1.5 s apart); the focused element, the offset and the selection are logged when they change. The headers are stops of
the arrow keys, and the selection stays while one has the focus. Whether the first focus is "by keyboard" or "by pointer"
follows the last input before the start.

With `groupstickyfocus.txt` a header has the focus while its group scrolls away and back and while groups are inserted and
removed; the `children` and `trace` lines are for reading on Wine. With `groupstickybutton.txt` a
button in the header has the focus instead; before that it logs what `VisualTreeHelper::FindElementsInHostCoordinates` gives for
some points and a rectangle on two small trees beside the list (a turned square, clips), on list rows and without a tree. The line
"on a row" names the parts of the row's template, which differ on Wine. With `groupstickywheel.txt` the wheel comes
from outside at "wheel ready", with `groupstickydrag.txt` a drag of a row at "drag ready" (`CanReorderItems` on; not recorded
on Windows, whose documentation has no reordering in a grouped list): the items and the extent must stay. Windows 10 19045,
all but the drag: `expected-windows-sticky.txt`.

## Bound session

With `LocalState\bound.txt` it runs `BoundPage`: two lists whose `ItemsSource` is bound to the page's data context, one to a
grouped view and one to a plain list. They get new sources, the same source again and an empty view, groups change under
them, the modes change, one view is in both lists, and a source set in code ends the binding until there is a new one. The
steps are logged as in the groups session. Windows 10 19045: `expected-windows-bound.txt` (the `bound` lines). At the last
step, "remove the first group for both", the probe itself ends there without a word, so the file has no line after it; on
Wine it goes on to "bound exit". Each `SelectionChanged`
line ends with the number of items the list has at that moment. Compare the "then" lines; differences (x64 and x86 alike) are those listed at BXAML-13, and
rows that are made anew.

## Clicks session

With `LocalState\clicks.txt` it runs `ClickProbe.cpp`: the time of a click in a `ListView` of 5000 strings with Extended
selection, and first the place and size of three rows and where their text starts. Windows 10: rows of 300x40, the text 12 in,
and a click anywhere on a row selects it (BXAML-17). The clicks come from outside (`xdotool` in the lab, most beside the rows'
text), five of them: alone, alone, with Shift, with Ctrl, alone. Two more lists show what the pointer does to a row: on Windows 10
it turns #E6E6E6 in the light theme, in the first list and in the one that only takes clicks, and not in the read-only one. On Wine it is the
same; in the dark theme #191919 on black there (not recorded on Windows). In the lab guest a click took about 3.4 s with the XamlShim that looked for equal values, and 0.1 to
0.25 s with the one that remembers the application's objects. Compare builds on one machine only.

## Tiles session

With `LocalState\tiles.txt` it runs `TileProbe.cpp`: three `GridView`s of four tiles, texts, grey squares and grey squares with a
multiple selection. The pointer and the keys come from outside, with a picture after each step; the log has the place of each
tile and the changes of the selection and the focus. `expected-windows-tiles.txt` is the log of Windows 10 19045 for this order:
point at, press, release, press and release square 1; Right; click square 2; click text 1; click squares 0 and 2 of the last view; Right; Escape.
In its pictures (light theme, accent #0078D7) every mark is an outline of 2 pixels inside the tile, over the content: pointer over
#E6E6E6 on white, selected #0078D7, selected with the pointer over #66AEE7 on white. With the keyboard's focus a black
rectangle of 2 pixels is around the tile and the accent outline stays; a click takes only the black one away (BXAML-20).

## Order checks

`expected-windows-order.txt` holds, for some sessions of 1.0.80.0 (`biglistkeys1000`, `biglistnobivkeys1000`,
`viewpivot`, `viewtiles`) and of 1.0.81.0 (`biglistdel1000`, `biglistdellast1000`, `biglistdelscrolled1000`: the
focused row deleted, BXAML-39), lines of the Windows 10 19045 log that must come in this order: the arrow keys' focus
padding and Tab in a list (BXAML-33, BXAML-40), Tab into a Pivot item below the view (BXAML-44), arrow keys in a
`GridView` without scrolling. `python3 check-order.py expected-windows-order.txt LOG` checks a probe log or a lab run's
output against it, one line per session found ("ok" or "FAIL" with the first pattern missing); the exit code is the
number of failures. It passes on the Windows recordings themselves (Win10-B `k6`, `v2`). A session missing from the
log is skipped, so a probe that dies early would pass: a lab run names the sessions it ran after LOG
(`check-order.py expected-windows-order.txt LOG biglistkeys1000`), and a named session that is missing from the log,
or has no expected order, fails.

Windows suspends a probe that is behind other windows after some seconds: run it in front, or in a virtual machine.
