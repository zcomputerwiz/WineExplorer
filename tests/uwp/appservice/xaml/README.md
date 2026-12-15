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

Timing (`run.ps1 -Mode timing`, the packages `AppxManifest-slow.xml` and `AppxManifest-lazy.xml`, the package name
with `Slow` and `Lazy` appended): **Timer** opens the **Slow** provider's services `com.wineexplorer.slow5`, `slow25`,
`slow60` and `slow120`, whose `OnBackgroundActivated` sleeps that many seconds before it takes the deferral, and then
**Lazy**'s `com.wineexplorer.lazy`, whose `App` constructor sleeps 90 s. `results.txt` is compared with
`expected-windows-timing.txt` (x64 and x86 identical, 50 lines):

- Every Slow open completes 31-282 ms after it starts, before `OnBackgroundActivated` returns, and its message is
  answered once the handler takes the deferral, however long the handler blocked (up to 120 s).
- The Lazy open fails with `AppUnavailable` (2) after 60 s (60.06-60.11 s), while `App` is still being constructed.

So Windows answers an open once the activation reaches the application (`App` constructed), and gives that 60 s from
the open. WineExplorer's broker does the same since batch 1230 (`ACCEPT`, `docs/uwp/APP_SERVICES.md` §2).

An application's own service (`run.ps1 -Mode self`, `AppxManifest-self.xml` once per variant, the package name with
the application's name appended): each application opens the service of its own package and waits for the open, as
an application that sets up its services at start-up does. **Self** opens from `wWinMain` before `Application.Start`,
**SelfUi** in `OnLaunched` on the view's thread (blocking it), **SelfBg** in `OnLaunched` from another thread; then one
message on that connection. `results.txt` is compared with `expected-windows-self.txt` (x64 and x86 identical, 28
lines):

- Self: the open never completes, no second process is started, and the launch fails after 60 s
  (`0x8027025A`, the activation timed out); the process is gone and records no result.
- SelfUi and SelfBg: the open succeeds within 125-160 ms, even while the view's thread is blocked waiting for it. The
  launched process is the provider: no second process, and its `OnBackgroundActivated` runs on the view's thread once
  that thread is free (after `OnLaunched` for SelfUi), with `OnLaunched` counted before it, a CoreWindow and the view's
  dispatcher. The message is answered by the same process.

So a launched application whose `App` exists serves its own package's in-process services, and its open is answered
without waiting for the view's thread; before `App` exists nothing answers it.

On Wine (a WoW64 build with phase 5's broker and `windows.applicationmodel`):

```
run-wine.sh WINE_BUILD_DIR FIXTURE_DIR XAMLSHIM_ZIP_DIR RUN_DIR [OVERLAY_DIR]
```

A fresh prefix gets the uwp-xaml component from the release zips (the steps of `scripts/wex-components.py`), optionally
with a newer build's files on top (`OVERLAY_DIR/x64.tar`, `x86.tar`), then both architectures run as on Windows. The
comparison accepts the differences listed in `known-wine.txt` (reported as `KNOWN`; none since batch 1230). The
Broken process must end.

XamlShim 0.3.12 does not route `OnBackgroundActivated` (the Provider never answers). XamlShim 0.3.13 (uno-uwp
`wex/appsvc-bgactivated`) matched every line, x64 and x86, apart from Broken: its open succeeded and its message
failed, because the broker answered an open once the started process hosted the service. With batch 1230's broker
and XamlShim 0.3.14 (`wex/appsvc-accept`, which accepts the activation once `App` exists) Broken's open fails with
`AppUnavailable` as on Windows.
