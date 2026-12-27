<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Feature complete: a proposal (2026-12-22)

**Decided by the owner (2026-12-22 and 23):** Wayland may be a preview, Fluent has to be polished and Aero functional, a selection of Store apps has to work out of the box, and the Microsoft Store itself is a goal. Tests on a real PC come last. Open: where the updates are kept, and the keys (question 5). "Feature complete" is the point after which only fixes, polish and releases follow.
From then on every release gets the whole test run (`TOOLING.md`, "Which checks when").

The rule used for the list: a person who knows Windows XP uses the system for a week, at home or in a small office, without
opening a Linux terminal and without meeting a control that does nothing. What Windows does beyond that can come later.

Marks: **C** checked in the code on 2026-12-22, or on 2026-12-26 where the row names a batch, **D** from our documents, which are partly older than the code.
"OS-" numbers are lines of `OPEN_STEPS.md`, the list of all steps that were begun and not finished.

## Must be in

| # | What | Today | Size |
| --- | --- | --- | --- |
| 1 | **Folder Options** (hidden files, file extensions, one or two clicks) and Recycle Bin properties | Both work since batch 1266 (C). Gray are New, Delete and Advanced of File Types, ten rarer options, and the bin's size | done |
| 2 | **Network settings:** a Network Connections folder; address, DNS and gateway can be edited; Repair and Connect report what happened | In batch 1275 (C): the folder, TCP/IP for IPv4 and IPv6, Repair, reasons when Wi-Fi fails. Tried with stand-ins, not on a real network card (D). Wi-Fi with a user name (OS-29) is left | done, but for the real PC |
| 3 | **User Accounts** in Control Panel, changing one's own password, the Windows Security dialog on Ctrl+Alt+Del | In batch 1275 (C): all three; the dialog comes with the classic logon, as on XP. Left: OS-31 and OS-37 | done |
| 4 | **Printers:** the printers of the system appear in Printers and Faxes and in print dialogs, one can be added | In batch 1275 (C): the folder lists the printers of CUPS and adds one; `scripts/printers-check.sh` prints a page through a CUPS of its own, 64 and 32 bit; no test covers the folder and the wizard, and no real printer was tried (D) | done, but for the real PC |
| 5 | **No dead controls** in Display, Mouse, Sounds, Power and System: each one works, or is gray with its reason | In batch 1275 (C, by samples of `DEAD_CONTROLS.md`): they work or are gray. The reason often stands only in the source, and some gray ones could work: the default sound device (OS-135) is the one users meet; also OS-9, OS-30, OS-136 | S to M |
| 6 | **Event Viewer** | In batch 1275 (C): the logs with the Linux journal, filters, saved files. Since batch 1276 what Windows programs write with the old functions (`ReportEvent`) reaches the logs. Left: the newer interface (OS-110) | done |
| 7 | **A standard user can install a program with an administrator's password** | Built and tested in the lab only, off in the product (C). Four of five steps of `E1_PRODUCTION_PLAN.md` and five decisions of the owner are open (`OPEN_STEPS.md` section 9) | L, plus a security review |
| 8 | **Stored passwords and keys are protected per user** (BXSRV-12) | Shipped in batch 1273 (2026-12-25): bound to the logon password as on Windows, with recovery through the domain; limits in the row BXSRV-12 | done |
| 9 | **Secure Boot:** Setup explains it at once, then supports it | Shipped in batches 1265 and 1268 (C): Setup installs with Secure Boot on and explains the one-time key. Tried in virtual machines only (D). Turning it on after the installation: OS-90 | done, but for the real PC |
| 10 | **Updates:** versions that grow, an update that keeps settings and files, and a way to get it without a terminal | Versions and the update test are done (C); an update survives a power cut (batch 1272). The windows are in batch 1275 and gray until the service is there, which is in work (OS-77). The place that serves the updates is open (OS-78) | L |
| 11 | **Fluent is polished** (`VISUAL_AUDIT_2026-12-22.md`, packages A to D). Aero is functional: it can be chosen and used without faults, but need not look finished | Luna and Classic are whole. Fluent has a visual style, light and dark parts and high contrast since batches 1271 and 1272; of package A the icons in Alt+Tab, the empty previews and the see-through menu text are fixed (C). Left: choosing a theme does not turn on glass and shadows (OS-40), the taskbar stays Classic (OS-41), no dark switch (OS-42), OS-44, OS-46 | L |
| 12 | **High contrast** and the keyboard aids (Sticky Keys and the like) | High contrast in black and white since batch 1272, the four keyboard aids and Accessibility Options in batch 1275 (C). The aids run through XKB in X11; Wayland only saves their settings. Left: the key combination for high contrast and rarer options (OS-26) | M |
| 13 | **One browser and one mail or office program installed by the user, that keep working** | Edge installs as a component and, since batch 1262, from its own MSI (B108, D: lab). No mail or office program was tried by a user's way, and none is offered (OS-80, OS-102) | M |

## Goals from the owner's answers of 2026-12-23

| # | What | Today | Size |
| --- | --- | --- | --- |
| 14 | **Packaged apps "just work" out of the box:** a selection of packages from the Windows 10 machine and the Windows 11 host installs, starts, can be used and closes, on a fresh installation without tricks. The list and the result of each are in `docs/uwp/APP_SELECTION.md` | In the lab Calculator, Clock and Media Player run and an older Notepad does; Terminal ends at its start; the others were not run yet, and none on a shipped image (D). Since batch 1276 an installed application is in the Start menu, can be removed and gets updates. Packaged applications are switched off by default until Calculator and one or two others have passed on that image (OS-59, C). Also needed: OS-60, OS-61 | L |
| 15 | **The Microsoft Store works:** a goal of its own, in steps: it starts and shows its pages; search and an app's page; a free app is installed; signing in | Installs, gets through its `App` constructor and reads its pages since 2026-12-23. In the lab it showed its home page with pictures from the network on 2026-12-26, with parts of it still empty (`docs/uwp/STORE_APP.md`, phase 7, `APP_SELECTION.md`, D). Left: OS-63 | L, unknown in parts |

Limits for both: Microsoft's packages are used in the lab only and never enter a repository, CI or a release. No licence check or copy protection is
worked around: an app that Windows itself would refuse to run without a licence is noted as such. Signing in is done by the owner, by hand.
Whether 15 holds the milestone is decided when the first steps show how far it is; it is worked on in any case.

## Can come after

Animations and the Windows 7 and 10 taskbar functions (audit packages F and G). Wayland as the default session. Aero's finish. Office with Click-to-Run: Office 2024 is a goal, but not required, and a known limit of the first release (owner, 2026-12-26; B217). Event subscriptions, Disk Management and the other
snap-ins that are gray today. Group Policy beyond what is read now. Magnifier, Narrator and the on-screen keyboard. Translations.
RAID roots. The rest of what was begun: `OPEN_STEPS.md`, the lines marked "after".

## Questions that decide the size

1. **Fluent and Aero: decided by the owner on 2026-12-23:** "Fluent should be polished. Aero should be functional, but isn't strictly required."
2. **Wayland: decided by the owner on 2026-12-22.** The milestone may be reached with X11 as the supported session and Wayland as a preview.
   Setup and the session list must then say "preview" (not done yet, OS-83), and faults that only Wayland has don't hold the milestone.
   Until BINT-103 has shipped (batch 1276), say with it: in the Wayland session the administrator's consent prompt is not kept apart from Linux programs
   (they can cover it, take its keyboard input or press its buttons), and the screen behind it is not dimmed.
3. **Store apps: decided by the owner on 2026-12-23:** yes, and "we should test a selection of packages from the Windows 10 vm and Windows 11 host to
   ensure they 'just work' out of the box". "The Store working should be a goal, so if that hasn't been done yet we can focus on it" (14 and 15).
4. **Real hardware: decided by the owner on 2026-12-23:** "Yes, we'll do that last. I'll get a PC ready at that point." So the last
   step before the milestone is an installation and a round of tests on a real PC with a graphics card. Until then the labs are virtual
   machines; what they cannot show (graphics drivers, sleep and wake, Wi-Fi, sound, the firmware's own start menu) is collected here
   for that day.
5. **Updates: direction decided by the owner on 2026-12-23:** a signed repository of our own first, sharing between computers later. Open, and needed before the first release: the address, where the files
   lie, the keys, and who releases (design on `claude/updates-u1`, section 10).

## Documents to correct on the way

Fifteen places where two documents disagree, or one is older than the code, were found on the way (Control Panel marked "done", the
elevation and Wayland parts of the administrator's guide, the plan of the desktop window manager, and others). They go with item 5. Those that six audits of 2026-12-26 found in the plans
were corrected with `OPEN_STEPS.md`; the administrator's guide was not looked at.
