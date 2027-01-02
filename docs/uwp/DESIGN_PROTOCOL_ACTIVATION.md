<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a link with a packaged application (design, 2026-12-26)

Status: first version, before the measurement and the review (BXAML-142). Of it only the catalog's lines are written. It covers links with a scheme of an application's
own (`ms-clock:`, `calculator:`), from `ShellExecute`, `Launcher.LaunchUriAsync` and `ActivateForProtocol`. It uses the way
of [DESIGN_FILE_ACTIVATION.md](DESIGN_FILE_ACTIVATION.md) and says here only what is different. **Links come first, files
second**: a link is a string without rights attached, so the common part can be built and tested with the simpler of the two.

## Today (read in the code)

* `ShellExecute` knows a scheme by `HKCR\SCHEME\shell\open\command` only. `LaunchUriAsync` hands every URI to `ShellExecute`.
* `ActivateForProtocol` is a stub. The catalog has no schemes. The view knows `ActivationKind_Launch` only.
* The shell has no items for URIs (`SHParseDisplayName("name:rest")` fails), so a program has nothing to pass to
  `ActivateForProtocol` in the documented way.

## What Windows does

Read in the registry of a Windows 11 computer, for the Calculator:

* `HKCU\Software\Classes\calculator` has `URL Protocol` and a description, **no command**;
* a program id of its own (`AppX...`) per package, application and scheme has the application's id in `Application\AppUserModelID`, and
  `Shell\open` with the contract `Windows.Protocol`; the command is a `DelegateExecute` object;
* the user's choice is `...\Shell\Associations\UrlAssociations\SCHEME\UserChoice`, as for other programs.

Documented by Microsoft: `LaunchUriAsync` refuses URIs of the local zone (`file:///`), and answers FALSE when nothing was started. In the
manifest schema a name is `[a-z][-a-z0-9.+]*`, 2 to 39 characters (since 2019 up to 2048 characters, any form).

**To be measured** on Windows 10, with our own packages (prepared, `proto`): the event of a view application that runs or not;
schemes it does not declare; long URIs; elevated callers; a full-trust program, with and without `Parameters`; `file:` and unknown
schemes with `LaunchUriAsync`; two applications for one scheme. Where the sections below say "expected", the measurement decides.

## Proposal

**1. Catalog.** `wexappx` reads `windows.protocol` and writes `x-protocol <AppId> <scheme>` lines, checked in `wex_appx_record.h` for the
writer and the reader: a lower-case letter, then lower-case letters, digits, `-`, `.`, `+`; 2 to 39 characters. Another
name is left out with a word, as a file type is. Schemes no application may take are left out too: those that this system
gives a meaning of its own (`file`, `shell`, `javascript`, `vbscript`, `about`, `res`, `ms-its`, `mk`, `search-ms`, `ms-appx`, `ms-appdata`,
`ms-resource`) and the names of file classes that run something (`exefile`, `batfile` and the like: a scheme and a file class
share one place in the registry). The list is policy, as with file types, and never makes a record invalid.
`Parameters` of a full-trust program is a second field, once it is measured what Windows does with it.

**2. Registration.** By `wexappx menu`, which already runs in every user's session when packages come or go, for the user's packages
and those of every user. So it is always the user's own registry, and nothing has to go through session 0.

* A program id of ours per application and scheme, `WexApp.` and a hash, with `Application\AppUserModelID` and the name. What is ours
  is in a list, as with the shortcuts; only what is on it and still ours is changed or removed.
* `HKCU\Software\Classes\SCHEME` with `URL Protocol` only when nobody has the scheme. **It never takes a scheme from another program** and
  never writes the user's choice.

**3. Who opens a link.** `SHELL_execute_url` in shell32, for every caller, `LaunchUriAsync` included:

1. the user's choice, when it names one of these program ids;
2. the scheme's own command, as today (a browser for `http` stays what it is);
3. otherwise the application that declares the scheme; of several the first by its id. (Windows asks. That is a later step, with
   "Open with" for files, and gets a line in OPEN_STEPS.)

The id comes from the registry, which any program of the user can write. That is no more than such a program can do anyway: the server takes the
program that runs only from its own catalog.

**4. The way to the application.** The request to the broker is that of the files, with another kind: application, kind `protocol`, one
string. The broker looks at its form: a scheme by the rule above, a colon, no control characters, at most 32,767 characters. It does not
compare it with the application's schemes if Windows does not. Everything else (one process and one use, 60 seconds, the suspended start,
the hint in the environment, the application that runs already, elevated callers and containers refused) stays word for word.

* The URI is never on the command line of a view application, and in no log: links carry sign-in codes.
* **Containers** (BXAML-96): a link carries no rights, so unlike a file it needs no handle and no second check. A container may launch a link on
  Windows, and the application at the other end must take it for untrusted text. Until containers exist the rule for files applies.

**5. What the application gets.** `ProtocolActivatedEventArgs`: `Uri`, `Kind` Protocol, `PreviousExecutionState`,
`CallerPackageFamilyName` (from the caller's token, by the broker; empty for a program without a package), `Data` NULL. XamlShim calls
`OnActivated`; `OnLaunched` is not called, also not when the link starts the application.

**6. Full-trust programs** (Notepad, Terminal) get the URI on their command line, by the shell and without the broker, as files do.
How it is written there: "The link is data" below; what Windows does with quotes and spaces is on the list of measurements.

**7. `LaunchUriAsync`** answers FALSE for `file:` and starts nothing. That is what Microsoft documents; today ours opens it.

**8. `ActivateForProtocol`** takes the URI of the first item (`SIGDN_URL`). Items for URIs are a small part of shell32's own; without
them only a program that brings its own item reaches this method. shell32 and the launcher use an internal entry of twinapi.appcore
instead, with the same checks.

## Who may start an application by a link

| Who | On this way |
|---|---|
| An ordinary program of the user | Yes, without a question. It can start every program of the user anyway. |
| A page in a browser | The page cannot; the browser can, and it asks the user first (Edge and Chromium do that themselves, before they call the shell). We add no second question and take none away. **To be tested with Edge before step 5 is released:** the question comes, and "no" starts nothing. |
| A sandboxed part of a browser, any low or restricted program, a container | No: the broker refuses it by its token, as for files. In shell32 it ends there too, before anything is started. The browser's own ordinary process does the asking and the starting. |
| An elevated program | Not in the first part: `ActivateForProtocol` gives `E_ACCESSDENIED`, and `ShellExecute` fails. On Windows the application starts as an ordinary one (to be measured); ours can when the shell does it for the elevated program, as it does for a plain start today. |
| Another user, another session | No: one broker per user and session. |

The broker knows who asks from the pipe, never from the message. The rule stands in one function that files and links share.

## The link is data

* **View applications:** never on a command line and never in the environment. It goes over the broker's pipe as a counted string and comes out
  as `ProtocolActivatedEventArgs.Uri`. The process is started with the command line of its record and nothing else.
* **Full-trust programs are the one exception**, because it is the interface these programs have: on Windows too they find the link among their
  arguments. There it is made by one function: the program from the catalog, then the link as one argument in quotes, with quotes, spaces
  and control characters escaped as `%XX` and a backslash before the closing quote doubled. So it cannot end the argument or add one. No
  shell and no `cmd.exe` is in between: `CreateProcess` with the program's path given separately.
* The scheme's text is used to look something up in the registry only after it has passed the rule of the catalog (no `\`, so it cannot leave its key).

## The questions a reviewer will ask

| Question | Answer |
|---|---|
| Can a package take `http` or `mailto` from the user's browser or mail program? | No: a command that is registered comes first, unless the user has chosen the application. |
| Can a link start a program that is not installed as a package? | Not by this way: the server knows only its catalog. |
| Does a caller learn whether an application is installed? | Yes, by FALSE. On Windows too. |

## Not part of this

`LaunchUriForResultsAsync`, `QueryUriSupportAsync`, `ReturnResults`, launcher options (a preferred application, a fall-back address), a choice between
several applications. They get lines in OPEN_STEPS when the first part is in.

## Order of work

1. Catalog lines, with a test beside that of the file types. They change nothing for the user.
2. Measurement on Windows 10; the second version of this design.
3. The broker's request, with a test for each refusal.
4. View and arguments; XamlShim.
5. Registration, shell32 and the launcher. **From here on a link opens something.**
6. Full-trust programs. Then files, on the same request.

Tests at the end: Clock (`ms-clock:`) and Calculator (`calculator:`) from the Run window and from a page in Edge, running and not
running; our own two packages for every row of the measurement, x64 and x86.
