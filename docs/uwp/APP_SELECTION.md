<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# The selection of packaged applications (goal 14 of FEATURE_COMPLETE.md)

Packages that are installed on the Windows 11 host or the Windows 10 lab VM, chosen for variety. Each has to install, start, be usable for a
minute, close, start again and uninstall on a **fresh installation of the shipped image, without lab switches**. The packages are copied into
the lab only: never into a repository, CI or a release. Nothing around licence checks or encrypted packages; no signing in.

**State: list of 2026-12-23, from the manifests on both machines; four of the 20 have been run.** The version is the host's unless it says VM.

| # | Application | Package, version (host) | Kind | Frameworks | Why it is here |
| --- | --- | --- | --- | --- | --- |
| 1 | Calculator | Microsoft.WindowsCalculator 11.2607.0.0 | UWP, XAML | WinUI 2.8, .NET Native 2.2, VCLibs | The minimum; runs in the lab in an older version |
| 2 | Notepad | Microsoft.WindowsNotepad 11.2609.11.0 | full trust, WinUI 3 | Windows App Runtime 2, VCLibs | The minimum; an older version runs |
| 3 | Clock | Microsoft.WindowsAlarms 11.2610.8.0 | UWP, XAML, with a full-trust widget part | WinUI 2.8, .NET Native 2.2, App Runtime 1.8 | Everyday .NET application, notifications, background tasks |
| 4 | Media Player | Microsoft.ZuneMusic 11.2610.16.0 | UWP, XAML | WinUI 2.8, .NET Native 2.2 | Sound and video, the file system, large lists |
| 5 | Films & TV | Microsoft.ZuneVideo 10.26091.10011.0 | UWP, XAML, C++ | WinUI 2.8, VCLibs | A C++ UWP application with video |
| 6 | Camera | Microsoft.WindowsCamera 2026.2610.4.0 | UWP, XAML | WinUI 2.8, .NET Native 2.2 | What an application does without its device |
| 7 | Sound Recorder | Microsoft.WindowsSoundRecorder 1.1.136.0 | UWP, XAML, C++ | VCLibs | Small, no WinUI 2; recording |
| 8 | To Do | Microsoft.Todos 2.182.9283.0 | UWP, XAML | WinUI 2.8, .NET Native 2.2 | Has WebView2; starts with a sign-in page, which is as far as it is tested |
| 9 | People | Microsoft.People 10.2202.100.0 | UWP, XAML | .NET Native 2.2 | An older application without WinUI 2 |
| 10 | Solitaire | Microsoft.MicrosoftSolitaireCollection 4.27.9181.0 | UWP, game | WinUI 2.8, .NET Native 2.2 | Own drawing, online services, WebView2 |
| 11 | Photos | Microsoft.Windows.Photos 2608.1401.21.0 | full trust, WinUI 3 | App Runtime 2, VCLibs | Large WinUI 3 application, pictures, WebView2 |
| 12 | Paint | Microsoft.Paint 11.2609.441.0 | full trust | App Runtime 2, VCLibs | Drawing |
| 13 | Snipping Tool | Microsoft.ScreenSketch 11.2610.26.0 | full trust | WinUI 2.8, App Runtime 2 | Takes the screen; both XAML generations |
| 14 | Terminal | Microsoft.WindowsTerminal 1.25.3521.0 | full trust, XAML islands | WinUI 2.8 | XAML islands, consoles, open source |
| 15 | Quick Assist | MicrosoftCorporationII.QuickAssist 2.0.29.0 | full trust | VCLibs | Small shell around a web page |
| 16 | Weather | Microsoft.BingWeather 4.54.63057.0, VM | UWP, XAML | WinUI 2.8, .NET Native 2.2 | Network, live data |
| 17 | Sticky Notes | Microsoft.MicrosoftStickyNotes 6.1.4.0, VM | UWP, XAML | .NET Native 2.2, no WinUI 2 | Several windows, ink, a database |
| 18 | Maps | Microsoft.WindowsMaps 11.2506.3.0, VM | UWP, XAML | WinUI 2.7, .NET Native 2.2 | The map control; how it fails without one |
| 19 | Snip & Sketch | Microsoft.ScreenSketch 10.2008.3001.0, VM | UWP, XAML, C++ | WinUI 2.4 | The older UWP form of number 13; ink |
| 20 | Paint 3D | Microsoft.MSPaint 6.1907.29027.0, VM | UWP, XAML, C++ | WinUI 2.0 | The oldest WinUI 2; Direct3D in a SwapChainPanel |

**Order.** Calculator and Notepad first, as the minimum; then the small ones without an account or a device (7, 19, 3, 16, 4), then the rest.

**Not in the list, and why.** Weather, News, Maps and Sticky Notes on the host are 1 MB stubs that fetch the application from the Store, so these come
from the VM. Mail, Phone Link, Outlook, OneNote, Skype, Clipchamp and the Xbox applications are useful only with an account or another device; Power
Automate is 1.2 GB.

**A 32-bit package is missing.** Every application on both machines is x64 or neutral. One has to come from elsewhere: our own `cx-probe` is built
for x86 and runs, but it is not a real application.

**The Windows App Runtime.** Clock (3), Notepad (2), Photos (11), Paint (12) and the Snipping Tool (13) depend on it. Since the owner's
decision of 2026-12-23 it is an optional component of its own, `windows-app-runtime`: the user reads Microsoft's terms, accepts them and
downloads it from Microsoft (`docs/OOBE_COMPONENTS_PACKAGE_STATUS.md`). These five are on the list of what has to work.

## Pages

The rule since 2026-12-24: every page of an application is opened by a click, not only the first one. Clock had started and closed without a
fault while four of its six pages ended it. One row a page: does it open, what is wrong, and the KNOWN_BUGS row or the fix.

| Application | Page | Opens | What is wrong | Row or fix |
| --- | --- | --- | --- | --- |
| Calculator 11.2607.0.0 | Standard (7 + 8 = 15) | yes | nothing found; the same picture as with XamlShim 0.3.32 | |
| | Menu | yes | nothing found | |
| | Date calculation | yes | nothing found; the calendar pickers were not opened | |
| | Scientific, Programmer, Currency, Volume, Length | yes | nothing found; the same pictures as with XamlShim 0.3.32. Currency has no rates (no network in the lab) | |
| | Settings | yes | nothing found; it shows the version number, which it did not with 0.3.32 | shim: triggers of the application |
| | Graphing, the other converters | not clicked in this round | | |
| Clock 11.2610.8.0 | Focus sessions | yes | "Get started" was not clicked | |
| | Timer | yes | **a timer does not start**: Clock asks for a scheduled notification first, which is not there | design claude/scheduled-toasts; shim: lists of framework objects, Uno.UI change 22 (the ring) |
| | Alarm | yes | nothing found; no alarm was made or rang | Wine claude/week-start, claude/datetime-patterns |
| | Stopwatch | yes | nothing found; it was not started | |
| | World clock | yes | nothing found; "Add new location" opens, no city was added | Wine claude/secondary-tile, shim: relative pictures |
| | Settings | yes | nothing found; its links and switches were not used | |
| | Sign in | not clicked | signing in is not tested | |
| Media Player 11.2610.16.0 | Home | yes | elements that should fade in or out appear and disappear at once, on every page | BXAML-100 |
| | Music, Video | yes | with empty libraries; **a short blue line beside the heading**, the mark of a tab that the application hides | two implementations of WinUI 2's classes, after 0.3.34 |
| | Play queue | yes | nothing found; empty, nothing was added | |
| | Playlists | yes | nothing found; no playlist was made | |
| | Settings | yes | nothing found; "App theme" and "Accent color" open with their choices, none was changed, "Add folder" was not used | Wine claude/uri-identity |
| | Menu | yes | nothing found; the search was not used | |
| | Playing | yes | "Open file(s)" with MP3, FLAC, M4A, WMA, MP4: sound, title, artist, album and cover, the bar, the times, pause; a file that cannot be played gets the application's message. a video of 4 s in 640x360 with its picture. Long and large videos, seeking in one and full screen were not tried; the looks were not compared with Windows; casting is not there | BXAML-102, 105, 108, 112, 119, 120 |
| Notepad, Terminal, Microsoft Store | | to do | | Terminal ends at its start (BXAML-94); the Store shows its frame only |

Lab runs of 2026-12-24 on wexgpo3: Wine of batch 1267 with the branches that wait for review, XamlShim wex/navigation 0eb303d4 (Media Player and the
later rows 55c86c0b, "Playing" of 2026-12-25 dcd9dcbc90), English (US). Not a shipped image: there Timer and Alarm still end Clock, and Media Player does not start, until those
branches and a shim after 0.3.33 are in it.

## Results

| # | Installs | Starts | Usable for a minute | Closes, starts again | Uninstalls | Where it stops |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | yes | yes | yes | yes | yes | Works. The window comes back at its place with Wine `claude/window-size` (BXAML-87) |
| 3 | yes, with the component windows-app-runtime | **no**: the process ends after 10 to 25 s without a window, unhandled 0x80004001 (not implemented) | | | | to be found; asked for without an answer before it: Windows.Security.Credentials.PasswordVault, Windows.ApplicationModel.Background.TimeTrigger |
| 2, 11, 12, 13 | need the component windows-app-runtime (2) by their manifests; not run yet | | | | | |
| 4 | yes | **no** | | | yes | No window. Reads its pages and styles, then a type initializer fails (0x80131534); not looked into yet |
| 14 | yes | **no** | | | yes | No window. Ends some seconds after its application resources are read; not looked into yet |

These are lab runs of 2026-12-23 (`app7.sh` on wexgpo3: batch 1263's Wine, a fresh prefix, XamlShim lab builds after 0.3.33), not the shipped image yet.
XamlShim up to 0.3.33 offers 272 classes; the lab build of numbers 4 and 14 offers every `Windows.UI.Xaml` class that Uno implements (693).
