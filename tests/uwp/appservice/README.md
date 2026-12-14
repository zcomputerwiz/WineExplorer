<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# App services probe (phase 2 of docs/uwp/APP_SERVICES.md)

A test package whose expected results were measured on Windows 11 (build 26300, x64 and x86 builds, identical). The same
package is later run on WineExplorer (phases 3-5) and compared with the same lists.

## Package

| Application | Executable | Declares |
|---|---|---|
| `Client` | appsvc.exe | in-process service `com.wineexplorer.self`; full-trust extension (companion.exe, group `Second`) |
| `Provider` | provider.exe (a copy of appsvc.exe) | in-process service `com.wineexplorer.probe` |
| `Companion` | companion.exe | Windows.FullTrustApplication, no tile |

appsvc.exe chooses its role from its application id. On a launch, the Client runs the checks. On a background
activation, either role serves the requests: echo, hello, size, defer, noresponse, callback, respond_twice and ping.
companion.exe opens both services. The Client starts it twice through FullTrustProcessLauncher, and run.ps1 starts it
once more without package identity.

## Running (Windows)

```powershell
tests\uwp\appservice\build.cmd x64 C:\Excluded\appsvc\x64
tests\uwp\appservice\package.ps1 -Architecture x64 -BuildDirectory C:\Excluded\appsvc\x64 -WorkDirectory C:\Excluded\appsvc\pkg -CertificateThumbprint <trusted test certificate>
tests\uwp\appservice\run.ps1 -WorkDirectory C:\Excluded\appsvc\pkg -ResultsDirectory C:\Excluded\appsvc\res -Launcher <U1.0 launcher.exe> -Expected tests\uwp\appservice\expected-default.txt
```

For `package.ps1 -NoClientService`, compare with `expected-single-declarer.txt`.

## Running (Wine)

`run-wine.sh WINE_BUILD_DIR FIXTURE_DIR RUN_DIR [single|default]` on a WoW64 build: FIXTURE_DIR holds the U1.0
`launcher.exe` and `x64/`, `x86/` with the MSVC builds of appsvc.exe and companion.exe. The script packs the
package unsigned (`wexappx install --development`), starts the broker from an unpackaged process (as the session
starter does), and compares with the same lists; phase 5's full-trust lines are listed, not compared. It also
checks the processes started for opens (event order, no window, every task canceled) and that none is left after
the broker's grace. Variants that are not compared:

- `-ProviderFirst` (manifest order): the same results as the default.
- `-ProviderId AProvider`: AProvider serves every service.
- `-ProviderId aProvider`: aProvider serves every service, so the compare ignores case.
- `-ProviderId client`: MakeAppx accepts the package, but registration refuses it (0x80073CF6).
- `-DuplicateService`: MakeAppx refuses the package.
- `-LargeSizes`: the Client also sends 16M- and 32M-character strings (32 and 64 MB). Both go through on x64 and
  x86.
- `-ExtraFullTrust`: the Client also launches a group id in another case and `LaunchFullTrustProcessForAppAsync`
  for each application (results in `docs/uwp/APP_SERVICES.md`, phase 5 design detail).
- `-NoRunFullTrust`: the full-trust extension without the `runFullTrust` capability: MakeAppx refuses the package.

`stable.txt` leaves out the per-connection lines. Two things vary between runs and architectures: the order in which
connections arrive, and whether a refused open counts as a connection.

## What Windows does

**Which process serves a service**

- All in-process app services of a package are served by one application. It is the application whose Id comes first
  in alphabetical order, ignoring case, among the applications that declare an in-process service. The manifest order and which
  application declared the service do not matter.
  - In the default package, Client serves `com.wineexplorer.probe` as well.
  - Without the Client's own service, Provider serves.
  - With Provider renamed AProvider, AProvider serves both services, even while the Client is running.
- A background start runs the serving application's executable with `-ServerName:<AppId>.AppX<id>.mca`. The usual
  CoreApplication start-up happens: CreateView and Initialize run, and the activation arrives as BackgroundActivated.
  When the serving application is already running, the connection goes to that running process.
- When its last connection closes, the process is suspended at once (Suspending in the same millisecond as the last
  task's Canceled), not ended. A process started for the background gets Suspending and Resuming on the view's
  thread before its first BackgroundActivated, and never SetWindow, Load or Run.

**Opening a service**

- Service names are case-insensitive. The provider sees the name with the caller's casing.
- A package cannot declare the same service name twice: MakeAppx refuses it.
- OpenAsync results:

  | Case | Result |
  |---|---|
  | Unknown family | 1 (AppNotInstalled) |
  | Unknown name | 3 (AppServiceUnavailable) |
  | Empty name or empty family | throws 0x8000000E |
  | Reopen after Close | 0 |

**Sending messages**

| Case | Result |
|---|---|
| SendMessageAsync before Open | 0x8000000E |
| SendMessageAsync after Close | 0x80000013 |

- Every primitive, array, DateTime, TimeSpan, Guid, Point, Size, Rect, nested ValueSet and null round-trips unchanged.
- A Uri object fails with 0x8007065E.
- A string of 4,194,304 characters (8 MB) goes through, and so does one of 33,554,432 characters (64 MB, with
  `-LargeSizes`). No size limit was hit.
- A request the provider completes without SendResponseAsync gives status 0 and an empty message.
- A second SendResponseAsync gives 0x8000000E.
- A deferral works.
- The provider can call back into the client while a request is open.
- Four concurrent requests are all answered.
- Close raises no ServiceClosed on the side that closed.

**Callers**

- A packaged caller of the same package is seen with its family.
- A process without package identity is seen with no family, and it can open the services.

**FullTrustProcessLauncher**

- companion.exe gets the arguments `/InvokerPRAID: Client` or `/InvokerPRAID: Client <group parameters>`.
- It runs with the invoking application's identity (`Client`), not the Companion application's.
- An unknown parameter group gives 0x80070057.
