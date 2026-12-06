<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# App services between processes (design note, 2026-12-06)

Status: proposal, for review before any code. Why: the Microsoft Store app (lab copy) waits forever at startup for its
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

## Behaviour to match (to be measured, phase 2)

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

Measured in phase 2 and written to the fixture's expected list: the exact statuses for missing packages, names and
callers without identity; whether a provider's own `OpenAsync` to its own service is allowed; the message size limit
and its status; the order of `ServiceClosed` and pending completions; how long a provider started only for the
background stays alive with no connection.

## Design

### 1. Catalog (wexappx, then the server reader)

New record lines, printable ASCII and at most four fields as the format requires:

    appservice<TAB><AppId><TAB><Name>[<TAB><EntryPoint>]
    fulltrust<TAB><AppId><TAB><Executable relative to root>[<TAB><ParameterGroup>=<Parameters>]

(one `fulltrust` line per parameter group; the group name and parameters are checked against the format's
character set and length, a declaration that does not fit is refused at install with a clear message).
**Order matters:** the server reader learns to accept (and for now ignore) both keywords first (a Wine commit that
ships in a batch of its own); only then does `wexappx` write them. A record without them keeps working; a package
installed before this needs a reinstall to get app services (`wexappx` prints it when a manifest declares one and the
record is older).

### 2. The app-service broker (`appservicebroker.exe`, WineExplorer `src/programs`)

One broker per user and session, started on demand, never in session 0: the token broker's pattern
(`src/programs/tokenbroker`), pipe name `\\.\pipe\WexAppService-<user SID>-<session>`, created with
`wex_pipe_create_instances`, a DACL for the user and `wex_pipe_grant_appcontainers` so that AppContainer
processes reach it. Clients check the server with `wex_pipe_server_is`.

* **Caller identity** comes from `NtQueryWexPipeCallerBinding`: the process, its token, and through
  `TokenWinePackage` the caller's package family and application (empty for a desktop program). Nothing the client
  says about itself is trusted.
* **Open:** `OPEN {family, name}` → the broker reads the catalogs the caller can see (the user's prefix catalog and
  the machine catalog, the same lookup `set_token_package` does) and finds the declaring application. Unknown
  family: `AppNotInstalled`; no such name: `AppServiceUnavailable`.
* **Providers:** a packaged process that adds a `BackgroundActivated` handler registers with the broker
  (`HOST {}`; the broker takes its application from its token). An open for that application goes to a registered
  instance; with none, the broker starts one through the activation manager's path with a background marker (an
  environment variable that only says "ask the broker", read and removed by `twinapi.appcore` at startup; the
  activation itself is fetched from the broker, which knows the process it started). An open waits up to 25 s for
  the provider (to be measured on Windows) and answers `AppUnavailable` after that.
* **Relay:** each end keeps its own pipe connection to the broker; the broker pairs the two and forwards frames
  (`{connection, request id, kind, length, payload}`, payload opaque to the broker) in both directions. It never
  decodes a `ValueSet`. A broken pipe or `CLOSE` closes the pair and sends `CLOSED {status}` to the survivor; all of a
  process's connections close when it exits. Limits: a frame size cap (the measured limit, `MessageSizeTooLarge`), a
  cap on connections and pending requests per process (`ResourceLimitsExceeded`).

Why a relay and not handles handed to both ends: the broker stays the only place that knows who talks to whom (both
ends' identities, limits, closing on exit), no handle crosses into an AppContainer, and the cost (one copy per
message) is small for the message sizes app services carry. A direct pipe pair can replace the relay later without
changing the client side.

### 3. Client and provider ends (`windows.applicationmodel`)

`appservice.c` grows the missing classes: `OpenAsync`, `SendMessageAsync` and `SendResponseAsync` as real
asynchronous operations; `RequestReceived` and `ServiceClosed` raised on a worker thread (the documented behaviour:
not on the UI thread), `AppServiceRequest` with `Message`, `SendResponseAsync` and `GetDeferral`;
`AppServiceTriggerDetails` (added to the IDL) wrapping the provider's end. The encoding of a `ValueSet` is a binary
form of the applicationdata one (type tag, length, value; strings UTF-16; nested sets; arrays), in a header both
ends include; types outside the documented set fail the send with `Failure`.

### 4. Background activation (`twinapi.appcore`)

* `BackgroundActivatedEventArgs` with an `IBackgroundTaskInstance` (`TriggerDetails`, `GetDeferral`, `Canceled`,
  `InstanceId`, `Task` as far as needed). The task ends when its deferral completes or its connection closes, and is
  canceled (`BackgroundTaskCancellationReason`) when the broker drops it.
* A process started with the marker runs `CoreApplication.Run` without activating a view: no window, no
  `Activated`, `BackgroundActivated` raised after the application's `Initialize`/`Load`. A later launch of the
  same application (a user click) reaches the running process only if the measured Windows behaviour says so;
  otherwise it starts a second process as today.
* XAML applications: `Application.OnBackgroundActivated` must be called from `CoreApplication.BackgroundActivated`.
  The XAML component (XamlShim) does this routing; a check in phase 5 and a fix there if Uno's application does not.

### 5. `FullTrustProcessLauncher` (`windows.applicationmodel`)

New class (IDL from the SDK metadata): reads the caller's package and application from its token, finds the
`fulltrust` line (the default group or the named one), and starts the executable through the activation manager's
process creation (package token, dependency PATH, the group's parameters as the command line). A caller without
package identity or without the `runFullTrust` capability gets `E_ACCESSDENIED`.

## Phases

| # | What | Where | Check |
|---|---|---|---|
| 0 | the catalog reader accepts `appservice` and `fulltrust` lines | Wine `server/uwp_context.c` | server test with such a record; a package still launches |
| 1 | `wexappx` writes them (manifest parsing, refusal of what does not fit) | WineExplorer | wexappx tests, record round trip |
| 2 | fixture package: a client app, a provider app (in-process service), a full-trust companion that opens the service; measured on Windows 11 x64 and x86, expected list | `tests/uwp/u1_1` | Windows runs |
| 3 | broker plus client end: open, send, respond, close, statuses | WineExplorer `src/programs`, Wine `windows.applicationmodel` | fixture on Wine x64 and x86; caller identity negatives (forged family, desktop caller) |
| 4 | background activation (running and started provider) | Wine `twinapi.appcore` | fixture; a provider started only for the background shows no window |
| 5 | `FullTrustProcessLauncher`; XamlShim's `OnBackgroundActivated` routing | Wine, uno-uwp | fixture's companion; a XAML provider probe |
| 6 | the Store (lab copy) | lab | Store gets past startup; the next stop recorded in `STORE_APP.md` |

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
