<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Scheduled notifications: timers and alarms (notifications, step 2)

**State: a proposal of 2026-12-24, with the measurements of the same day; nothing of it is written.** Step 1 (`ToastNotifier.Show`, shown by
the shell) is `claude/badges` in Wine and `claude/toast-step1` here. That the shell keeps the schedule is agreed with the Orchestrator.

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
| Who may schedule | whoever may show a notification in step 1, by the same check of the caller |
| Who may see and remove one | the application that made it, by its package family or registered id, never by what the message says |
| The XML | at most 5 KB, as on Windows; the shell keeps it as bytes and gives it back only to its owner (`GetScheduledToastNotifications` has to return it). The shell does not parse it: title, text, sound and kind come from the program's side as in step 1, and are checked the same way |
| The picture | scaled to 64 pixels in the program's process, at most 16 KB in the registry |
| Limits | 4096 of an application, as on Windows, and 8 MB for all of a user's; above either the error is Windows' for the number, 80070718 (`ERROR_NOT_ENOUGH_QUOTA`) |
| When `AddToSchedule` returns | success only after the entry is in the registry and the shell has it. No shell, a refused message or a failed write is an error for the application, never a silent success |

## What Windows 10 does (lab VM, 2026-12-24)

| | |
| --- | --- |
| A time in the past | 80070057; the present time is taken |
| An id of 16 characters or more | 803e0120; shorter ids were not tried one by one |
| The same id twice, the same object twice | both stay, as entries of their own |
| Removing one that is not there, or by another object with the same id | success, and nothing is removed |
| XML | 5 KB taken, 6 KB refused with 803e0115 |
| Number | 4096 taken, the next one 80070718 |
| Two years ahead | taken |
| Snooze interval | 60 s taken; 30 s and 61 min 80070057. Count 0, 1 and 5 taken, 6 80070057 |
| How long it stays | plain 8 s, `duration="long"` 26 s, the same with a looping sound 27 s; `reminder` and `alarm` were still there after 450 s |
| The time passed while the machine was off | after the start the entry is gone, nothing is in the application's history; an alarm too |

**Not settled:** notifications turned off (the setting still read Enabled after the change, so the run says nothing). The clock set forward past the
time: nothing was shown in the 80 s after it, and the run did not wait longer. A time that passed while the user was logged off or the machine
slept. How long a looping sound goes on (the VM has no sound).

## What the shell does at the time

- One waitable timer for the next one, by the time in UTC: a change of the time zone changes nothing. After a change of the clock
  (`WM_TIMECHANGE`) and after standby the list is looked at again, and what has become due is shown at once.
- What became due while the computer was off or nobody was logged on is removed without a word, an alarm too, as Windows does it for a machine that
  was off.
- **Neither lost nor twice.** Before a notification is shown its entry is marked "due", after it is on the screen "shown"; a plain one is then
  removed, an alarm when the user has answered. A shell that starts again shows what is "due" but not "shown", and an alarm that has no answer.
  It is shown twice only if the shell ends between the screen and the second mark.
- **Two sessions of one user:** the shell that holds a mutex named after the user keeps the schedule; when it ends, the other one takes over.
- **Unscheduling one that is on the screen** succeeds and leaves it there; `ToastNotifier.Hide` takes it away.
- **An application that is uninstalled,** or whose registration for the user is removed, loses its key in the same step. The shell also drops, when it
  starts, what belongs to an application that is not there.
- **What is read from the registry is not trusted:** any program of the user can write there. Every length and number is checked as in a message
  of the pipe, an entry of another version or a damaged one is removed and logged, and the time, the application and the text are all it can decide.
- **Sound.** Step 1 is silent. A notification gets the sound that its XML names out of Windows' fixed list (`ms-winsoundevent:...`), sent as a
  number, never as a file name; `silent` is kept. A looping one (alarm, call) sounds until it is closed, at most for a time to be measured.
- **Alarms** (`scenario="alarm"`): stay until the user answers; buttons Snooze and Dismiss, which the system handles itself
  (`activationType="system"`). A balloon tip has no buttons, so this needs a small window of the shell; XP has none to compare with. It is
  plain, in the current theme, and on top. It does not take the keyboard focus when it appears, but can be reached and answered by
  keyboard. Its size follows the DPI and the length of the text, and several alarms at once can all be reached.
- Other buttons, text boxes and a click that starts the application (`Activated`) stay in step 3.
- On a locked screen: the sound, not the text.

## Order

1. `ScheduledToastNotification`, the three calls of `ToastNotifier`, the schedule in the shell, shown as step 1 shows them. Clock's timer starts and its
   end is seen.
2. Sound, also for step 1. Both go into the same batch, so that no timer ends silently in a release.
3. Alarms with Snooze and Dismiss.

Each is a review of its own. The shell's changes need a logon test on X11 and Wayland, as step 1.

## For containers (BXAML-96)

The caller is identified by its token, and nothing here reads a path that the application names: the picture and the XML are read in its process.
A contained application needs no more than step 1's pipe.
