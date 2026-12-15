# XAML app service provider probe

Phase 5's second check (`docs/uwp/APP_SERVICES.md` §4, "XAML applications"): a `Windows.UI.Xaml` application that hosts
an app service in the application itself gets `Application.OnBackgroundActivated`. `xamlsvc.cpp` is one C++/WinRT
executable without markup, packaged as two applications: **Client** opens the **Provider**'s service
`com.wineexplorer.xaml` twice, 4 s apart; the Provider records what it sees. Output and line format as the main
fixture (`../common.h`).

Build and measure on Windows (the certificate of [the U1 oracle](../../u1_1/README.md), already trusted):

```
build.cmd x64 <out>
run.ps1 -Architecture x64 -BuildDirectory <out> -WorkDirectory <new dir> -Launcher <U1.0 launcher.exe> -CertificateThumbprint <thumb>
```

`results.txt` is compared with `expected-windows.txt` (Windows 11 build 26300, x64 and x86 identical).

Measured on Windows:

- One provider process serves both opens. `App` is constructed once, on the view's thread (not `wWinMain`'s), before
  the first `OnBackgroundActivated`. `OnLaunched` is never called.
- `OnBackgroundActivated` runs on that same thread, for both opens. (`CoreApplication.BackgroundActivated` of a
  non-XAML application runs on another thread: the XAML layer moves it.)
- In `OnBackgroundActivated`, `Application.Current` is the App, and `Window.Current` is a window without a CoreWindow
  or a Dispatcher.
- `Application.Suspending` follows each task end, and `Application.Resuming` comes before the next
  `OnBackgroundActivated`, all on the view's thread. `RequestReceived` and `Canceled` run on pool threads.
- The task is canceled with reason 7 when the client closes the connection, as in the main fixture.
