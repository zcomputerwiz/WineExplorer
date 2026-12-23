<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Showing notifications (design note, 2026-12-23)

Status: GO for step 1 (Session 0 reviewer, 2026-12-23), nothing is built. Reviewed by the Session 0 reviewer (C1 to C4, S1 to S8 are in this text) and by Integration (the look).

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
| Pipes that know their caller (`include/wine/wex_pipe.h`) | message-mode, started on demand. `NtQueryWexPipeCallerBinding` answers session 0's system role only (B256), so not the shell. The app service broker, a user's process like the shell, takes the token recorded at the open by impersonation (B147, B254, B257) and compares it with the client process's own token |
| Package identity of a process | asked from the Wine server (`GetPackageFullName`, `GetApplicationUserModelId` of a process handle), not from the program |
| Starting an application (`IApplicationActivationManager`) | by AUMID, with the package's token; only `ActivationKind_Launch`, and the arguments go through the command line (`activate_application`, `launch_arguments`). The app service broker has a better way: the process is started with a marker and fetches its activation from the broker |
| `Windows.UI.Notifications` (`dlls/wpnapps`) | notifier, empty schedule; no `ToastNotification`, no templates |

## 1. Who shows them: the shell

The shell (explorer, `wexshell`) of the user's session, on the thread that has the balloon tips. It runs as the user, has the
desktop, the theme and the queue, and already takes records from another thread (the tray).

Not session 0: showing pictures and text from programs is work for a process without rights. Session 0 has no part in this.

Without a shell (it is restarted, or a session has none) `Show` succeeds, as with notifications turned off, and a line is logged.

### The two ways in

1. **Windows programs:** `wpnapps.dll` sends a message to a pipe of the shell, one per session. The connection carries no name, no
   AUMID and no path that the shell would believe (section 2).
   * **Rights:** the app service broker's descriptor: the user and ALL APPLICATION PACKAGES may read and write, without
     FILE_CREATE_PIPE_INSTANCE, and OWNER RIGHTS has the same mask. "The user only" would shut out the containers this is for.
   * **The client checks the server** before it sends anything: `wex_pipe_server_is` knows system32 and syswow64 only, and the shell's
     `explorer.exe` is in the Windows directory; step 1 says which file is the shell and extends the check for exactly that one. So that
     a container can make the check, the shell calls `wex_pipe_grant_appcontainers`; step 1's description lists what that opens on
     the shell's process.
   * **A thread of its own** in the shell, a fixed number of connections and a time limit for each: a program that connects and says
     nothing holds neither the taskbar nor another program. In the program, `Show` hands the message to a worker and returns: a
     hanging shell does not block its window.
2. **Linux programs:** the name `org.freedesktop.Notifications` on the session bus, taken only when nobody has it, never from somebody. The
   image has no such service (batch 1266), but a user can get one with a Linux program (`notification-daemon` comes with
   network-manager's GNOME applet), and D-Bus starts it when any program notifies before our shell is up, as autostart programs do.
   So a small **helper** of ours is what D-Bus starts:
   * a service file in `/usr/local/share/dbus-1/services`, which D-Bus looks at before `/usr/share`; Debian's file stays as it is. To be
     tried with a real `notification-daemon` installed; part of the package with our session files, not a hook of the image.
   * the helper takes the name, keeps what arrives (with the limits of section 4) and hands it to the shell as soon as that is there.
     The shell does not own the name itself, so a restarted shell loses nothing either.
   * **Another desktop on the same machine keeps its service:** the helper works only if `XDG_CURRENT_DESKTOP` names WineExplorer.
     Otherwise, or without the variable, it does not take the name and starts instead what the next service file for the name in the
     order of `XDG_DATA_DIRS` says. Our session script sets the variable; whether D-Bus gets to know it is checked on an
     installed machine first, for X11 and Wayland: LightDM sets it from the session's `.desktop` file, and Debian's Xsession scripts pass
     some variables on. Where it is missing, the script passes it with `dbus-update-activation-environment`: only named variables
     (this one, and what the helper needs: `DISPLAY`, `XAUTHORITY`, `WAYLAND_DISPLAY`), never `--all`.
   * **The next session:** what the user's service manager was told stays there after logging off. The session unsets it at its end, and
     because a session can end without that, the helper also checks that our shell's session is the current one.
   * If another service has the name already, the shell shows the notifications of Windows programs and leaves the Linux ones to it.

   `Notify` returns a real id, and `NotificationClosed` comes with its reason.

Both become the same record for the shell: source (kind, identity, display name, icon), title, text, picture, a number, a time limit.

## 2. Whose it is

Only a package's identity can be proven. The design says so to the user instead of hiding it.

* **Who calls:** as in the app service broker: the shell impersonates the client, takes the token recorded at the open, and requires that
  the client process's own token agrees in user, session, package and application. The AUMID comes from that token. The function moves
  from the broker into one shared place; there is no second copy.
* **Packaged application:** name and icon from the installed package's manifest. An AUMID in the message is ignored.
* **Desktop program with an id of its own** (`CreateToastNotifierWithId`): only for a caller without a package and outside a container
  (its own AUMID as the id may be allowed for a packaged one). Otherwise a container would speak as a desktop program. Not registered
  (`HKCU\Software\Classes\AppUserModelId\<id>`, or a Start menu shortcut with that id): the setting is "not found", as on Windows 11
  (0x80070490), and `Show` fails. The id's name is in the user's own registry: a claim, not a proof.
* **Linux program:** the name is a claim too.

Two programs can claim the name "Microsoft Store", and comparing strings does not prevent it. So the source is shown differently: for a
package its name and icon from the manifest; for all others the name of the program's file or the D-Bus sender's process next to the
claimed one, and never an icon of the package kind. This holds for the balloon as well, which has a line for the source: without it
an application could title its toast "Windows Security".

## 3. What a click may start

| Source | A click does |
|---|---|
| Packaged application, `activationType="foreground"` (the default) | activates **that** application: the AUMID of the token at `Show`. At the click the shell looks it up again and requires the same package family to be still installed; if it is gone, nothing starts |
| `activationType="protocol"` | the address is parsed, `http` and `https` only, and the parsed form is opened, not the text. Everything else is not started in the first version, and logged |
| `activationType="background"` | nothing in the first version, logged |
| Desktop program | raises `Activated` in the process that showed it. If that has ended, nothing happens (a row in KNOWN_BUGS; what Windows does without an activator is measured) |
| Linux program | the signal `ActionInvoked("default")` to the sender. Nothing is started |

**The `launch` text never touches a command line.** Today's `activate_application` would put it there, so toasts take the broker's way: the
process is started with a marker only and fetches its activation from the broker, which knows the process it started. The broker gets
a new kind (toast) with the text, for a running application as well, and takes such a request only from an ordinary token without a
package and outside a container. The text has at most 5 KB, as a whole toast on Windows.

**Real input:** the consent prompt's rule does not carry over; that one has its own desktop. Here a click counts by the origin the
server marks (`IMO_HARDWARE`, not `IMO_INJECTED`), posted messages do not, and clicks in the first half second are ignored, so that nobody
hits a notification that appears under the pointer. There is a way by keyboard.

**COM activators** of desktop programs: not in the first version. Later in both hives: the shell has the user's ordinary token, so a class
in HKCU starts nothing the user's programs could not start themselves. Conditions: the class comes from the id's registration, never
from the message; never when the shell itself runs elevated; and never for a caller with a package.

## 4. What is taken from the message

* The XML of a toast is read in the program (`wpnapps`); the shell gets plain fields with length limits: title 128, text 1024
  characters. Control characters and the direction overrides (U+202A to U+202E, U+2066 to U+2069) are removed. No markup reaches the
  shell.
* `org.freedesktop.Notifications`: the capabilities say `body`, `actions` and `icon-static`, not `body-markup`; tags are shown as text.
* Pictures: for a package only files inside it or its own data (`ms-appx:`, `ms-appdata:`), read **by the program** and sent as
  pixels, at most 256x256. Never a web address. For Linux programs the pixels of `image-data` with the same limit, or a named icon.
  Width, height, row length and the size of the message are checked against each other before any pixel is used, in the shell and in
  the helper, with tests that send wrong numbers.
* Limits: separate totals for Windows and Linux programs, 20 waiting each. They count what a program cannot choose: the package family,
  the process of a desktop program, the D-Bus connection of a Linux one; never the id or the claimed name. 5 for one source; when a
  total is full, the source with the most entries loses its oldest. Besides that a rate limit for each source.
* A `Tag`/`Group` or `replaces_id` replaces an earlier one of the same source only.

## 5. Settings

As on Windows, per user: `HKCU\Software\Microsoft\Windows\CurrentVersion\PushNotifications`, `ToastEnabled`, and
`...\Notifications\Settings\<AUMID>`, `Enabled`. `ToastNotifier.Setting` tells the truth: `Enabled`, `DisabledForUser` or
`DisabledForApplication`. XP's `EnableBalloonTips` = 0 turns them off as well. No page in the Control Panel in the first version.

While the session is locked, the screen saver runs or a program fills the screen, nothing is shown; it waits, and what is older than its
time limit is dropped. Alarms are the exception (section 7).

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

## 7. Sound and alarms

* **Sound:** the toast's `audio` element: `ms-winsoundevent:` names, `loop`, `silent`. The names are mapped to the sounds of the user's
  scheme; no file of the program is played in the first version.
* **`scenario="alarm"`** (and `incomingCall`, `reminder` as far as they do the same): stays and rings until it is dismissed, is not pushed
  out by others, not dropped by the time limit, and does not count into the total of 20. One source can have two
  of them, all sources together 10. More wait and come when one is dismissed; an alarm is never dropped. Only one sounds at a time, the
  newest. The rate limit counts alarms as well.
* **Locked:** an alarm rings then too. What the lock screen shows is a decision of its own; as on Windows, once that is
  measured in a VM; until then it rings and shows no text.
* **Schedule** (`ScheduledToastNotification`, which Clock needs): the shell keeps a user's schedule in a key under `HKCU` that containers
  cannot write; the owner of an entry is written by the shell, from the token of section 2. At most 4096 entries and 1 MiB for one
  program. While no shell runs, nothing rings; what was missed by less than 15 minutes is shown when the shell starts. Waking the
  computer is not part of this.
* **Notifications turned off:** whether alarms are off then too: as on Windows, measured with the others.

## Steps

1. The queue and the record in the shell with the balloon tip and its line for the source; the pipe with the shared identity function;
   `ToastNotification`, templates, `Show`, `Hide`, `Dismissed`, `Failed`; settings. Tests: a package and a desktop program that try to
   speak for each other, a caller in a container, a client that connects and says nothing, an impostor that owns the pipe's name first,
   pictures with wrong numbers.
2. Clicks: the broker's new kind, `ActivationKind.ToastNotification`, running and not running; injected and posted clicks. Any ordinary
   desktop program can send the broker such a request, as it can call `ActivateApplication` today: the kind tells the application how
   it was started, it proves no click. The broker runs unelevated only: under an elevated shell a click starts nothing, and a line is
   logged.
3. The helper for `org.freedesktop.Notifications`; `notify-send` in both themes, and before the shell is up; `notification-daemon`
   installed; another desktop's session; a session where another service has the name. The change
   to `wine-explorer-session-common.sh` goes through the Orchestrator and is shown to Integration (the Wayland session starts from the
   same script); before a batch: a logon to both sessions, and to another desktop after ours.
4. Sound, `scenario="alarm"`, schedules, with Clock's timer and alarm as the test.
5. The Fluent card.

Each step is a branch of its own with tests; behaviour that is not documented is measured first (a VM for everything that shows
notifications or changes settings, never the host).

## Open

* To measure in a VM: an alarm while locked, and with notifications off; a click on a desktop program's toast after the program has ended; what `Show` returns while
  notifications are off.
