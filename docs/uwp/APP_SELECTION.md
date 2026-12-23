<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# The selection of packaged applications (goal 14 of FEATURE_COMPLETE.md)

Packages that are installed on the Windows 11 host or the Windows 10 lab VM, chosen for variety. Each has to install, start, be usable for a
minute, close, start again and uninstall on a **fresh installation of the shipped image, without lab switches**. The packages are copied into
the lab only: never into a repository, CI or a release. Nothing around licence checks or encrypted packages; no signing in.

**State: draft of 2026-12-23. The list is from the host's manifests; nothing below has been run for this list.** The versions on the Windows 10 VM are
still to be read.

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
| 16 | Weather | Microsoft.BingWeather, from the Windows 10 VM | UWP, XAML | to be read | Network, live data. The host has only a 1 MB stub that fetches the application from the Store |

**Not in the list, and why.** News, Maps and Sticky Notes on the host are the same kind of stub (Maps or Sticky Notes from the VM can take a place if the
real ones are there). Power Automate (1.2 GB), Phone Link, Outlook and Clipchamp are useful only with an account or another device. A 32-bit
package was not found on the host: one is still wanted.

## Results

| # | Installs | Starts | Usable for a minute | Closes, starts again | Uninstalls | Where it stops |
| --- | --- | --- | --- | --- | --- | --- |
| | | | | | | nothing run yet |
