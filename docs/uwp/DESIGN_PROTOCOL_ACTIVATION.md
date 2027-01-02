<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Opening a link with a packaged application (design, 2026-12-26)

Status: accepted (BXAML-142), third version with the points of the last review. Written: the catalog's lines, the
broker's request and the view's end (`ActivateForProtocol` works). Not written: registration, shell32, the launcher, full-trust programs, so for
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

**Measured** on Windows 10 (19045), 2026-12-26, with our own packages (`proto`): a view application, a full-trust program, and two more
schemes (one with `Parameters`, one that both applications declare).

| Case | What Windows did |
|---|---|
| View application, not running | `Activated` with kind Protocol, previous state NotRunning; the caller gets the process id; the window is in front |
| It runs | the same process: `Load` again, then `Activated`, previous state Running |
| The caller is not in front | the application comes to the front all the same |
| A scheme it does not declare, `http` too, by `ActivateForProtocol` | delivered: the scheme is not compared |
| The text | as it was given: `%20` stays, two spaces stay; the scheme in small letters |
| 2,000 characters; 40,000 | delivered; `E_INVALIDARG` before anything starts |
| An elevated caller, `ActivateForProtocol` and `ShellExecute` | works; the application starts as an ordinary one in its container |
| An application launches a link of another | TRUE; `CallerPackageFamilyName` is its family. Empty for programs without a package |
| `LaunchUriAsync` with `file:` | an application: FALSE, nothing starts. **A desktop program: TRUE, the file opens** |
| An unknown scheme | TRUE for both, and `ShellExecute` succeeds: Windows shows its own question ("get an app") |
| Two applications for one scheme | Windows asks which; nothing starts before the answer |
| Full-trust program, `ActivateForProtocol` | `E_APPLICATION_NOT_REGISTERED`, nothing starts |
| Full-trust program, `ShellExecute` | a new process each time. The link stands on the command line **as it is, without quotes and without escapes**: `"...\desk.exe" wexdesk:a%20b c&d="e"\` |
| The same with `Parameters="--uri %1 --end"` | the link in the place of `%1`, again as it is |
| What such a program asks with `AppInstance.GetActivatedEventArgs` | kind Protocol with the exact link |

Not measured: whether an application in the background may launch a link (if not, the broker needs that rule); `file:` from a full-trust program of a
package; how a scheme typed in capitals stands on a full-trust program's command line.

## Proposal

**1. Catalog.** `wexappx` reads `windows.protocol` and writes `x-protocol <AppId> <scheme>` lines, checked in `wex_appx_record.h` for the
writer and the reader: a lower-case letter, then lower-case letters, digits, `-`, `.`, `+`; 2 to 39 characters. Another
name is left out with a word, as a file type is. Schemes no application may take are left out too: those that this system
gives a meaning of its own (`file`, `shell`, `javascript`, `vbscript`, `about`, `res`, `ms-its`, `mk`, `search-ms`, `ms-appx`, `ms-appdata`,
`ms-resource`) and the names of file classes that run something (`exefile`, `batfile` and the like: a scheme and a file class
share one place in the registry). The list is policy, as with file types, and never makes a record invalid.
`Parameters` of a full-trust program is one more field, with `%1` as the link's place; `own_record_names` and `wex_record_valid_declaration` have to
take a line of that length then.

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
Windows does more here (measured: the application starts, as an ordinary one). That is a later step, by way of the user's shell, and gets a line in OPEN_STEPS.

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
  (`AllowSetForegroundWindow` does nothing here, so the application could not take it). **Different from Windows:** there the application comes to the front
  also for a caller that is not in front. Ours stays behind then, because the server lets only the program in front give the front away. Line for OPEN_STEPS.
* Four requests at a time for each process (the shell opens links for others), 16 in all, counted in the broker's total. An application that does not read
  what is sent to it gets no more links ("busy" for the caller), so it does not lose its app services for them. 10 s to send it, 60 s for the application to start, 30 s to take it; then
  the caller gets Windows' own errors (`E_APPLICATION_ACTIVATION_TIMED_OUT`, `..._EXEC_FAILURE`), not a second process.
* A malformed request is answered with `E_INVALIDARG` and does not end the connection, which the caller's app services share.
* The form of a link is checked by one function (`wine/wex_link.h`), for the caller, the broker and the full-trust programs: a scheme by the catalog's rule
  in capitals or not, a colon, no control characters. It is not compared with the application's own schemes, as on Windows.
* The URI is in no log of ours, traces included: links carry sign-in codes. No message that is on by default names more than its scheme. (Wine's own class
  for addresses, in iertutil, traces the text when somebody switches its channel on.)
* An application that was started in the ordinary way and does not listen yet gets a second process by a link. That is a short moment.
* **Containers** (BXAML-96): a link carries no rights, so unlike a file it needs no handle and no second check. A container may launch a link on
  Windows, and the application at the other end must take it for untrusted text. Until containers exist the rule for files applies.

**5. What the application gets.** `ProtocolActivatedEventArgs`: `Uri`, `Kind` Protocol, `PreviousExecutionState`,
`CallerPackageFamilyName` (from the caller's token, by the broker; empty for a program without a package), `Data` NULL. XamlShim calls
`OnActivated`; `OnLaunched` is not called, also not when the link starts the application.

**6. Full-trust programs** (Notepad, Terminal) get the URI on their command line, by the shell and without the broker, as files do.
The program comes from the catalog. No rule about callers is needed: a low program starts one with its own low token, as it can start any program.
How the link is written there: "The link is data" below. Each link starts a new process, as on Windows. `ActivateForProtocol`
answers `E_APPLICATION_NOT_REGISTERED` for them.

**7. `LaunchUriAsync`** answers FALSE for `file:` and starts nothing **when a view application asks**. For a desktop program, one of a package included (the test of `is_desktop_program`), it opens the file, as today: the
measurement corrects the second version, which followed the documentation. It decides by the scheme of the `Uri` object, not by the text, and hands over
the scheme it found: `ShellExecute` alone would also try a string as a file name. For an unknown scheme ours answers FALSE: Windows says TRUE because it
shows a question, and we show none.

**8. `ActivateForProtocol`** takes the URI of the first item (`SIGDN_URL`). Items for URIs are a small part of shell32's own; without
them only a program that brings its own item reaches this method. shell32 and the launcher use an internal entry of twinapi.appcore
instead, with the same checks.

## Who may start an application by a link

| Who | On this way |
|---|---|
| An ordinary program of the user | Yes, without a question. It can start every program of the user anyway. |
| A page in a browser | The page cannot; the browser can, and it asks the user first (Edge and Chromium do that themselves, before they call the shell). We add no second question and take none away. **To be tested with Edge before step 5 is released:** the question comes, and "no" starts nothing. |
| A sandboxed part of a browser, any low or restricted program, a container | No: the broker refuses it by its token, as for files. In shell32 it ends there too, before anything is started. The browser's own ordinary process does the asking and the starting. |
| An elevated program | Not in the first part: `ActivateForProtocol` gives `E_ACCESSDENIED`, and `ShellExecute` fails. On Windows the application starts as an ordinary one (measured); ours can when the shell does it for the elevated program, as it does for a plain start today. The link goes to the shell as data then, and the shell asks the broker like any other caller. |
| Another user, another session | No: one broker per user and session. |

The broker knows who asks from the pipe, never from the message. The rule stands in one function that files and links share.

## The link is data

* **View applications:** never on a command line and never in the environment. It goes over the broker's pipe as a counted string and comes out
  as `ProtocolActivatedEventArgs.Uri`. The process is started with the command line of its record and nothing else.
* **Full-trust programs are the one exception**, because it is the interface these programs have: on Windows too they find the link among their
  arguments. There it is made by one function: the program from the catalog, then the link as one argument. The link passes the same check as for
  the broker (control characters are refused, not escaped), and it begins with the scheme that was looked up, so it can never look like an option.
  **Changed by the measurement:** a space becomes `%20` and a quote `%22`, and the link is then written **without** quotes around it. It has nothing left that
  could end the argument, so backslashes need no doubling either. For every link without a space or a quote the command line is the one of Windows, byte
  for byte. For the others Windows gives several arguments, or none that can be read; ours stays one. In `Parameters` the manifest may have quotes around `%1`:
  when a quote follows `%1`, a backslash at the link's end (the last one is enough) becomes `%5C`, so it cannot take the closing quote with it.
  `%1` is replaced once, and the result is not looked at again. A command line that gets too long is refused. No shell, no
  `cmd.exe` and no command template of the registry is in between. `AppInstance.GetActivatedEventArgs` gives the link as the command line has it, a space as `%20`: the process has no other way to it. On Windows it is
  the link as it was typed.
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
3. Measurement on Windows 10; what it changes here. **Done** (this version): `file:` from desktop programs, the form of the command line, the front, elevated callers.
4. XamlShim: `OnActivated`. **Written** (`wex/link-activation`); Calculator in the lab: opened by a link, brought to the front from behind another window and back from
   the taskbar, and typing arrives each time.
5. Registration, shell32 and the launcher. **From here on a link opens something.** The wait for an application is up to two minutes, so `ShellExecute` does it
   on another thread and handles the messages of a thread with windows meanwhile (`MsgWaitForMultipleObjects`, sent messages only), unless the caller passes
   `SEE_MASK_NOASYNC`, which waits without. The launcher works on a thread of its own already. An application that opens a link of its own on its view's
   thread would wait for itself: there the shell asks and does not wait. Before it is released, Edge: the question comes and names the application, and
   "no" starts nothing.
6. Full-trust programs. Then files, on the same request.

Test of step 6: a link with quotes, a backslash at its end, `%20`, a space and an ampersand; the argument that the program receives is compared byte by byte,
with what the design says; and an ordinary link, where it has to be the command line of Windows (both are in the table above).

Tests at the end: Clock (`ms-clock:`) and Calculator (`calculator:`) from the Run window and from a page in Edge, running and not
running; our own two packages for every row of the measurement, x64 and x86.
