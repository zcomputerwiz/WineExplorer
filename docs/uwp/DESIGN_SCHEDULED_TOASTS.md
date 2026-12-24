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

The shell. It shows notifications already, runs as long as the user is logged on, and knows who calls (`wexcaller.h`).

The schedule is the user's and is kept in files, one for each notification, in `WineExplorer\ScheduledNotifications` below the user's local
application data. Not in the registry: Wine saves a user's hive as one text file with three characters for a byte, so a large schedule would
be written again with every change of any setting, and an entry would be on the disk only after that save. A file is written under another
name, synced and renamed; then it is there, and a damaged one costs one notification.

| | |
| --- | --- |
| New messages of the pipe | `WEX_TOAST_SCHEDULE` (as `WEX_TOAST_SHOW`, plus the time, id, snooze interval and count, sound, kind and the XML), `WEX_TOAST_UNSCHEDULE` (id), `WEX_TOAST_LIST` (answers one message per notification) |
| Who may schedule | whoever may show a notification in step 1, by the same check of the caller |
| Who may see and remove one | the application that made it, by its package family or registered id, never by what the message says |
| The XML | at most 5 KB, as on Windows; the shell keeps it as bytes and gives it back only to its owner (`GetScheduledToastNotifications` has to return it). The shell does not parse it: title, text, sound and kind come from the program's side as in step 1, and are checked the same way |
| The picture | scaled to 64 pixels in the program's process, at most 16 KB in the file |
| Limits | 4096 of an application, as on Windows, and 8 MB for all of a user's; above either the error is Windows' for the number, 80070718 (`ERROR_NOT_ENOUGH_QUOTA`) |
| What an entry has | version, time in UTC, id, snooze interval and count, sound, kind, texts, picture, XML, the owner's package family or registered id, the logon that made it. **Never** the owner's name or icon, which are looked up when it is shown, and never the name of a file, a program or a command. What a click starts (step 3) comes from the package's registration |
| When `AddToSchedule` returns | success only after the file is synced and renamed. No shell, a refused message or a failed write is an error for the application, never a silent success. The program's side gives every entry a number of its own; after a timeout it withdraws the entry by that number, so that a second try does not make a second alarm |
| Notifications turned off | `AddToSchedule` takes the entry. At its time it is neither shown nor heard, an alarm too, and it is removed and logged. (Ours to decide: Windows is not measured) |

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

- **The time.** The shell waits for the next entry's time, but never longer than 30 seconds, looks at the folder again and compares with the time in UTC. It does not rely on
  messages: `WM_TIMECHANGE` is sent only by our own Date and Time applet, not after a correction by NTP or `timedatectl`, and nothing sends
  `WM_POWERBROADCAST`. This covers standby, NTP, a clock set by hand and a change of the time zone.
- **Claiming.** A shell claims a due entry by renaming its file; the new name has the logon, the time of the claim and the number of tries. Both
  names are in the same folder, or the renaming would not be one step. Of two shells only one can succeed, so two sessions of one user need no mutex that another program could hold. The session in use claims at once; one that is locked
  or in the background waits 5 seconds first, so that the notification comes where the user is.
- **Neither lost nor twice.** Claimed means "due"; when it is on the screen the file is renamed once more to "shown". A plain one is then removed, an
  alarm when the user has answered. A shell that starts again **in the same logon** shows what is due and not shown, an alarm that has no
  answer, and what became due while no shell ran. It is shown twice only if the shell ends between the screen and the second renaming.
- **A claim whose shell has died.** The next shell of the same logon takes it back when it starts. The shell of another session of the user takes it
  when the claim is older than a minute, is not marked "shown", and no shell answers on the pipe of the session that claimed it; again by
  renaming, so that only one can. This counts as a try.
- **A limit on tries.** The second try is without the picture. After that the entry is removed and logged, so that a notification that ends the shell
  cannot keep it from staying up.
- **Another logon.** What became due while the computer was off or nobody was logged on is not shown, an alarm too, as Windows does it for a machine
  that was off; nor is an alarm of an earlier logon that had no answer. The logon needs an identifier that differs for each one here; which one is
  to be shown in the lab before code.
- **A wrong clock at the start** (a machine with another system can be hours off until NTP corrects it): what has passed is not removed at once but
  set aside for a day. If the time goes back before it, it counts again.
- **Unscheduling one that is on the screen** succeeds and leaves it there; `ToastNotifier.Hide` takes it away.
- **An application that is uninstalled,** or whose registration for the user is removed, loses its entries in the same step. When the shell finds
  entries of an application that is not there, it hides them, since an update may be running, and removes them after 7 days.
- **What is read from the files is not trusted.** Any program of the user can write there; there is no place that only the shell can write, because
  all programs of a user are one Unix user here. We accept that: such a program can also draw the window itself. Only plain files are read, no
  links, the size is checked before the content, and every length and number as in a message of the pipe. An entry of another version or a
  damaged one is removed and logged. A program with low integrity or in a container must not be able to write there: a row of the test.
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
   end is seen. An alarm already stays until it is clicked, though it has no buttons yet.
2. Sound, also for step 1. Both go into the same batch, so that no timer ends silently in a release.
3. Alarms with Snooze and Dismiss.

Each is a review of its own. The shell's changes need a logon test on X11 and Wayland, as step 1.

## For containers (BXAML-96)

The caller is identified by its token, and nothing here reads a path that the application names: the picture and the XML are read in its process.
A contained application needs no more than step 1's pipe.

## Tests

- Two shells of one user: one entry due, shown once, in the session in use. That a second session of the same user sees the folder and the names.
- The shell ends before, between and after the two renamings; it ends at every try.
- A new logon with entries that passed and an alarm without an answer: nothing is shown. The clock set back before them: they are shown.
- The clock set forward and back without any message, and standby.
- Damaged files, a link, a file that is too large, an entry of another version.
- A program with low integrity and one in a container cannot write to the folder.
- `AddToSchedule` with a shell that does not answer: an error, and no entry afterwards.
- An application uninstalled, and one that is away for a moment.
