<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Scheduled notifications: timers and alarms (notifications, step 2)

**State: a proposal of 2026-12-24; nothing of it is written.** Step 1 (`ToastNotifier.Show`, shown by the shell) is `claude/badges` in Wine
and `claude/toast-step1` here.

## Why

Windows' Clock does not start a timer without `Windows.UI.Notifications.ScheduledToastNotification` (lab, 2026-12-24): the click has no
effect. The end of a timer and the time of an alarm are not the application's to notice: it gives the system a notification with a time
(`ToastNotifier.AddToSchedule`), and the system shows it, also when the application was closed. An alarm that is lost with its window
would be worse than none, so keeping the schedule in the application's process is not enough.

## Who keeps it

The shell. It shows notifications already, runs as long as the user is logged on, and knows who calls (`wexcaller.h`). The schedule is
the user's: it is kept in the registry under `HKCU\Software\WineExplorer\ScheduledNotifications`, one key per application, one value per
notification, and is read again when the shell starts.

| | |
| --- | --- |
| New messages of the pipe | `WEX_TOAST_SCHEDULE` (as `WEX_TOAST_SHOW`, plus the time, id, snooze interval and count, sound, kind and the XML), `WEX_TOAST_UNSCHEDULE` (id), `WEX_TOAST_LIST` (answers one message per notification) |
| Who may see and remove one | the application that made it, by its package family or registered id, never by what the message says |
| The XML | at most 5 KB, as on Windows (to be measured); the shell keeps it as bytes and gives it back only to its owner (`GetScheduledToastNotifications` has to return it). The shell does not parse it: title, text, sound and kind come from the program's side as in step 1, and are checked the same way |
| The picture | scaled to 64 pixels in the program's process, at most 16 KB in the registry |
| Limits | 64 notifications of an application, 512 in all, times at most one year ahead; one too many is refused with the error that Windows gives |

## What the shell does at the time

- One waitable timer for the next one. After a change of the clock (`WM_TIMECHANGE`) and after standby the list is looked at again.
- What was missed while the computer was off or nobody was logged on: Windows' rule has to be measured. Until then: shown at the next logon with
  its time, without sound, if it is less than a day old.
- **Sound.** Step 1 is silent. A notification gets the sound that its XML names out of Windows' fixed list (`ms-winsoundevent:...`), sent as a
  number, never as a file name; `silent` is kept. A looping one (alarm, call) sounds until it is closed, at most for a time to be measured.
- **Alarms** (`scenario="alarm"`): stay until the user answers; buttons Snooze and Dismiss, which the system handles itself
  (`activationType="system"`). A balloon tip has no buttons, so this needs a small window of the shell; XP has none to compare with.
- Other buttons, text boxes and a click that starts the application (`Activated`) stay in step 3.
- On a locked screen: the sound, not the text.

## Order

1. `ScheduledToastNotification`, the three calls of `ToastNotifier`, the schedule in the shell, shown as step 1 shows them. Clock's timer starts and its
   end is seen.
2. Sound, also for step 1.
3. Alarms with Snooze and Dismiss.

Each is a review of its own. The shell's changes need a logon test on X11 and Wayland, as step 1.

## To be measured on Windows 10 (lab VM; it shows notifications, so not on the host)

- `AddToSchedule`: a time in the past, too many, an id longer than 16 characters, the same id twice, XML above 5 KB, notifications turned off.
- What comes after a time that passed while the machine was off, and while the user was logged off.
- How long a looping sound goes on, and what an unanswered alarm does then.
- Whether an application that was uninstalled leaves its schedule (here it must not).

## For containers (BXAML-96)

The caller is identified by its token, and nothing here reads a path that the application names: the picture and the XML are read in its process.
A contained application needs no more than step 1's pipe.
