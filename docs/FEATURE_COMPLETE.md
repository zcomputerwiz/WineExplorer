<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Feature complete: a proposal (2026-12-22)

**Draft for the owner.** Decided so far: Wayland may be a preview (question 2); the rest is open. "Feature complete" is the point after which only fixes, polish and releases follow.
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
| 11 | **The themes that are offered are whole:** Aero and Fluent as in `VISUAL_AUDIT_2026-12-22.md`, packages A to D | Luna and Classic are; Fluent has no visual style (C) | L |
| 12 | **High contrast** and the keyboard aids (Sticky Keys and the like) | Off, always (D) | M |
| 13 | **One browser and one mail or office program installed by the user, that keep working** | Edge as a component works; installed by a user it fails (B108, D) | M |

## Can come after

Animations and the Windows 7 and 10 taskbar functions (audit packages F and G). Wayland as the default session. The Microsoft Store
program (parked) and signing in with a Microsoft account. Office with Click-to-Run. Event subscriptions, Disk Management and the other
snap-ins that are gray today. Group Policy beyond what is read now. Magnifier, Narrator and the on-screen keyboard. Translations.
RAID roots.

## Questions that decide the size

1. **Fluent and Aero:** must both be whole for the milestone, or is one modern theme enough, with the other marked as a preview?
2. **Wayland: decided by the owner on 2026-12-22.** The milestone may be reached with X11 as the supported session and Wayland as a preview.
   Setup and the session list must then say "preview", and faults that only Wayland has don't hold the milestone.
3. **Store apps:** is "Calculator and Notepad run when installed from a package" enough?
4. **Real hardware:** the labs are virtual machines, nearly all without a real graphics card. The milestone needs at least one or two real PCs.

## Documents to correct on the way

Fifteen places where two documents disagree, or one is older than the code, were found on the way (Control Panel marked "done", the
elevation and Wayland parts of the administrator's guide, the plan of the desktop window manager, and others). They go with item 5.
