<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a file with a packaged application (design, 2026-12-24)

Status: third version, after two reviews and the measurements on Windows; nothing is built (BXAML-109). It covers "Open
with" and a double click in the Explorer, for every application that declares file types. Protocols (`mailto:`),
`Launcher.LaunchFileAsync` from inside an application and other verbs can use the same way later and are not part of this.

## What Windows does

Measured on Windows 10 22H2 with our own test packages (a view application and a full-trust program).

| Case | Result |
|---|---|
| One file, nothing runs | the process starts; `Activated` with `ActivationKind.File`, verb `open`, `PreviousExecutionState` ClosedByUser or NotRunning |
| Several files | one event with all of them |
| The application runs | the same process, `Activated` on the same thread, state Running, the window in front |
| A type the application does not declare | started all the same, the file can be read |
| A missing file, alone or among others | started; a `StorageFile` whose reading gives 0x80070002 |
| A file without read permission | started; reading gives 0x80070005 |
| A directory | started; a `StorageFolder` |
| A symbolic link, a `subst` drive | the path as the caller gave it |
| A read-only file (attribute or rights) | reading works, opening for writing gives 0x80070005 |
| An elevated caller | works; the application is an ordinary one, not elevated |
| A full-trust program, `ActivateForFile` | 0x80270254 |
| A full-trust program, double click | a new process each time, the path in quotes on its command line; `AppInstance.GetActivatedEventArgs` gives `FileActivatedEventArgs` |

So Windows refuses nothing. The application opens the files itself, with the user's rights, and shows what went wrong.

## Today (read in the code)

* `ActivateForFile` is a stub. `ActivateApplication` starts the application **in the caller's own process, with a copy
  of the caller's own token**; the server checks the name and the program against its catalog.
* Every start makes a new process, also when the application runs already.
* The catalog has no file types, and the view only knows the plain start (`ActivationKind_Launch`).

## The rule everything rests on

**This way exists only between processes with the same rights.** The broker is an ordinary process of the user; any
program of that user at the same level can influence it, so it can protect nothing above itself. Therefore:

* an elevated application does not register for files and does not ask the broker for an activation at its start. The
  application checks this itself, on its own token;
* an elevated caller gets `E_ACCESSDENIED` from `ActivateForFile` before anything is started. Windows lets it, and starts
  an ordinary application; ours can follow once a start with the session's ordinary token exists (a design of its own);
* AppContainers and restricted or low callers get the same;
* the broker refuses all of these as well, by their token, as a second line.

Since both ends have the same rights, the broker opens no file and checks no permission: the check would protect nobody.
**When applications run in containers (BXAML-96), that check comes back:** the broker then opens each file as the caller
and gives the application the opened handle. Otherwise a container could get a file that nobody was allowed to open, or
use an application to reach one. The request has room for it (a kind per file). Containers must not be switched on for
file activation before that is done.

## Proposal

**1. File types.** `wexappx` reads `windows.fileTypeAssociation` and writes `x-filetype <AppId> <name> <.ext>` lines
(`x-`: older readers skip them). The form is checked in `wex_appx_record.h`, for the writer and the reader: one dot, no
separator, a limited length, compared without regard to case. Extensions that no application may take (`.exe`, `.com`,
`.bat`, `.cmd`, `.lnk`, `.msi`, `.reg`, `.scr` and the like) are refused.

For the Explorer it registers a program id of its own per application and adds it to `OpenWithProgids` of each
extension. **The registration follows the package:** one that is installed for one user goes to that user's
`Software\Classes`, one for all users through session 0 to the machine. Uninstalling removes both, and only what is still
ours. It **never becomes the default** by itself: that stays the user's choice.

**2. View applications.** `ActivateForFile` (behind the same `UwpCompatibility` gate as `ActivateApplication`) sends the
broker of its user and session a request: application, verb, paths. The broker

1. knows the caller from the pipe, never from the message, and applies the rule above;
2. looks at the form of each path only: a full path, no `\\.\`, no pipe, device or DOS device name. It hands the path on
   as it is. A type that is not declared is no reason to refuse; the Explorer's menu does not offer the application for it;
3. keeps the request for one process and one use, at most 60 seconds. Its number is only a name inside the broker and
   no secret: the process is the key.

* *The application does not run (or only elevated):* the caller starts it **suspended**, reports it, lets it run, and
  keeps the process handle until the broker has answered, so that the process id cannot be used again. The broker takes
  only a process of the expected package, user, session and level that started after the request and has not asked yet.
  Nothing of the request is on the command line. The start carries a **hint in the environment**, as background starts do:
  "ask the broker for your activation". It is not trusted, and an application without declared types learns of its files
  this way too.
* *It runs:* an application that declares file types has registered with the broker at its start. The caller, which has
  the foreground, allows it to take the foreground. A suspended application is resumed first; then it raises `Activated`
  on the thread of its view and answers. Without an answer in time the caller gets an error, not a second process. A
  running application without declared types is not registered, and a new process is right for it.

**3. What the application gets.** `FileActivatedEventArgs` with `Files`, `Verb`, `PreviousExecutionState`. An item is made
from its path without opening it, also when nothing is there; whether it is a file, a folder or missing is found out in the
application, away from the thread of its view, so that a dead network share delays that application and nobody else.
(`GetFileFromPathAsync` does not give such an item.) XamlShim calls `OnFileActivated` instead of `OnLaunched`.

**4. Full-trust programs** (Notepad is one) go another way: `ActivateForFile` answers 0x80270254, and the shell starts them
like any other program, with the path on the command line. The program comes from the catalog and never from the request;
the path stands in quotes, and a path cannot contain one. `AppInstance.GetActivatedEventArgs` answers with the file. The
broker has no part in it.

## The three questions

| Question | Answer |
|---|---|
| Which access does the application get? | None from us. It gets a name and uses its own rights, which are those of the user. |
| Who checks that the user may read the file? | The file system, when the application opens it. |
| Can a program hand over a file with more rights than it has? | No: a new application runs with the caller's token, and an elevated one takes no files on this way at all. |

## Limits

One request has at most 256 files, 32,767 characters per path and **1 MB in all**. One longer than a pipe message (64 KB)
is sent in chunks like the messages of the app services (`FIRST`, `LAST`, the whole length in the first one) and counts
in the broker's existing total. One request in flight per caller, 16 per broker; a larger or malformed one ends the
connection. Paths are not written to any log.

## Still to measure

* A full-trust program with several files at once: one process, or one for each?
* An ordinary double click while an elevated instance runs.

## Order of work

Catalog and registration; broker with its tests (each refusal above is one); view and arguments; XamlShim; full-trust
programs; the Explorer's menu. Up to the menu nothing changes for the user. Then Media Player with the files of
`tests/media`, Notepad and Photos on an image.
