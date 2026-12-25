<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a file with a packaged application (design, 2026-12-24)

Status: for review, nothing is built (BXAML-109). It covers "Open with" and a double click in the Explorer, for every
application that declares file types. Protocols (`mailto:`), `Launcher.LaunchFileAsync` from inside an application and
other verbs can use the same way later and are not part of this.

## Today (read in the code)

* `ActivateForFile` is a stub. `ActivateApplication` starts the application **in the caller's own process, with a copy
  of the caller's own token**; the server checks the name and the program against its catalog. So a new application
  never has more rights than the one who started it.
* Every start makes a new process, also when the application runs already. Windows gives a second start to the running
  one, unless the application asks for several instances.
* The catalog has no file types, and the view only knows the plain start (`ActivationKind_Launch`).

## Proposal

**1. File types.** `wexappx` reads `windows.fileTypeAssociation` and writes `x-filetype <AppId> <name> <.ext>` lines (`x-`:
older readers skip them; the same header checks them for writer and reader). For the Explorer it registers a program id
of its own per application and adds it to `OpenWithProgids` of each extension, through session 0 like all machine
settings. It **never becomes the default** by itself: that stays the user's choice.

**2. The way of a file.** The caller's `ActivateForFile` sends the broker of its user and session a new request:
application, verb, paths. The broker

1. knows the caller from the pipe, never from the message, and refuses another user or session (as today). It also
   refuses AppContainers and restricted callers for now;
2. checks that the application declares the type of each file (what Windows does with an undeclared one: see
   Measurements);
3. opens each file for reading **as the caller** (impersonation) and takes the path from that handle. What the caller
   cannot read, a directory, a device or a pipe is refused, and then the whole request is;
4. keeps the request under a random number for one process and one use, for at most 60 seconds.

* *The application does not run:* the broker tells the caller to start it, and the caller does that as today, with its
  own token. The caller reports the process; the broker ties the request to it only if the process has the expected
  package identity and the caller's user, session and integrity level. The new process asks the broker for its
  activation. It is found by the process, not by a number on the command line.
* *It runs:* the application has registered with the broker at its start (application from its token, as service hosts
  do today). It gets the request on that pipe and raises `Activated` on the thread of its view.

**3. What the application gets.** `FileActivatedEventArgs` with `Files`, `Verb`, `PreviousExecutionState`; each file a
`StorageFile` of the path from step 3, the same class as from the file dialog. XamlShim calls `OnFileActivated` instead
of `OnLaunched`. The application opens the file **with its own token**: reading and writing as far as that user may,
nothing is granted in addition.

## The three questions

| Question | Answer |
|---|---|
| Which access does the application get? | None from us. It gets a name and uses its own rights, which are those of the user. |
| Who checks that the user may read the file? | The broker, by opening it as the caller; afterwards the file system again, when the application opens it. A check only in the caller's process would be worthless, since the caller could leave it out. |
| Can a program hand over a file with more rights than it has? | Not by a new start: it runs with the caller's token. **A running application is the risk**, since it may run with a higher integrity level (as administrator). The broker therefore only delivers when the caller's level is at least the application's, and otherwise answers `E_ACCESSDENIED`; it does not start a second process instead. |

What remains: between the check and the opening, someone may replace the file. The application then opens the other one
with the user's own rights, which that program could do itself as long as both are the same user at the same level.
**This stops being true with containers (BXAML-96):** then the application must get the opened handle instead of a
name. The request has room for that (a kind per file), and containers must not be switched on for file activation before
it is used.

## Limits

At most 256 files and 32,767 characters per path; one request in flight per caller and 16 per broker; larger or malformed
requests end the connection. Nothing from a request reaches a command line. Paths are not written to any log.

## Measurements on Windows before the code

With our own test package and an extension of its own (`.wextest`), in a lab machine, not on the host:

1. A cold and a warm start: order of the events, `PreviousExecutionState`, thread; one event for several files?
2. An undeclared extension, a missing file, a file without read permission, a directory: which error, and is the
   application started?
3. The caller's level below the running application's.
4. Is `Files` writable for a file that the user may only read?

## Order of work

Measurements; catalog and registration; broker with its tests (each refusal above is one); view and arguments; XamlShim;
the Explorer's menu. Up to the menu nothing changes for the user. Then Media Player with the files of `tests/media`,
Notepad and Photos on an image.

## For the reviewer

1. Is refusing right for a caller of a lower level, or should a second process start with the caller's token? Windows'
   answer (measurement 3) should decide, unless it is the weaker one.
2. The caller reports the process it started. Is the check of identity, user, session and level enough, or should the
   server tell the broker who the parent is?
3. Registration at every start gives each application a pipe to the broker, and the broker then runs whenever one
   does. Acceptable, or only for applications that declare file types? I would take the second.
