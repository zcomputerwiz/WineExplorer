<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Showing notifications (design note, 2026-12-23)

Status: a proposal, nothing is built. For the Session 0 reviewer (identity, what a click may start) and Integration (the look).

## Why

Store applications ask for a toast notifier when they start; the Windows Clock 11.2610 ended without one. Since Wine
`claude/toast-notifier` they get one, whose setting says that notifications are turned off, because nothing shows them. A clock
whose alarms are silent is not finished. Linux programs have notifications too (`org.freedesktop.Notifications`): today Debian's
`notification-daemon` draws them, in its own look, started by D-Bus when a program asks.

Goal: one place that shows both, in the look of the current theme, with title, text and a picture; a click goes back to the program.

Not in this design: a notification centre, live tiles, badges, push notifications from Microsoft's servers, buttons and text boxes in
a toast (a toast that has them is shown without them).

## What exists

| Piece | State |
|---|---|
| Balloon tips of the notification area (`src/dlls/wexshell/systray.c`) | title (63 characters), text (255), icon, a queue with timers, a click message to the icon's owner |
| The shell's service on the session bus (`src/dlls/wexhost/tray.c`) | owns `org.kde.StatusNotifierWatcher` when nobody else does, hands copied records to the shell's thread |
| Pipes that know their caller (`include/wine/wex_pipe.h`) | message-mode, started on demand; the server gives the caller's process and token (`NtQueryWexPipeCallerBinding`); used by the DWM, token, elevation and app service brokers |
| Package identity of a process | asked from the Wine server (`GetPackageFullName`, `GetApplicationUserModelId` of a process handle), not from the program |
| Starting an application (`IApplicationActivationManager`) | by AUMID, with the package's token; only `ActivationKind_Launch` |
| `Windows.UI.Notifications` (`dlls/wpnapps`) | notifier, empty schedule; no `ToastNotification`, no templates |

## 1. Who shows them: the shell

The shell (explorer, `wexshell`) of the user's session, on the thread that has the balloon tips. It runs as the user, has the
desktop, the theme and the queue, and already takes records from another thread (the tray).

Not session 0: showing pictures and text from programs is work for a process without rights. Session 0 has no part in this.

Without a shell (it is restarted, or a session has none) `Show` succeeds, as with notifications turned off, and a line is logged.

### The two ways in

1. **Windows programs:** `wpnapps.dll` sends a message to a pipe of the shell, one per session. The connection carries no name, no
   AUMID and no path that the shell would believe (section 2).
2. **Linux programs:** `wexhost` owns `org.freedesktop.Notifications` on the session bus, as it does for the tray: only when nobody
   has the name, never taking it from somebody (another desktop's service keeps working). It must have the name before the first
   program asks, or D-Bus starts `notification-daemon`; if that one is already there, it stays for the session and a line is logged.

Both become the same record for the shell: source (kind, identity, display name, icon), title, text, picture, a number, a time limit.

## 2. Whose it is

The shell shows the program's name and icon with every notification, so a program must not be able to speak for another one.

* **Packaged application:** the shell takes the caller's process from the pipe binding and asks the server for its AUMID. Name and
  icon come from the installed package's manifest. An AUMID in the message is ignored.
* **Desktop program with an id of its own** (`CreateToastNotifierWithId`): shown with the name registered for that id
  (`HKCU\Software\Classes\AppUserModelId\<id>`, or a Start menu shortcut with that id) **and** only if the id is not one of an installed
  package. Not registered: the notifier's setting is "not found", as on Windows 11 (0x80070490), and `Show` fails.
* **Linux program:** D-Bus knows the sender's process, but the name and the icon are the program's own claim, as everywhere on Linux.
  They are shown under the claimed name, never with the icon or name of an installed package.
* A process of another user cannot connect to the pipe (its security descriptor: the session's user only); an elevated program of the
  same user is the same user here.

## 3. What a click may start

| Source | A click does |
|---|---|
| Packaged application, `activationType="foreground"` (the default) | activates **that** application by the AUMID the server gave when the toast was shown, with the toast's `launch` text as the argument. Running: it gets `Activated` with `ActivationKind.ToastNotification`; not running: it is started with it |
| `activationType="protocol"` | `http` and `https` only, opened as a link a user clicked. Everything else is not started in the first version, and logged |
| `activationType="background"` | nothing in the first version, logged |
| Desktop program | raises `Activated` in the process that showed it, if it still runs. Starting it again through its registered COM class: later, and only for a class registered in HKLM or by an installer the user ran elevated: to be decided |
| Linux program | the signal `ActionInvoked("default")` to the sender. Nothing is started |

The shell never puts a path or a command line from a toast into anything it starts. The `launch` text is an argument of the
activation event, not of a command line, and at most 5 KB (the size of a whole toast on Windows).

A click counts only as real input on the notification's window (as for the consent prompt), so that a program cannot click its own.

## 4. What is taken from the message

* The XML of a toast is read in the program (`wpnapps`); the shell gets plain fields with length limits: title 128, text 1024
  characters, control characters removed. No markup reaches the shell.
* `org.freedesktop.Notifications`: the capabilities say `body`, `actions` and `icon-static`, not `body-markup`; tags are shown as text.
* Pictures: for a package only files inside it or its own data (`ms-appx:`, `ms-appdata:`), read **by the program** and sent as
  pixels, at most 256x256. Never a web address. For Linux programs the pixels of `image-data` with the same limit, or a named icon.
* Limits, counted apart for Windows and for Linux programs: 20 waiting notifications each, 5 for one source; more replace that
  source's oldest. Apart, because a Linux program's name is only its claim: under many names it could push out an alarm. A `Tag`/`Group` or
  `replaces_id` replaces the earlier one.

## 5. Settings

As on Windows, per user: `HKCU\Software\Microsoft\Windows\CurrentVersion\PushNotifications`, `ToastEnabled`, and
`...\Notifications\Settings\<AUMID>`, `Enabled`. `ToastNotifier.Setting` tells the truth: `Enabled`, `DisabledForUser` or
`DisabledForApplication`. XP's `EnableBalloonTips` = 0 turns them off as well. No page in the Control Panel in the first version.

Nothing is shown while the session is locked or the screen saver runs, nor over a full-screen program; it waits, and what is older
than its time limit is dropped.

## 6. The look

One queue, two ways to draw it (settled with Integration, 2026-12-23):

* **Classic and Luna:** the balloon tip at the notification area, as XP has it, with the program's icon there while it is shown.
* **Fluent:** a card at the bottom right: icon and name, title, text, picture, a close button.

The theme chooses, as it does for window frames: the card for a theme that asks for the modern look (`HKCU\Software\WineExplorer\Shell`,
`DwmFrameStyle` = 0; it comes with `claude/dwm-frame`), the balloon otherwise.

The card is an ordinary window that the shell draws; there is no shared card code to reuse. It paints only its contents, the
compositor adds the effects around it:

* `WS_POPUP`, `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`, as the taskbar's preview (`taskband_preview.c`); it never takes the
  focus;
* round corners by `DWMWA_WINDOW_CORNER_PREFERENCE` = 2, the shadow by `CS_DROPSHADOW` (Fluent's own shadow will come from the
  compositor's side);
* with the DWM settings off, which is how we ship: a plain rectangle with a border of one pixel, no transparency;
* colours, fonts and sizes in one table, scaled by DPI: system colours and the message font until Fluent's controls set the values;
* placed by the primary monitor's work area, and moved when the taskbar or the monitors change.

Wayland: no layer surface, our driver has none. The shell's windows are toplevels that the compositor places by role, and a topmost
popup gets the topmost layer by itself; if that is not enough, the taskbar's role (`WEX_WAYLAND_ROLE_PROP`). X11 comes first.

## 7. Alarms

`ScheduledToastNotification` is what Clock needs. The shell keeps a user's schedule in `HKCU` (bounded: 4096 a program, as
documented for Windows) and shows an entry when its time comes, with the same rules. While no shell runs, nothing rings; what was
missed by less than 15 minutes is shown when the shell starts. Waking the computer is not part of this.

## Steps

1. The queue and the record in the shell with the balloon tip; the pipe; `ToastNotification`, templates, `Show`, `Hide`, `Dismissed`,
   `Failed`; settings. Test: a package of our own and a desktop program, each trying to speak for the other.
2. Clicks: `ActivationKind.ToastNotification`, running and not running.
3. `org.freedesktop.Notifications` in `wexhost`; `notify-send` in both themes; a session where another service has the name.
4. Schedules, with Clock's timer and alarm as the test.
5. The Fluent card.

Each step is a branch of its own with tests; behaviour that is not documented is measured first (a VM for everything that shows
notifications or changes settings, never the host).

## Questions

1. **Reviewer:** is the session user's pipe with the caller's binding enough for section 2, or should the activation in section 3 ask
   the server again whether the AUMID still belongs to an installed package? (I would do both.)
2. **Reviewer:** desktop programs and COM activators: leave them out for good, or allow machine-wide registered ones?

Answered by Integration: the look and who draws it (section 6), and limits of their own for both kinds of programs (section 4).
