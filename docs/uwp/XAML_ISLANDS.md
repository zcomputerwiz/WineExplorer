<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# XAML Islands for the system XAML: scope note (BNPAD-26, 2026-12-10)

Status: approved 2026-12-10 (Orchestrator) with the design below: XamlShim's own child-window rendering, the opaque
backdrop documented as a limit. Steps 1 and 2 done (uno-uwp `wex/islands` 9d68a95d34 with the generator fix 34390da8b7,
and 5bde2bacf6); steps 3 and 4 open. `PLAN_XAML.md` listed Islands as a non-goal before this.

## What Windows does (black-box host, Windows 11 26100)

`C:\Excluded\island-host` (local only): an unpackaged Win32 program with a `maxversiontested` manifest,
`InitializeForCurrentThread`, one `DesktopWindowXamlSource` with a `Grid` and a `TextBlock`, its own
`PeekMessage` loop with `PreTranslateMessage`.

- `InitializeForCurrentThread`: S_OK; a second call on the thread is S_OK with a different object. `Window.Current` is
  an object on an island thread.
- `get_WindowHandle` before `AttachToWindow`: S_OK, NULL. `AttachToWindow(host)`: S_OK; the island window is then a
  child of the host, class `Windows.UI.Composition.DesktopWindowContentBridge`, style `WS_CHILD` (not visible),
  extended style `WS_EX_NOREDIRECTIONBITMAP`, 0x0 at the host's client origin. The host's `SetWindowPos` with
  `SWP_SHOWWINDOW` shows and sizes it; `XamlRoot.Size` follows the island window (444x261 for a 444x261 window at 96
  DPI).
- `AttachToWindow` a second time: S_OK, and the process later fails fast in `Windows.UI.Xaml.dll` (stowed
  RO_E_CLOSED); programs do not do this, the shim need not copy it.
- `Close` on the source destroys the island window.

## Step 1: WindowsXamlManager (done)

`InitializeForCurrentThread` starts the Uno host on the calling thread without Uno's message loop. Uno's dispatcher
posts to a message-only window created on the host's thread (`Win32EventLoop`), so the program's own loop serves it.
`Win32Host`'s loop ends once it has no windows and an empty queue; the shim marks it windowless before `Run` (its
internal `ForceAllWindowsClosed`, Uno.Sdk 7.0.22, by reflection), so `Run` serves the queued start and returns. No
change to Uno itself: XamlShim builds against the released Uno.Sdk, and a source-built Uno would be a large change for
this. The internal member is checked against Uno.Sdk 7.0.22 (pinned in `XamlShim/global.json` and in `Islands.cs`):
it is looked up once with its signature (static, no arguments, void), and if a later Uno.Sdk drops or changes it,
`InitializeForCurrentThread` fails with an ERR naming both versions instead of an exception; re-check it at every
Uno.Sdk bump. It runs only on the Islands path: `Application.Start` (CoreWindow programs) marks the process and the
islands start is then refused (uno-uwp a0cecd3cdd). The call pumps the thread until Uno has launched (1.6 s on U1), then the program's `Application` gets its
resources; no `OnLaunched`, as on Windows. A manager per call; `Close` keeps XAML up on the thread. One islands thread
per process for now. Under Wine the black-box host gives Windows' answers (S_OK, distinct managers, `Window.Current`
an object), and its loop runs on.

## Step 2: DesktopWindowXamlSource (done, uno-uwp 5bde2bacf6)

Each source has a Uno window of its own, created hidden on first use. `AttachToWindow` makes it a hidden 0x0
`WS_CHILD` at the program's client origin; the program sizes and shows it and Uno renders into it. `get_WindowHandle`
is NULL before the attach, `Content` is the window's content, `XamlRoot.Size` follows the island, `Close` destroys the
window. `IDesktopWindowXamlSourceNative2.PreTranslateMessage` answers "not handled" until step 3. Uno sets its window
to its own window rectangle at times (a frame or min/max size change, screen coordinates), which for a child moved it
by the parent's client origin; the island window drops a move to where it already is on the screen. Differences from
Windows a program could see: the island's class is Uno's (`UnoPlatformRegularWindow`, not
`Windows.UI.Composition.DesktopWindowContentBridge`), it has `WS_CLIPSIBLINGS` and no `WS_EX_NOREDIRECTIONBITMAP`.
Under Wine the black-box host gets Windows' answers and the content is drawn at the place the host gave.

## Why

Snipping Tool 11.2609 is a desktop (full-trust) program that shows its WinUI 2 user interface through XAML Islands. With
BNPAD-23 to BNPAD-25 fixed, its `SnippingToolUI.dll` initializes and XamlShim creates its `Application`; it then asks for
`Windows.UI.Xaml.Hosting.WindowsXamlManager`, XamlShim has no factory, and the program fails fast (c0000602) before any
window.

## Who needs it

Packages on the Windows 11 host with a WinUI 2 dependency (`Microsoft.UI.Xaml.2.*`) and a full-trust
(`Windows.FullTrustApplication`) entry point, which on the system XAML means an Islands host (manifests only):

| Package | Entry points | Islands |
|---|---|---|
| Snipping Tool (Microsoft.ScreenSketch) | full trust only | yes (lab: `WindowsXamlManager` at startup) |
| Windows Terminal | full trust only | yes (its whole user interface) |
| Xbox app (Microsoft.GamingApp) | full trust, two UWP entries | its main window |
| Clock (Microsoft.WindowsAlarms), Microsoft Store, Store purchase | UWP main entry plus a full-trust entry | probably a helper only; the main window is a CoreWindow app |

Calculator, Camera, Media Player, Solitaire, To Do, Game Bar, Windows Security and the other WinUI 2 packages are
CoreWindow (UWP) apps, which XamlShim already serves. WinUI 3 programs (Windows App SDK: Notepad, PowerToys) use `Microsoft.UI.Xaml.Hosting`, a different stack (`WINAPPSDK.md`), and are not affected either way. So
system-XAML Islands buys Snipping Tool, Terminal and the Xbox app.

## What it needs over Uno

The Windows interfaces:

- `WindowsXamlManager.InitializeForCurrentThread` (and `Close`): XAML on the calling thread of a program that owns its
  own message loop. Today XamlShim starts Uno through `UnoPlatformHostBuilder...UseWin32(...).Build().Run()` inside
  `FrameworkView.Run` and then takes over the thread's loop (`CoreDispatcher.ProcessEvents`). For an island the host must
  be initialized without `Run` and without a loop of its own; Uno's work (render pacing, dispatcher queue) has to be
  driven from the program's loop through window messages and the thread's dispatcher. This is the main Uno-side change.
- `DesktopWindowXamlSource`: `Content`, `HasFocus`, `NavigateFocus`, `TakeFocusRequested`, `GotFocus`, `Close`, and the
  native interfaces `IDesktopWindowXamlSourceNative` (`AttachToWindow(HWND)`, `get_WindowHandle`) and
  `IDesktopWindowXamlSourceNative2` (`PreTranslateMessage`, which programs call from their loop for keyboard input).
- A dispatcher and `CoreWindow.GetForCurrentThread` answer for an island thread with no app CoreWindow.

What Uno already has: its own `DesktopWindowXamlSource` and `XamlIslandRoot` (every Skia desktop window is built on
them: `DesktopWindow.cs`), so layout and the visual tree of an island exist. Multiple windows are supported by Uno's
Win32 host (`_hwndToWrapper`). Missing: attaching to a foreign HWND (Uno's `AttachToWindow` is internal and takes an Uno
`Window`), `WindowsXamlManager` (generated stub that throws), and island focus (`HasFocus` always false, `NavigateFocus`
false, events never raised).

What XamlShim has to change: it assumes one window per process (static `CoreWindowHost` state, static `FrameworkView`
fields, one `MainWindow`, `Window.Current` a singleton). Islands need that state per `DesktopWindowXamlSource`.

## How the island reaches the host window

Recommended: XamlShim's own rendering, the way CoreWindow apps work today, not our dcomp/composition path.

On Windows, `DesktopWindowXamlSource.WindowHandle` is a child window of the host; the program positions and sizes it with
`SetWindowPos`. XamlShim already does the same thing for CoreWindow apps: it creates Uno's top-level Win32 window, strips
its frame, makes it `WS_CHILD` and `SetParent`s it into the CoreWindow's HWND, keeping it sized to the parent (`CoreStart.cs`
`CoreWindowHost.Embed`, about 150 lines). For an island, each `DesktopWindowXamlSource` gets a hidden Uno `Window` whose
content is the island's content; `AttachToWindow` reparents it under the program's HWND and `get_WindowHandle` returns
it, and the program's own `SetWindowPos` calls size it (no fill-the-parent subclassing). Rendering stays Uno's (OpenGL,
or software through a DIB and `BitBlt`), so an island gets exactly what Calculator gets today, and none of the dcomp work
is on the critical path.

Not covered by that: islands drawn transparently over the host's own backdrop (Terminal's Mica/acrylic and transparent
tab row). A child GL or GDI window is opaque; transparency needs the island's content composed into the host's visual
tree, which is our composition path and a later step. Expected effect: Terminal shows an opaque background where Windows
shows the backdrop.

## Size and steps

Estimate: 600 to 1,000 new lines in XamlShim plus 150 to 300 in our Uno fork, about the size of the CoreWindow host
work. Step 1 needed no Uno change (about 130 lines in XamlShim); the island focus of step 3 is the likely Uno part,
which would mean building XamlShim against the fork's own Uno for that piece. Steps, each testable on its own:

1. `WindowsXamlManager` on the calling thread without `Run` or a loop takeover; Uno's dispatcher pumped from the
   program's loop. Test: a small MSVC Islands host (`InitializeForCurrentThread`, one `DesktopWindowXamlSource` with a
   `TextBlock`), checked against Windows first and then run under Wine.
2. `DesktopWindowXamlSource` with per-instance state: hidden Uno window, `AttachToWindow`, `get_WindowHandle`,
   `Content`, `Close`; `Window.Current`/dispatcher answers on an island thread. Test: the probe host shows the text and
   resizes.
3. Keyboard and focus: `PreTranslateMessage`, `HasFocus`, `NavigateFocus`, `TakeFocusRequested`, `GotFocus`; Uno island
   focus (the fork part). Test: Tab into and out of the island in the probe host.
4. Snipping Tool to its first window, then Terminal (opaque background expected).

Not in scope: the transparent backdrop over the host (composition), WinUI 3 islands (`Microsoft.UI.Xaml.Hosting`).

Still missing for Snipping Tool beyond Islands (seen so far): `Windows.Media.MediaProperties.MediaEncodingProfile`
(screen recording), and possibly more once its window comes up.

## Step 4: Snipping Tool's first window (2026-12-10, XamlShim 0.3.7)

Snipping Tool 11.2609 shows its window in the lab (U1, s1184 build): title bar, mode toggle, the Rectangle and No delay
dropdowns and the "Press Windows + Shift + S" hint; it stays up and makes no unimplemented call on its startup path.
What it took after steps 1 and 2, in the order the program met it:

* Islands: the islands thread's DispatcherQueue and a hidden CoreWindow (Wine `claude/island-corewindow` 2caf463b);
  `DependencyObject.Dispatcher` in an island is that CoreWindow's dispatcher (the program uses it in a `Loaded`
  handler and crashed on null). The island keeps `TakeFocusRequested`/`GotFocus` handlers without raising them
  (step 3): failing the subscription made the program fail fast.
* XamlShim: weak references (`IWeakReferenceSource`) for every shim object, resolved through the object or its outer
  object (the program takes them of its elements); `MenuFlyout.Items`; `CommandBar.PrimaryCommands` and
  `SecondaryCommands` (vectors of an interface type); `XamlBindingHelper.ConvertValue` (Uno's conversion; an image
  URI becomes a `BitmapImage`); new classes (app bar buttons, `CommandBar`, `InfoBar`, `TeachingTip`, `GridView`,
  `ThicknessHelper`, `XamlCompositionBrushBase`, `ImageSource`/`BitmapSource`/`BitmapImage`).
* Ink (BNPAD-29): XamlShim stand-ins for `InkCanvas`, `InkToolbar` and its buttons; the `InkCanvas`'s presenter is Wine's
  (`claude/ink-presenter`), with stroke container, wet-stroke source and ruler. Nothing draws ink.
* shcore `GetFeatureVariant` (`claude/feature-variant`), called in the page's `Loading` handler.

Left for the window: the New button and the Windows-key glyph do not draw (an icon font), step 3, and
`MediaEncodingProfile` once recording is used.

## Step 5: the toolbar row (2026-12-10, XamlShim 0.3.8)

The row matches the host: New, the mode toggle, shape and delay, text actions and "...". What it took:

* Font family lists fall back per family to the program's own fonts (uno-uwp abafe7841a): the New button's glyph.
* Wine `claude/device-family-version` (bbcf6133): `RtlGetDeviceFamilyInfoEnum` reports the version (with the UBR), as
  Windows packs it; at version 0 the program collapsed the text-actions button.
* The "..." button is the `CommandBar` template's `MoreButton`. Its `LayoutRoot` clip binds to
  `TemplateSettings.ClipRect` through the templated parent, which Uno's XamlReader drops on a geometry; XamlShim moves
  such clips onto the element (`ClipBinding.cs`) and rewrites element-form relative-source bindings into attribute form
  (uno-uwp 0a55fc38d5).
* The Windows-key glyph is the Windows-key notation ⊞ at U+F23F of Seagull (WE `claude/key-notation-font`).

Workaround to drop later: XamlShim removes the "..." `FontIcon`'s `Height` (`AppBarExpandButtonCircleDiameter`,
`UnclampEllipsisIcons` in `XbfLoader.cs`). At that height Uno draws only two of the glyph's three pixel rows, where
Windows draws all three. This works around an Uno rendering difference, not a template difference: remove it when Uno
draws the three-row dots correctly at the template's height.

## Step 3: keyboard and focus (2026-12-11)

Measured before changing anything: Snipping Tool's keyboard already works in the lab. The island window has the
thread's keyboard focus once it is shown, Uno's window procedure gets the keys, and Space on a focused button presses
it. The order is Windows' (UI Automation on the host, focused element after each key; `xdotool` and screenshots in the
lab): New has focus at start, Tab cycles New and the more button ("More app bar"), Shift+Tab cycles the more button and
Text extractor, and the arrow keys do not move focus off the button. The program subscribes only to
`TakeFocusRequested` and calls `FocusManager.FindLastFocusableElement`; it never calls `NavigateFocus`
(`PreTranslateMessage` is not traced; it answers "not handled").

So nothing moves focus between the island and Win32 controls of the host: Tab inside the island cycles through its
elements as Uno does in a window, which is what a program whose window is only the island gets on Windows too.
`HasFocus` reports whether the thread's focus is the island window or inside it (uno-uwp `wex/island-focus`
13625bf36e). Left for a host with Win32 controls beside an island (none known): raising `TakeFocusRequested` when Tab
leaves the last element, `NavigateFocus` (the generated ABI has no `XamlSourceFocusNavigationRequest`/`Result` yet) and
`GotFocus`.

Next for Snipping Tool is not Islands: New (and Ctrl+N) needs `Windows.Graphics.Capture` (KNOWN_BUGS BNPAD-30).
