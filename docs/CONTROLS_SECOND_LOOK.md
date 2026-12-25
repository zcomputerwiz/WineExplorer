<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Controls second look

Source-only recheck of `docs/DEAD_CONTROLS.md`, based on the `ext/controls-second-look`
branch from `claude/milestone-m1`. This is an in-progress audit, not runtime acceptance:
no build or VM/UI run is part of this work order. Wine submodules are uninitialized,
so shell behavior implemented in upstream Wine cannot be confirmed here.

## Findings 1-28: shell menus and Start Menu settings

| # | Recheck | Current source evidence |
|---:|---|---|
| 1 | Fixed | `desktop_view.c` dispatches `IDM_ARRANGE_NAME` to `arrange_items(ARRANGE_NAME)`, then arranges and saves item positions. |
| 2 | Fixed | `IDM_ARRANGE_SIZE` uses file metadata to sort, arranges, and saves positions. |
| 3 | Fixed | `IDM_ARRANGE_TYPE` obtains shell type names, sorts, arranges, and saves positions. |
| 4 | Fixed | `IDM_ARRANGE_MODIFIED` sorts by file modification time, arranges, and saves positions. |
| 5 | Fixed | Paste menu state is derived from available shell clipboard formats; `IDM_PASTE` is handled. |
| 6 | Fixed | Paste Shortcut shares the clipboard availability check and has its own handled command. |
| 7 | Unresolved outside this tree | The desktop command still invokes the `appwiz.cpl` shortcut wizard. The Wine submodule is uninitialized, so its export/argument behavior cannot be checked. |
| 8 | Unresolved outside this tree | Recycle Bin Properties still delegates to Wine `shell32`; its implementation is unavailable in this worktree. |
| 9 | Fixed | The taskbar notification-customization command calls `notifyprops_show()` directly. |
| 10 | Fixed | Task-window enumeration now uses `EnumWindows` and `taskband_is_task_window`; the menu's enabled state uses that enumeration. |
| 11 | Fixed | Horizontal tiling uses the enumerated windows and the taskbar command handler. |
| 12 | Fixed | Vertical tiling uses the enumerated windows and the taskbar command handler. |
| 13 | Fixed | Arrange/minimize operations save window placements; Undo restores live windows after checking their handles and process IDs. |
| 14 | Grayed | Help and Support is marked unavailable and the command dispatcher refuses it. |
| 15 | Grayed | The XP Start Panel Help and Support item uses the same unavailable-command gate. |
| 16 | Grayed | Program Access and Defaults is now marked unavailable; it no longer launches the nonexistent `appwiz.cpl,,3` page. |
| 17 | Grayed | The XP Start Panel uses the same unavailable-command gate for Program Access and Defaults. |
| 18 | Grayed | Windows Update is marked unavailable; no missing `wupdmgr.exe` launch is attempted. |
| 19 | Grayed | Windows Catalog is marked unavailable rather than opening its obsolete URL. |
| 20 | Grayed | Search for Computers is marked unavailable; file search remains a separate command. |
| 21 | Cannot verify downstream | Printers and Faxes is dispatched to Wine `shell32`'s `CSIDL_PRINTERS` folder. Its enumeration behavior needs the initialized Wine source/runtime. |
| 22 | Cannot verify downstream | The XP Start Panel Printers and Faxes item uses the same `CSIDL_PRINTERS` dispatch. |
| 23 | Cannot verify downstream | My Network Places is dispatched to Wine `shell32`'s network folder; the Wine implementation is unavailable here. |
| 24 | Fixed | The Internet client combo enumerates registered clients, reads the default, and saves a changed selection. It is disabled when there is no choice. |
| 25 | Fixed | The Mail client combo has the same enumerate/default/save behavior as the Internet combo. |
| 26 | Fixed | The saved hover-open setting is read by the Start Menu view and controls the submenu hover timer. |
| 27 | Grayed, feature absent | Newly installed program highlighting is explicitly disabled in the Advanced page because shortcut tracking/highlighting is not implemented. The page does not explain this disabled state in visible text. |
| 28 | Fixed | Clear removes Recent `.lnk` files, the Start program list, Run MRU, and TypedURLs. |

## Additional source findings

- `wexbrowse/browser_ui.c`: the Go command could inspect an uninitialized address buffer
  when the combo edit control was unavailable. The buffer is now zero-initialized.

## Visual/runtime follow-up

- Visually check the newly disabled Start Menu “Highlight newly installed programs”
  option and confirm the page remains understandable without a reason label.
- Check the customized Start Menu's client combos with zero, one, and multiple registered
  browser/mail clients.
- Runtime-check the arrange, paste, window tiling/undo, and hover-open flows. Source
  handlers are present, but source inspection cannot confirm their pixel/interaction
  behavior.

## Findings 29-53: power tray and Volume Control

| # | Recheck | Current source evidence |
|---:|---|---|
| 29 | Fixed | The power tray opens `powercfg.cpl,,1`; the menu grays Power Meter when no battery is present. |
| 30 | Fixed | Power schemes are loaded from the power policy store; selecting one sets the active scheme and calls `powerpolicy_apply()`. |
| 31 | Fixed | Same scheme selection path as #30. |
| 32 | Fixed | Same scheme selection path as #30. |
| 33 | Fixed | Same scheme selection path as #30. |
| 34 | Fixed | Same scheme selection path as #30. |
| 35 | Fixed | Same scheme selection path as #30. |
| 36 | Fixed | `sndvol32` reads the default playback device through `WexAudioList`; its dynamic strip applies volume, balance, and mute through `WexAudioSet*`. |
| 37 | Fixed | The Wave strip represents all current program streams and applies changes through the stream backend. |
| 38 | Fixed | Same all-stream Wave control as #37. |
| 39 | Fixed | Same all-stream Wave control as #37. |
| 40 | Fixed | Recording mode enumerates real recording devices; each strip handles volume and the Select/default-device action. |
| 41 | Fixed | Same per-device recording controls as #40. |
| 42 | Fixed | Same per-device recording controls as #40. |
| 43 | Not applicable, absent | The Linux mixer has no software-synth control strip. |
| 44 | Not applicable, absent | Same as #43. |
| 45 | Not applicable, absent | Same as #43. |
| 46 | Not applicable, absent | No analog CD playback strip is exposed by the host audio backend. |
| 47 | Not applicable, absent | Same as #46. |
| 48 | Not applicable, absent | Same as #46. |
| 49 | Fixed to available host devices | Recording mode enumerates host capture devices, including line-in devices when the backend reports them; it does not offer a legacy analog playback mixer strip. |
| 50 | Fixed to available host devices | Same as #49. |
| 51 | Fixed to available host devices | Same as #49. |
| 52 | Grayed | Advanced Controls is marked `GRAYED` in the menu resource. |
| 53 | Grayed | Help Topics is marked `GRAYED` in the menu resource. |

## Findings 54-87: Display, Mouse, and Sounds

| # | Recheck | Current source evidence |
|---:|---|---|
| 54 | Fixed | Themes page handles Save As and exports the selected/current theme. |
| 55 | Fixed | Themes page handles Delete and disables it for non-deletable/current built-in themes. |
| 56 | Fixed | Appearance page handles Effects and opens its property dialog. |
| 57 | Fixed | Appearance page handles Advanced Appearance. |
| 58 | Grayed | Adapter/monitor Advanced is disabled in the resource; those controls are owned by the host display system. |
| 59 | Fixed | Customize Desktop persists the My Documents visibility selection. |
| 60 | Fixed | Customize Desktop persists the My Computer visibility selection. |
| 61 | Fixed | Customize Desktop persists the My Network Places visibility selection. |
| 62 | XP parity correction | The checkbox is Internet Explorer, not Recycle Bin, matching XP; its visibility is persisted. |
| 63 | Fixed | Change Icon is handled and opens the icon selection flow. |
| 64 | Fixed | Restore Default is handled for the selected desktop icon. |
| 65 | Fixed | OK persists desktop icon visibility and closes the dialog. |
| 66 | Fixed | Cursor schemes are enumerated and selection loads their cursor paths; Apply persists the active cursor settings. |
| 67 | Fixed | Save As opens the scheme-name dialog and writes a user cursor scheme. |
| 68 | Fixed | Delete removes a selected user cursor scheme and is disabled for built-ins. |
| 69 | Fixed | The cursor scheme save dialog has a modal procedure that handles its buttons and save validation. |
| 70 | Fixed | Cancel closes the same modal save dialog without saving. |
| 71 | Fixed | Use Default updates the selected cursor entry; Apply persists it and reloads system cursors. |
| 72 | Fixed | Browse updates the selected cursor entry; Apply persists it and reloads system cursors. |
| 73 | Grayed | Hide pointer while typing is disabled in the resource because it needs a global display-server hook. |
| 74 | Grayed | Pointer location sonar is disabled in the resource because it needs a global hook/overlay. |
| 75 | Fixed | The volume tray reads the `Applets\\SysTray\\Services` flag; the Sounds page updates it and notifies the tray. |
| 76 | Disabled; explanation not visible | Speaker setup is disabled because the host audio server owns channel layout. The reason is only a source comment, not explanatory text in the page. |
| 77 | Fixed | Sound schemes are enumerated and selection loads their event sounds. |
| 78 | Fixed | Save As writes a user sound scheme. |
| 79 | Fixed | Delete removes a user sound scheme and selects the default scheme. |
| 80 | Fixed, Apply failure now reported | Browse updates the selected event, and Apply writes its sound path. A failed registry write now keeps the page dirty, reports an error, and blocks Apply/OK. |
| 81 | Disabled; possible missing integration | Playback device selection is hard-disabled. `WexAudioList` and `WexAudioSetDefault` exist, but `mmsys.cpl` does not import/use them; the resource comment saying there is no helper is stale. |
| 82 | Disabled; possible missing integration | Recording device selection is hard-disabled despite the same available enumeration/default-selection APIs. |
| 83 | Grayed | MIDI default-device selection is disabled; WineExplorer has no MIDI mapper backend. |
| 84 | Grayed | Playback Advanced is disabled because DirectSound hardware/SRC settings do not apply to the host PipeWire/Wine path. |
| 85 | Grayed | Recording Advanced is disabled for the same host audio limitation. |
| 86 | Grayed | MIDI Volume is disabled; a separate MIDI volume control is not provided by this host path. |
| 87 | Grayed | MIDI About is disabled; a separate MIDI driver dialog is not provided by this host path. |

## Findings 88-109: Power and Network Connections

| # | Recheck | Current source evidence |
|---:|---|---|
| 88 | Fixed | Selecting a power scheme updates the active policy and sends a power notification; the tray applies monitor, standby/hibernate, and profile settings. |
| 89 | Fixed | Save As writes a user power scheme. |
| 90 | Fixed | Delete removes a user power scheme and updates the active selection. |
| 91 | Fixed/conditional | Monitor timeout is applied through the host monitor-timeout API when supported. |
| 92 | Fixed/conditional | Battery monitor timeout is applied when a battery is present. |
| 93 | Grayed | Disk timeout is disabled; Linux/system disk policy owns it. |
| 94 | Grayed | Battery disk timeout is disabled for the same reason. |
| 95 | Fixed/conditional | Standby timeout is applied through logind when available. |
| 96 | Fixed/conditional | Battery standby timeout is applied when available. |
| 97 | Fixed/conditional | Hibernation timeout is applied only when the host reports hibernation capability. |
| 98 | Fixed/conditional | Battery hibernation timeout follows the same capability check. |
| 99 | Fixed | The tray icon preference is stored in the power policy and read by the power tray. |
| 100 | Fixed/conditional | Resume password setting is shown only when session locking is available; the active policy locks before sleep. |
| 101 | Grayed with explanation | Power-button action is read from logind and shown disabled; the page explains that the system administrator controls it in `logind.conf`. |
| 102 | Grayed with explanation | Lid action is read-only; it is hidden when no lid exists, with the same administrator-setting explanation otherwise. |
| 103 | Grayed with explanation | Hibernation capability is shown in a disabled checkbox with explanatory text about host swap/capability. |
| 104 | Fixed | Limited-connectivity notification preference is persisted per connection and consumed by the NetworkManager-backed tray warning. |
| 105 | Grayed, reason not in page | Configure is disabled because Linux owns NIC drivers; the explanation is currently a source comment. |
| 106 | Fixed | IPv4/IPv6 component checkboxes persist the disabled state through NetworkManager; host-managed file sharing is displayed without a mutable checkbox. |
| 107 | Grayed, reason not in page | Install is disabled because clients/services/protocols come from distro packages; explanation is currently a source comment. |
| 108 | Grayed, reason not in page | Uninstall is disabled for the same package-management reason. |
| 109 | Fixed | Properties opens IPv4/IPv6 dialogs; address validation and settings are written through NetworkManager. |

## Findings 110-127: System, Built-in Applications, Compatibility, and Device Manager

| # | Recheck | Current source evidence |
|---:|---|---|
| 110 | Fixed | Performance page handles “Let Windows choose,” applies its effect defaults, and stores `VisualFXSetting`. |
| 111 | Fixed | Custom mode is selected when checklist state changes; Apply persists the chosen mode. |
| 112 | Fixed/conditional | The performance checklist reads and applies the supported SPI/shell/style settings; unsupported animation is omitted rather than presented as working. |
| 113 | Grayed | Hardware Profiles is disabled because Linux/udev owns device profiles. |
| 114 | Grayed | User Profiles settings are disabled; Wine user profiles are automatic. |
| 115 | Grayed | Calculator Help Topics is disabled by `DISABLE_HTMLHELP_SUPPORT` in its Makefile. |
| 116 | Grayed | Same disabled Help Topics command in the second calculator menu. |
| 117 | Grayed | Same disabled Help Topics command in the third calculator menu. |
| 118 | Grayed | Calculator Quick Help is also excluded when HTML Help support is disabled. |
| 119 | Fixed | Media Player Skip Backward calls `SkipBackward()`, which seeks through MCI. |
| 120 | Fixed | Skip Forward calls `SkipForward()`, which seeks through MCI. |
| 121 | Fixed/conditional | Eject calls `EjectMedia()`; the toolbar enables it only when the device reports eject capability. |
| 122 | Grayed | 256-color compatibility option is disabled in the resource. |
| 123 | Grayed | 640x480 compatibility option is disabled in the resource. |
| 124 | Grayed | Disable visual themes compatibility option is disabled in the resource. |
| 125 | Grayed | Run as administrator compatibility option is disabled in the resource. |
| 126 | Grayed | Computer Management's Resources by Connection menu item is explicitly appended with `MF_GRAYED`. |
| 127 | Grayed | Device Manager's Resources by Connection menu item is marked `GRAYED` in its menu resource. |

## Findings 128-136: Setup (read-only review)

Setup sources are excluded from edits by the work order. Their current source behavior is recorded here without changes:

| # | Recheck | Current source evidence |
|---:|---|---|
| 128 | Still a stub; not changed | Customize locale displays a message deferring configuration to post-install Control Panel. |
| 129 | Still a stub; not changed | Customize keyboard layout displays the same deferral; setup continues to use its default layout. |
| 130 | Still not imported | Owner name is written to setup state under `/etc/wineexplorer`; `sysdm.cpl` reads the RegisteredOwner registry value. |
| 131 | Still not imported | Organization is written to setup state but is not imported to the RegisteredOrganization registry value. |
| 132 | Still questionable; not changed | The Setup date/time handler calls `SetLocalTime` and ignores its result rather than using the privileged timedate service API. |
| 133 | Still questionable; not changed | The time picker follows the same `SetLocalTime` path and ignores its result. |
| 134 | Custom networking disabled | The Custom choice is `WS_DISABLED`; no custom networking page is implemented. |
| 135 | Typical networking only | The Typical choice is selected, but its backing `typical_net` state is not used to configure networking. |
| 136 | Still not consumed | Workgroup is written to `/etc/wineexplorer/workgroup`; no reader was found in the reviewed repository paths. |

## Additional code-side findings

- `mmsys.cpl`'s Sounds page previously cleared `g_snd_dirty` after `apply_sounds()` without
  checking registry write failures. It now reports a failed save and keeps the property
  sheet open; because registry values are written individually, a failed Apply can still
  leave earlier values persisted. No build or runtime verification has been performed.
- Paint has no dirty-state tracking or unsaved-changes prompt: New clears the canvas, Open
  replaces it, and Exit destroys the window without asking. Its Save command also ignores
  `save_bitmap()`'s return value, and `save_bitmap()` does not check the `WriteFile` results,
  so a failed/truncated write can appear successful. Evidence: `mspaint/main.c:143-183,
  614-650, 694`.
- The playback and recording default-device combos are hard-disabled even though
  `wexhost` exports `WexAudioList` and `WexAudioSetDefault`; the applet currently imports
  neither. Confirm the intended policy before implementing this host-device selection.
- The disabled DST checkbox is accompanied by an implementation comment but no visible
  explanation in the Time Zone page. The host's zone rules are always used.
- Internet Time has a live status page and a Change Settings dialog for synchronization,
  server selection, and Update now. Its controls are gated by host time-service support;
  verify the dialog's status and disabled states visually.
- The Network Connections Configure, Install, and Uninstall buttons are disabled with
  their rationale only in source comments, not user-facing page text.

## Visual/runtime follow-up

Source review cannot establish pixel layout, focus/keyboard behavior, or actual Wine/host
integration. Ask the visual/runtime reviewer to check:

- The Regional Options Date page after its height/vertical-layout change, especially the
  alternate-calendar explanation and the Short/Long date groups.
- The disabled Start Menu “Highlight newly installed programs” option and its missing
  explanation.
- Sound and Audio pages: speaker setup; playback/recording/MIDI device selectors; the
  distinction between disabled host-managed controls and active controls.
- Time Zone's disabled DST checkbox and Network Connection's disabled buttons.
- Internet Time status and Change Settings behavior with time synchronization unavailable,
  disabled, and enabled; Event Viewer properties on live logs versus saved log files.
- Windows XP menu placement, clipping, disabled styling, and taskbar arrange/undo behavior.
- Printer/My Network Places and Recycle Bin Properties, which dispatch into uninitialized
  Wine submodules and need runtime confirmation.

This audit document is still in progress. The new account/Event Viewer modules and several
other newly added modules have source notes below, but the complete dialog/menu pass for
previously clean modules remains incomplete; no build or VM test has been run.

## Additional module source pass

- **User Accounts (`nusrmgr.cpl`)**: the account pages dispatch their task buttons to
  handlers. The last-admin restriction has an adjacent explanation; Fast User Switching
  is disabled when the Welcome screen is off. Selection-dependent OK buttons are gated
  until a choice is made. See `nusrmgr.c:332-498, 960-1040`.
- **Event Viewer (`compmgmt/events.c`)**: event navigation, byte/word data views, copy,
  log properties, retention, clear, and column reorder commands have handlers. Properties
  for a saved log file are disabled because those settings belong to live logs. Live-log
  property Apply validates ranges and keeps the sheet open on validation or registry
  failures. See `events.c:915-1047, 1255-1275, 1437-1571, 1646-1701, 1868-1895`.
- **Computer Management (`compmgmt`)**: service Start/Stop/Pause/Resume, startup type,
  failure recovery, and user/group management have command handlers and report operation
  errors. A remote-computer target returns `ERROR_NOT_SUPPORTED` rather than connecting;
  this remains a feature gap. Evidence: `services.c:470-530, 660-740`,
  `users.c:600-674`, `compmgmt.c:734-744`.
- **Network Connections**: the notification checkbox is persisted; component selection
  gates Properties on a selected/enabled component, and the TCP property pages handle
  Apply. Host firewall/sharing features are hidden in the resource templates. Evidence:
  `net_props.c:127-142, 207-242, 271-320`, `net_tcpip.c:458-493, 618-626, 824-846`.
- **Time Zone**: automatic DST is informational and disabled while host zone rules apply.
  The current page has no visible explanation for the disabled checkbox; see
  `timezone.c:324-326`, `timedate.rc:60`.
- **Internet Time**: the status page reflects host timedate/time-sync service state;
  Change Settings gates synchronization, server, and Update now controls on service
  capability and current state. See `internettime.c:42-76, 96-113, 145-218`.
- **Search Companion**: file search and its command handlers are present. Network computer
  search is unavailable, and tape backup search is disabled; these are visual candidates
  because the tape-backup control has no adjacent user-facing explanation. Evidence:
  `wexsearch/search_companion.c:572, 1662-1673`.
- **Wireless Configuration**: Connect is disabled when no network is selected or the
  selected network cannot be joined; the adjacent status text explains why. Evidence:
  `wzcdlg/wlan_dialog.c:121-160`.
- **Logon UI / Windows Security**: the password input is disabled while LightDM checks
  credentials; Windows Security dispatches password, lock, logoff, shutdown, and Task
  Manager commands. Lock is disabled when the host cannot lock the session. Evidence:
  `logonui.c:696`, `msgina/security.c:252-330`.
- **Calculator and Media Player**: Help commands are disabled at build configuration;
  Media Player's three transport controls dispatch to MCI operations. Evidence:
  `calc/Makefile.in:4`, `calc/winmain.c:746,1202,1443`, `wmplayer/mplay32.c:866-951,1637-1654`.
- **Paint**: New/Open/Save/Save As/Undo/Clear/Exit/About commands are dispatched. The
  confirmed unsaved-changes and Save error-path issues above merit follow-up; no code change
  was made in Paint.
- **Group Policy Editor and Security Policy**: property pages gate unsupported settings,
  show applicability/support text, validate numeric values, and handle Apply. The exhaustive
  menu and per-dialog inventory is still pending.
- **OOBE**: no source edits were made. A complete dialog review remains pending under the
  work order's restricted-path rules.
