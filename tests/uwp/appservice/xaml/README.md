# XAML app service provider probe

Phase 5's second check (`docs/uwp/APP_SERVICES.md` §4, "XAML applications"): a `Windows.UI.Xaml` application that hosts
an app service in the application itself gets `Application.OnBackgroundActivated`. `xamlsvc.cpp` is one C++/WinRT
executable without markup, packaged as three applications in two packages:

- `AppxManifest.xml`: **Client** opens the **Provider**'s service `com.wineexplorer.xaml` three times, 4 s apart (the
  first open starts the Provider, the others find it running); the Provider records what it sees.
- `AppxManifest-broken.xml` (the package name with `Broken` appended): **Broken**, whose `App` constructor throws
  (E_FAIL); the Client opens its service `com.wineexplorer.xaml.broken` once, with 30 s limits, to show that the open
  ends and does not hang. A package of its own: with three applications in one package, Windows served all the
  package's services in Broken.

Output and line format as the main fixture (`../common.h`).

Build and measure on Windows (the certificate of [the U1 oracle](../../u1_1/README.md), already trusted):

```
build.cmd x64 <out>
run.ps1 -Architecture x64 -BuildDirectory <out> -WorkDirectory <new dir> -Launcher <U1.0 launcher.exe> -CertificateThumbprint <thumb>
```

`results.txt` is compared with `expected-windows.txt` (Windows 11 build 26300, x64 and x86 identical, 38 lines).

Measured on Windows:

- One provider process serves all three opens. `App` is constructed once, on the view's thread (not `wWinMain`'s),
  before the first `OnBackgroundActivated`. `OnLaunched` is never called.
- `OnBackgroundActivated` runs on that same thread, for every open. (`CoreApplication.BackgroundActivated` of a
  non-XAML application runs on another thread: the XAML layer moves it.)
- In `OnBackgroundActivated`, `Application.Current` is the App, and `Window.Current` is a window without a CoreWindow
  or a Dispatcher.
- `Application.Suspending` follows each task end, and `Application.Resuming` comes before the next
  `OnBackgroundActivated`, all on the view's thread. `RequestReceived` and `Canceled` run on pool threads.
- The task is canceled with reason 7 when the client closes the connection, as in the main fixture.
- Broken: its `App` constructor runs once (on the view's thread) and throws; the open fails at once with
  `AppUnavailable` (2) and the process is gone.

On Wine (a WoW64 build with phase 5's broker and `windows.applicationmodel`):

```
run-wine.sh WINE_BUILD_DIR FIXTURE_DIR XAMLSHIM_ZIP_DIR RUN_DIR [OVERLAY_DIR]
```

A fresh prefix gets the uwp-xaml component from the release zips (the steps of `scripts/wex-components.py`), optionally
with a newer build's files on top (`OVERLAY_DIR/x64.tar`, `x86.tar`), then both architectures run as on Windows. The
comparison accepts the differences listed in `known-wine.txt` (reported as `KNOWN`): Broken's open succeeds on Wine
and its message fails, because WineExplorer's broker answers an open once the started process hosts the service, not
once its application has taken the activation. The Broken process must end.

XamlShim 0.3.12 does not route `OnBackgroundActivated` (the Provider never answers). From XamlShim 0.3.13 (uno-uwp
`wex/appsvc-bgactivated`) every line matches, x64 and x86, apart from the known Broken difference.
