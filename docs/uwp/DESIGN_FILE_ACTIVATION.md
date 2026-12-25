<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a file with a packaged application (design, 2026-12-24)

Status: second version, after the first review; nothing is built (BXAML-109). It covers "Open with" and a double click
in the Explorer, for every application that declares file types. Protocols (`mailto:`), `Launcher.LaunchFileAsync` from
inside an application and other verbs can use the same way later and are not part of this.

## Today (read in the code)

* `ActivateForFile` is a stub. `ActivateApplication` starts the application **in the caller's own process, with a copy
  of the caller's own token**; the server checks the name and the program against its catalog. So a new application
  never has more rights than the one who started it.
* Every start makes a new process, also when the application runs already. Windows gives a second start to the running
  one, unless the application asks for several instances.
* The catalog has no file types, and the view only knows the plain start (`ActivationKind_Launch`).

## The rule everything rests on

**This way exists only between processes that are not elevated.** The broker is an ordinary process of the user; any
program of that user at the same level can influence it, so it can protect nothing above itself. Therefore:

* an elevated application does not register for files and does not ask the broker for an activation at its start. The
  application checks this itself, on its own token;
* an elevated caller gets `E_ACCESSDENIED` from `ActivateForFile` before anything is started, until there is a design
  for that level. AppContainers and restricted or low callers get the same;
* the broker refuses all of these as well, as a second line.

An elevated instance is thus not known to the broker: a double click starts a second one with the caller's own token,
as every start does today.

## Proposal

**1. File types.** `wexappx` reads `windows.fileTypeAssociation` and writes `x-filetype <AppId> <name> <.ext>` lines
(`x-`: older readers skip them). The form is checked in `wex_appx_record.h`, for the writer and the reader: one dot, no
separator, a limited length, compared without regard to case. Extensions that no application may take (`.exe`, `.com`,
`.bat`, `.cmd`, `.lnk`, `.msi`, `.reg`, `.scr` and the like) are refused.

For the Explorer it registers a program id of its own per application and adds it to `OpenWithProgids` of each
extension. **The registration follows the package:** one that is installed for one user goes to that user's
`Software\Classes`, one for all users through session 0 to the machine. Uninstalling removes both, and only what is still
ours. It **never becomes the default** by itself: that stays the user's choice.

**2. The way of a file.** `ActivateForFile` (behind the same `UwpCompatibility` gate as `ActivateApplication`) sends the
broker of its user and session a request: application, verb, full paths. The broker

1. knows the caller from the pipe, never from the message, and applies the rule above;
2. checks that the application declares the type of each file;
3. checks each file: first the form of its path (no `\\.\`, no pipes, devices or DOS device names), then by opening it for
   reading **as the caller**, as a file and not a directory, with identification only for a server at the other end
   (`SECURITY_SQOS_PRESENT`), then with `GetFileType`. This runs on a thread of its own with a time limit, so that a dead
   network share does not hold the broker;
4. hands on the path **as the caller gave it**, if it leads to the file that was opened; otherwise it refuses. The path
   of the handle would show the user the target of a link instead of what they clicked;
5. keeps the request for one process and one use, at most 60 seconds. Its number is only a name inside the broker and
   no secret: the process is the key.

* *The application does not run (or only elevated):* the caller starts it **suspended**, reports it, lets it run, and
  keeps the process handle until the broker has answered, so that the process id cannot be used again. The broker takes
  only a process of the expected package, user, session and level that started after the request and has not asked yet.
  The new process asks the broker for its activation; nothing is on its command line.
* *It runs:* an application that declares file types has registered with the broker at its start (application from its
  token, as service hosts do today). The caller, which has the foreground, allows it to take the foreground. A suspended
  application is resumed first; then it raises `Activated` on the thread of its view and answers. Without an answer in
  time the caller gets an error, not a second process.

**3. What the application gets.** `FileActivatedEventArgs` with `Files`, `Verb`, `PreviousExecutionState`; each file a
`StorageFile` of that path, the same class as from the file dialog. XamlShim calls `OnFileActivated` instead of
`OnLaunched`. The application opens the file **with its own token**: reading and writing as far as that user may, nothing
is granted in addition.

## The three questions

| Question | Answer |
|---|---|
| Which access does the application get? | None from us. It gets a name and uses its own rights, which are those of the user. |
| Who checks that the user may read the file? | The file system, when the application opens it with the user's rights. The broker's check before that is for a clear error, not for safety. |
| Can a program hand over a file with more rights than it has? | No: a new application runs with the caller's token, and an elevated one takes no files on this way at all. |

Between the check and the opening someone may replace the file. The application then opens the other one with the same
user's rights, which that program could do itself. **This stops being true with containers (BXAML-96):** then the
application must get the opened handle instead of a name. The request has room for that (a kind per file), and containers
must not be switched on for file activation before it is used.

## Limits

One request has at most 256 files, 32,767 characters per path and **1 MB in all**. One longer than a pipe message (64 KB)
is sent in chunks like the messages of the app services (`FIRST`, `LAST`, the whole length in the first one) and counts
in the broker's existing total. One request in flight per caller, 16 per broker; a larger or malformed one ends the
connection. Paths are not written to any log.

## Measurements on Windows before the code

With our own test package and an extension of its own (`.wextest`), in a lab machine, not on the host:

1. A cold and a warm start: order of the events, `PreviousExecutionState`, thread, foreground; one event for several
   files? Which path does the application see for a file behind a link or a `subst` drive?
2. An undeclared extension, a missing file (alone, and one of several), a file without read permission, a directory:
   which error, and does the application start and show a message of its own?
3. An ordinary caller while the application runs elevated: refused, or a second instance? Should Windows refuse, that
   goes to the reviewer before anything follows it.
4. Is `Files` writable for a file that the user may only read?

## Order of work

Measurements; catalog and registration; broker with its tests (each refusal above is one); view and arguments; XamlShim;
the Explorer's menu. Up to the menu nothing changes for the user. Then Media Player with the files of `tests/media`,
Notepad and Photos on an image.
