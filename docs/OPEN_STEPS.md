<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Open steps: what was begun and is not finished

State: 2026-12-26, batch 1275 (`208f92052`, Wine `98168a1a`).

**What this is.** Many features were built in steps. The first step shipped, and the later ones were written down in the feature's own document, where
nobody looks again. This page is the one list of those later steps. It is for the owner, who decides what matters, and for whoever plans the next batch.

**How it is kept.**

- A line is added when the first step of a feature ships and later steps remain.
- The line goes when the step ships. Its number is never used again.
- Faults do not belong here but in `KNOWN_BUGS.md`. A line here may name rows there.
- What the next milestone needs is decided in `FEATURE_COMPLETE.md`. This page only says which line serves which of its points.
- This page is public: work on hardening gets a neutral line without details.

**How to read it.**

- **Size** is the work of one person: S up to a day, M a few days, L more.
- **Belongs to:** "milestone (n)" is point n of `FEATURE_COMPLETE.md`. "Milestone, proposed" is not in that list, but fits its rule (a week of use without a
  terminal and without a control that does nothing). "After" is after the milestone. "On need" waits for a program that needs it.
- **In work** means that somebody is on it on 2026-12-26.
- Each table is sorted by how often a user meets the gap. The first third of each table was checked in the code on 2026-12-26. The rest comes from an audit of the
  same night that searched the code for each item; look again before you start on one.

## 1. Desktop, Start menu and folder windows

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-2 | **Built** (batch 1277), not yet compared with an XP machine. Control Panel does not open with XP's nine categories ("Pick a category"), only with the icons | The folder in classic view, most applets | `CONTROL_PANEL.md`, "The folder", step 2 | M | XP users, each time they open it | after | |
| OS-3 | Linux programs stand in the Start menu as one long list without icons and without folders; they cannot be pinned and do not come up among the most used | The list itself; the icon file and the categories are already delivered to the shell and not used | `START_MENU.md`, "Linux applications" | M | everyone who installs a Linux program, daily | milestone, proposed | |
| OS-5 | Messages of Linux programs ("download finished") are shown nowhere | The shell shows Windows balloons and the notifications of packaged applications | `DBUS_PLAN.md`: serve `org.freedesktop.Notifications` with the same windows | M | users of Linux programs, daily | milestone, proposed | |
| OS-6 | The View menu of a folder window has no Arrange Icons By, Choose Details, Customize This Folder or search, favorites and history panes; Details always has the same five columns | Sorting by a click on a column and by the right mouse button in the folder; all views | `XP_SETTINGS_GAPS.md` section 9 | M | everyone who sorts or compares files, often | after | |
| OS-7 | My Network Places shows no computers or shares, and there is no Map Network Drive | Network Connections; printers on the network are found | Decide between Samba and gvfs behind `wexhost`, then the folder, the Tools menu and "A computer on the network" in Search (`XP_SETTINGS_GAPS.md` sections 9 and 11, `DEAD_CONTROLS.md` 20 and 23) | L | a small office with a file server, daily; at home seldom | after | |
| OS-8 | A .zip file does not open as a folder; New and Send To have no Compressed Folder, Send To no Mail Recipient, New no Briefcase | New, Send To, Open With | `FILE_EXPLORER.md`, "Done (stage 1)": a zip folder in shell32 | M to L | sometimes, by double click | after | |
| OS-9 | My Documents, Control Panel and others cannot open as a menu in the Start menu; the options of the classic Start menu are all gray | General and Advanced pages with the options that work | `XP_SETTINGS_GAPS.md` section 3: lazy folder menus, then Administrative Tools and Scroll Programs; a reason for what stays gray | M | sometimes | after | |
| OS-10 | There are no Sharing, Security, Customize and Summary pages in Properties and no page for a drive | General page | `XP_SETTINGS_GAPS.md` section 9: the drive page first (used and free space), Sharing with OS-7 | M; Sharing L | sometimes | after; the drive page: milestone, proposed | |
| OS-11 | Display Properties has no Screen Saver tab, and no screen saver starts | Idle time is known to the shell (power schemes), and so is locking | `XP_SETTINGS_GAPS.md` section 2: tab, idle timer, start of `.scr` files | M | XP users look for it; sometimes | after | |
| OS-12 | Searching for words in many files is slow: there is no index ("With Indexing Service" is gray) | Search Companion with all of XP's criteria, which walks the folders | `SEARCH.md` section 6 | L | sometimes, with large folders | after | |
| OS-160 | A search cannot be saved, and a saved search (`.fnd` on XP, `.search-ms` later) does not open | Search with a folder to look in (`SHFindFiles`, the verb `find`); the saved search that `SHFindFiles` is given is ignored | A file with the criteria of the Search Companion: "Save Search" writes it, and opening it, or giving it to `SHFindFiles`, fills them in | S to M | seldom: who repeats a search | after | |
| OS-13 | Help and Support, Set Program Access and Defaults and Windows Catalog are gray in the Start menu | Gray since 2026-12-23, so nothing dead | Decide: our own help pages for the first, the default programs of the desktop for the second, take out the third (`DEAD_CONTROLS.md` 14 to 19) | S to M | sometimes | after | |
| OS-14 | Character Map, Sound Recorder, Disk Cleanup, Backup and Clipboard Viewer do not exist | Notepad, WordPad, Paint, Calculator, Minesweeper, Media Player | Character Map first (`XP_SETTINGS_GAPS.md` section 11) | S to M each | sometimes | after | |
| OS-15 | Small things in folder windows: groups in Details, free space of a drive in Tiles, Undo of New Folder, "Edit" in a file's menu | All views, Undo of the rest | `FILE_EXPLORER.md`, "Left for later" and gap 4 | S each | sometimes | after | |
| OS-159 | The mark on the Start button and the Welcome screen is the glass; the boat takes its place when the user interface gets its last polish (owner, 2026-12-26) | Both are drawn (`assets/art`), the glass is in use | `MARK` in `scripts/open_assets.py`, then `open_assets.py mark`. Weak point: the hull at 16 pixels on the Welcome screen's blue. In System Properties as an icon at the page's DPI | S | everyone, looks only | after | |
| OS-150 | The taskbar has a button for each window, not for each program, and cannot keep a packaged application | Buttons by window | Shortcuts keep `System.AppUserModel.ID` (shell32's store of properties is a stub), then grouping and pinning by it | M | everyone who wants to pin a packaged application | after | |
| OS-18 | A window waits for a network share or a drive that is gone in some places: a folder window whose own folder is there (`ui-freeze-test.sh folder`), My Computer with a dead drive, the folder tree, the size column, New Folder, the pictures of the Start panel, the wireless list, deleting several items | Folder windows, file dialogs and the desktop do not wait for pictures any more | `UI_BLOCKING.md`, "What is left first" and "What still waits on the UI thread" | M | seldom | after | B383, B389 |
| OS-19 | Customize Notifications has no list of past icons | The list of the present ones | `SYSTEM_TRAY.md` | S | seldom | after | |
| OS-20 | Steam and Windows games through Proton were never tried in our session | Linux windows get our frames; Steam's tray icon is shown | `HANDOFF.md`, "Remaining work", 3; with the real PC, because a VM has no graphics card | L | players | after | |

## 2. Logon, accounts and Control Panel

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-21 | A standard user who installs a program is refused; Windows asks for an administrator's name and password | The whole way works in the lab | See "Standard users" in section 9 | L | every standard user, whenever something is installed | milestone (7) | |
| OS-22 | A film in a window does not keep the monitor on or the computer awake: Wine does not carry out what the program asks for | Full-screen programs with sound do; the shell already reads the state | `CONTROL_PANEL.md`, "Power schemes": `SetThreadExecutionState` in ntdll | S | everyone who watches a film in a window, often | milestone, proposed | |
| OS-135 | **Built on `claude/sounds-card-outputs`, for review.** Sounds and Audio Devices chooses the default device for playback and recording; the Volume page shows its name and follows it. Speakers, headphones and HDMI of one sound card are devices of their own, as on Windows, and only those with something plugged in are listed | `mmsys.c` with `wexhost`; test `audio-power-check.sh`, parts `devices` and `card`; also PipeWire 1.4.2 with the kernel's dummy card in a virtual machine: the choice stays after a restart of the sound server and after the card was pulled out | A look on a computer with a sound card and a screen with sound: names, a screen pulled out and in again | S | everyone with a headset or a second output, often | milestone, proposed (5) | |
| OS-23 | The Welcome screen does not say "2 programs running", has no password hint, no fading, and no way to scroll when there are more accounts than fit; a first logon does not say "Applying your personal settings" | The Welcome screen with pictures and balloons | `WINLOGON_AND_DWM.md`, W3 "Not done" and W6 | S each, scrolling M | everyone at each logon; looks only, but for scrolling | after | B221 (temporary paths) |
| OS-24 | Control Panel has no Fonts, no Administrative Tools and no Scheduled Tasks, and two items have Wine's names instead of XP's | The tools themselves are in the Start menu; Wine has a task scheduler | `CONTROL_PANEL.md`, the applet table: the first two are folders, so begin there | S; Scheduled Tasks M | sometimes | milestone, proposed (the two folders) | |
| OS-167 | The policies `DisallowCpl` and `RestrictCpl` (hide applets, show only some) do nothing | `NoControlPanel`; the policies' names in `shpolicy.c` | Read the two lists in Wine's Control Panel folder (`cpanelfolder.c`), by file name and by applet name as on XP; add both to `gpedit` | S | administrators, seldom | after | |
| OS-26 | Accessibility: no key combination for high contrast, no high contrast schemes in other colours; Mouse Keys without the speed keys and the Num Lock choice; no signs in the taskbar | High contrast in black and white, the four keyboard aids on X11, Accessibility Options | `FLUENT_THEME.md`, "High contrast"; `STOCK_CHANGES.md`, "X11: the desktop applies keyboard aids" | M | who needs them, daily | milestone (12) | |
| OS-27 | No page for automatic logon with a password (`control userpasswords2`) | Setup turns it on for a single account without a password | `WINLOGON_AND_DWM.md` W6; what the page must ask first is in `DPAPI_SECRETS.md` 4.11, point 7 | M | home users who want it, once | after | |
| OS-28 | No low-battery alarms, no UPS page; Sounds has no Voice and no Hardware page | Schemes, Power Meter, Volume, Sounds, Audio | `XP_SETTINGS_GAPS.md` sections 6 and 7; alarms from UPower | M | laptop users, sometimes | after; alarms: milestone, proposed | |
| OS-29 | Wi-Fi with a user name and password (802.1X, as in offices and schools) cannot be joined | Home networks (WPA), with reasons when it fails; the dialog says what it cannot do | `XP_SETTINGS_GAPS.md` section 8: the Authentication tab | M | offices, schools: daily there | after | |
| OS-30 | Two monitors cannot be arranged by dragging; "Advanced" (refresh rate, colour profile) is gray | Both monitors, their resolution and the arrangement kept for the next logon (X11) | `DISPLAY.md`, "Several monitors" | M | who has two monitors, once | after | BINT-65 |
| OS-31 | Classic logon: no "Press Ctrl+Alt+Delete to begin", no legal notice, the last user's name cannot be hidden, no "Computer Locked" window | The Log On to Windows and Windows Security dialogs | `WINLOGON_AND_DWM.md` W4, "Open" | M | offices with classic logon | after | |
| OS-32 | Six settings of the policy editor are gray because no program looks at them (hide the desktop's icons, Task Manager, registry editor, Lock Computer, Display, last user name) | 17 restrictions of the shell work | `GROUP_POLICY.md`, "Shell restrictions"; each is a look at one value | S each | administrators, sometimes | after | |
| OS-33 | Local Users and Groups has no description, no "must change password at next logon", no "password never expires" | Create, rename, delete, disable, password, two groups | `LOCAL_USERS_DESIGN.md`, "The snap-in" | M | administrators, sometimes | after | |
| OS-34 | Own groups, Power Users, Guests, and domain accounts as members of a local group cannot be used | Administrators and Users | `LOCAL_USERS_DESIGN.md`, "Goals and non-goals" (phase 2); a design for the token comes first | L | administrators, installers that make a group: sometimes | after | B119 (4) |
| OS-35 | Task Manager shows only the programs of the own session, no services and no other users; it has no Networking and Users pages; the columns USER and GDI Objects are gray | Applications, Processes, Performance | `SESSION0_PROCESS_IDS.md`, step 4; `STOCK_CHANGES.md`, "Task Manager" (`GetGuiResources`) | M to L | sometimes | after | |
| OS-36 | Event Viewer forgets chosen columns, views and filters | Event Viewer with filters, files and elevation | `EVENTLOG_DESIGN.md`, "L3 as built", "Not there" | S | administrators, sometimes | after | |
| OS-161 | A program that is started by one with choices on its Compatibility page does not get them; on Windows it does (`__COMPAT_LAYER` in the environment) | The choices of the program itself; what an administrator's program starts has its rights already | `STOCK_CHANGES.md`, "The choices of the Compatibility page"; `include/wine/compat_layer.h` | S | seldom: a launcher that starts the real program | after | |
| OS-37 | A standard user without a password cannot set the first one; an administrator has to | The page says so | `LOCAL_USERS_DESIGN.md`, "The own password" | S to M | seldom | after | |
| OS-38 | Shift with Stand By does not become Hibernate | Hibernation works through the power schemes | `DEAD_CONTROLS.md`, "Notable" | S | seldom | after | |
| OS-39 | Device Manager: no Power Management page, no properties of a class; resources by connection are gray | The whole tree with four pages | `ROADMAP.md`, phase 8 | S each | seldom | after | |

## 3. Windows, themes and graphics (X11)

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-40 | **Built on `claude/theme-effects`, for review.** Aero and Fluent turn glass, shadows, frames and live previews on, Luna, Classic and high contrast off, also for programs that are open; a box in Display Properties > Appearance > Effects does without them. Not in Safe Mode; and they go by themselves, with a line in the session's log, where the computer draws them too slowly or another program composes the screen (X11) | `theme_engine.c`, test `theme-effects.sh` | A look on an installed image, with a real graphics card (OS-50) | S | everyone who chooses one of them, daily | milestone (11) | |
| OS-41 | With Fluent the taskbar and the Start menu stay as in Windows Classic | The Fluent style for controls, menus and dialogs, light and dark parts | `VISUAL_AUDIT_2026-12-22.md` row 7, `FLUENT_THEME.md` | M to L | everyone with Fluent, daily | milestone (11) | |
| OS-42 | The desktop itself has no dark look (taskbar, Start menu, folder windows) | Programs that ask for it get dark controls and menus; the box "Use dark colors in programs that support them" writes Windows' value (`claude/theme-effects`, for review) | `FLUENT_THEME.md`, "Dark parts"; with the taskbar of Fluent (OS-41) | S to M | everyone who likes it dark, daily | milestone, proposed (11) | |
| OS-43 | Nothing moves: windows, menus and tooltips appear at once; buttons do not fade | Windows' times are measured; a window's own fade works with composition | `VISUAL_AUDIT_2026-12-22.md`, package F; `BeginBufferedAnimation` in uxtheme | L | everyone, always; looks only | after | |
| OS-44 | After a change of the theme, open programs keep the old height of captions and the old fonts | Colours follow at once | The cache of sizes as the one of colours | M | who changes themes, sometimes | milestone, proposed (11) | BINT-96 |
| OS-45 | Panels and docks of Linux programs get no room: maximized windows cover them | The taskbar's room, and that of the docked bars of Windows programs (batch 1276) | `LINUX_WINDOWS.md`, "Not done yet" | M | users of such a panel, daily | after | BINT-113 |
| OS-46 | Rarer window effects differ from Windows: hidden ("cloaked") windows stay visible, glass without a material is a hole, acrylic blurs too little, inactive windows keep their material, some Aero controls look like Classic | The usual effects | `VISUAL_AUDIT_2026-12-22.md`, rows 9, 10, 17, 18, 20, 29, 31, 32 (package E) | M | with Aero or Fluent, sometimes | milestone (11), rows 9 and 10; the rest after | |
| OS-47 | The taskbar of Windows 7 to 11: progress and badges on buttons, snapping with keys, Task View or Flip 3D (Windows+Tab), jump lists, several previews side by side | Live previews and Peek | `VISUAL_AUDIT_2026-12-22.md` row 13 (package G); `DWM_PLAN.md` 2.3 for Flip 3D | L, S to M each | with Aero or Fluent, often | after | BXAML-91 (badges) |
| OS-48 | A window that a program opens on its global hotkey can come up behind the others | Hotkeys arrive | `WAYLAND_ONE_WINDOW_DESIGN.md`, "Two rules for Wine's foreground check"; measure on Windows first | S to M | users of launchers and clipboard tools, sometimes | milestone, proposed | |
| OS-49 | Windows do not return to a monitor that comes back | They move to the first one when it goes | Remember where each window was | M | laptops with a dock, daily there | after | BINT-75, BINT-87 |
| OS-50 | On a slow graphics card nothing is reduced: blur is on or off as set. Nothing was ever measured on a real card | All effects on the processor | `DWM_PLAN.md` 4.3; first the numbers on the real PC, then decide on the OpenGL compositor (`DWM_PLAN.md`, phase D11) | M; the compositor L | with Aero or Fluent on a weak PC | the measurement: milestone (11), with the real PC; the rest after | |
| OS-51 | Video in Edge and Chromium is decoded on the processor; WebGPU does not work | Pages, WebGL and films in software | `CHROMIUM_GRAPHICS_PLAN.md`, G5 | L | films in the browser on slow PCs | after | |
| OS-52 | Colour fonts of the newest kind (COLR version 1) are drawn without colour or not at all | Older colour fonts | Paint trees in dwrite (`STOCK_CHANGES.md`, dwrite) | L | sometimes, with new emoji fonts | on need | |
| OS-53 | Direct2D has only a few effects; DirectComposition has no 3D, no groups and no effects | What Edge, Chromium and Notepad use | `DCOMP_STAGING_PLAN.md`: "only effects demanded by a consumer" | L | not seen yet | on need | |
| OS-54 | Transparent DirectComposition windows are composed on the processor for each frame | A fast processor path; simple scenes on the graphics card | `DCOMP_GPU_SCENE.md`, `ROADMAP.md`, "DWM graphics follow-ups" | L | popups of Edge on slow PCs | after the measurement of OS-50 | |
| OS-55 | No Windows 8 and Windows 10 styles, no Aero Basic, no icon packs for Vista, 7 and Classic | Luna, Classic, Aero, Fluent, high contrast | `WIN8_FRAME_STYLE_DESIGN.md`, `THEMES.md`, "Open icon packs" | M each | who wants that look | after | |
| OS-56 | Start menu skins that ask for glass are drawn solid | Five skins | `START_SKINS.md` | S to M | users of such skins | after | |
| OS-57 | Finishing of the materials: noise in acrylic, blur regions of several parts, pictures of a window's inside only | Mica, acrylic and blur as measured | `MATERIAL_BLEND_PLAN.md`, "Later items"; `DWM_ARCHITECTURE.md` section 11 | S each | hardly seen | after | B151 |

## 4. Packaged applications and the Microsoft Store

The list of applications to try, with the result of each, is `uwp/APP_SELECTION.md` (point 14 of the milestone). Not one of them has been run yet on the shipped image.

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-59 | Packaged applications are switched off until a value in the registry is set | The switch | See "Packaged applications" in section 9 | S | everyone, before the first one | milestone (14) | |
| OS-60 | A file, a link or a mail address cannot be opened with a packaged application | Its file types are read at the installation | The design is written; then links in the same way | M | everyone who opens a picture, song or link with one, daily | milestone (14) | BXAML-109; `claude/file-activation-design` |
| OS-61 | Timers and alarms do not ring: Windows shows them from a schedule, which we do not have | Notifications that an application shows at once | The design is written: the schedule in the shell, then the sound, then Snooze and Dismiss | L | users of Clock, daily | milestone (14) | `claude/scheduled-toasts` |
| OS-62 | Pages inside applications (sign-in, help, news) cannot be shown, because the browser part draws into the application's own picture | The WebView2 runtime as a component; windows with a page of their own | `uwp/STORE_APP.md`, "WebView2 hosting in XAML": Windows.UI.Composition beyond the first shapes | L | To Do, Photos, Solitaire, the Store | milestone (14 and 15) | |
| OS-63 | The Microsoft Store shows its home page and product pages, not signed in; it installs nothing but shows "Get", and several pictures and colours are wrong | Seen in the lab only (2026-12-27), with Wine branches for batch 1277 and XamlShim 0.3.36 | The rows named here; then installing, planned as a step of its own (`uwp/STORE_APP.md`, phase 7) | L, unknown in parts | everyone who wants the Store | milestone (15), a goal | BXAML-152 |
| OS-64 | Signing in with a Microsoft account is off, and was never done with a real one | The sign-in window and the broker, tested against a test server | See "Signing in with a Microsoft account" in section 9 | M | Copilot, Store, To Do: once each | milestone (15), last step | B72, B80 |
| OS-65 | Installers and applications that ask for the list of installed packages get an empty one; removing and registering through that interface do not work | Adding works | `uwp/INVENTORY.md`, PackageManager; the catalog is there | M | the Store, installers; sometimes | milestone (15) | B229 (test) |
| OS-66 | Packages in a bundle (`.msixbundle`, `.appxbundle`), the usual form of a download, are refused | Single packages | `uwp/DESIGN_PACKAGE_CONTEXT.md`, "Not done" | M | everyone who downloads one | milestone, proposed (14) | |
| OS-67 | Notifications have no buttons, no sound and no history; a click does not go to the application; tiles do not change by themselves; the number on a taskbar button is not drawn | Text, picture and icon of a notification | `claude/scheduled-toasts`, step 3; badges with OS-47 | L | sometimes | after | BXAML-91, BXAML-95 |
| OS-68 | An application cannot do anything while it is closed (background tasks) | Services between applications, with a start in the background | No design yet; begin with timers, after OS-61 | L | reminders, mail; sometimes, silently | after | BXAML-93, BAPPS-2 |
| OS-69 | An application cannot keep a password (`PasswordVault`), so a sign-in is asked for again | Protected data for each user (batch 1273), which can carry it | `WAM_PLAN.md`, step 2 | M | applications that remember a sign-in | after | BXAML-93 |
| OS-70 | Small conveniences: file dialogs do not remember their folder, no Share, no reaction to a change of scale, a second start is not handed to the first, no language packs | The dialogs and classes | `STOCK_CHANGES.md`, the entries of `pickers.c`, `display.c`, `app_instance.c`, `resources.c` | S each, Share L | sometimes | after | BXAML-63 |
| OS-71 | Snipping Tool cannot record the screen, and its picture under Wayland lacks the Linux windows | Pictures, ink, clipboard, saving | `uwp/XAML_ISLANDS.md`, "Who needs it"; encoders in Media Foundation | L | sometimes | after | BNPAD-30 |
| OS-72 | 32-bit applications that need Microsoft's frameworks are refused, because we offer those for 64 bit only | XamlShim and the Windows App Runtime in both | Pin the x86 packages, find a real 32-bit application (`uwp/APP_SELECTION.md`) | M | seldom: few exist | milestone, proposed (32-bit programs must run) | |
| OS-73 | A click can wait while an application is busy, and dragging out of it can fail | Input goes to the right thread in all usual cases | `uwp/DESIGN_DELEGATED_INPUT.md`, phase 2 | L | Notepad under load, seldom; accepted by the owner for now | on need | B172, B225 |
| OS-74 | A package whose certificate has run out, but which was signed in time, counts as untrusted; a package signed by the Store was never checked | The check with revocation | `uwp/SIGNATURE_CHECK.md`, "Not done" | S to M | seldom | after | |
| OS-75 | Looks and loose ends of XAML: shadow of popups, acrylic that shows what is behind the window, moving with Tab out of an island, drawing a curve in Calculator (not tried) | The pages as in `uwp/APP_SELECTION.md` | `uwp/XAML_LOOKS.md`, `uwp/XAML_ISLANDS.md` step 3 | S to M each | hardly seen | after | BXAML-81 |
| OS-76 | Office with Click-to-Run: not tried are updates, repair, removal, 64 bit, Office 2019 and 2021, and the other programs of the suite | Office 2024 installs in the lab; Word and Excel open documents | `OFFICE_2024.md`; the licence part is another project | L | Office users | after | B215, B217, B219, B220 |
| OS-147 | A program is not told when a package is installed or removed while it runs (`PackageCatalog`'s events) | The catalog itself; the Start menu follows by its own way | The events from the catalog's change number | S | few programs | on need | |
| OS-148 | The Store's policies are not read: `AppInstallManager` and `StoreConfiguration` answer "not blocked" | The answers | `RemoveWindowsStore` and `RequirePrivateStoreOnly` under `Software\Policies\Microsoft\WindowsStore`, for the machine and the user | S | managed computers | before the Store installs anything (15) | |
| OS-149 | `shell:AppsFolder` cannot be listed | Its applications start by name | Listing, `IShellItem` and `SHParseDisplayName`, so that programs can show and choose applications | M | few programs | on need | |
| OS-151 | A copy of an application's shortcut on the desktop loses its picture after the application's update | The entry in the Start menu gets the new one | An icon file whose name has no version, and the picture cache told of the change | S | who copies an entry to the desktop | after | |
| OS-165 | Sensors (acceleration, rotation, compass, light) and NFC are reported as "none", also where the computer has them | The classes answer as Windows does on a computer without them (`windows.devices.sensors`, `windows.networking.proximity`) | Ask `iio-sensor-proxy` over D-Bus for the sensors; the interfaces of the devices themselves are missing in the headers too | M | tablets and convertibles, seldom | after | Wine `claude/system-features` |
| OS-166 | `ApiInformation` says "not there" for methods, properties, events and most enumerations of Windows, so applications leave out what they could use | Registered classes, contracts, and a table with one enumeration | Our own metadata files (`*.winmd`, `widl` makes ten of them) become part of a prefix, with `Windows.Foundation`, and `wintypes` reads them; then the table goes. Metadata says what is declared, not what works: a stub must not become "there" | M | packaged applications, often, unseen | after | Wine `claude/system-features` |

## 5. Setup, updates and components

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-77 | **In work.** An installed PC does not update WineExplorer: the update service is not there, so Automatic Updates and Windows Update are gray | The windows, the shield in the taskbar and the interface between them and the service | Stage U2: service, installation at the restart, repair after a power cut (`UPDATES_WINDOWS.md`; design `UPDATES_DESIGN.md` on `claude/updates-u1`) | L | every PC, from the first week | milestone (10) | `claude/updates-u1`, `copilot/updates-service` |
| OS-78 | There is no place from which PCs get updates, and the first package is one piece of 521 MB | Tools that make a signed repository, tried in the lab | Stage U4 (split the package), then U5 (the owner's keys, address, server, release machine, first release). Four decisions of the owner, section 10 of the design | L | every PC | milestone (10) | `claude/updates-u1` |
| OS-79 | The choice "Help protect your PC" at the first start and Automatic Updates in Control Panel do not know of each other: one is for Debian's packages, the other for ours | Both | The first start sets both (`UPDATES_WINDOWS.md`, `SetSettings`) | S | everyone, once | milestone (10), with OS-77 | |
| OS-80 | A user cannot choose LibreOffice, a mail program or file sharing without a terminal | Windows Components offers Microsoft's runtimes and browsers | `INSTALLER.md` section 4, limit 2: a list of Linux programs through PackageKit | L | who wants an office or mail program, first week | milestone, proposed (13) | |
| OS-82 | While the computer starts one sees its maker's logo, not a picture of ours | The start is quiet, with a moving mark | `VINTNER_BOOT.md` D2: original art with a moving bar | S to M (drawing) | everyone, each start; looks only | milestone, proposed | |
| OS-84 | Most components cannot be removed, and the window offers no removal at all | Removal by command for XAML, the App Runtime and PowerShell | `wex-components.py`: a receipt for the others, then a button | M | sometimes | after | |
| OS-85 | `pwsh` cannot be started by name and PowerShell has no entry in the Start menu | PowerShell 7 as a component; 32 bit runs too | `ROADMAP.md`, "PowerShell 7": App Paths and a shortcut; the 32-bit package in the list | S | administrators, sometimes | after | |
| OS-86 | Setup cannot join a domain, name a workgroup or take a fixed network address: the choices are gray | All of it after the installation, except the workgroup's name | `INSTALLER.md` section 4, limit 3; also as keys of the answer file | M | offices, once a PC | after | |
| OS-87 | An old `setup.exe` without a mark is not recognized as an installer; it runs without rights and fails half-way. No shield on such icons | The prompt for marked programs and "Run as..." | `ROADMAP.md`, "E1 follow-ups" | M | who installs old programs, sometimes | milestone, proposed (7) | |
| OS-88 | No System Restore: a bad installation cannot be taken back | Safe Mode, Last Known Good | `ROADMAP.md`, "E1 follow-ups": a copy of the machine's files and registry before an installer | L | seldom, but then badly missed | after | |
| OS-89 | The Recovery Console cannot take back the last update, and Setup has no Repair | Recovery Console, Safe Mode, Last Known Good | "Remove the last update" (design of the updates, section 8); then `INSTALLER.md` section 4, limit 1; hardening of the console | M; Repair L | seldom | the first: milestone (10); the rest after | |
| OS-90 | Secure Boot: turning it on after the installation stops the start; a signature that needs no key of the user is not there | Setup with Secure Boot on, tried in virtual machines | `VINTNER_BOOT.md` section 3 (tier C); a command that prepares the change; the real PC | M | who turns it on later, once | the real PC: milestone (9); the rest after | B323, B327 |
| OS-91 | NVIDIA's own driver cannot be installed from the desktop | The open drivers; the card is recognized | `VINTNER_BOOT.md` section 6 (signing with the machine's key) | L | owners of such a card, once | after the real PC | |
| OS-92 | No memory dump after a crash of the system; Startup and Recovery shows the choice gray | Automatic restart | `VINTNER_BOOT.md` 4.6 (kdump) | M | support, seldom | on need | |
| OS-93 | Tahoma, XACT and PhysX are in the list of components but switched off | The entries | Terms and tests (`OOBE_COMPONENTS_PACKAGE_STATUS.md`) | M each | some games | on need | |
| OS-94 | Updates of a few MB instead of the whole package | | Stage U6 of the update design | L | every PC, each update | after | `claude/updates-u1` |
| OS-95 | PCs in one house do not give each other the updates | | Stage U7 of the update design | L | houses and offices with several PCs | after | `claude/updates-u1` |
| OS-137 | A new Wine Mono does not come with an update: the step that renews the machine's Wine leaves it out | Programs that need .NET run with the Mono of the installation | Decide whether that step (`setup-machine-root.sh`, `wex_wine_overrides`) may install add-ons, and try it with an update that changes Mono's version | S | nobody until Mono's version changes | milestone, proposed (10) | |
| OS-139 | The machine's files cannot lie in another folder in every part of the system (Windows Components, the server's list of files) | The default folder; the setup scripts and the units know another one | `wex-components.py` and `server/registry.c` ask the same setting; until then another folder is for tests | S | nobody | after | |
| OS-140 | A program run as administrator starts in the folder of the program that asked, not in system32 | Folder windows no longer give the file's own folder (B391) | In `wexelevate`: look up a relative `.msi` path by the caller's folder first, and only then start in system32 | S | hardly seen; safer | after | B391 |
| OS-141 | A program opened from the results of Search does not start in its own folder | Folder windows and the desktop give the folder (B391, B400) | `wexsearch` gives it with its menu and double click, as the folder window does | S | sometimes, with old programs | after | B391 |
| OS-142 | A local account and a domain account with the same plain name share one folder in the machine's own `C:\users`, and the first of them in the accounts map decides whose group may look in. An account may be called "Default" or "All Users", which mean something in that folder | Every account has its folder there, closed to other accounts (B304); the name "Public" is refused | Give the second account another folder name, as Windows does (`NAME.DOMAIN`), in `ProfileList` and in `wex-register-profiles.sh` alike; refuse the two names, or treat them the same way | S | seldom: only in a domain, and with such a name | after | B304 |
| OS-143 | The start of an approved program by its file, not its path | The program is held and checked until right before the start | `wexelevate`, at the start | M | nobody sees it | after | |
| OS-144 | When a shutdown is cancelled, programs that had already agreed to it are not told that it does not come | The question itself, with a way out after 20 seconds | `power_mgmt_execute_action` sends `WM_ENDSESSION` with FALSE to those that said yes | S | seldom: a program that closed its documents on the question | after | |
| OS-145 | An installation for all users that needs session 0's services in the few seconds in which an update starts them again fails and is undone | The service manager waits up to 15 s for them in the same case | The same short wait in `dlls/msi/syshost.c` before the action fails | S | seldom | after | |
| OS-146 | Setup over an old system, with the files in `/home` kept, has not been tried as a whole | The old system moves to `/previous-system`, the home folders go to the new accounts of the same names; each step is tested alone, also when cut (`installer/tests/test_previous_system.py`) | A whole installation over an old WineExplorer and over another Linux in a virtual machine, on UEFI and BIOS (`scripts/lab/old-disk.sh` makes and checks the disks); then the warning in `ADMIN_GUIDE.md` 1.2 goes | S | everybody who installs again | milestone, proposed (10) | |
| OS-162 | User Accounts and the first start do not say that a home folder of the typed name waits from the system before, and gets given to the new account | The guide says it (`ADMIN_GUIDE.md` 1.2); only the name decides | A question "Give it to this account?" with No as the way to another name; `/home/.previous-owners` is root's to read, so a service has to answer | S | after Setup over an old system | after, 1278 | |
| OS-163 | A domain user who logs on again after Setup over an old system gets the old `.wine`, whose links lead into the old machine's folders | Local accounts: `wex-home-handover` moves it aside | The same at the first logon of a domain account on a new machine | S | domains, after Setup over an old system | after | |
| OS-157 | An update on a very slow computer can run out of time: its step for the machine's files has 15 minutes in all, and it starts session 0's services, which alone may take up to an hour while they work | The services' own start is ended only when it hangs (`scripts/wex-while-working.sh`) | The same rule for the update's step, or a start of the services that it does not wait for | S | very slow computers, at an update | milestone, proposed (10) | |
| OS-154 | The packages of a build are not the same bit by bit when they are built twice | The sources and tools are pinned | `SOURCE_DATE_EPOCH` from the commit in `package-wine.sh` and `package-wexcomp.sh`, then a comparison | S | nobody sees it; who wants to check a release | before the first signed release (10) | |
| OS-158 | `Program Files` has no permissions of its own that new files take over, so what an installer creates without a word about them has none stored | The files' Linux rights say who may write: administrators only | The entries as on Windows, in the machine root's making; it touches every installer | M | programs that read their folder's permissions | after | |
| OS-96 | Setup onto a RAID volume; XP's question about the resolution at the first start | One disk | `VINTNER_BOOT.md` D4, `INSTALLER_WORK_ORDER.md` | M; S | seldom | after | |

## 6. Services and what programs ask of the system

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-99 | **In work.** Hardening of the sandbox for browser pages and packaged applications. Its file check is being built now | The sandbox as programs see it | In the order agreed with the owner on 2026-12-25 | L | not seen by a user | a goal of the milestone, no condition | B369, BAPPS-3, BXAML-96 |
| OS-100 | Permissions can be given to other people only by their number: a name such as "bob" is not found (`icacls`, `net localgroup`, installers) | From number to name; the own name | `SID_TO_NAME.md`, the other direction; also domain names (`DOMAIN_LOGON.md`) | M | administrators, installers; sometimes | milestone, proposed | |
| OS-102 | The big installers were never run through install, update, repair and remove (Edge, Office, NSIS, Inno, WiX) since the rule about who owns program files changed | Two of them in the suite, with small packages | `ELEVATED_FILE_OWNERSHIP.md` section 9, step 5 | M (tests) | who installs programs | milestone (13) | BXSRV-25, B108 |
| OS-103 | Some steps of Windows Installer packages that should run as SYSTEM run as the user (scripts, types 18, 34 and 50) | Programs and DLLs of a package | `MSI_NOIMPERSONATE_SYSTEM.md`, point 5 and "B is an interim" | M | some packages for companies | after | B108 |
| OS-104 | A service or a scheduled task cannot run as a named user | The three service accounts | `DPAPI_SECRETS.md` 4 (what such a logon must do); a design is missing | L | offices, sometimes | after | B119 (2) |
| OS-105 | The log has no entries for logons, and none for start and shutdown | The Security log is there, empty | `EVENTLOG_JOURNAL.md`, J2 and J3; the audit policy first | M | administrators, seldom | after | |
| OS-106 | "Restart the Computer" as the answer to a failed service is kept and not done | The Recovery page; restarting the service, and running a program (batch 1276) | `STOCK_CHANGES.md`, B119: the restart, with the message to everybody who is logged on | S | administrators, seldom | after | B119 |
| OS-107 | Web access of Windows programs through a company's proxy that asks for the Windows logon; HTTP/2 | Proxies, automatic scripts | `STOCK_CHANGES.md`, winhttp | M to L | companies, sometimes | on need | |
| OS-108 | `reg load` and `reg save` for the machine's part; keys handed to a child program; the registry folders of other logged-on users; a journal against the loss of the last five seconds at a power cut | The machine's registry in session 0 | `SYSTEM_TIER_WORK_ORDERS.md` (T2, T4a); `STOCK_CHANGES.md`, "one handle table" | M each | installers, seldom | after | |
| OS-109 | Functions for scripts and domains: full name and domain address of the user (`whoami /upn`), `net config`, a password change by program, refreshing policy by program, being told of new services | The windows for the same things | `DOMAIN_JOIN.md`, `GROUP_POLICY.md` step 3, `LOCAL_USERS_DESIGN.md` U2 | S to M each | domain users, scripts; seldom | after | B45 |
| OS-110 | The newer event interface (`wevtutil`, PowerShell's `Get-WinEvent`) is empty | | `EVENTLOG_DESIGN.md`, L3 (`wevtapi`); the old functions reach the service since batch 1276 | L | administrators, seldom | after | |
| OS-111 | Programs that ask Windows whether updates are due get no answer (`wuapi`) | On, off and the settings | Design of the updates, section 6 | M | seldom | after | |
| OS-112 | Between services and a user's programs: rarer kinds of shared objects, threads and handles, output of a program that a service starts, calls back into the user's programs | The common ones, enough for Click-to-Run and Edge's updater | `SESSION0_CROSS_SERVER.md` ("Deferred"), `SESSION0_USER_LAUNCH.md` 6, `SESSION0_REVERSE_PIPES.md` R6 | M each | not seen yet | on need | B17, B285, BWO-11 to 13 |
| OS-113 | Protected data: old machine keys are not cleared away, no import from an older format | Shipped in batch 1273 | `DPAPI_SECRETS.md`, "Order" and O4 | S; import M | not seen | after | BXSRV-43 |
| OS-114 | Hardening of accounts, services and sessions, and protected processes | The parts in `STOCK_CHANGES.md` | The session that owns the system tier keeps the list | M each | not seen by a user | after, before the first public release where it matters | B238 |
| OS-115 | COM: strings that come back from a function described only by a type library | Strings that go in | `TYPELIB_LPWSTR_OUT_PLAN.md` | M | no program known | on need | |
| OS-116 | Some thirty functions answer "not implemented" and nobody has asked for them yet: among them the console's session number for services, calendars other than the Gregorian, picture codec details, 3D parts of D3D11, private graphics interfaces for 32-bit programs | | `STOCK_CHANGES.md`, at each module | S each | hardly ever | on need | BNPAD-40 |
| OS-164 | An error that nobody handles in a C# or C++/CX application is told to nobody: the application goes on, perhaps in a state that its author never expected. Before, it ended with the wrong error (BXAML-148) | The error itself, with its text; `RoReportUnhandledError` writes it to the log | `CoreApplication.UnhandledErrorDetected`, from it `Application.UnhandledException`, and the end of the program when nobody handles the error, as on Windows | M | packaged applications with a fault, sometimes | after 1277, soon | Wine `claude/restricted-error-info` |

## 7. The Wayland session (a preview)

Faults and gaps that only Wayland has do not hold the milestone (owner, 2026-12-22).

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-117 | A second monitor stays black, and Display Properties refuses to change anything when there are two | One monitor; the taskbar and windows know both | `WAYLAND_DEFAULT.md`, the table; the desktop over all monitors, then the saved arrangement (`DISPLAY.md`) | L | everyone with two monitors, always | after | BINT-65 (b) |
| OS-119 | At 125 or 150 % windows grow, but not what is in them | The parts, behind a switch | See "Scaling under Wayland" in section 9 | M to L | laptops with a sharp screen, always | after | B234, BGFX-2, BINT-106 |
| OS-120 | Blur, Mica and acrylic are off, also with a graphics card | The second compositor, which can do it, is installed | `WAYLAND_BLUR.md`: set the default when B150 is settled; fall back when it ends | S | with Aero or Fluent, always | after | B150 |
| OS-121 | **In work.** The screen behind the administrator's prompt is not dimmed | It is on X11 | One request of the shell to the compositor | M | administrators, each prompt | after | BINT-103; `claude/consent-exclusive-r2` |
| OS-122 | A program that runs as administrator has a second frame | Ordinary programs have one | `WAYLAND_ONE_WINDOW_DESIGN.md`, "Which programs still get two windows" | S to M | administrators, sometimes | after | BINT-44 |
| OS-123 | Global hotkeys of applications do not work | The shell's own keys | `WAYLAND_DEFAULT.md`: the portal for global shortcuts | M | users of such programs, daily | after | |
| OS-124 | Standby, monitor off and the keyboard aids can be set but do nothing | The compositor has the protocols | `CONTROL_PANEL.md`, "Power schemes": a client in `wexhost` | M | laptops, daily | after | |
| OS-125 | Windows programs that photograph the screen see only Windows programs | The compositor can deliver the picture | `WAYLAND_PLAN.md` (screen capture) | L | sometimes | after | |
| OS-126 | Menus of Edge and Notepad are composed on the processor | A faster way, behind a switch | See "Layers under Wayland" in section 9 | M to L | slow PCs | after | |
| OS-127 | While a window is resized its content lags behind | | `ROADMAP.md`, "DWM graphics follow-ups": measure first | S, then M | sometimes | after | |
| OS-128 | Programs get an unusual number for the keyboard layout | Right on X11 | As on X11 | S | seldom | after | BINT-91 |

## 8. Tests and maintenance

Nobody but the developers meets these.

| ID | What is missing | What exists | Next step | Size | Who meets it, how often | Belongs to | Rows, branches |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OS-129 | The nightly run of all tests is a rule without a timer | The run itself | `TOOLING.md`, "Which checks when" | S | the Orchestrator, daily | at once, helps every batch | |
| OS-130 | A queue of ready builds for each commit; a comparison of single failing test lines | Counts of failures | `TOOLING.md`, "not yet" and "not done yet" | S each | the Orchestrator, each batch | at once, helps every batch | |
| OS-131 | Checks owed by hand: Steam's tray icon when signed in, previews at 125 and 150 % and across monitors, Display Properties under Wayland | | `TRAY_SNI.md`, `DWM_P5_WAYLAND.md`, `DISPLAY.md` | S each | before the milestone | milestone, with the real PC | |
| OS-132 | Checks without a run: Safe Mode of a standard user, a domain's policy over a local one, the acceptance scripts S2 to S4 that wait for the broker (some may be out of date) | | `SAFE_MODE_ELEVATED_DESKTOP.md`, `GPO_LAB.md` "Next", `ELEVATION_CALLERS_WORKORDER.md` | S to M | each release | after | |
| OS-133 | XamlShim: memory given to a program is not freed; a release cannot be repeated bit by bit | | `uwp/REVIEW_2026-12-21.md` | L; S | long-running applications | after | |
| OS-134 | Clearing up: the rest of the compositor review, log channels from the search for the Edge faults, `wexdev` (finish or remove), the test harness as a project of its own | | `COMPOSITOR_REVIEW.md`, `STOCK_CHANGES.md`, `TOOLING_GAPS.md`, `APP_TEST_HARNESS.md` | S to M each | developers | after | |
| OS-152 | On monitors of different scales a program's menus have the size of the main scale on every monitor. Font, metrics and distances would have to follow the menu's monitor together, and the font is made once in a process | | `STOCK_CHANGES.md`, "win32u: bitmaps in menus" (B402) | M | who has two such monitors | after | |

## 9. Built but switched off

These are finished enough to be tried and are off in a shipped image. For each: what is missing before it can be on, and the decision.

### The look of Aero and Fluent (`Composition` and the switches with it; OS-40)

- **On with the theme** (`claude/theme-effects`, for review): Aero and Fluent turn the switches on; Luna, Classic and high contrast turn them off, so the look of XP stays as it is and has
  no new risk (`DWM_PLAN.md` 4.2). The box "Use desktop effects" in Display Properties turns them off for a slow PC.
- **Decided: yes**, the theme turns them on, as on Windows. Accounts that have one of the two already get the effects with the update.
- **Not caught:** a render node that draws in software makes a Wayland session slow; the check for a slow computer is in the X11 compositor only.
- **Missing:** the taskbar's look (OS-41). Numbers on a real graphics card (OS-50).

### Live previews in the taskbar and Alt+Tab (`TaskbarThumbnails`, `AltTabThumbnails`, `TaskbarPeek`)

- **On together with Aero and Fluent** (`claude/theme-effects`, for review), as `DWM_PLAN.md` 4.1 meant it. Known fault: BINT-71 (a white block in the picture of a minimized window
  with Aero).

### Packaged applications (`UwpCompatibility`; OS-59)

- **Missing:** the first applications of `uwp/APP_SELECTION.md` run on a shipped image, not only in the lab.
- **Decided (2026-12-26):** on by default, now that the Start menu entries are there (batch 1276), once Calculator and one or two others have passed on that image. The switch only stands before
  packaged applications; nothing changes for other programs (`uwp/README.md`, 6). "Out of the box" (point 14) is not possible without it.

### Standard users and an administrator's password (`EnableStandardUserElevation`; OS-21)

- **Missing:** steps 2 to 5 of `E1_PRODUCTION_PLAN.md`: one build switch for the product, the password check as an installed service, an image to try it on, then the
  open points and the review. Two of its limits show to users: one request at a time on the whole computer, and the two stricter prompt policies for administrators are refused (B90).
- **Decided (owner, 2026-12-26, as recommended; the plan, "The owner's answers"):** the local password first; the same lockout as for logging on, 10 attempts and 10 minutes
  by default; every attempt in the Security log, never the password; everyone in `sudo`, the built-in Administrator only when it is switched on. It stays off until the
  final review is done, it has passed on an installed computer and the owner has tried it.
- **Next:** steps 2 to 4 of the plan; none of them waits for a decision. Then, before the final review, the password dialog in the Wayland session under
  BINT-103's hold, from a lab build (`scripts/lab/r8-lab-build.sh`), with a GTK window in front before it: typing and Tab in its fields, a wrong password and a
  second try, Cancel, its 120 seconds ending by themselves, the keyboard after each of these, windows started meanwhile, pictures of the screen; with it BINT-117
  (on-screen keyboards cannot type there).

### Signing in with a Microsoft account (the token broker's `Broker`; OS-64)

- **Missing:** one real sign-in by the owner (step 5 of `WAM_BROKER_PLAN.md`), which nobody else can do; signing out; hardening of the broker,
  for which the protected data of each user (batch 1273) can be used.
- **Decision:** when the owner signs in on a lab machine.
- **Recommended:** the hardening first, then the sign-in, then on by default. Until then it stays off.

### Scaling under Wayland (`WINE_EXPERIMENTAL=waylanddpi`; OS-119)

- **Missing:** the rare faults B234 and BGFX-2, monitors of different scale (BINT-106), then taking out the old way (`WAYLAND_PER_MONITOR_DPI.md`, step 4).
- **Decision:** none now. **Recommended:** make it the default of the Wayland session, now that the frames are in (batch 1276); X11 is not touched.

### Layers under Wayland (`WINE_EXPERIMENTAL=dcomplayers`; OS-126)

- **Missing:** a count of what real programs use, and a test of one surface in two windows (`DCOMP_SURFACE_FRAMES.md`, "Order of work").
- **Decision:** none now. **Recommended:** leave it off until after the milestone; it saves time on the processor and changes no picture.
