<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# App services between processes (design note, 2026-12-06)

Status (2026-12-14): phases 0 to 5 are done. Phases 0 to 3 shipped (batches 1178 to 1181), phase 4 (background
activation) in batch 1228; phase 5 (`FullTrustProcessLauncher`, XamlShim 0.3.13's `OnBackgroundActivated`) is approved
for batch 1229; the accept step (an open is answered once the provider accepts it, XamlShim 0.3.14) for batch 1230. Next is
phase 6, the Store (lab copy). The design below is the GO of 2026-12-06. Why: the Microsoft Store app (lab copy) waits forever at startup for its
desktop extension to reach it through the app service `StoreDesktopExtension-AppService` (`STORE_APP.md`, "The real
wait"). Users cannot get XAML applications such as the Calculator while the Store is blocked. App services are also a
general UWP feature: any packaged application may host one, and packaged and desktop programs may call it.

Sources: Microsoft's public API documentation of `Windows.ApplicationModel.AppService`,
`Windows.ApplicationModel.Activation.BackgroundActivatedEventArgs`, `Windows.ApplicationModel.Background` and
`Windows.ApplicationModel.FullTrustProcessLauncher`, the package manifest schema, and measurements of our own fixture
package on the Windows 11 host (phase 2). No Microsoft binaries are read; the Store is run only as a black box in the lab.

## What exists (Wine development 1208a993, WineExplorer master 4385c5b1)

| Piece | State |
|---|---|
| `AppServiceConnection` (`dlls/windows.applicationmodel/appservice.c`) | properties, `Close`; `OpenAsync` answers `AppServiceUnavailable`, `SendMessageAsync` a `Failure` response; `RequestReceived` and `ServiceClosed` handlers are dropped |
| `AppServiceRequest`, `AppServiceRequestReceivedEventArgs`, `AppServiceDeferral`, `AppServiceClosedEventArgs`, `AppServiceTriggerDetails` | missing (the last is not in the IDL either) |
| `CoreApplication.BackgroundActivated` (`dlls/twinapi.appcore/core_application.c:586`) | the handler is stored, never raised; no `IBackgroundActivatedEventArgs` or `IBackgroundTaskInstance` implementation |
| Activation (`dlls/twinapi.appcore/activation_manager.c`, `IApplicationActivationManager`) | `ActivateApplication` launches by AUMID with the package token and dependency PATH; every activation is `ActivationKind_Launch` |
| `FullTrustProcessLauncher` | missing (no IDL) |
| Package catalog (`src/programs/wexappx/wexappx.c`, records `appx-catalog\<FullName>.wexappx`) | keeps applications, in-process classes, dependencies; no app service or full-trust declarations. The server's reader (`server/uwp_context.c:532`, `:548`) rejects a record with an unknown line |
| `ValueSet` (`dlls/wintypes/propertyset.c`) | works in process; no serialization in wintypes. `windows.storage.applicationdata` has a text encoder for scalars and nested sets |
| Transport | `include/wine/wex_pipe.h` (message-mode pipes, on-demand brokers, caller identity through `NtQueryWexPipeCallerBinding`), used by the DWM, token and elevation brokers |

## Behaviour to match (documented, then measured in phase 2)

* `OpenAsync(PackageFamilyName, AppServiceName)` finds the application of that package whose manifest declares
  `<uap:Extension Category="windows.appService"><uap:AppService Name=.../>`. A declaration with an `EntryPoint`
  (out-of-process background task) and one without (in-process: the application's `OnBackgroundActivated`) are
  both allowed; the Store and the fixture use the second.
* The system activates the provider in the background: a running instance of that application receives
  `BackgroundActivated` in its own process; otherwise the application is started without a window and receives it.
  The event carries an `IBackgroundTaskInstance` whose `TriggerDetails` is an `AppServiceTriggerDetails` (`Name`,
  `CallerPackageFamilyName`, `AppServiceConnection`: the provider's end).
* Results: `Success`, `AppNotInstalled`, `AppUnavailable`, `AppServiceUnavailable`, `Unknown`, `RemoteSystem*`
  (not applicable), `NotAuthorized`.
* Messages are `ValueSet`s of primitive values, strings, arrays of them and nested `ValueSet`s.
  `SendMessageAsync` completes with the peer's `SendResponseAsync` value or a status (`Failure`,
  `ResourceLimitsExceeded`, `MessageSizeTooLarge`, `Unknown`). Both ends may send; requests may overlap; a request
  handler may take a deferral.
* Either end's `Close`, process exit or the background task's end raises `ServiceClosed` on the other end
  (`AppServiceClosedStatus`: `Completed`, `Canceled`, `ResourceLimitsExceeded`, `Unknown`) and fails its pending
  requests.
* `FullTrustProcessLauncher.LaunchFullTrustProcessForCurrentAppAsync()` (and the parameter-group overloads) starts
  the `desktop:Extension Category="windows.fullTrustProcess"` executable of the calling application's package, with
  the package identity. The Store starts `StoreDesktopExtension.exe` this way (two processes on Windows, the second
  two seconds after the first).

### Measured (phase 2, Windows 11 build 26300, x64 and x86 identical)

The fixture `tests/uwp/appservice` (README there) holds the expected lists, `expected-default.txt` and
`expected-single-declarer.txt`. The runs: the default package three times on x64 and twice on x86, the variant once
on each, and the 32/64 MB runs once on each.

* **Host:** all in-process services of a package are served by the application whose Id comes first, compared
  case-insensitively, among the applications that declare an in-process service. The variants:
  * Client and Provider: Client serves both services.
  * Provider first in the manifest: still Client, so the manifest order does not matter.
  * Only Provider declares: Provider serves.
  * Provider renamed AProvider: AProvider serves both, even while Client runs.
  * Provider renamed aProvider: aProvider serves. An ordinal compare would have picked Client.

  Ids that differ only in case (`Client` and `client`) pass MakeAppx, but registration refuses them (0x80073CF6), so
  the writer refuses them as well.
* **Background start:** the serving application's executable runs with `-ServerName:<AppId>.AppX<id>.mca` (the id:
  32 lowercase letters and digits). CreateView and Initialize run, then BackgroundActivated. An open goes to the
  running process when there is one. When the last connection closes, the process is suspended, not ended (§4 has
  our stand-in).
* **Background start in detail** (re-measured 2026-12-14, build 26300, `package.ps1 -NoClientService`): CreateView
  and Initialize on the view's thread, then Suspending and Resuming on that thread, then BackgroundActivated on
  another thread (neither the view's nor the main one). No SetWindow, Load, Run, view activation, EnteredBackground or
  LeavingBackground. Requests arrive on threadpool threads. When the caller closes, the task gets Canceled with
  reason 7 (SystemPolicy) and the provider's `ServiceClosed` is not raised, though the fixture subscribes to it.
  Suspending follows in the same millisecond as the last task's Canceled (the earlier "about 0.5 s" was the runner's
  polling). The next open raises Resuming on the view's thread, then BackgroundActivated. `InstanceId` is a fresh
  GUID per task. A user launch of the Client for comparison: CreateView, Initialize, SetWindow, Load, view
  activation (Launch), Run, LeavingBackground.
* **Names:** case-insensitive, and the provider sees the caller's casing. MakeAppx refuses a duplicate name in one
  package.
* **Statuses:**

  | Case | Result |
  |---|---|
  | Unknown family | 1 |
  | Unknown name | 3 |
  | Empty family or name | throws 0x8000000E |
  | Send before open | 0x8000000E |
  | Send after close | 0x80000013 |
  | Reopen after close | 0 |
  | Second `SendResponseAsync` | 0x8000000E |
  | A request completed without a response | status 0, empty message |
* **Values:** every documented type, arrays, nested sets and null round-trip unchanged. A `Uri` object fails with
  0x8007065E.
* **Sizes:** strings of up to 33,554,432 characters (64 MB of UTF-16) went through on x64 and x86, so Windows hit no
  limit.
* **Concurrency:** a deferral works, a callback to the client during a request works, and four concurrent requests
  are all answered. Close raises no `ServiceClosed` on the closing side.
* **Callers:** a desktop program without identity can open the services. The provider sees no family.
* **Full trust:** the process gets `/InvokerPRAID: <AppId>[ <group parameters>]` and runs as the invoking
  application. An unknown group gives 0x80070057.

## Design

### 1. Catalog (wexappx, then the server reader)

New record lines, printable ASCII and at most four fields as the format requires:

    appservice<TAB><AppId><TAB><Name>[<TAB><EntryPoint>]
    fulltrust<TAB><AppId><TAB><Executable relative to root>[<TAB><ParameterGroup>=<Parameters>]

    x-<anything><TAB>...        reserved: readers skip the line

(one `fulltrust` line per parameter group; the group name and parameters are checked against the format's
character set and length, a declaration that does not fit is refused at install with a clear message). A keyword
starting with `x-` is reserved for later record versions, and today's readers skip it. A reader that later gives an
`x-` keyword a meaning validates it as strictly as a regular keyword. Any other unknown keyword makes the record
corrupt (0xc0000102).

Paths (app lines included) are relative, below the root, with no drive, no leading `\` or `/`, no `..`, and no DOS
device name (CON, NUL, AUX, PRN, COM1-9, LPT1-9, CONIN$, CONOUT$, with or without an extension).

Cross-checks are made by the reader. A check that a phase 1 reader leaves out is refused by the writer instead, and
the broker treats the record as corrupt. The checks:

* an `appservice` or `fulltrust` line whose AppId has no `app` line;
* the same service name twice in a package, compared case-insensitively (Windows' MakeAppx refuses this; the name is
  unique per package, not per application);
* one application's `fulltrust` lines naming different executables;
* two `fulltrust` lines of one application without a group, or the same group twice.

**One grammar.** The record's form rules and cross-checks live in one Wine header of static inline functions,
`include/wine/wex_appx_record.h` (`wex_record_check` for a whole record, plus the field validators). The server's
reader, `wexappx` and the broker all use it; `wexappx` runs `wex_record_check` on every record before it writes it.
Two readers are still lenient: `kernelbase`'s package-information reader, and the server's walk over the records of
a package's dependencies (`append_framework_classes`, `dependency_classes` in `server/uwp_context.c`). The second
changes in a Wine commit of its own, with its own review because it changes behaviour: the server runs
`wex_record_check` on each dependency's record, and a corrupt framework record makes the dependent application's
context corrupt. That fails closed, as Windows refuses to launch an application whose framework is broken.
`wex_record_check` needs about 20 KB of stack; its callers run it on ordinary thread stacks.

**Dependencies fail closed (phase 3f).** The server checks the record of every dependency of the package it makes a
context for, as strictly as the package's own. A dependency's record that fails the check (framework or not), or that
is there but cannot be read as a file (a link, a directory, no access), makes the context corrupt: a new start of
the dependent application fails with `STATUS_FILE_CORRUPT_ERROR` (0xD0000102); running processes are not affected. A
dependency that is not installed, a well-formed record that is not a framework's, and classes over the table limit
are left out as before. A `dependency` line must name a valid package full name, or the record is corrupt.
`wexappx` flushes a record before it publishes it, so a crash never leaves an empty record under a framework's
name. This puts the machine catalog's folders under the same rule as the rest of the machine root: root owns them
(`scripts/setup-machine-root.sh`, SIGNATURE_CHECK.md), and only the machine group may write besides the owner.

The Store's manifest (lab copy) goes through this grammar with no change: its record gets four `appservice` lines
and two `fulltrust` lines.

**Order matters:** the server reader learns to accept (and for now ignore) both keywords first (a Wine commit that
ships in a batch of its own); only then does `wexappx` write them. A record without them keeps working; a package
installed before this needs a reinstall to get app services (`wexappx` prints it when a manifest declares one and the
record is older).

### 2. The app-service broker (`appservicebroker.exe`, WineExplorer `src/programs`)

One broker per user and session, started on demand, never in session 0: the token broker's pattern
(`src/programs/tokenbroker`), pipe name `\\.\pipe\WexAppService-<user SID>-<session>`, created with
`wex_pipe_create_instances`, a DACL for the user and `wex_pipe_grant_appcontainers` so that AppContainer
processes reach it.

* **Every client checks the server first** (a requirement of the client commit): `wex_pipe_server_is` (the image
  `appservicebroker.exe` in the system directory, running with an ordinary token) once per connection, before it
  sends anything.
* **One instance.** The pipe's descriptor gives the user and AppContainers read and write but never
  `FILE_CREATE_PIPE_INSTANCE` (`0x12018b` for both), and an OWNER RIGHTS ACE with the same mask takes the owner's
  implicit `WRITE_DAC` away. The Wine server lets the creator of a pipe add instances and checks that right for every
  other process (B162), so a second broker's create fails and it exits at once. `FILE_FLAG_FIRST_PIPE_INSTANCE`,
  which the first create asks for, adds Windows' own refusal once Wine honours it (B252; Wine ignored it until then).
  There is no named object besides the pipe: a mutex would be a second name that anything in the session's `Local\`
  namespace could create first.
* **Own token.** The broker runs with an ordinary token only (`wex_token_is_ordinary` on itself: not an
  AppContainer, not restricted, medium integrity or above) and exits otherwise. A client never starts it with its own
  `CreateProcess`, which would give an AppContainer client's token to the broker. The starter is a D-Bus request
  through `wexhost` (the project's rule: D-Bus over spawning), which starts `appservicebroker.exe` in the caller's
  session with the session's ordinary token (§3, "The session starter"); an ordinary caller without a starter
  starts it itself.
* **Fixed paths.** The machine catalog is always `C:\ProgramData\WineExplorer\appx-catalog`, the path the Wine server
  reads (`server/uwp_context.c`), never `%ProgramData%` from an inherited environment. The user catalog is the
  prefix directory's `appx-catalog`, found through `WINECONFIGDIR`: ntdll sets that variable from the prefix it runs
  in at every process start, over any value the parent passed (`dlls/ntdll/unix/env.c`, `add_dynamic_environment`,
  on both the first process's and a child's start), so a parent cannot point the broker at another catalog.

* **Caller identity** combines two sources and needs both to agree:
  1. The identity is the client's token as the Wine server recorded it when the pipe was opened (B147: bound to the
     connection, kept after the client exits), read by impersonation: `ImpersonateNamedPipeClient`,
     `OpenThreadToken` (OpenAsSelf), `RevertToSelf`. A client that opened anonymously, or a failed impersonation, is
     refused. A pending package context (`set_token_package`, no image checked yet) never follows a token into an
     impersonation duplicate (B254), so a package on this token is one an executable vouched for.
  2. The cross-check is the client process's own primary token, found by the process id the server recorded
     (`GetNamedPipeClientProcessId`, `OpenProcess`, `OpenProcessToken`). User and session must be the broker's in
     both, and the package full name and application id must be the same in both (or both absent). Otherwise the
     caller is refused. A reused process id can therefore only cause a refusal, never another identity; this
     matters most for `HOST`. What binds the identity are two server rules: a thread token is always an
     impersonation token (B257, as on Windows) and a pending context never reaches an impersonation duplicate
     (B254). The cross-check is defence in depth. Before B257 it was the only guard against a pending package on a
     primary token used as the thread token to open the pipe and then settled by starting the package's image with
     it (`CreateProcessAsUser`); `brokertest`'s token swap case covers that route (with B257: `ERROR_BAD_TOKEN_TYPE`
     at `SetThreadToken`).

  Through `TokenWinePackage` the identity gives the caller's package family and application (empty for a desktop
  program). Nothing the client says about itself is trusted. (`NtQueryWexPipeCallerBinding` is answered for session
  0's system role only; measured in the phase 3 lab, 0xc0000022.)
* **Open:** `OPEN {family, name}` → the broker reads the catalogs the caller can see (the user's prefix catalog and
  the machine catalog, the same lookup `set_token_package` does), under the same strict grammar as the server's
  reader (one shared parser, never a lenient third one). It finds the service by name, compared case-insensitively,
  and passes the caller's casing through to the provider. Unknown family: `AppNotInstalled` (1); no such name:
  `AppServiceUnavailable` (3); an empty family or name fails the call with `E_ILLEGAL_METHOD_CALL` (0x8000000E), as
  on Windows.
* **Host:** the in-process services of a package are all served by one application. It is the application whose Id
  comes first (case-insensitive compare) among those that declare an in-process service (no `EntryPoint`), whichever application declared the
  service that was opened (measured, see below). Out-of-process services (`EntryPoint`) are not in the first phases.
* **Providers:** a packaged process that adds a `BackgroundActivated` handler registers with the broker
  (`HOST {}`; the broker takes its application from its token). An open for that application goes to a registered
  instance; with none, the broker starts one through the activation manager's path with a background marker (an
  environment variable that only says "ask the broker", read and removed by `twinapi.appcore` at startup; the
  activation itself is fetched from the broker, which knows the process it started). An open waits up to 25 s for
  the provider to host (our choice) and answers `AppUnavailable` after that.
* **Accept (batch 1230):** the broker sends the provider `INCOMING` and answers the caller's `OPENED Success` only when
  the provider sends `ACCEPT` for it (or talks on the connection first), as Windows does once the activation reaches
  the application. A provider that closes the connection or goes before it accepts gives the caller `AppUnavailable`,
  and so does one that has not accepted within 60 s of the `OPEN`. Measured on Windows (`xaml/run.ps1 -Mode timing`,
  `xaml/expected-windows-timing.txt`): the open completes 31-282 ms after it starts, before `OnBackgroundActivated`
  returns, however long the handler blocks (5 to 120 s, every message still answered); a provider whose `App`
  constructor takes 90 s gets `AppUnavailable` after 60 s. `twinapi.appcore` accepts right before it raises
  `BackgroundActivated`; XamlShim defers that (`WexBackgroundActivationDeferAccept`) and accepts once `App` exists,
  right before `OnBackgroundActivated` (`WexBackgroundActivationAccept`). Any other `WexAppServiceHost` callback is
  accepted when it returns, unless it accepted itself (`WexAppServiceAccept`).
* **Relay:** each end keeps its own pipe connection to the broker; the broker pairs the two and forwards frames
  (`{connection, request id, kind, length, payload}`, payload opaque to the broker) in both directions. It never
  decodes a `ValueSet`. A broken pipe or `CLOSE` closes the pair and sends `CLOSED {status}` to the survivor; all of a
  process's connections close when it exits. Limits:
  * a message size cap of 128 MB, beyond which the answer is `MessageSizeTooLarge`. This is our choice: it sits
    above the 64 MB string Windows passed (see Measured), and Windows' own limit is unknown. The broker checks the
    header's length against the cap before it forwards any byte. It relays a large frame in chunks as they arrive
    and never buffers a whole message;
  * caps on connections and pending requests per process, and on the broker's total memory
    (`ResourceLimitsExceeded`). These caps count what the broker actually holds (queued chunks and pending-request
    state), not message sizes. A reader that stops reading stalls only its own connection, and the broker never
    grows past its total cap;
  * the receiving application's decoder still checks every length against the bytes it actually received.

  Relay rules:
  * (a) The receiver must hold a whole message to decode it. So the per-process pending cap also bounds the bytes in
    flight toward one receiver: the broker forwards a chunk only while the receiver's unacknowledged bytes stay
    under that cap, and otherwise holds back the sender's connection.
  * (b) Every chunk carries its connection and request id, and flow control is per connection. A 128 MB frame
    toward one connection never blocks the same process's other connections; chunks of different connections
    interleave.
  * (c) A sender that dies, or whose pipe breaks, in the middle of a frame gives the receiver `CLOSED` for that
    connection. The receiver throws the partial message away and never decodes it.
  * (c') The mirror: a receiver that dies in the middle of a frame gives the sender `CLOSED`, and the sender's
    pending `SendMessageAsync` (and every other request of that connection) completes with the connection-closed
    status.
  * (d) **Admission.** The first chunk's header carries the message's whole length. Before the broker forwards that
    chunk, it reserves the whole length against the receiving process's byte budget
    (`BROKER_RECEIVER_BUDGET`, our choice: 256 MB). One sender holds at most half of it (a sender group, §2a: a
    package family, all its processes together, or a desktop program's process)
    (`BROKER_SENDER_SHARE`, 128 MB, so a message at the cap always fits). A message that does not fit the budget
    waits, in arrival order, until earlier messages toward that process are acknowledged; one that fits the budget
    but not its sender's share waits for that sender's own messages, and the others go past it. Its chunks stay in
    the broker, within the sender's window. A message larger than the share fails at once with
    `ResourceLimitsExceeded`. The reservation is released when the receiver has acknowledged the message's last
    byte. A message never goes on with a hole or without its reservation: a held chunk that cannot be queued, or a
    reservation that cannot be recorded, closes the connection with `ResourceLimitsExceeded` (review R1, R5).
  * (d') **Progress, as idle time.** A sender is idle while its window (what the broker holds for it and what the
    receiver has not acknowledged) has room for a whole chunk, or for the rest of the message when that is less, and
    it does not send. Its idle time is added up from the message's first chunk to its last; over 30 s in all
    (`BROKER_PROGRESS_MS`) plus a millisecond per KB of the message (`BROKER_PROGRESS_BYTES_PER_MS`: a sender
    streaming to a receiver that keeps up is idle between its chunks, so the allowance is a floor of about 1 MB/s,
    161 s for 128 MB; fourth review G1) the connection closes (`ResourceLimitsExceeded`), and the message's reservation or place
    in line goes with it (R2). Each chunk, each acknowledgement toward the sender and each admission of held chunks
    updates it (second review C3, third review D2). A byte now and then while room is left is idle all along; a
    sender that waits for a slow receiver is idle only between an acknowledgement and its next chunk, however long
    the message takes; a sender that never quite fills its window is busy while there is no room for a chunk. A
    chunk over the window (held and unacknowledged bytes together) is a protocol break, `CLOSED Unknown` (N3).
  * (d'') **Queues.** Each message the broker queues toward a client costs its bytes plus 64. Data counts against
    the client's cap (48 MB) and the broker's (256 MB); over either it closes its connection
    (`ResourceLimitsExceeded`). Control messages (acknowledgements, `OPENED`, `CLOSED`, `INCOMING`, ...) are counted
    in the broker's total too, so they take data's room, but they are refused only by the client's control cap (1 MB,
    `BROKER_CLIENT_CONTROL`): one over it means the client does not read, and the broker ends that client (R3). A
    full broker never ends a client that reads (C1); the control headroom is at most 64 clients times 1 MB (N7). An
    acknowledgement is added onto one of the same connection still queued last, so a slow reader's queue grows by
    data, not by an acknowledgement per chunk (N6). An open toward a provider whose control queue is over half its cap gets
    `AppUnavailable` (AppServiceConnectionStatus has no resource-limits value), so other apps' opens and closes refuse
    the opener, never end the provider (N2).
  * (d''') **Per process.** Connections (32, both ends), opens waiting for a provider (counted with them, R4) and a
    sender's share are added up over all of a process's pipes; the broker serves at most 64 pipes at once, and a
    client over that waits for a pipe instance (C2). A pipe counts against its client process from connect on (the
    process id the server recorded, the same one the caller check reads): one process has at most 8 pipes
    (`BROKER_PIPES_PER_PROCESS`), and a pipe that sends nothing within 10 s (`BROKER_FIRST_MESSAGE_MS`) is closed, so
    one app's silent pipes cannot take the slots (D1).
  * (e) **Acknowledgements come from the receiving end's pipe reader**, as soon as a chunk is copied into the
    message being assembled, never from the application's `RequestReceived` handler. A handler that calls back
    into the other end while a large frame is arriving cannot deadlock the connection.

Why a relay and not handles handed to both ends: the broker stays the only place that knows who talks to whom (both
ends' identities, limits, closing on exit), no handle crosses into an AppContainer, and the cost (one copy per
message) is small for the message sizes app services carry. A direct pipe pair can replace the relay later without
changing the client side.

#### 2a. Design note G2: a packaged sender's share by package family (built)

**Before G2.** A sender's share of a receiver's budget (§2 d) was keyed by the sending *process*: `sender_reserved`
added up what was admitted from `end[side]->proc` toward the receiving process. One package can run several processes
that all send to the same receiver: an app and its full-trust process (§5: the same family), a multi-instance app,
an app and its background task (phase 4). Each gets its own 128 MB, so two processes of one family can hold the
whole 256 MB budget of a receiver, and every other sender's message waits behind them in arrival order (`OVER_BUDGET`
stops the walk). The limit meant to bound one sender bounds one process instead.

**The rule.** The share is keyed by a *sender group*:

* a packaged client: its package family (`client->family`, from the caller's own token, the same value INCOMING
  carries; never anything the client sends);
* an unpackaged client: its process, as before. Desktop programs of the user are not grouped: they run with the
  user's ordinary token and can already do anything the user can, so a per-user group would only let one desktop
  program slow the others.

The group is interned when the caller is identified (`identify_caller`, its first message; then
`relay_client_identified`), not at connect: `relay_client_attach` has only the process id then. The group pointer
lives on `struct client` (per pipe), never on `struct process`: that is keyed by a process id, and a reused id
briefly shares the old process's counts, so a group stored there could carry family A onto family B's process. An
unidentified client has no group, and needs none: it cannot own a connection before it is identified. The share's
key is one `const void *` per client, `client->sender`, set once in identification: `client->group` for a packaged
client, `client->proc` for a desktop program. `sender_reserved` compares that pointer per connection, as it compared
`proc` before; the walk and its cost stay the same. `struct sender_group` is reference-counted by its identified
clients, the family compared case-insensitively (as Windows compares family names), and freed with its last client
(`relay_client_gone` closes that client's connections first, so nothing compares the group after).

`struct process` stays the key for the receiver's budget (memory is per receiving process) and for the counts of
pipes at connect (8), connections (32) and waiting opens.

**Pipes per group.** D1's first-message deadline sheds only unidentified pipes; an identified pipe waits for its
next message without one. So a family whose app starts 8 children (they keep its identity), each opening 8 pipes
and saying HELLO, would hold all 64 slots for as long as it likes, and nobody else in the session (desktop programs
too) would be served. A family has at most `BROKER_PIPES_PER_GROUP` (`BROKER_MAX_CLIENTS / 2`, 32) identified pipes,
all its processes together: counted in `relay_client_identified`, and a pipe over it is refused (closed) there. The
per-process 8 at connect stays; desktop programs stay per process. Multi-instance apps do not come near it: the
client end uses one link per process (one pipe, briefly two while it reconnects).

**Non-goals.** Any two installed packages, of one publisher or not, can together fill a receiver's 256 MB, and two
colluding families can together hold the 64 pipe slots; a per-publisher bound would only catch a subset. What G2
buys is that one family cannot hold more than half of either. Collusion between installed packages can delay other
senders' messages until the receiver drains, never lose them. Families come only from packages the user installed:
an app cannot make one up.

**Connections (accepted, as before).** One sender process can take all 32 connection slots of a provider process
(`handle_host` counts them on the host's process), and other callers' opens then time out with AppUnavailable. G2
does not change that, and counting per group would not fix it. A later, optional G3: a sender group holds at most
half of one provider process's connections.

**What changes for senders.** Two processes of one family toward one receiver share 128 MB: the second's message
waits for the first one's (`OVER_SHARE`), and other senders' messages go past it. A message at the protocol's cap
(128 MB) still always fits a share (the C_ASSERT stays true). A family sending to one of its own processes is
counted like any other sender. Package updates: the old and the new version's processes have the same family and
share, which is the point. The broker runs per user and session, so a group never spans users.

**Tests (brokertest).** The share: Other and a child of it (the same family, two processes) each announce a
128 MB message to the Host and send its first chunk only, so the broker reserves the whole message once it admits
it and keeps it reserved. Per family, one is admitted and the other waits for its group's share (`OVER_SHARE`; the
Host logs which big messages started), and a desktop program's 8 MB echo fits the budget (128 + 8 MB) and is
answered at once. Then a packaged sender alone sends a whole 128 MB message through. The pipes: Other starts 8
children, each opening 8 pipes and saying HELLO on each; 31 are answered (the Host holds the family's 32nd), the rest
refused, and a desktop program connects, says HELLO and opens a service meanwhile. The control run (the same test
against the broker before G2) admits both 128 MB messages, the echo waits (`OVER_BUDGET`), the family holds 62 pipes
and the desktop program is not served.

### 3. Client and provider ends (`windows.applicationmodel`)

`appservice.c` grows the missing classes: `OpenAsync`, `SendMessageAsync` and `SendResponseAsync` as real
asynchronous operations; `RequestReceived` and `ServiceClosed` raised on a worker thread (the documented behaviour:
not on the UI thread), `AppServiceRequest` with `Message`, `SendResponseAsync` and `GetDeferral`;
`AppServiceTriggerDetails` (added to the IDL) wrapping the provider's end. The encoding of a `ValueSet` is a binary
form of the applicationdata one (type tag, length, value; strings UTF-16; nested sets; arrays), in a header both
ends include; a value outside the documented set (a `Uri` object, for one) fails the send with 0x8007065E
(`ERROR_UNSUPPORTED_TYPE`), as on Windows.

**Built (phase 3, 2026-12-06; Wine `claude/appsvc-client`).** `include/wine/appservice_valueset.h` is the encoding
(every documented type and its arrays, null values, nested sets; the decoder checks every length before it
allocates, caps nesting at 32 and created items at 2^20, and refuses unknown tags, a Boolean other than 0 or 1, a key
twice and trailing bytes). `appservice_link.c` is the process's one pipe to its session's broker: a reader thread
takes the broker's messages, and requests, `ServiceClosed` and incoming connections run as threadpool work items;
sends are chunked to the pipe message, one message at a time per end, and wait for room in the window. `appservice.c`
has the classes with the behaviour measured in phase 2 (statuses, 0x8000000E before the open and for a second
response, `RO_E_CLOSED` after a close, a reopen after a close, an empty Success response when the provider answers
nothing, no `ServiceClosed` on the closing end). A message over `APPSERVICE_MAX_MESSAGE` completes
MessageSizeTooLarge without going out. Not yet: `AppServiceTriggerDetails` (phase 4), `User`/`OpenRemoteAsync`
(remote systems are out of scope).

After the client end's review (E1-E4, 2026-12-06):
* The decoder counts a StringArray's strings against the item cap before it allocates their table (E1), and builds
  a set from its entries sorted by key, so every insert into the ValueSet is an append (E2: 524288 keys in
  descending order decode in about 0.4 s; a map that keeps its keys sorted would otherwise shift its tail at every
  insert). Wine's ValueSet itself stays quadratic for applications that insert in descending order: the
  orchestrator's general-bug item.
* **Receiver budget (E3).** A process counts the bytes of the messages it received, from their first chunk until
  the buffer is gone (a request's: until the request object is destroyed, since its decoded message stands for the
  bytes; a response's: when its waiter has decoded it). Over `APPSERVICE_RECEIVER_BUDGET` (the largest message plus
  two windows) acknowledgements are owed, per end, and sent as memory is freed: the broker sees a slow receiver,
  and the sender is not charged (D2). While the complete messages alone are under the budget, the oldest message in
  progress is still acknowledged, so partly received messages cannot hold each other up. Buffers grow with the
  chunks received, not with the total a peer announces. Measured: 20 requests of 100 MB to a provider that holds
  each for 6 s raise its working set by about 400 MB at most (x64 and x86); the client end before E3 grew by
  706-718 MB in the same row, which fails it (limit 550 MB). An application that keeps an `IAppServiceRequest`
  alive keeps its bytes counted and so slows what that process receives: intended backpressure.
* **Provider order (E4).** A provider's end holds its requests and its close until the host's callback for that
  connection has returned, so a request sent right after OpenAsync reaches the handler the callback subscribed.
* One rule for the broker's token, `wex_token_is_ordinary_unelevated` (`wine/wex_pipe.h`): the broker checks its
  own process token with it, and the client end starts the broker only when its process token (never a thread's)
  passes it. `wex_token_is_ordinary` keeps admitting elevated tokens for its other callers (dwm_channel).
* A request that comes after its end closed is not raised (work items are not ordered).
* After the broker's pipe breaks, a process that hosted registers again (one rehoster per process): after 1, 2, 4 ...
  s, at most 60 s apart, 20 tries per outage, starting a new broker if it may. A HOSTED ends the outage (the next
  break starts from 1 s again); a refusal (E_ACCESSDENIED) or the last try gives up with an ERR. Work that cannot be
  queued (thread pool exhausted) is cleaned up outside the link's lock; a provider's INCOMING then runs on the
  reader thread, so its held requests are not held forever. Fixture: the broker is killed and kept away 2.5 s six
  times; each time the same provider process answers again.
* Follow-ups (with the session starter): the rehoster is a threadpool timer re-armed between tries, so no thread
  waits; after its last try the next link the process opens registers the host again at once (lazy re-HOST,
  KNOWN_BUGS BAPPS-2; a refusal is still final). The app's own `WexAppServiceHost` call wins over a rehoster: it
  drops the lost callback, and a rehoster that was started before it (a generation count) neither registers its old
  callback nor gives up into a lost one. The wait for the broker's pipe counts from after the starter's call
  returns. The inline INCOMING's callback runs on the reader thread and would
  deadlock the link if it waited for broker traffic: accepted, only when the thread pool is exhausted.

**Who starts the broker (orchestrator's decision, 2026-12-06).** In phase 3 the client end starts it: when no broker
pipe exists and the caller's token is ordinary (not AppContainer, Low, restricted or elevated), it runs
`system32\appservicebroker.exe` by its absolute path, with no arguments and no inherited handles, waits up to 5 s for
the pipe, and still checks with `wex_pipe_server_is` that the server is that image before it sends anything. An
AppContainer caller never starts it and gets AppUnavailable while no broker runs (KNOWN_BUGS BAPPS-1, a phase 3
limitation). That is closed before phase 4, in its own reviewed commit, by a session starter: a D-Bus-activatable
session service of wexhost (a `.service` file on the session bus, not explorer.exe) that starts only
`system32\appservicebroker.exe` in the caller's session through Wine, rate-limited, one start in flight per session.
Anything heavier is asked of the orchestrator first.

**The session starter (closes BAPPS-1).** When no broker pipe exists, the client end first calls wexhost's
`WexAppServiceStartBroker` (found by name in system32's `wexhost.dll`), for every caller, an AppContainer's
included; only when that gives no starter does an ordinary caller start the broker itself, as above. It then waits
up to 10 s for the pipe (a new Wine process) and checks the server's image as before.

* `WexAppServiceStartBroker` takes no argument. Its Unix side asks the user's session bus
  (`DBUS_SESSION_BUS_ADDRESS`; never libdbus' autolaunch) for `StartServiceByName("org.wineexplorer.AppServiceStart1")`,
  10 s at most. Success means the starter owns the name, newly or already; no session bus or no service file gives
  ERROR_NOT_SUPPORTED.
* `installer/dbus/session/org.wineexplorer.AppServiceStart1.service` (installed in `/usr/share/dbus-1/services`)
  activates `/usr/local/libexec/wineexplorer/wex-appservice-start` (`src/wex-appservice-start`) as the session's
  user. Activation is the whole request: the name has no methods (a call gets UnknownMethod), and nothing of the
  caller's is read. It refuses to run as root (no user session runs as root, and nothing on the app-service path may: the broker is
  what AppContainer programs talk to) or set-id, takes the name with DO_NOT_QUEUE (a second starter exits),
  and runs `/usr/local/bin/wine C:\windows\system32\appservicebroker.exe` in its own Unix session, with no
  descriptors of its own and that prefix's system32 as its directory. The broker's environment is a whitelist from
  the bus's activation environment, never all of it: every process of the user (Low and AppContainer ones too) could
  set that environment, and the broker is the identity boundary for AppContainer callers. It gets `HOME`, `USER`,
  `LOGNAME`, `XDG_RUNTIME_DIR`, `DBUS_SESSION_BUS_ADDRESS`, `LANG` and `LC_*` (only locale names: no '/', at most
  64 characters; glibc takes a value with a '/' as a path to locale data); `WINEPREFIX` only when it is an
  absolute path to a directory (not a symbolic link, `lstat`) owned by the user, else none (`~/.wine`); and a fixed
  `PATH`. No `LD_*`, `WINEDLL*`, `WINELOADER`, `WINESERVER` or `WINEDEBUG`.
* The session bus is open to every process of the user's uid today, sandboxed ones included (they have no Unix
  containment yet). When they get it, the bus must be closed to them and an AppContainer caller's start needs another
  route (KNOWN_BUGS BAPPS-3).
* The broker started this way has no Windows parent: the Wine server gives it the session's logon token, filtered as
  the user's explorer has it (`session_logon_token`), so an ordinary, unelevated token whoever asked. In Safe Mode an
  administrator's session token is the full one, so neither start passes the rule there and app services are
  unavailable to that administrator (as the broker's rule already had it).
* One start in flight per session: the starter keeps the name while the broker runs, so a request then starts
  nothing; after the broker ends it keeps the name until 2 s after its start, so starts come at most every 2 s.
  A broker that finds one already serving exits at once (one pipe instance).
* Not covered: a session whose programs use a prefix other than the bus's activation environment's gets a broker in
  that other prefix and keeps AppUnavailable for AppContainer callers (the client end cannot name its prefix to the
  starter: that would be the caller's input).

Fixture: `run-client.sh ... STARTER` adds a starter round per architecture: with no broker running, a child of the
test at Low integrity (its token fails the broker's rule, as an AppContainer's does; the fixture's packaged app is
not an AppContainer in the lab's compatibility mode) opens toward a missing family, first with no session bus
(AppUnavailable, the client end may not start the broker) and then on a private session bus (`dbus-run-session`
with the starter's service file), where it gets AppNotInstalled from the broker the starter started, which serves
the pipe. The bus's environment there carries `LD_PRELOAD` and `WINEDLLOVERRIDES` markers the caller does not have;
the round reads the broker's `/proc/<pid>/environ` and checks that neither marker nor any other excluded variable
reached it, and that it has the fixed `PATH` and the run's `WINEPREFIX`. The bus's `LANG` and `LC_MESSAGES` there
are paths (dropped) and its `LC_TIME` a locale name (kept).

**The provider end before phase 4.** `WexAppServiceHost( callback, context )` is a private export of
`windows.applicationmodel` (`include/wine/appservice_host.h`), for `windows.applicationmodel` itself, phase 4's
`twinapi.appcore` and the phase 3 fixture only. It sends HOST and so bypasses nothing: the broker decides from the
caller's own token, and a desktop program or another package's process gets E_ACCESSDENIED. Each connection opened
toward the package's in-process services then comes to the callback as the provider's `AppServiceConnection`, with
the caller's family (empty for a desktop program). Phase 4 moves the fixture to `BackgroundActivated`. The
contract (in the header): a call replaces any earlier registration and stops automatic re-registration; if it
fails, the process is not hosted until the caller calls again, so the caller handles a failure itself (retry, or
fail its activation).

**Fixture (`tests/uwp/appservice/client`, `run-client.sh`).** A desktop caller with no broker running and a packaged
Host that provides `com.wineexplorer.probe` through the export, x64 and x86, 44 checks (E3's, E4's and six re-HOST cycles included): the measured errors and
statuses, the unpackaged caller's HOST through the export refused, the caller's casing of the name and an empty
caller family at the provider, four concurrent requests, a deferral, a request answered with nothing, a second
response, an object value (0x8007065E), an 8 MB message, one over 128 MB (MessageSizeTooLarge), `ServiceClosed`
Completed at the other end (on another thread) and none at the closing end, a send after either close, a reopen.
A raw sender (the broker protocol, no memory for its messages) pipelines 20 requests of 100 MB for E3; a provider
callback that sleeps 300 ms before subscribing checks E4. All pass at both widths.

**The shell starts the broker first (2026-12-25).** The session starter's broker has no screen: nothing tells the bus reliably which one the session
has. Under X11 the full-trust processes that broker starts get no window (measured on an installed machine, x64 and x86); under Wayland
`XDG_RUNTIME_DIR` is enough to find the shell's socket. The user's Explorer has the display, the bus and the user's prefix, so the client end asks it
first, over a pipe of its own (`wine/wex_shell_start.h`, `src/dlls/wexshell/startpipe.c`):

* `\\.\pipe\WineExplorerStart-<user SID>-<session>`, one request and one answer per connection. The shell has it only when its own token is ordinary
  and not elevated (`wex_token_is_ordinary_unelevated`): in Safe Mode an administrator's session is elevated as a whole. The client checks the
  server (`wex_pipe_server_is_shell`) before it says anything.
* `START_BROKER`, no parameter, for every program of the user and session, a container's and an elevated one too: one start at a time, at most one in
  two seconds; within these two seconds the answer is success without a new start.
* `START_TOKEN_BROKER`, no parameter, the same for `tokenbroker.exe`: for programs of the user and session that are neither in a container nor
  restricted (the token broker serves no others), elevated or not. Its client, `windows.security.authentication.web.core`, asks in the same order;
  the token broker does not run elevated, so without a shell an elevated program starts none and is answered as without a broker. When the shell is there but cannot (busy, no
  answer, an older one that does not know the request), an ordinary program starts the broker itself. A sandboxed program never starts it, and it
  ends at once with a sandbox's token.
* `ACTIVATE` (an application user model id and arguments) for an elevated program that is neither in a container nor restricted, nobody else. The
  shell finds the package itself and activates it as its own, so the application is an ordinary program with the user's home, as on Windows. Nothing
  else of the elevated program's gets to it. The activation manager of `twinapi.appcore` asks so when its process is elevated; without a shell it
  answers `E_APPLICATION_ACTIVATION_EXEC_FAILURE` and starts nothing.
* Order of the client end without a broker: the shell; only when there is no pipe of the shell's the session starter; without that, an ordinary
  program itself. When the shell is there and answers with an error the open ends with AppUnavailable. The shell has 10 s; when there is no broker's
  pipe 2.5 s after its answer it is asked once more (the last broker may just have been ending).
* A broker without a screen does not stay. The starter gives it `WEX_NO_SCREEN=1` as a fixed string. It makes an event, then asks the shell for a broker
  and ends when there is a shell; the shell makes its pipe, then sets that event when it is there and waits until the broker is gone, 1.5 s at most (any
  program can hold the event); once that was in vain it does not wait again until the event has been gone. Whichever comes first, one of the two sees
  the other. Clients of a broker that ends register again, as after any loss of the broker.
* Limits: 16 connections, 6 of a process, 4 activations of a process at once, 64 KB, 3 s for the request; an elevated client waits 30 s for its answer.
  Nothing of it runs on the taskbar's thread.

Test: `tests/uwp/shell-start/run-shell-start.sh` (x64 and x86: with a shell, without, with an elevated one, with an impostor, with a broker
from before the shell and one that comes later).

### 4. Background activation (`twinapi.appcore`)

* `BackgroundActivatedEventArgs` with an `IBackgroundTaskInstance` (`TriggerDetails`, `GetDeferral`, `Canceled`,
  `InstanceId`, `Task` as far as needed). The task ends when its deferral completes or its connection closes, and is
  canceled (`BackgroundTaskCancellationReason`) when the broker drops it.
* A process started with the marker runs `CoreApplication.Run` without activating a view: no window, no
  `Activated`, `BackgroundActivated` raised after the application's `Initialize`/`Load`. A later launch of the
  same application (a user click) reaches the running process only if the measured Windows behaviour says so;
  otherwise it starts a second process as today.
* **The end of a background provider (a stand-in).** Windows suspends a provider about 0.5 s after its last
  connection closes, and does not end it. The system may end a suspended application at any time without notice, so
  ending it stays within the application model's contract. Until the UWP suspend/resume work lands, the broker
  handles an idle provider like this:
  1. About 0.5 s after the provider's last connection closes (the measured idle time), the broker asks the process
     to suspend.
  2. `twinapi.appcore` raises `CoreApplication.Suspending` (the U1.1c path in `lifecycle.c`, with its deferral and
     the 5 s `SUSPEND_DEADLINE_MS`).
  3. The process ends only after a 15 s grace period from Suspending (and not before its deferral completes or
     its deadline passes).
  4. An open that arrives during the grace period raises `CoreApplication.Resuming`, and the same process serves it.
     Resuming is raised only after the Suspending handler and its deferral have finished: an open that arrives
     during the deferral gets Resuming once the deferral completes.
  5. An open that arrives once the process is ending waits for it to end and then starts a fresh instance. It never
     goes to the ending process. The broker moves a provider from grace to ending as one state change under its
     lock, the same lock an open takes to choose a provider, so no open lands in between.
  6. Whether the user launched the provider is judged when it goes idle, not when it started: a provider started
     for the background that the user activated later (it shows a window) is never ended.
  This is our stand-in, not measured Windows behaviour. When real suspend exists, step 3 becomes a suspend: the
  trigger and the Suspending and Resuming events stay the same.

**As built (phase 4, 2026-12-14).** No new message kind: HOSTED carries `APPSERVICE_HOSTED_BACKGROUND` when the
broker started the process (by its process id; the broker holds the process handle).

* *The broker* (`background.c`): an open whose service has no hosting process queues a start of the host
  application, one per target, on a threadpool thread outside the lock, through twinapi.appcore's private
  `WexActivateForAppService` (the activation manager's own path: the package token from the server, no broker
  handles inherited, no new privilege for the broker). The arguments are `-ServerName:<AppId>.AppX<32>.mca`, the 32
  characters our own random ones. Its timer (500 ms) moves an idle started process to the grace (15 s), back to
  running on a connection, and at the grace's end takes it out of the providers and terminates it in one step under
  the lock; the exit then starts a fresh process for opens that waited. A start that fails, or a process that ends
  without HOST, answers the waiting opens AppUnavailable at once (no restart loop); one that does not HOST within
  25 s is ended. A visible top-level window at idle (or at the HOST deadline) means the user's: it is left alone.
* *The process* (`twinapi.appcore`): the marker (`WINE_APPSERVICE_BACKGROUND`) is read and removed at load. With
  it, the view's thread hosts after Initialize; only HOSTED's flag makes it a background start, which raises
  Suspending at once and dispatches without SetWindow, Load or Run. A forged marker gives a plain launch. Each
  connection is a task: Resuming first if suspended (after the Suspending deferrals or their 5 s deadline), then
  BackgroundActivated on the threadpool thread. The broker's close cancels the task (SystemPolicy, no
  `ServiceClosed`); a task whose handlers returned without a deferral, or whose deferrals completed, closes its
  connection (documented, not measured). After the last task, Suspending. The broker's grace starts from its own
  idle check (within 500 ms of the close), so the end comes after Suspending and its 5 s deadline.
* *A user launch:* adding a `BackgroundActivated` handler makes the process host its package's in-process services
  if its catalog record makes it the host (the lowest app id, ignoring case); the registration is asynchronous and
  the process's own opens wait for it. Nothing is started for an application that hosts nothing.
* *Not yet:* `IBackgroundTaskInstance.Task` is NULL (FIXME); `SuspendedCount` 0; the stand-in ends rather than
  suspends. KNOWN_BUGS BAPPS-4: without the session starter, a broker started by a packaged program cannot start
  providers.

**Check (`tests/uwp/appservice/run-wine.sh`).** The MSVC-built fixture on Wine, x64 and x86, both packages: every
stable line as on Windows (phase 5 added the full-trust companions' lines); every process started for an open runs the
measured order with no window; each task gets Canceled (7); no started process is left 15-16 s after the last close.
* XAML applications: `Application.OnBackgroundActivated` must be called from `CoreApplication.BackgroundActivated`.
  The XAML component (XamlShim) does this routing; a check in phase 5 and a fix there if Uno's application does not.
  Phase 5 as built: XamlShim 0.3.12 did not route it (a XAML provider never answered). The fix (uno-uwp
  `wex/appsvc-bgactivated`, `BackgroundActivation.cs`) follows what `tests/uwp/appservice/xaml` measured on Windows:
  the view's `Initialize` adds a `BackgroundActivated` handler that moves the call to the view's thread
  (`CoreDispatcher.RunAsync`) and waits until `OnBackgroundActivated` has returned; in a process started for an app
  service (no `Run`) the first one starts the Uno host on the view's thread, constructs `App` without `OnLaunched`, and
  the dispatcher loop runs on the view's dispatcher. Every exit of the launch settles waiting activations (delivered,
  or failed when no `App` was made; a process started for an app service without an `App` ends, as on Windows).
  Released as XamlShim 0.3.13. The probe (three opens, plus a provider whose `App` constructor throws) matches Windows
  on Wine, x64 and x86 (`xaml/run-wine.sh`). With 0.3.13 one broker difference remained: the broker answered an open
  once the started process hosted the service, so a provider whose application failed gave a successful open and a
  failed message. Batch 1230's accept step (above, XamlShim 0.3.14) fails that open with AppUnavailable as on Windows,
  and `xaml/known-wine.txt` is empty.

### 5. `FullTrustProcessLauncher` (`windows.applicationmodel`)

New class (IDL from the SDK metadata). The launch is brokered, and the class itself only sends
`LAUNCH {group}` to `appservicebroker`. The broker then:

1. takes the caller's package, application and capabilities from the pipe client's token (§2, caller identity),
   never from the message. A caller without package identity or without `runFullTrust` in its token gets `E_ACCESSDENIED`.
2. reads the caller's application's `fulltrust` line for that group. An unknown group gives `E_INVALIDARG`
   (0x80070057), as on Windows.
3. resolves the executable beneath the package root without following any link: `openat2` with
   `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS`, or `O_NOFOLLOW` on each component. Today `open_prefix_file` refuses a
   link only in the last component.
4. creates the process with the command line `/InvokerPRAID: <AppId>` or `/InvokerPRAID: <AppId> <group parameters>`,
   as measured.

**Identity.** On Windows the full-trust process runs as the invoking application (its AUMID is `Family!Client`), not
as the application that declares the executable. Its executable is not the invoking application's own `app` line.
So the server needs a package context for (AUMID, full-trust group), bound to the executable's dev/ino through
`open_prefix_file` and the check-image path, as `set_token_package` binds an application today. The change extends
`set_token_package`, with no second resolver. It is a protocol change, so it gets its own numbered Wine commit and
its own review before phase 5.

**Phase 5 design detail (for review, 2026-12-14).** Branches: Wine `claude/appsvc-fulltrust`, WineExplorer
`claude/uwp-appservice-p5`, both on phase 4.

*Server: the full-trust package context (its own Wine commit, reviewed first).*
- `set_token_package` gets a `flags` field (`TOKEN_PACKAGE_FULLTRUST`) and an `aumid_len`; with the flag, the data
  is the AUMID followed by the group id (empty: the default group). Without the flag nothing changes. The rules on
  the token stay: a fresh primary token with no package that no process runs with.
- `uwp_context_from_aumid` with a group: the same record checks; the AUMID's `app` line must exist (the invoking
  application); its `fulltrust` line for that group must exist, else `STATUS_INVALID_PARAMETER` (the launcher's
  0x80070057). The context is the invoking application's (its full name, family, application id, root,
  classes), but its executable, the one the image check binds by dev/ino, is the full-trust executable, and its
  entry point is `Windows.FullTrustApplication`. So the process runs as `Family!Client`, as measured, and only when
  its image is that executable. The group's parameters are not in the context: the broker writes the command line.
- `open_prefix_file` refuses a link in every component below `drive_c` (and the catalog directory), not only the
  last: `openat2` with `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS` where the kernel has it, else
  a walk with `O_NOFOLLOW | O_DIRECTORY` per component. This changes the `app` lines too: a package whose path
  holds a link no longer starts (as with a link in the last component today). Tests: a link as a middle component,
  for an app and for a full-trust executable.
- No new privilege: whoever may set a package context today (anyone, for a fresh token) gets an identity only
  through the image check, and a full-trust context binds only the record's own full-trust executable. Who may
  *launch* (the caller's own package, `runFullTrust`) is the broker's check.

*Twinapi: `WexActivateFullTrust( aumid, group, arguments, HANDLE *process )` (private), the activation manager's
path with the flag; the command line is `"<exe>" /InvokerPRAID: <AppId>[ <parameters>]` as measured.*

*Broker: one new message kind, `LAUNCH` (payload: the target application id, empty for the caller's own, then the
group id, empty for the default), answered `LAUNCHED` (status: an HRESULT).*
- The caller's package and application come from its token (`identify_caller`), never the message; a desktop
  program gets `E_ACCESSDENIED`.
- Its record: the caller's application's `fulltrust` line for the group (unknown: `E_INVALIDARG`, as measured). The
  parameters from that line.
- `runFullTrust`: `wexappx` writes `fulltrust` lines only for a manifest that declares the `runFullTrust`
  capability and refuses the package otherwise, so a `fulltrust` line is the capability (to be measured: what
  Windows does with a package that declares the extension without the capability).
- The start on a threadpool thread outside the lock (as phase 4's), one launch per request; no idle handling:
  a full-trust process is the application's own and lives as long as it wants.

*`windows.applicationmodel`: `FullTrustProcessLauncher` statics.* `LaunchFullTrustProcessForCurrentAppAsync()` and
`...WithParameterGroupIdAsync(group)` send `LAUNCH`; `ForAppAsync`/`ForAppWithParameterGroupIdAsync` send it with an
application id (measured below). The class's activation factory is registered.

*Measured 2026-12-14 (host, build 26300, x64, `package.ps1 -ExtraFullTrust` and `-NoRunFullTrust`):*

| Case | Result |
|---|---|
| The extension without `runFullTrust` | MakeAppx refuses the package (so `wexappx` refuses it too, and a `fulltrust` line stands for the capability) |
| Group id in another case (`second` for `Second`) | 0x80070057, as an unknown group: group ids are compared exactly |
| `ForAppAsync("Client")`, with and without group `Second` | ok; command line `/InvokerPRAID: Client[ second run]` |
| `ForAppAsync("client")` (application id in another case) | ok; the companion's application id is then `client`, the caller's casing |
| `ForAppAsync("Companion")`, `ForAppAsync("Provider")` (applications without the extension) | 0x80080204 |
| `ForAppAsync("NoSuchApp")` | 0x80070490 |

So `ForAppAsync` goes into phase 5 too: the broker takes the target application id from the message, but only
within the caller's own package, and checks that application's `fulltrust` line (none: 0x80080204; no such
application: 0x80070490). Application ids match ignoring case; group ids match exactly.

**As built (phase 5, 2026-12-14).** Three Wine commits on `claude/appsvc-fulltrust`, in review order:
1. d8380b49, the server: `TokenWinePackageFullTrust` (1001) sets a full-trust context (AUMID, NUL, group) through
   `set_token_package`'s `TOKEN_PACKAGE_FULLTRUST`; a lowbox token is refused. The context is the invoking
   application's, with the application id as the caller wrote it, the record's own full-trust executable (bound by
   the image check) and the entry point `Windows.FullTrustApplication`; no `fulltrust` line for the group gives
   `STATUS_INVALID_PARAMETER`.
2. f56c3cd6, the strict path: `open_prefix_file` walks each component with `openat` on the previous directory's
   descriptor (`O_DIRECTORY | O_NOFOLLOW`, the file `O_NOFOLLOW`), never by a path string; a link in any component
   is refused, for `app` lines too. No install root is under a folder Wine links out of the prefix (the roots are
   `AppData\Local\WineExplorer\WindowsApps` and `Program Files\WindowsApps`; shell32 links Desktop, Documents,
   Downloads, Music, Pictures, Videos and Templates). A user who redirects AppData into a linked folder (User Shell
   Folders) gets per-user packages refused; accepted in review. e6dccddf (review nit on 1): an odd AUMID length is
   refused.
3. d9e6eeb1, the client and twinapi: `WexActivateFullTrust` (twinapi.appcore, private) and the `FullTrustProcessLauncher`
   statics (`windows.applicationmodel/fulltrust.c`), whose four methods send `LAUNCH` and complete an
   `IAsyncAction` with the broker's answer.

The broker (`launch.c`): `LAUNCH` from a desktop program is `E_ACCESSDENIED`; the target application is always in the
caller's own package (from its token), matched ignoring case against the record, while the executable comes from the
record's own line; group ids are exact. Parameters go into the command line as the record has them, after
`/InvokerPRAID: <the caller's application id>` (from the token). One caller process has at most
`APPSERVICE_LAUNCHES_MAX` (4) launches in flight; more are `E_ACCESSDENIED`. Which Windows behaviour `runFullTrust`
matches: MakeAppx refuses a package that declares the extension without the capability, and so does `wexappx`
(the capability must be in the restricted-capabilities namespace); so a `fulltrust` line stands for the capability,
and the reader's comment says so. The full-trust process has the package identity without an AppContainer, at the
user's integrity level, as measured.

Checks: the fixture (`run-wine.sh`, both packages, x64 and x86) now compares every line, the companions' included:
the default launch, the group `Second`, `ForAppAsync("client")` (the companion's application id `client`, invoker
`Client`), the group `second` (0x80070057), and each companion's token (no AppContainer). `brokertest`: a desktop
`LAUNCH` refused; Other's own launches, its group with the parameters verbatim (two spaces, quotes), the application
in another case, Host without the extension (0x80080204), an unknown application (0x80070490), malformed lengths
(0x80070057), and eight launches at once (at least 4 started, the rest refused). `context-negatives.c`: a full-trust
context only for its own executable, lowbox refused, a link in a middle component refused (app and full-trust), an
odd length refused, and controls in real directories accepted. On the strict walk, Notepad (installed through
`wexappx`, its framework in `Program Files\WindowsApps`) starts and saves, and the Store Calculator (lab copy, U1
guest) starts drawn.

## Phases

| # | What | Where | Check |
|---|---|---|---|
| 0 | the catalog reader accepts `appservice` and `fulltrust` lines | Wine `server/uwp_context.c` | server test with such a record; a package still launches |
| 1 | `wexappx` writes them (manifest parsing, refusal of what does not fit); the reader's cross-checks | WineExplorer, Wine `server/uwp_context.c` (written) | wexappx tests, record round trip |
| 2 | fixture package: a client app, a provider app (in-process service), a full-trust companion that opens the service; measured on Windows 11 x64 and x86, expected list | `tests/uwp/appservice` (done) | Windows runs |
| 3a | one record grammar (`include/wine/wex_appx_record.h`) for the server, `wexappx` and the broker | Wine, WineExplorer | done: batch 1179 |
| 3f | the server checks every dependency's record with `wex_record_check`: a corrupt one (framework or not), or one that is there but cannot be read as a file, makes the dependent application's context corrupt; a dependency that is not installed, and a well-formed record that is not a framework's, are left out as before (behaviour change: its own commit and review) | Wine `server/uwp_context.c` (`claude/appsvc-strict-deps`) | a package with a corrupt framework record, or one replaced by a directory or a link, fails to start (0xD0000102); a good one still starts |
| 3 | broker plus client end: open, send, respond, close, statuses | WineExplorer `src/programs`, Wine `windows.applicationmodel` | fixture on Wine x64 and x86; caller identity negatives (forged family, desktop caller) |
| 4 | background activation (running and started provider) | Wine `twinapi.appcore`, `windows.applicationmodel`; WineExplorer broker (`claude/appsvc-bg-activation`, `claude/uwp-appservice-p4`; batch 1228) | fixture; a provider started only for the background shows no window (`run-wine.sh`: passes, x64 and x86) |
| 5 | `FullTrustProcessLauncher`; XamlShim's `OnBackgroundActivated` routing | Wine, uno-uwp (approved for batch 1229) | fixture's companion; a XAML provider probe (`tests/uwp/appservice/xaml`) |
| 5a | the broker answers an open once the provider accepts it (`APPSERVICE_ACCEPT`), 60 s limit from the open as on Windows | Wine `claude/appsvc-accept`, WineExplorer `claude/uwp-appsvc-accept`, XamlShim 0.3.14 (approved for batch 1230) | brokertest (late accept, refusal); XAML timing mode measured on Windows; xaml run 38/38 |
| 6 | the Store (lab copy) | lab (next) | Store gets past startup; the next stop recorded in `STORE_APP.md` |

Each phase is a branch of its own, reviewed and batched on its own; phase 0 goes first because a record line written
before the reader knows it breaks every application of that package.

## Review (2026-12-06): GO, with these decisions and conditions

Decisions on the open questions:

1. **A separate `appservicebroker.exe`**, on the token broker's pattern, so that a fault stays apart from the token
   broker and `explorer.exe`; never in session 0.
2. **Relay through the broker.** The client-side frame format stays independent of the transport, so that a direct
   pipe pair remains possible later.
3. **The environment marker is a hint without authority:**
   (a) the broker decides that a process is a background launch by the process it started itself (the caller
   binding's process), never by the variable;
   (b) a process with the marker and no pending activation at the broker behaves as a plain launch, so a forged
   marker gains nothing;
   (c) `twinapi.appcore` removes the variable before the process can start a child, so no grandchild inherits it.

Conditions for phases 1 to 5:

* **Broker access:** besides the DACL, the broker refuses a caller whose token user SID or session ID differs from
  its own.
* **HOST:** a process registers as a provider only if its token's application is the one that declares the service
  it registers for; being packaged is not enough. Negative test: another package's process tries HOST for it.
* **Hostile frames:** a `ValueSet` is decoded in the receiving application, and the sender may be less trusted (an
  AppContainer client sending to a full-trust companion). Every length is bounds-checked, nesting depth and element
  count are capped, unknown type tags are refused; phase 3 has a garbage-input (fuzz) test. The broker enforces the
  frame size cap before it forwards anything.
* **Broker resources:** a total memory cap and a deadline for pending requests, besides the per-process caps, so
  that a client that stops reading cannot grow the broker.
* **Background-only providers** exit or are stopped when their task ends, with the Windows timing measured in
  phase 2. Phase 4's check includes "no windowless provider left after the fixture", counted as the T1 leftover
  check counts processes.
* **Processes the broker starts** inherit no broker handles; the package token comes through the same server path
  the activation manager uses, and the broker holds no new privilege.
* **`FullTrustProcessLauncher`:** the executable must resolve inside the package root (canonical path, no `..`, no
  link out of it); parameters come only from the manifest's parameter group, never from the caller; `runFullTrust`
  is checked in the caller's token capabilities, not only in the catalog.
* **Phase 0** changes no protocol (no shared numbering); the reader stays strict for every other keyword, and its
  test shows that an unknown keyword is still refused.
* Every phase's check includes a 32-bit run (the fixture's x86 build). The Store stays a lab-only black box.

## Decisions after phase 0 and phase 2 (2026-12-06)

The reviewer's items and the orchestrator's decisions on the measurements; the sections above are already updated.

**Phase 1 (Wine and WineExplorer branches):**

* `valid_relative_path` refuses DOS device names (§1).
* The reader's cross-checks (§1). Each check left out of the reader is refused by the writer.
* The writer also refuses:
  * a duplicate service name (case-insensitive);
  * application Ids that differ only in case.
* Tests:
  * a control record (the same root and app line, no bad line) that expects 0xc0000034, not 0xc0000102;
  * full-trust path negatives: a drive (`C:\x.exe`), a leading `\`, and `/`.
* §1's grammar carries the `x-` rule.

**The broker and the ends (phases 3-4):**

* The host is the first in-process declarer by case-insensitive Id.
* Names are compared case-insensitively, and the caller's casing passes through.
* The status table above is the expected list.
* A `Uri` value fails with 0x8007065E.
* The message cap is 128 MB (raised from 64 MB because Windows passed a 64 MB string). Frames are relayed in chunks,
  and the per-process and total caps count what the broker holds (§2).
* An idle background provider ends after Suspending, as a stand-in until real suspend exists (§4).

**Before phase 3 (2026-12-06):**

* One grammar header, `include/wine/wex_appx_record.h`, for the server, `wexappx` and the broker (§1); phase 3's
  first commit.
* The Store's manifest (lab copy) passes the phase 1 parser with no grammar change.
* Relay rules (a)-(c) in §2: in-flight bytes bounded per receiver, chunks with connection and request id and flow
  control per connection, `CLOSED` and the partial message dropped when a sender dies mid-frame.
* Lifecycle stand-in in §4: Suspending at about 0.5 s idle, end after a 15 s grace period, Resuming on an open
  during it, a fresh instance for an open while ending, "launched by the user" judged at idle.
* After the grammar's review: the dependency walk in the server checks records too (phase 3f, its own commit);
  relay rules (c'), (d) admission and (e) acknowledgements from the pipe reader (§2); Resuming only after the
  Suspending deferral, and grace to ending as one state change under the broker's lock (§4).
* The host pick's compare, measured (Windows 11 build 26300, x64 and x86): with the provider's Id `Cl.z` against
  `Client`, `Cl.z` hosts; `Cl1z` hosts too. The compare does not ignore symbols, and '.' sorts before letters and
  digits. Application Ids are letters, digits and dots, where an ordinal case-insensitive compare and a plain
  linguistic one agree, so the broker compares ordinally ignoring case (`package.ps1 -ProviderId Cl.z`).

**Before phase 5:**

* The launch is brokered (`LAUNCH {group}`).
* The server context for (AUMID, full-trust group) is its own numbered Wine commit.
* The full-trust executable is resolved beneath the package root without following links (§5).
