<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a link with a packaged application (design, 2026-12-26)

Status: second version, after the first review (BXAML-142); the measurement on Windows is still missing. Written: the catalog's lines, the
broker's request and the view's end (`ActivateForProtocol` works). Not written: registration, shell32, the launcher, XamlShim, full-trust programs, so for
a user nothing has changed yet. It covers links with a scheme of an application's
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

Also to be measured: whether an application in the background may launch a link (if not, the broker needs that rule).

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

* A program id of ours per application and scheme, `WexApp.` and a hash, with `Application\AppUserModelID` and the name. The ids of a scheme stand
  under `HKCU\Software\Classes\SCHEME\OpenWithProgids`, as those of a file type do. What is ours is also in a list, as with the shortcuts.
* The scheme's own key gets `URL Protocol` only when the merged `HKEY_CLASSES_ROOT` has no such key at all, in whatever form. **It never takes a
  scheme from another program** and never writes the user's choice.
* Removal deletes our own values, and a key only when it is empty then. Never a tree.
* `wex_record_forbidden_protocol` is asked again here and at the lookup: a record may name such a scheme and be valid.
* Everything stands behind the `UwpCompatibility` switch, shell32's part too. Switched off, the registration goes.

**3. Who opens a link.** `SHELL_execute_url` in shell32, for every caller, `LaunchUriAsync` included:

1. the user's choice, when it names one of these program ids and that id is still there;
2. the scheme's own command, as today (a browser for `http` stays what it is);
3. otherwise the application that declares the scheme, from `OpenWithProgids`; of several the first by its id. (Windows asks. That is a later step,
   with "Open with" for files, and gets a line in OPEN_STEPS.) An id whose package is gone ends in the ordinary "no application" error.

**An elevated caller skips 1 and 3 completely**: only the scheme's command, and without one an access-denied error that is shown. So it takes nothing
from the part of the registry that every program of the user can write, and a packaged browser as the user's choice breaks no link in an elevated program.

A packaged mail program never gets `mailto:` until the user can choose it: our own registry has a command for `http`, `https` and `mailto`,
and there is no place to choose yet. Line for OPEN_STEPS.

`AssocQueryString` answers with the application's name for a scheme without a command: Edge and Chromium ask for it before they show their question.

**4. The way to the application** (`wine/appservice_broker.h`, `appservicebroker/activate.c`). `ACTIVATE` carries a kind, the application's id and the
link, in chunks from the start: 32,767 characters do not fit one pipe message. A longer link is refused, never cut.

* **The broker starts the application, not the caller.** This differs from the file design, which had the caller start it suspended and report it. A packaged
  caller cannot: a token with a package gets no other one. The broker does this for app services already, with the same rights: it is an ordinary,
  unelevated program of the user and serves only such callers. It keeps the handle of the process, so the id it compares cannot be used again.
* The started process carries a hint in its environment (`WINE_APPSERVICE_ACTIVATION`), which it removes at once, and asks with `LISTEN`. Only the broker says
  whether it was started for a link; then the link follows. Links that come while the application starts wait for that process.
* An application that runs has registered with `LISTEN` when its catalog record has `x-protocol` lines (files: or `x-filetype`). `Activated` is raised on the
  view's thread; a minimized window comes back first. The program that asked, if it is the one in front, then gives the front to the application
  (`AllowSetForegroundWindow` does nothing here, so the application could not take it). One that is not in front cannot, as on Windows (to be measured).
* One request at a time for each process, 16 in all, counted in the broker's total. 10 s to send it, 60 s for the application to start, 30 s to take it; then
  the caller gets Windows' own errors (`E_APPLICATION_ACTIVATION_TIMED_OUT`, `..._EXEC_FAILURE`), not a second process.
* A malformed request is answered with `E_INVALIDARG` and does not end the connection, which the caller's app services share.
* The form of a link is checked by one function (`wine/wex_link.h`), for the caller, the broker and the full-trust programs: a scheme by the catalog's rule
  in capitals or not, a colon, no control characters. It is not compared with the application's own schemes if Windows does not (to be measured).
* The URI is in no log, traces included: links carry sign-in codes. No message that is on by default names more than its scheme.
* **Containers** (BXAML-96): a link carries no rights, so unlike a file it needs no handle and no second check. A container may launch a link on
  Windows, and the application at the other end must take it for untrusted text. Until containers exist the rule for files applies.

**5. What the application gets.** `ProtocolActivatedEventArgs`: `Uri`, `Kind` Protocol, `PreviousExecutionState`,
`CallerPackageFamilyName` (from the caller's token, by the broker; empty for a program without a package), `Data` NULL. XamlShim calls
`OnActivated`; `OnLaunched` is not called, also not when the link starts the application.

**6. Full-trust programs** (Notepad, Terminal) get the URI on their command line, by the shell and without the broker, as files do.
The program comes from the catalog. No rule about callers is needed: a low program starts one with its own low token, as it can start any program.
How the link is written there: "The link is data" below; what Windows does with quotes and spaces is on the list of measurements. `ActivateForProtocol`
answers `E_APPLICATION_NOT_REGISTERED` for them, as `ActivateForFile` does on Windows (measured for files).

**7. `LaunchUriAsync`** answers FALSE for `file:` and starts nothing. That is what Microsoft documents; today ours opens it. It decides by
the scheme of the `Uri` object, not by the text, and hands over the scheme it found: `ShellExecute` alone would also try a string as a file name.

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
  arguments. There it is made by one function: the program from the catalog, then the link as one argument in quotes. The link passes the same check as for
  the broker (control characters are refused, not escaped), and it begins with the scheme that was looked up, so it can never look like an option.
  Quotes and spaces become `%22` and `%20`; **all** backslashes before the closing quote are doubled. A command line that gets too long is refused. No shell, no
  `cmd.exe` and no command template of the registry is in between. If the manifest's `Parameters` have a placeholder, it is replaced once, and the
  result is not looked at again.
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

1. Catalog lines, with a test beside that of the file types. **Done** (`claude/protocol-catalog`).
2. The broker's request, with a test for each refusal; the view and its arguments. **Written** (`claude/protocol-broker`, Wine `claude/protocol-delivery`).
3. Measurement on Windows 10; what it changes here.
4. XamlShim: `OnActivated`. **Written** (`wex/link-activation`); Calculator in the lab: opened by a link, brought to the front from behind another window and back from
   the taskbar, and typing arrives each time.
5. Registration, shell32 and the launcher. **From here on a link opens something.** Before it is released, Edge: the question comes and names the application, and
   "no" starts nothing.
6. Full-trust programs. Then files, on the same request.

Test of step 6: a link with quotes, a backslash at its end, `%20`, a space and an ampersand; the argument that the program receives is compared byte by byte,
with what the design says and with what Windows gives (measured with the same link).

Tests at the end: Clock (`ms-clock:`) and Calculator (`calculator:`) from the Run window and from a page in Edge, running and not
running; our own two packages for every row of the measurement, x64 and x86.
