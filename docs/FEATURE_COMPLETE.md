<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Feature complete: a proposal (2026-12-22)

**Decided by the owner (2026-12-22 and 23):** Wayland may be a preview, Fluent has to be polished and Aero functional, a selection of Store apps has to work out of the box, and the Microsoft Store itself is a goal. Tests on a real PC come last. Open: where updates come from (question 5). "Feature complete" is the point after which only fixes, polish and releases follow.
From then on every release gets the whole test run (`TOOLING.md`, "Which checks when").

The rule used for the list: a person who knows Windows XP uses the system for a week, at home or in a small office, without
opening a Linux terminal and without meeting a control that does nothing. What Windows does beyond that can come later.

Marks: **C** checked in the code on 2026-12-22, **D** from our documents, which are partly older than the code.

## Must be in

| # | What | Today | Size |
| --- | --- | --- | --- |
| 1 | **Folder Options** (hidden files, file extensions, one or two clicks) and Recycle Bin properties | The menu entry is there and gray (C) | M |
| 2 | **Network settings:** a Network Connections folder; address, DNS and gateway can be edited; Repair and Connect report what happened | The properties are a message box (C); `ncpa.cpl` opens the Wi-Fi list (D) | L |
| 3 | **User Accounts** in Control Panel, changing one's own password, the Windows Security dialog on Ctrl+Alt+Del | No applet, though the logon screen tells users to open it (C); Local Users and Groups works for administrators (D) | L |
| 4 | **Printers:** the printers of the system appear in Printers and Faxes and in print dialogs, one can be added | The folder lists nothing (D); CUPS support is not checked end to end | M |
| 5 | **No dead controls** in Display, Mouse, Sounds, Power and System: each one works, or is gray with its reason | Several do nothing or don't stay (D, November; some fixed since) | M |
| 6 | **Event Viewer** | The service and the bridge to the Linux journal exist, the viewer does not (C) | M |
| 7 | **A standard user can install a program with an administrator's password** | Built and tested in the lab only, off in the product (D) | M, plus a security review |
| 8 | **Stored passwords and keys are protected per user** (BXSRV-12) | In work; ships as a whole | in work |
| 9 | **Secure Boot:** Setup explains it at once, then supports it | The boot loader can do it, Setup cannot (C) | M |
| 10 | **Updates:** versions that grow, an update that keeps settings and files, and a way to get it without a terminal | Versions and the update test are done today (C); no update channel yet | M |
| 11 | **Fluent is polished** (`VISUAL_AUDIT_2026-12-22.md`, packages A to D). Aero is functional: it can be chosen and used without faults, but need not look finished | Luna and Classic are whole; Fluent has no visual style (C) | L |
| 12 | **High contrast** and the keyboard aids (Sticky Keys and the like) | High contrast: two themes and the flag for programs (`FLUENT_THEME.md`), no switch in the control panel. The keyboard aids: off, always (D) | M |
| 13 | **One browser and one mail or office program installed by the user, that keep working** | Edge as a component works; installed by a user it fails (B108, D) | M |

## Goals from the owner's answers of 2026-12-23

| # | What | Today | Size |
| --- | --- | --- | --- |
| 14 | **Packaged apps "just work" out of the box:** a selection of packages from the Windows 10 machine and the Windows 11 host installs, starts, can be used and closes, on a fresh installation without tricks. The list and the result of each are in `docs/uwp/APP_SELECTION.md` (to be made) | Calculator and Notepad run (C) | L |
| 15 | **The Microsoft Store works:** a goal of its own, in steps: it starts and shows its pages; search and an app's page; a free app is installed; signing in | Installs and starts, fails in its `App` constructor (`docs/uwp/STORE_APP.md`, parked 2026-12-15 with XamlShim 0.3.14, not tried since) | L, unknown in parts |

Limits for both: Microsoft's packages are used in the lab only and never enter a repository, CI or a release. No licence check or copy protection is
worked around: an app that Windows itself would refuse to run without a licence is noted as such. Signing in is done by the owner, by hand.
Whether 15 holds the milestone is decided when the first steps show how far it is; it is worked on in any case.

## Can come after

Animations and the Windows 7 and 10 taskbar functions (audit packages F and G). Wayland as the default session. Aero's finish. Office with Click-to-Run. Event subscriptions, Disk Management and the other
snap-ins that are gray today. Group Policy beyond what is read now. Magnifier, Narrator and the on-screen keyboard. Translations.
RAID roots.

## Questions that decide the size

1. **Fluent and Aero: decided by the owner on 2026-12-23:** "Fluent should be polished. Aero should be functional, but isn't strictly required."
2. **Wayland: decided by the owner on 2026-12-22.** The milestone may be reached with X11 as the supported session and Wayland as a preview.
   Setup and the session list must then say "preview", and faults that only Wayland has don't hold the milestone.
   Until BINT-103 is fixed, say with it: in the Wayland session the administrator's consent prompt is not kept apart from Linux programs
   (they can cover it, take its keyboard input or press its buttons), and the screen behind it is not dimmed.
3. **Store apps: decided by the owner on 2026-12-23:** yes, and "we should test a selection of packages from the Windows 10 vm and Windows 11 host to
   ensure they 'just work' out of the box". "The Store working should be a goal, so if that hasn't been done yet we can focus on it" (14 and 15).
4. **Real hardware: decided by the owner on 2026-12-23:** "Yes, we'll do that last. I'll get a PC ready at that point." So the last
   step before the milestone is an installation and a round of tests on a real PC with a graphics card. Until then the labs are virtual
   machines; what they cannot show (graphics drivers, sleep and wake, Wi-Fi, sound, the firmware's own start menu) is collected here
   for that day.
5. **Updates (open):** where installed PCs get them from; suggested: one signed package repository for WineExplorer and Vintner Boot together.

## Documents to correct on the way

Fifteen places where two documents disagree, or one is older than the code, were found on the way (Control Panel marked "done", the
elevation and Wayland parts of the administrator's guide, the plan of the desktop window manager, and others). They go with item 5.
