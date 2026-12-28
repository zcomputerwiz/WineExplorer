<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# The Microsoft Store app on Wine (lab only)

The installed Microsoft Store (`Microsoft.WindowsStore` 22610.1401.10, x64) is the second real UWP target after the Calculator.
The package was copied into the owned lab guest for tests, as the Calculator was (none of its files enter this or any other
repository, CI or a release; only observations are written here). `tests/uwp/lab-helpers/store-run.sh` installs it (fresh prefix,
XamlShim 0.3.3, the framework components, `wexappx install --development`) and launches it; `store-go.sh` and `store-peek.sh`
launch it again in that prefix with debug channels and look at its threads.

## What the package is

* `WinStore.App.exe` and a 107 MB `WinStore.App.dll`: a **Native AOT .NET 10** application (CoreCLR 10.0.15, stack traces
  as `WinStore.App!<BaseAddress>+0x...`), WinUI 2.8 (`Microsoft.UI.Xaml.2.8`) and VCLibs 140 as the only dependencies,
  WebView2 (`Microsoft.Web.WebView2.Core.dll`), SQLite, Win2D (`Microsoft.Graphics.Canvas`).
* Three applications: the Store (`App`), `StoreDesktopExtension` (a full-trust COM server for six classes and a
  full-trust process of the Store) and `StoreCLI`. Extensions: 8 background tasks, app services
  (`StoreDesktopExtension-AppService`, `microsoft-store-appservice`, `microsoft-storeconfig`, `microsoft-store-windowssearch`),
  protocols, publisher cache folders. Capabilities: `runFullTrust`, `packageQuery`, `confirmAppClose` and others.

## Where it stops (2026-11-22)

1. **Installs and starts.** `wexappx` installs it (the dependency check passes with the five framework packages the
   `uwp-frameworks` component provides); the runtime starts, the Store loads `windows.applicationmodel.dll`.
2. **`Windows.ApplicationModel.AppService.AppServiceConnection` did not exist** (`REGDB_E_CLASSNOTREG`, a
   `System.NotSupportedException` that ended the process). The class now exists in `windows.applicationmodel.dll`
   (`appservice.c`, `include/windows.applicationmodel.appservice.idl`, a test in `tests/model.c`): the properties, the events
   and `Close` work, `OpenAsync` answers `AppServiceUnavailable` (no provider is hosted) and `SendMessageAsync` answers a
   response with the status `Failure`.
3. **The main thread then blocks forever** in a wait for an event that nothing sets (the process has two threads, the main
   one and the .NET finalizer; no window, no XAML class is activated, so XamlShim is never reached). The Store sets
   `PackageFamilyName` to its own family and `AppServiceName` to `StoreDesktopExtension-AppService`, adds `RequestReceived`,
   opens, reads the status, and (when the status is Success) adds `ServiceClosed`, then waits. Answering `Success` moves the
   wait one step further and no more. What it waits for is a message or a connection from the provider side: the real
   service has to be hosted.

## Prior art, and what was measured on Windows (2026-11-22)

* **Prior art for app services:** none open. A web search found no Wine, Uno or other open implementation of
  `AppServiceConnection` (Uno's generated class is a not-implemented stub); the only open pieces are Microsoft's API
  documentation and the Windows Community Toolkit's wrapper library (a client of the API). `ValueSet` is built on what Wine
  already has: the `wintypes` `PropertySet` (upstream, over its `multi_threaded_map`), which now also serves `ValueSet`.
* **Black box on the Windows host** (the Store launched from the shell, then stopped): two processes, `WinStore.App.exe`
  (71 threads) and, two seconds after it, `StoreDesktopExtension.exe` (9 threads): the Store starts its full-trust companion itself.
* On Wine the Store opens an app-service connection to the name `StoreDesktopExtension-AppService` (the manifest's app service) before the
  companion is started (seen in the Wine log), so on Windows the open must complete in a way that lets the start go on.

## The real wait (2026-11-22, found with a stack probe)

* **Where.** A probe that prints the code addresses on the main thread's stack (`tests/uwp/lab-helpers/appservice-probe.diff`,
  `WINEAPPSERVICE_STACK`; no debugger can attach: `winedbg` kills the process and an outside tool gets "access denied" on the
  threads of a packaged process) shows the main thread in the program's startup function (it reads the activation URI, the
  schemes `store` and `microsoftstore`, "This property must be accessed after calling 'BuildStartupServices'"), blocked in a
  synchronous wait (`Task.Wait`) on the asynchronous start of the application's services. The stack below it is the async state
  machine of that start, which is where the connection to `StoreDesktopExtension-AppService` is made.
* **What it waits for.** With the connection answered `Success` and a first request sent by the lab patch (`WINEAPPSERVICE_HELLO`:
  an empty `ValueSet` after 1.5 s), the Store answers it, so it is serving requests on that connection: the answer is a
  `ValueSet` with `__status` (an Int32, an error for an empty request). After that one request the Store goes on waiting: what it waits for is **the Desktop Extension
  process**, which is the other end of that remote-call layer (the extension offers methods such as `RunProcessAsync` and
  `LaunchWordFromExecutableAsync`, and the Store logs "The Store has been background activated for an AppServices response from
  the Desktop Extension").
* **The extension is a client of the same service name**: started alone (`applaunch ...!StoreDesktopExtension`), it constructs
  an `AppServiceConnection` for the same family and name, adds `RequestReceived` and opens, exactly as the Store does. So both
  processes run the same pairing code, and on Windows the system connects them: the extension opens the service of the Store's
  package, the system starts the Store in the background for it (`OnBackgroundActivated`, an `AppServiceTriggerDetails` with the
  server end of the connection) and the two exchange `ValueSet`s.
* **Windows**: `WinStore.App.exe` and, two seconds later, `StoreDesktopExtension.exe`.

So the missing piece is exactly app services between two processes of one package, with the system activating the provider
(a background activation of the application, delivered as `BackgroundActivated` with `AppServiceTriggerDetails`) and a transport
for `ValueSet`. Nothing smaller moves the Store.

(2026-12-15: only half right. App services were needed and are done, but the Store took this path only because Wine
told it that it was a desktop program; see "Phase 6" below.)

## Phase 6: the wait was the wrong windowing model (2026-12-15)

With app services in place (phases 1 to 5 and the accept step, batches 1227 to 1230), the Store (lab copy 22611.1401.8.0
x64, `store6.sh` on wexgpo3) still opened `StoreDesktopExtension-AppService` before `Application.Start`, the broker
started a second Store for the service, that one did the same and left, and the open failed after 60 s. The section
above read this as the system pairing the Store with its extension. It is not what Windows does:

* **Windows** (the Store launched from the shell, black box; `wintrace` on `combase!RoGetActivationFactory` and
  `RoActivateInstance` and on exported app-model functions): the Store never creates an `AppServiceConnection` while it
  starts. One `WinStore.App.exe -ServerName:...` runs and starts `StoreDesktopExtension.exe /InvokerPRAID: App` (~0.8 s
  after its first class), and asks `AppPolicyGetWindowingModel` (answer 1, Universal) and
  `AppPolicyGetThreadInitializationType` (answer 1, InitializeWinRT).
* **Wine**: right before it created the connection, the Store's main thread asked `AppPolicyGetWindowingModel`, and
  Wine's stub answered ClassicDesktop for every process. A Store that is told it is a desktop program acts as its
  own desktop extension, which is the code path seen above. `-ServerName` on the command line made no difference.

What changed (Wine branch `claude/appmodel-policy`, `docs/STOCK_CHANGES.md`):

1. `kernelbase`: `AppPolicyGetWindowingModel` and `AppPolicyGetThreadInitializationType` answer by the package context:
   Universal and InitializeWinRT for an application of a package with an entry point of its own, ClassicDesktop and
   None for a full-trust process, a partial-trust Win32 application and an unpackaged program. The Store then runs
   `Application.Start`, gets its view, is activated (`kind 0`, Launch) and enters `Run`.
2. `windows.ui`: the thread of a view's CoreWindow gets a `DispatcherQueue` (on Windows `GetForCurrentThread` is not null
   there). Without it the Store's launch code looked up the thread's queue and ended the process with `ExitProcess(0)`
   (relay trace: the call came from `WinStore.App.dll` on the view thread right after the `DispatcherQueue` factory).
   With it the Store keeps running (50 threads after 80 s).

**Where it stops now.** The Store's `App` constructor fails in XamlShim: the initialization callback returns
`0x80131534` (a type initializer threw) right after the Store creates a `Windows.UI.Xaml.PropertyMetadata`, and XamlShim
drops the `Application`; the view's message loop keeps running with no content. On Windows the Store's next class after
`PropertyMetadata` is `DependencyProperty`, which the Wine run never asks for. Also seen: two lookups of
`WindowsUdk.Services.OneSettings.OneSettingsManager` (an OS-internal class) fail on the view thread; the Windows trace
of the first 800 lookups does not show it, so whether it matters is open.

**The type initializer (2026-12-15, lab exception text).** With a lab-only change that logged the text of the
exception .NET Native hands to `RoOriginateLanguageException` (its `IStringable`; the change was reverted), the failure
reads `TypeInitializationException ---> ArgumentNullException` for the parameter `pUnk`, raised in the Store's own code.
It comes right after both `OneSettingsManager` factory lookups fail on the view thread (IID
`1ea95298-8257-597f-ac75-a3052e439cab`), so the working reading is that a static constructor wraps that factory and gets
null. XamlShim's missing `IReferenceTracker` (asked of the `PropertyMetadata` just before) is probably not the cause.

On Windows the class is registered (`ActivatableClassId` in `HKLM\...\WindowsRuntime`, in an OS-internal shell DLL; on
Windows 10 19045 as well as on the Windows 11 host), but the Store does not ask for it while it starts. The first traces
attached only after the activation had returned and missed the start, so `wintrace` got `WINTRACE_EARLY` (the package
starts suspended through `IPackageDebugSettings`, and the trace begins at the first instruction). With it (host, Store
22611.1401.8.0, 25 s), the view thread asks for `CoreDispatcher`, `FrameworkView`, `CoreApplication`, `PropertyValue`,
`Uri`, `UISettings`, `DispatcherQueue`, `Application`, `CoreApplication`, then `PropertyMetadata` and `DependencyProperty`:
no `AppInfo` and no `OneSettingsManager`. The shell DLL's `DllGetActivationFactory` is called three times, later and on
another thread, for other classes (`ApiInformation` and two start-screen classes). On Wine the view thread asks for
`CoreApplication`, `AppInfo`, `DispatcherQueue`, `Application`, then `OneSettingsManager` twice, then `PropertyMetadata`.
On the Windows 10 lab VM (Store 22611.1401.10.0), with the Store's local, cache, temporary and roaming data moved aside
(the `Settings` folder must stay, or the activation fails with 0x80040904), a trace did not show the class either, but it
attached late. The early trace there (2026-12-15, `WINTRACE_EARLY`, started from the Run box with the files on a shared
folder, no guest control) shows the same as Windows 11: the view thread goes `DispatcherQueue`, `Application`,
`PropertyMetadata`, `DependencyProperty`, with no `OneSettingsManager`; the only OneSettings class asked for is
`Windows.Internal.Flighting.OneSettings.OneSettingsPayload`, on another thread at about 440 ms.

The `AppInfo` lookup on Wine is not the Store's: Wine's `windows.ui` asks `AppInfo.Current.DisplayInfo` for the CoreWindow
title. On the view thread the Store goes from `Application.CreateInstance` (and `add_Suspending`) to `OneSettingsManager`
(twice) to `PropertyMetadata`, and the exception names `pUnk`, the parameter that `Marshal.AddRef`, `QueryInterface` and
`Release` reject when it is null: most likely the null factory itself. Ruled out on Wine (lab runs s16 to s19, 2026-12-15):

* the command line: `-ServerName:App.AppX....mca` on the process command line, as on Windows, changes nothing;
* a failed WinRT call: the view thread logs no `GetRestrictedErrorInfo` and no error before the first lookup (only
  `E_NOINTERFACE` for `IReferenceTracker`, as everywhere);
* the package query: another thread's `FindPackagesByUserSecurityIdPackageFamilyName` for the WebP extension (a stub, an
  empty list) starts after the first lookup;
* the Windows version: the prefix set to Windows 11 (`winecfg -v win11`) fails the same way.

**Parked from 2026-12-15 to 2026-12-23** (solved, see "Phase 7" below; `OneSettingsManager` had nothing to do with it). Neither Windows 10 nor Windows 11 asks for `OneSettingsManager`, so there is no Windows behaviour
to trace for a Wine class, and the check that sends the Store there on Wine is unknown. The Store waits for a new lead
(for example a difference in what Wine's `Application`, `DispatcherQueue` or the activation hand the Store before the
`App` constructor). On the lab VM, use the shared folder and the Run box, not guest control.

## Phase 7: past the App constructor (2026-12-23)

Lab runs t1 to t8 (`store7.sh` on wexgpo3, Store 22611.1401.8.0 x64, batch 1263's Wine). With XamlShim 0.3.32 as released the Store
stopped where it did on 2026-12-15 (t1). What was in the way, in the order it came up:

| What | Where | State |
| --- | --- | --- |
| No inner object when a composable class is made without an outer one. C#/WinRT's constructors release it always, and `Marshal.Release` throws for null: the `pUnk` above. Windows 10 gives the object itself | XamlShim (BXAML-84) | fixed on `wex/composed-inner` |
| `Application.UnhandledException` could not be subscribed to | XamlShim | fixed there |
| Some pages did not decode: an enum constant above 0x7FFFFFFF overflowed in XbfKit | XamlShim, XbfKit's source (MIT) carried | fixed there |
| A setting set to null was refused. Windows 10 takes the entry away and answers S_OK | Wine `windows.storage.applicationdata` | fixed on `claude/store-start` |
| `Windows.UI.Xaml.DependencyObjectCollection` did not exist (the behaviours' collection derives from it) | XamlShim | there on the branch; `VectorChanged` is accepted but not raised |
| `Windows.Web.Http.HttpClient.DefaultRequestHeaders` answers E_NOTIMPL: the class is an empty shell | Wine; a module of its own is being written (`claude/web-http`) | open; passed with a stand-in that exists in the lab only |
| `Windows.UI.Composition.CompositionEffectSourceParameter` does not exist; the last class asked for before the end | XamlShim or Wine, to decide | **open: the Store ends here** (that this class is the cause is likely, not shown) |

It gets through its `App` constructor, `OnLaunched` returns S_OK, its pages are read and its styles built, and it makes its navigation view
model. With the stand-in for the web client (run t11) it registers WinUI's `ProgressRing`, so it is making its first page, and then ends with an
unhandled `NotImplementedException`. No window content yet.

**What it asked of the web client until there** (public calls seen on our side, all on the view thread, in this order): `HttpClient` made with a filter
(`IHttpClientFactory.Create`); `DefaultRequestHeaders`; the header collection queried for `IMap<String, String>`; `HasKey("Referer")`; `Insert("Referer", ...)`.
No request was sent, no other header set through the typed properties, and `HttpRequestMessage` was not asked for.

**2026-12-26** (batch 1275's Wine with `claude/store-classes-2`, XamlShim 0.3.34, a network that leads nowhere): the Store stays open and shows its title bar, the search box and the frame of its first
page with a loading ring. It has sent no request and asked for no name. Without the classes of that branch the window stays empty. What the ring waits for is not known; it is not the network
(the ring stays without a network card too, where Windows 10 shows "Check your connection" after 10 s).

Seen on the way until 2026-12-23 and not looked at again since: `Windows.UI.Xaml.Media.XamlLight` did not exist; boxed `Thickness`; setters of some of the application's own classes
answer "not implemented"; Win2D's `CanvasAnimatedControl` and a panel of a control library are not found by the page reader.

## Phase 8: the companion program, and what the ring is (2026-12-26)

Offline runs in the lab's closed network, nobody signed in, Store 22611.1401.8.0 x64, XamlShim 0.3.34, with the time of each of our own calls. The window, its frame and a loading ring are there since phase 7.

* **The companion program starts now.** The Store asks `ApiInformation` for `Windows.ApplicationModel.FullTrustAppContract` before it uses `FullTrustProcessLauncher`; Wine said no (BXAML-141). With the right answer the
  desktop extension is started, opens the package's app service, the Store is activated for it, sends two messages and gets both answers within milliseconds. It is the first time that the two real programs use our app services.
* **The ring is not endless.** 60 seconds after the page was made a timer of the Store's own switches the ring off and the area stays empty. That is a limit for the ring, not the end of the wait: no content is set. Runs of
  less than about 90 seconds do not show it.
* **What it waits for is not known.** Its last calls to us before the silence: it asks for the network connection, the region and the languages and stores a setting; none of our calls fails there. No name is looked up and
  no request is made through `Windows.Web.Http` or `winhttp`.
* **Not the missing account provider alone.** With Wine's diagnostic provider (a provider exists, nobody is signed in, never a token) the Store reads the provider's identity and asks for nothing more; the page stays empty as well.
* **Windows, for comparison** (the class lookups recorded on 2026-12-15, a PC with a signed-in account and a network): after the provider come requests for tokens, `AdvertisingManager`, a file, and then the first web request. None
  of these is reached on Wine.

### 2026-12-26, evening: the first finished page

Offline the Store now shows what it shows on a Windows 10 without a network: "Check your connection", with its picture, its text and its two buttons.

* The record of Windows 10 (offline, nobody signed in) settled the question of the account provider: Windows answers "none" as well. The first thing Windows' Store did and ours
  did not was to prepare a web request.
* What kept it from that were two answers of ours, in the order it asked for them: the hardware information was null, and the device form was not implemented (BXAML-143).
* Then the requests came and failed for want of a network, as on Windows, and the page still stayed empty: XamlShim did not give the named templates of a resource dictionary to the
  dictionary's class (BXAML-144). Every page of the Store is made from such a template, so with a network they would have been empty too.
* How the last one was found: the program tells its own story by event tracing. A lab build of ntdll that writes those events to the log (in no branch) had the page's name and
  its error in one line.

**Different from Windows still:** the icon in the title bar is missing and the name stands there instead; about 140 errors inside the page's code are reported, on Windows none; the features of
the computer (`FilterUnsupportedSystemFeaturesAsync`) are not answered. **Not tried:** anything with a network. What the Store asks for has to be looked at first.

## Where missing pieces come from

(An inventory of what the Store takes from the system was removed: it was counted from strings of the package's binaries, which the owner's
rule for this work does not allow. The manifest, the public API documentation and runs on Wine are the sources now.)

**Nothing of the `Windows.*` Runtime classes is a download.** The implementations of the `Windows.*` Runtime classes are
components of Windows itself. Microsoft publishes their *metadata and headers* (the Windows SDK, the
`Microsoft.Windows.SDK.Contracts` package) and, in the Windows App SDK, new implementations under `Microsoft.Windows.*` names,
not these. So they have to be written in Wine; only the frameworks and the WebView2 runtime are components.

### WebView2 hosting in XAML (general)

How the Store hosts WebView2 (windowed or by visual hosting) is not established here: the earlier reading of the Store's names was removed
(strings of a shipped binary). What is general and public: the WinUI 2.8 WebView2 control can host the browser by **visual hosting** (the browser
draws into a composition visual that is put into the XAML tree with `ElementCompositionPreview`), which needs (1) `Windows.UI.Composition`
(`Compositor`, `SpriteVisual`, `ElementCompositionPreview`) as a Windows Runtime API, which Wine does not have, and (2) a composition visual backed
by something the browser's output can reach: Wine's `dcomp` is the DirectComposition API, not the Windows.UI.Composition one. The lab's windowed
hosting (Windows 7 version plus SwiftShader) does not cover visual hosting. The WebView2 runtime component is enough as a *runtime*; the host
side is the open track for WebView2 in XAML and for WinUI 3 applications that use the same visual hosting.

### Is WebView2 enough, is WAM?

* **WebView2.** The runtime part is: the component installs the Evergreen runtime, registers it (the discovery keys), and
  windowed hosting works in the lab (Windows 7 version for `msedgewebview2.exe` plus SwiftShader: `docs/WEBVIEW2.md`).
  Not shown: visual hosting into XAML needs `Windows.UI.Composition` and DirectComposition, which Wine still answers `E_NOTIMPL`
  (`DCompositionCreateDevice`); which hosting the Store uses is not established here.
* **WAM.** The API and a broker exist, but only as far as `WAM_BROKER_DESIGN.md` says: a sign-in against the real service was
  never done end to end (only the owner can do it, by hand). Wine also has `AccountsSettingsPane` (now an object model: showing
  it asks the handlers for the commands and completes, no pane is drawn, so the Store's sign-in list is still not on screen) and the
  older `OnlineIdAuthenticator`. Enough for the Store to start and ask; not shown to be enough for it to sign in.

## What a real answer needs

The design for this (catalog lines, a per-session broker, background activation, `FullTrustProcessLauncher`, phases)
is in [APP_SERVICES.md](APP_SERVICES.md) (proposal of 2026-12-06).

* **Application services as the system does them.** `OpenAsync` finds the provider declared in a catalog record
  (`uap:AppService`), starts it (a background activation of the package's application, or the full-trust companion) and
  connects the two ends; the provider receives `AppServiceTriggerDetails` (name, caller family, its end of the connection)
  in the background-activated event; messages are `ValueSet`s sent both ways (`SendMessageAsync`, `RequestReceived`,
  `SendResponseAsync`, deferrals), a closed end raises `ServiceClosed`. The catalog records do not carry the app service
  declarations yet (`wexappx` keeps only applications, activatable classes and dependencies).
* **`Windows.Foundation.Collections.ValueSet`**: done (2026-11-22, `wintypes`, 13 checks in its test; the kinds of value a
  message may carry are not restricted yet) and a transport for it between processes (not done).
* More classes will show up as runs of the Store on Wine ask for them (an earlier list taken from strings of the package's binaries was removed).
* After that the window itself (WinUI 2.8 on XamlShim, as the Calculator) and the WebView2 content, which needs an Edge
  WebView2 runtime that Wine does not have (the Chromium lab work may supply one).

## Smaller things seen

* `CoCreateInstance` of `{45BA127D-...}` (the application activation manager) from `applaunch.exe` logs "class not
  registered" (a local-server activation of a class registered as an in-process surrogate); harmless so far.
* The signature check says "not checked, the members, content types and block map of the package do not agree" for the zip made
  from the extracted folder (the extraction left out the files Windows keeps away from the folder); with `--development`.
