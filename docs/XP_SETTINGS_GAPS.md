# XP settings parity: what is missing and why

Survey of 2026-11-22 (read-only, from source and docs; nothing was built or run, and most file:line citations were not
re-opened by a second reader, so check one before relying on it). Goal of the project: XP's dialogs with XP's settings;
what cannot work on Wine/Linux is shown grayed, with a reason a user can read.

**State 2026-12-26: this is the picture of November.** Done since, whatever the tables say: Environment Variables, Internet Time, Performance's effects, Automatic Updates (sections 1
and 4); Themes Save As and Delete, Effects, Advanced Appearance, Customize Desktop (2); pointers and their schemes (5); sounds and their schemes (6); Power Options (7); Network
Connections (8); Folder Options (9); User Accounts, Windows Security, Event Viewer, Accessibility Options, Printers and Faxes (10 and 11). What cannot work is gray. **What is
still open, with sizes, is in `OPEN_STEPS.md`** (sections 1 and 2); this survey keeps the details.

Classes used below:

- **A** works.
- **B** grayed or left out because it does not apply to Wine/Linux. "stated" means the code or docs give the reason;
  "unstated" means the reason is only inferred here and should be written down (a tooltip, a comment, this table).
- **C** not implemented yet, but could be.
- **D** stub: the control exists but does nothing, or is grayed with no reason.

Paths are relative to `src/dlls` unless they start with `wine/`.

## Summary

- Most missing settings are **C or D, not B**. The grays that are genuinely "not applicable" are few and mostly stated.
- Several dialogs that `docs/CONTROL_PANEL.md` and `docs/ROADMAP.md` (Phases 8 to 11) call done are not: System
  (4 of XP's 7 tabs), Display (no Screen Saver tab, no Effects/Advanced), Mouse (scheme not applied), Sounds (event list
  not saved), Power Options (timeouts not saved), Network Connections (no folder, no TCP/IP editing).
- Silent grays break the project rule ("gray out what does not apply"): each needs either an implementation or a stated
  reason. The list is in "Silent grays" at the end.
- Policy: `mmsys.cpl` shells out to `wpctl`/`pactl`/`amixer` (against "prefer D-Bus over spawning tools"); `stobject`
  already uses mmdevapi. The roadmap says "authentic Server 2003 assets" were extracted; check that against the
  proprietary-material rule (`docs/ASSETS.md`).

## 1. System Properties (`sysdm.cpl`, 4 tabs; XP has 7)

| XP item | Here | Class |
|---|---|---|
| General | Wine version, owner, organisation, product ID, CPU, RAM | A. `sysdm.rc:54` still says "Service Pack 2 (Gamescope)"; `:342` hard-codes "Administrator" |
| Computer Name, Change (domain, workgroup rename) | works through polkit and wexhost, join/leave/rename with the join engine | A |
| Change: workgroup edit, DNS suffix | read-only / disabled | B stated (`compname.c:324,367`, `netid.c:12-16`: Samba's setting) |
| Hardware: Device Manager | opens `devmgmt.msc`; Update, Disable, Uninstall grayed | A, B stated (kernel owns drivers) |
| Hardware: Hardware Profiles | message box claiming "managed by the display manager" | D (the claim is untrue; gray it with a reason) |
| Hardware: Driver Signing, Add Hardware Wizard | absent | B unstated (no driver signing; Linux finds hardware) |
| Advanced: Performance Settings | Visual Effects tab only; OK applies 2 of 9 effects; "Let Windows choose" does nothing | D; the 7 others are C (SPI_* calls and registry values) |
| Performance: Advanced tab (scheduling, memory, virtual memory), Data Execution Prevention | absent | B unstated (Linux owns swap, scheduling, NX); a read-only page with grayed controls would match XP |
| Advanced: User Profiles | message box | D, C feasible (profile storage in `docs/E1_S12_PROFILE_STORAGE.md`) |
| Advanced: Startup and Recovery | boot timeout, recovery, auto restart via `org.wineexplorer.Boot1`; dump/event controls grayed | A, B stated (no kdump; the journal logs) |
| Advanced: Environment Variables | lists User and System variables; New/Edit/Delete/OK have no handlers | D; easy C (write the registry, broadcast `WM_SETTINGCHANGE`) |
| Advanced: Error Reporting | absent | B unstated (no WER) |
| System Restore | absent | C (a ROADMAP idea: snapshot before elevated installers) |
| Automatic Updates | absent | B stated for the applet (`CONTROL_PANEL.md:23`), not for the tab; a wexhost apt toggle is C |
| Remote (Assistance, Desktop) | absent | B plausible (no RDP server here), unstated; Remote Desktop could be C via xrdp |

## 2. Display Properties (`desk.cpl`; XP has 5 tabs)

Ours: Themes, Desktop, Appearance, Settings, plus Wine's leftover "Virtual Desktop" tab (XP has none).

| XP item | Here | Class |
|---|---|---|
| Themes: list, preview, open `.theme` | works | A |
| Themes: Save As, Delete | no handlers (`desk.rc:47-48`); roadmap claims them | D; C (the engine already writes `WineExplorer Custom.theme`) |
| Desktop: picture, Browse, Position, Color | works (bmp, jpg, png only) | A |
| Desktop: Active Desktop, HTML wallpaper | absent | B unstated |
| Customize Desktop: icon checkboxes | always checked, not saved | D |
| Customize Desktop: Change Icon, Restore Default | no handlers | D |
| Customize Desktop: opening it | loads its template from `GetModuleHandleW(NULL)` (`desktop_page.c:215`), so likely fails when `desk.cpl` runs under `control.exe` or `rundll32` | D, probable bug |
| Customize Desktop: General tab | absent | C |
| Customize Desktop: Web tab, Desktop Cleanup | absent | B unstated (no Active Desktop) |
| **Screen Saver tab** (list, Settings, Preview, wait, Power) | absent, no doc mentions it | C (idle timer in the shell, `.scr` runner, `SPI_SETSCREENSAVE*`; Power could open `powercfg.cpl`) |
| Appearance: style, colour scheme, font size | works | A |
| Appearance: Effects..., Advanced... (item colours and fonts) | no handlers | D; C |
| Settings: resolution slider with keep/revert | works (wexhost, XRandR) | A |
| Settings: Color quality | disabled, one entry; roadmap claims 16/32 bit | D (B probable, the compositor decides; unstated) |
| Settings: Advanced (Adapter, Monitor, Troubleshoot, Color Management) | button disabled | D. Adapter and Monitor refresh rate are C (`host_modes` carries rates); Troubleshoot is B; Color Management is C (ICC) |
| Settings: monitor list, Identify | one "Display:" label | unverified (roadmap claims multi-monitor) |

## 3. Taskbar and Start Menu (`wexshell`)

The most complete of the dialogs.

| XP item | Here | Class |
|---|---|---|
| Taskbar tab (lock, auto-hide, on top, group, Quick Launch, clock, hide inactive, Customize) | wired | A |
| Notification area Customize (per-icon behaviour, Restore Defaults) | wired; the "Past Items" list is not done | A, C |
| Start Menu tab (Start menu or Classic, two Customize) | wired; extra Skin tab is ours | A |
| Customize Start Menu: General | wired; Internet and E-mail combos hold one fixed entry | A, C (default-browser list) |
| Customize Start Menu: Advanced | tree wired; about 12 items shown `disabled` ("offered like on Windows but not available here", `startprops.c:50`): Display as a menu (5 folders), drag and drop, Favorites menu, Scroll Programs, System Administrative Tools | grays without a per-item reason. Cascading menus and Scroll Programs are C; Favorites is B (no IE) |
| Customize Classic Start Menu | all 11 tree options disabled; Remove and Sort grayed ("the menu always lists folders sorted") | D/C; Sort B stated |
| Language bar toolbar | absent | B unstated (no TSF) |

## 4. Date and Time, Regional and Language

| XP item | Here | Class |
|---|---|---|
| Date and Time, Time Zone | works through timedated and polkit; the calendar is a month calendar control, not XP's month and year drop-downs | A |
| Time Zone: adjust for daylight saving | disabled, informational ("the host's zone rules always apply") | B stated |
| **Internet Time tab** | absent; wexhost already has `WexTimedateGet` (ntp_enabled, can_ntp, ntp_synchronized) and `WexTimedateSetNtp` | C, the cheapest item in this survey |
| Regional Options, Customize (Numbers, Currency, Time, Date, Sorting) | works (ReactOS port, registry overrides) | A |
| Languages: Details (text services, language bar) | disabled | B stated in code ("keyboard layouts come from the system"); `CONTROL_PANEL.md:39` says "future work": the two disagree |
| Languages: complex-script and East Asian file install | disabled | B stated (fonts come from the system) |
| Advanced: non-Unicode language, code pages, default profile | page for admins; all three disabled | B plausible, unstated |

## 5. Mouse and Keyboard (`main.cpl`)

No class B items: every gap could be done.

| XP item | Here | Class |
|---|---|---|
| Buttons (swap, double-click speed and test, ClickLock) | works | A |
| Pointers: scheme list, Save As, Delete | scheme only marks "changed" (`mouse_pointers.c:237`); no handlers for Save/Delete | D |
| Pointers: Browse, Use Default | change an in-memory icon, nothing written to `HKCU\Control Panel\Cursors` | D (the user32 loader already reads that key) |
| Pointers: Apply | `SPI_SETCURSORS` returns TRUE without doing anything (`wine/dlls/win32u/sysparams.c:6797`) | D/C |
| Pointer Options: speed, precision, snap-to, trails | stored | A (host effect unverified) |
| Pointer Options: hide while typing | stored; user32's and common controls' edit controls do it | A |
| Pointer Options: show location on Ctrl | stored; the shell draws the rings (`pointer_rings.c`) | A |
| Wheel | works; always shown (XP shows it only with a wheel) | A |
| Keyboard Speed: delay, rate, blink | stored, not pushed to the host repeat rate; "None" blink maps to 1200 ms | A (stored) |
| Hardware: device list | reads `/proc/bus/input/devices`; status hard-coded "Working"; no Troubleshoot | A/D/C |

## 6. Sounds and Audio Devices (`mmsys.cpl`, `sndvol32`; XP has 5 tabs, ours 3)

| XP item | Here | Class |
|---|---|---|
| Volume: slider, mute, taskbar icon | works, but shells out to `wpctl`/`pactl`/`amixer` | A; policy issue |
| Volume: Speaker setup | combo filled, no handler | D (B possible: Wine takes the layout from the mix format) |
| Volume: Speaker Volume, Advanced | both just start `sndvol32` | D |
| Sounds: scheme, Save As, Delete | no handlers | D |
| Sounds: event list | hard-coded 21 rows, no apply; the real store `HKCU\AppEvents\Schemes` is read by `themeui/theme_engine.c` | D; C |
| Sounds: Browse, Play, Stop | works | A |
| Audio: device combos | list real winmm devices; the choice is never applied (`WexAudioSetDefault` in `wexhost` does it, 2026-12-23) | D |
| Audio: Advanced, MIDI Volume, About; "use only default devices" | dead or missing | D |
| Voice tab | absent (`wine/dlls/sapi` exists) | C |
| Hardware tab | absent | C |
| `sndvol32`: Volume Control, Wave, balance, Mute, `/t` tray mode | works (2026-12-23); Wave is all programs' streams together and gray while nothing plays | A |
| `sndvol32`: recording window (Options > Properties, `/r`), a strip with Select for each recording device | works (2026-12-23) | A |
| `sndvol32`: SW Synth, CD Player; tone controls (Advanced Controls), Help | no such controls on Linux: no strips, menu items gray | B stated |

## 7. Power Options (`powercfg.cpl`; XP has 6 tabs, ours 4)

| XP item | Here | Class |
|---|---|---|
| Power Schemes: scheme list, Save As, Delete | works, stored as on XP; the tray menu has the same list (2026-12-23) | A |
| Power Schemes: monitor, standby, hibernation | works on X11 (DPMS, logind); hibernation needs logind's yes and standby Never; gray on Wayland | A |
| Power Schemes: hard disks | gray: no service sets it for a user | B stated |
| Alarms tab | absent | C (UPower thresholds) |
| Power Meter | works, all batteries as one; the page is there only with a battery, as on XP | A |
| Advanced: taskbar icon, password on resume | works; the password needs LightDM (the session's lock) | A |
| Advanced: power button, lid | gray, showing logind's setting: it is the administrator's, for the whole computer | B stated |
| Hibernate | the box is gray and shows whether logind can hibernate; space figures real | B stated |
| APM tab | absent | B (XP shows it only on non-ACPI machines; unstated) |
| UPS tab | absent | C (UPower, NUT or apcupsd) |

## 8. Network Connections (`ncpa.cpl`, `netshell`, `wlanui`, `wzcdlg`)

| XP item | Here | Class |
|---|---|---|
| Network Connections folder | shell folder `{7007ACC7-3202-11D1-AAD2-00805FC1270E}` in `netshell.dll`, hosted by Explorer (`wexbrowse`) with Network Tasks pane, groups by type, tile sub-lines, column sorting, and context menu (Enable/Disable or Connect/Disconnect, View Available Wireless Networks, Status, Repair, Rename, Properties; Bridge/Create Shortcut/Delete grayed); `ncpa.cpl` launches it and hides itself from the Control Panel folder when `hwnd == NULL` | A |
| New Connection Wizard | `StartNCW` returns `E_NOTIMPL`; "Create a new connection" and "Set up a home or small office network" are grayed (NetworkManager's own tools create new VPN/bridge profiles) | B stated |
| LAN and wireless status: General, Support, Details | speed, duration, bytes/packets, activity icon, signal bars, View Wireless Networks, Properties, Disable/Disconnect, Repair, Details dialog with physical address, IP/mask, gateway, DHCP server and lease times, DNS, WINS, IPv6 | A |
| Properties: General (adapter, protocols, show icon, notify when limited) | `ShowIcon` and `NotifyLimited` stored per connection in HKCU and honored by `nettray.c` (with 10 s balloon delay when limited); TCP/IPv4 and IPv6 checkboxes toggle `disabled` method; Client for Microsoft Networks and File and Printer Sharing show Samba state without checkbox | A |
| Properties: Configure, Install, Uninstall | grayed (`WS_DISABLED`) with comments: Linux kernel owns NIC drivers, clients/services/protocols come from distribution packages | B stated |
| **TCP/IP properties** (IPv4 General & Advanced, IPv6) | IPv4 DHCP/static address/mask/gateway, DNS auto or two servers, Advanced (multiple addresses, gateways with metrics, DNS list and search suffixes with Up/Down; WINS and Options tabs grayed); IPv6 auto or manual address/prefix/gateway/DNS; validation (contiguous mask, class 1-223 != 127, host bits, gateway-outside-subnet warning); reads/writes NetworkManager `Update2`/`Reapply` and shows refusals plainly | A; WINS/Options B stated |
| Authentication tab (802.1X) | absent; `wzcdlg` disables Connect and explains that Enterprise (802.1X) and WEP cannot be joined from the quick-connect dialog | B stated / C |
| Wireless Networks tab | absent; wireless properties uses the connection Properties dialog and View Available Wireless Networks opens `wzcdlg` | C |
| Advanced tab (Firewall, ICS) | grayed (`WS_DISABLED`) with comments: nftables guards the host, ICS is a NetworkManager profile | B stated |
| Repair, Wi-Fi connect | Repair runs on a worker thread with progress dialog (re-activates connection to renew DHCP, calls `org.freedesktop.resolve1.Manager.FlushCaches` and honestly skips when absent); `wzcdlg` validates keys, clears key buffers, reports wrong key/timeout/etc. from `WexNetJoinWifi`, and deletes failed temporary profiles | A |
| Bridges | user-made bridges/bonds/VLANs/teams are listed, enabled/disabled, renamed, and configured; NetworkManager-generated/volatile/external bridges (`Flags & 0xe`) are hidden; creating new bridges is grayed | A; creation B stated |
| `wlanui` | `WlanUIEditProfile` runs `explorer /wlan`; 3 exports are stubs | D |

The Control Panel **Category View** ("Pick a category") is not implemented either; `wexbrowse` shows the folder in Icons view only.

## 9. Folder Options and Explorer

| XP item | Here | Class |
|---|---|---|
| **Folder Options** (General, View with Advanced list, File Types, Offline Files) | implemented in `wine/dlls/shell32/folder_options.c` (General, View, File Types; Offline Files omitted — no client-side caching), Tools > Folder Options enabled in `wexbrowse/browser_ui.c` (hidden under `NoFolderOptions`), Control Panel CLSID registered in `shell32.rgs`, `Options_RunDLL` 0/2/7. File Types New/Delete/Advanced and 10 Advanced tree options remain grayed (see below). | A (batch 1266); Offline Files B stated |
| Hidden files, system files, file extensions, single-click, tasks pane, new-window browsing, full path in title/address bar | wired via `SHGetSetSettings` (`shellord.c`), `enumidlist.c`, `shlview.c`, `ebrowser.c`, `comdlg32`, `wexbrowse`, `wexshell/desktop_view.c` with `WM_SETTINGCHANGE` broadcast | A (batch 1266) |
| View menu: Toolbars, Status Bar, Explorer Bar > Folders, views, Go To, Refresh | works | A |
| View menu: Arrange Icons By, Choose Details, Customize This Folder, Explorer Bar Search/Favorites/History | absent | C |
| Details columns | fixed five (`shell32/shfldr_fs.c:178-182`); no chooser, no Author/Title/dimensions | A, C |
| File, Edit, Favorites menus | works | A |
| Tools: Map/Disconnect Network Drive | absent | C (`WNetConnectionDialog` plus Samba) |
| Tools: Synchronize | absent | B (Offline Files) |
| Properties: General (file, folder) | works for read-only, hidden, archive, opens with; folder size and "Contains" show "(unknown)" (TODO, `shlview_cmenu.c:1002`); no Advanced button | A/C. Compress and Encrypt are B (no NTFS), Archive and Index C |
| Properties: Sharing | absent (the task pane shows "Share this folder" grayed) | B unstated; C via Samba usershares |
| Properties: Security, Summary, Customize | absent | C (Security needs a POSIX permission mapping; Summary is the OLE property set; Customize is `desktop.ini`) |
| Properties: Previous Versions | absent | B unstated (no VSS analogue) |
| Drive and My Computer Properties (General, Tools, Sharing, Quota) | missing; My Computer opens `sysdm.cpl` | C |
| Send To | works (Desktop, My Documents, `SendTo`); no Mail Recipient, Compressed Folder | A, C |
| Open With | works, hidden under the `NoFileAssociate` policy | A |
| **Recycle Bin Properties** | global page implemented in `wine/dlls/shell32/folder_options.c` (desktop icon via `SHObjectProperties` and Recycle Bin folder background menu; `Options_RunDLL 6` not bound because ReactOS uses `6` for Vista+ taskbar toolbars): `NukeOnDelete` and delete-confirmation (`SSF_NOCONFIRMRECYCLE`) wired in `shlfileop.c`; maximum size grayed (freedesktop Trash in `recyclebin.c` has no size limit). | A (batch 1266); max size B stated |
| New menu | Folder, Shortcut; no Briefcase, Compressed Folder | A, C |
| Task pane: Publish to the Web, E-mail, order prints | grayed ("not available on Wine") | B stated |

## 10. Start menu items, logon, accounts

| XP item | Here | Class |
|---|---|---|
| Start menu styles, pinned, most used, All Programs (plus "Linux Applications") | works; the Linux list is flat and capped at 512 | A, C |
| Run, Search Companion | works; Help, Internet search, Indexing grayed with stated reasons; "Computers and people" grayed with none | A, B stated, D |
| Help and Support | gray since batch 1275; no Help and Support Center | B, or our own pages |
| Windows Update, Windows Catalog | `wupdmgr.exe` exists (batch 1275) and waits for the update service; both items are gray in the classic Start menu | C, B |
| Log Off, Switch User, Turn Off Computer | works (logind, LightDM greeter); Stand By grayed when logind says no (B stated); Shift for Hibernate not wired (`WEX_POWER_HIBERNATE` exists) | A, C; Disconnect B |
| Welcome screen, classic Log On | works; no "N programs running", no password hint | A, C |
| Fast User Switching | works; turned off in User Accounts | A |
| **User Accounts** (`nusrmgr`) | `src/dlls/nusrmgr.cpl` (2026-12-23): create, name, password, picture, type, delete, Welcome screen and Fast User Switching (`docs/CONTROL_PANEL.md`); no password hint, no first password by a limited user himself, the built-in Administrator is not shown | A |
| Users and Passwords (`netplwiz`, `control userpasswords2`) | missing; automatic logon is set by Setup only | C (`docs/WINLOGON_AND_DWM.md` W6) |
| **Windows Security dialog** (Ctrl+Alt+Del in a session) | `src/dlls/msgina/security.c` (2026-12-23), with the classic logon; Task Manager with the Welcome screen; Change Password | A |

## 11. Administrative tools and other applets

| XP item | Here | Class |
|---|---|---|
| **Computer Management** (`compmgmt.msc`) | the console `src/dlls/compmgmt` (2026-11-24): the XP tree, Device Manager hosted as a node, the other nodes grayed with a reason; the desktop "Manage" item launches it | A (the shell), the snap-ins below |
| Snap-ins: Event Viewer, Shared Folders, Local Users and Groups, Services, Performance Logs, Disk Management, WMI Control | nodes of Computer Management, grayed with a reason until each exists (Services: probe of the service manager first; Local Users and Groups: Users and Groups nodes in compmgmt.dll through netapi32 and the accounts service, 2026-11-25, `docs/LOCAL_USERS_DESIGN.md`, `scripts/lab/compmgmt-users-test.sh`; Event Viewer: works, 2026-12-23, as a node and as `eventvwr.msc`, docs/EVENTLOG_DESIGN.md "L3 as built", `scripts/eventvwr-check.sh`; what programs write with `ReportEvent` does not reach the logs before its step L2) | C (the Wine tree has `wevtapi`, the services program; `NetUserAdd` and `NetLocalGroupAdd` are stubs); Disk Management B/C |
| Local Security Policy, Group Policy editor | works; not every XP node | A |
| Administrative Tools folder | absent in Control Panel (`devmgmt`, `gpedit`, `eventvwr` exist); the Start menu has the folder, with Event Viewer | C |
| Task Manager | stock Wine: Applications, Processes, Performance; no Networking, Users, Shut Down menu | A, C |
| Accessibility Options | `src/dlls/access.cpl` (batch 1275): high contrast and the four keyboard aids on X11 (`STOCK_CHANGES.md`) | A; the rest C |
| Game Controllers | stock Wine (`joy.cpl`) | A, not XP's tabs |
| Printers and Faxes | `shfldr_printers.c` lists the printers of CUPS and adds one through `printui` (batch 1275) | A |
| Fonts | no applet; the folder exists | C |
| Add or Remove Programs | stock Wine, named "Add/Remove Programs", one page | A, C (XP name and left band) |
| Internet Options | stock Wine, named "Internet Settings"; Privacy, Programs, Advanced absent | A, C |
| Scheduled Tasks | none (`taskschd`, `schtasks` exist in the tree) | C |
| My Network Places | stock stub with FIXMEs, only "Entire Network" | D, C (Samba or gvfs) |
| Windows Firewall, Security Center | left out ("not Windows' firewall or antivirus") | B stated |
| Add Hardware, Automatic Updates, Network Setup Wizard, Phone and Modem, Wireless Setup Wizard | left out | B stated |
| Scanners and Cameras | left out ("SANE later") | C |
| Speech | left out | C ("later, if Wine's SAPI speaks") |
| Paint | 9 tools, File/Edit/Help menus only | A, C |
| Accessories not present | Character Map, Magnifier, On-Screen Keyboard, Narrator, Sound Recorder, Disk Cleanup, Backup, Tour, Clipboard Viewer, games other than Minesweeper | C |
| Notepad, WordPad, Command Prompt, Regedit, Minesweeper, Calculator | present | A |

## Highest-value C items

(November's list. Of it are left: the Screen Saver tab, `netplwiz`, Scheduled Tasks, Fonts and the two names; `OPEN_STEPS.md` OS-11, OS-24, OS-27.)

1. Internet Time tab (backend exists), Environment Variables handlers, the Customize Desktop module-handle fix: three
   small items.
2. Network Connections folder and TCP/IP properties over NetworkManager; honest Repair and Connect results.
3. Persistence for Pointers, Sounds and Power Options (registry keys already read elsewhere); Power through wexhost.
4. Screen Saver tab; Appearance Effects and Advanced; Themes Save As and Delete.
5. Users and Passwords (`netplwiz`) with automatic logon. (User Accounts and Windows Security: done 2026-12-23.)
6. Computer Management with Services, Event Viewer and Local Users and Groups snap-ins.
7. Printers and Faxes over `EnumPrinters`; Scheduled Tasks folder; Fonts folder; XP names for Add or Remove Programs and
   Internet Options.

## Silent grays (give each a reason or an implementation)

Hardware Profiles (and its false message), Driver Signing, Error Reporting, Remote, Display Settings colour quality and
Advanced, the Start-menu "Display as a menu" items and the classic menu options, Regional Options Advanced controls,
the Network Advanced tab's reasons, the Sharing and Previous Versions pages of file Properties, "Computers and people"
in the Search Companion. (Folder Options and Recycle Bin Properties came with batch 1266; remaining grayed items inside them are File Types New/Delete/Advanced, Recycle Bin maximum size, and 10 Advanced tree checkboxes marked `Grayed=1` in `wine.inf.in`.)

## Documentation to correct

- `docs/CONTROL_PANEL.md`: the "done" rows for System, Display, Keyboard, Mouse, Network Connections, Power Options and
  Sounds; add per-control reasons.
- `docs/ROADMAP.md`: Phases 8 to 11 (Performance Visual Effects, colour depth, save/delete themes, multi-monitor,
  powercfg timeouts, the sound scheme, `ncpa.cpl`); several paths say `wine/dlls` where the code is in `src/dlls`.
- `docs/CONTROL_PANEL.md:39` and `languages.c`: "Languages details future work" against "keyboard layouts come from the
  system".
- `sysdm.rc:54` ("Service Pack 2 (Gamescope)"), `sysdm.rc:342`, `timedate.rc:49` (placeholder text).
- Dead resources in `main.cpl`: Printers, Fonts and Admin icons and strings.
