/*
 * WineExplorer app services probe, XAML provider: Application.OnBackgroundActivated (docs/uwp/APP_SERVICES.md §4)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * One executable, two applications of one package, both Windows.UI.Xaml applications (C++/WinRT, no markup):
 *   Client    launched by the runner: opens the Provider's service three times (a few seconds apart), sends one
 *             message each time, records the answers; then opens the Broken provider's service once; then exits.
 *   Provider  started by the system for the service: records when its App is constructed and on which thread,
 *             whether OnLaunched runs, and, in OnBackgroundActivated, the thread, Window.Current and its CoreWindow;
 *             answers each message with what it saw so far.
 *   Broken    the Provider with an App constructor that throws (E_FAIL), in a package of its own
 *             (AppxManifest-broken.xml): an open of its service must fail, not hang.
 *   Timer     (AppxManifest-slow.xml, run.ps1 -Mode timing): opens the Slow provider's services, whose
 *   Slow      OnBackgroundActivated blocks for N seconds first: when an open completes; then the Lazy provider's
 *   Lazy      (AppxManifest-lazy.xml), whose App constructor takes 90 s: the open timeout.
 *   Self      (AppxManifest-self.xml, run.ps1 -Mode self): opens its own package's service from wWinMain before
 *             Application.Start, as a program that sets up its services first: the open's status and when it
 *             completes, a message sent on it, and whether the activation comes to this process once App exists.
 * Output: LocalState\xaml-<role>-<pid>.txt, the format of ../common.h (RESULT lines are compared across runs).
 */

#include "../common.h"
#include <thread>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Background.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.UI.Core.h>
#undef GetCurrentTime   /* windows.h's macro clashes with Storyboard.GetCurrentTime */
#include <winrt/Windows.UI.Xaml.h>

using namespace probe;
using namespace Windows::ApplicationModel;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::ApplicationModel::Background;
using namespace Windows::UI::Xaml;

static std::string role;
static DWORD main_tid, ctor_tid;
static int ctor_count, launched_count, background_count;

/* a thread as it compares across runs: the thread of wWinMain, the thread App was constructed on, or another */
static std::string thread_label()
{
    DWORD tid = GetCurrentThreadId();
    if (tid == main_tid) return "main";
    if (tid == ctor_tid) return "ctor";
    return "other";
}

/* one open of SERVICE with one message; an open or a message that does not end in 30 s is recorded as a timeout (the
 * provider hangs) and left behind */
static void client_open(std::string const &n, std::wstring const &family, wchar_t const *service, int i)
{
    try
    {
        AppServiceConnection connection;
        connection.AppServiceName(service);
        connection.PackageFamilyName(family);
        auto open = connection.OpenAsync();
        if (open.wait_for(std::chrono::seconds(30)) != Windows::Foundation::AsyncStatus::Completed)
        {
            result(n + "_status", "timeout");
            return;
        }
        auto status = open.GetResults();
        result(n + "_status", (int)status);
        if (status == AppServiceConnectionStatus::Success)
        {
            ValueSet message;
            message.Insert(L"open", PropertyValue::CreateInt32(i));
            auto send = connection.SendMessageAsync(message);
            if (send.wait_for(std::chrono::seconds(30)) != Windows::Foundation::AsyncStatus::Completed)
            {
                result(n + "_response_status", "timeout");
                return;
            }
            auto response = send.GetResults();
            result(n + "_response_status", response_status(response));
            if (response.Status() == AppServiceResponseStatus::Success) result(n + "_response", describe(response.Message()));
        }
        connection.Close();
    }
    catch (hresult_error const &e) { result(n + "_threw", hex(e.code())); }
}

/* Timer: the Slow provider's services com.wineexplorer.slow<N> block OnBackgroundActivated for N seconds. For each:
 * the open's status, and whether it completed only after the provider's handler had returned (the open waits for the
 * provider to take the activation) or before; then one message. Limits of 200 s, past any open timeout. */
static void timer_checks()
{
    init_apartment(apartment_type::multi_threaded);
    std::wstring family = own_family;
    for (int seconds : { 5, 25, 60, 120 })
    {
        auto n = "timer_slow" + std::to_string(seconds);
        try
        {
            AppServiceConnection connection;
            connection.AppServiceName(L"com.wineexplorer.slow" + std::to_wstring(seconds));
            connection.PackageFamilyName(family);
            ULONGLONG start = GetTickCount64();
            auto open = connection.OpenAsync();
            if (open.wait_for(std::chrono::seconds(200)) != Windows::Foundation::AsyncStatus::Completed)
            {
                result(n + "_status", "timeout");
                continue;
            }
            ULONGLONG waited = GetTickCount64() - start;
            auto status = open.GetResults();
            trace(n + " open after " + std::to_string(waited) + " ms");
            result(n + "_status", (int)status);
            result(n + "_open_completed", waited + 500 >= (ULONGLONG)seconds * 1000 ? "after_handler" : "before_handler");
            if (status == AppServiceConnectionStatus::Success)
            {
                ValueSet message;
                message.Insert(L"open", PropertyValue::CreateInt32(seconds));
                auto send = connection.SendMessageAsync(message);
                if (send.wait_for(std::chrono::seconds(200)) != Windows::Foundation::AsyncStatus::Completed)
                    result(n + "_response_status", "timeout");
                else
                    result(n + "_response_status", response_status(send.GetResults()));
            }
            connection.Close();
        }
        catch (hresult_error const &e) { result(n + "_threw", hex(e.code())); }
        Sleep(3000);
    }
    /* the Lazy provider (a package of its own, name + "Lazy"): its App constructor takes 90 s, so the activation
     * reaches it late: does the open wait for it, and how long at most (the open timeout) */
    /* ours is the main name + "Slow": the Lazy package is the main name + "Lazy", same publisher (same suffix) */
    std::wstring lazy = own_family;
    auto sep = lazy.rfind(L'_');
    if (sep != std::wstring::npos && sep >= 4 && lazy.compare(sep - 4, 4, L"Slow") == 0)
        lazy = lazy.substr(0, sep - 4) + L"Lazy" + lazy.substr(sep);
    try
    {
        AppServiceConnection connection;
        connection.AppServiceName(L"com.wineexplorer.lazy");
        connection.PackageFamilyName(lazy);
        ULONGLONG start = GetTickCount64();
        auto open = connection.OpenAsync();
        if (open.wait_for(std::chrono::seconds(200)) != Windows::Foundation::AsyncStatus::Completed)
            result("timer_lazy_status", "timeout");
        else
        {
            ULONGLONG waited = GetTickCount64() - start;
            trace("timer_lazy open after " + std::to_string(waited) + " ms");
            result("timer_lazy_status", (int)open.GetResults());
            result("timer_lazy_open_completed", waited >= 89000 ? "after_ctor" : "before_ctor");
        }
        connection.Close();
    }
    catch (hresult_error const &e) { result("timer_lazy_threw", hex(e.code())); }
    put("CLIENT-DONE");
}

/* Self: the connection opened before Application.Start, kept for the process's life */
static AppServiceConnection self_connection{ nullptr };
static ULONGLONG self_start;

/* Self, on the main thread before Application.Start (SelfUi: in OnLaunched, on the UI thread; SelfBg: in OnLaunched,
 * on a thread of its own): open the package's own service and wait for the open as a program's synchronous start-up
 * would (70 s limit, past the open timeout) */
static void self_open_premain()
{
    try
    {
        self_connection = AppServiceConnection();
        self_connection.AppServiceName(role == "selfui" ? L"com.wineexplorer.selfui" :
                                       role == "selfbg" ? L"com.wineexplorer.selfbg" : L"com.wineexplorer.self");
        self_connection.PackageFamilyName(own_family);
        self_connection.RequestReceived([](AppServiceConnection const &, AppServiceRequestReceivedEventArgs const &e) {
            trace("client end RequestReceived");
            result("self_client_end_request", describe(e.Request().Message()));
        });
        self_start = GetTickCount64();
        auto open = self_connection.OpenAsync();
        if (open.wait_for(std::chrono::seconds(70)) != Windows::Foundation::AsyncStatus::Completed)
        {
            result("self_premain_open_status", "timeout");
            return;
        }
        ULONGLONG waited = GetTickCount64() - self_start;
        trace("self premain open after " + std::to_string(waited) + " ms");
        result("self_premain_open_status", (int)open.GetResults());
        result("self_premain_open_completed", waited < 5000 ? "at_once" : waited < 55000 ? "late" : "at_timeout");
    }
    catch (hresult_error const &e) { result("self_premain_threw", hex(e.code())); }
}

/* Self, after OnLaunched: one message on the connection opened before Application.Start */
static void self_checks()
{
    init_apartment(apartment_type::multi_threaded);
    if (self_connection)
    {
        try
        {
            ValueSet message;
            message.Insert(L"open", PropertyValue::CreateInt32(1));
            ULONGLONG start = GetTickCount64();
            auto send = self_connection.SendMessageAsync(message);
            if (send.wait_for(std::chrono::seconds(30)) != Windows::Foundation::AsyncStatus::Completed)
                result("self_send_status", "timeout");
            else
            {
                auto response = send.GetResults();
                trace("self send after " + std::to_string(GetTickCount64() - start) + " ms");
                result("self_send_status", response_status(response));
                if (response.Status() == AppServiceResponseStatus::Success) result("self_send_response", describe(response.Message()));
            }
        }
        catch (hresult_error const &e) { result("self_send_threw", hex(e.code())); }
    }
    Sleep(5000);
    result("self_background_count", background_count);
    put("CLIENT-DONE");
}

static void client_checks()
{
    if (role == "timer") { timer_checks(); return; }
    if (role == "selfbg") self_open_premain();
    if (role == "self" || role == "selfui" || role == "selfbg") { self_checks(); return; }
    init_apartment(apartment_type::multi_threaded);
    /* three opens of the Provider: the first starts it, the second and third find it running (the steady state) */
    for (int i = 1; i <= 3; i++)
    {
        auto n = "client_open" + std::to_string(i);
        client_open(n, own_family, L"com.wineexplorer.xaml", i);
        trace(n + " done");
        Sleep(4000);   /* the provider's task ends; its process stays (suspended on Windows) for the next open */
    }
    /* the Broken provider's App constructor throws: the open must end (a failure), not hang. Its package is ours
     * with "Broken" appended to the name (same publisher, so the same family suffix). */
    std::wstring family = own_family;
    auto sep = family.rfind(L'_');
    family = sep == std::wstring::npos ? family : family.substr(0, sep) + L"Broken" + family.substr(sep);
    client_open("client_broken", family, L"com.wineexplorer.xaml.broken", 1);
    trace("client_broken done");
    put("CLIENT-DONE");
}

struct App : ApplicationT<App>
{
    App()
    {
        ctor_tid = GetCurrentThreadId();
        ctor_count++;
        trace("App constructed");
        result(role + "_ctor_thread", GetCurrentThreadId() == main_tid ? "main" : "other");
        if (role == "lazy")
        {
            trace("App constructor sleeps 90 s");
            Sleep(90000);
            trace("App constructor slept");
        }
        if (role == "broken")
        {
            trace("App constructor throws");
            throw hresult_error(E_FAIL);
        }
        Suspending([](IInspectable const &, SuspendingEventArgs const &) { trace("Application.Suspending"); });
        Resuming([](IInspectable const &, IInspectable const &) { trace("Application.Resuming"); });
    }

    void OnLaunched(LaunchActivatedEventArgs const &)
    {
        launched_count++;
        trace("OnLaunched");
        result(role + "_onlaunched_thread", thread_label());
        Window::Current().Activate();
        if (role == "selfui") self_open_premain();
        if (role == "client" || role == "timer" || role == "self" || role == "selfui" || role == "selfbg")
            std::thread([] {
                client_checks();
                /* Exit on the UI thread */
                CoreApplication::MainView().CoreWindow().Dispatcher().RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal,
                    [] { Application::Current().Exit(); });
            }).detach();
    }

    void OnBackgroundActivated(BackgroundActivatedEventArgs const &args)
    {
        int n = ++background_count;
        auto k = role + "_bg" + std::to_string(n);
        trace("OnBackgroundActivated " + std::to_string(n));
        result(k + "_thread", thread_label());
        result(k + "_launched_before", launched_count);
        result(k + "_app_current_is_this", Application::Current() ? 1 : 0);
        Window window{ nullptr };
        try { window = Window::Current(); } catch (hresult_error const &e) { result(k + "_window_current_threw", hex(e.code())); }
        result(k + "_window_current", window ? "set" : "null");
        if (window)
        {
            try { result(k + "_core_window", window.CoreWindow() ? "set" : "null"); }
            catch (hresult_error const &e) { result(k + "_core_window_threw", hex(e.code())); }
            try
            {
                auto dispatcher = window.Dispatcher();
                result(k + "_dispatcher", dispatcher ? (dispatcher.HasThreadAccess() ? "this_thread" : "other_thread") : "null");
            }
            catch (hresult_error const &e) { result(k + "_dispatcher_threw", hex(e.code())); }
        }
        auto details = args.TaskInstance().TriggerDetails().try_as<AppServiceTriggerDetails>();
        result(k + "_trigger", details ? narrow(details.Name()) : "none");
        if (!details) return;
        if (role == "slow")
        {
            /* com.wineexplorer.slow<N>: return from the handler (and take the deferral) only after N seconds */
            int seconds = _wtoi(details.Name().c_str() + wcslen(L"com.wineexplorer.slow"));
            trace(k + " sleeps " + std::to_string(seconds) + " s");
            Sleep(seconds * 1000);
            trace(k + " slept");
        }
        auto deferral = args.TaskInstance().GetDeferral();
        auto connection = details.AppServiceConnection();
        connection.RequestReceived([n](AppServiceConnection const &, AppServiceRequestReceivedEventArgs const &e) {
            auto d = e.GetDeferral();
            trace("RequestReceived " + std::to_string(n));
            ValueSet answer;
            answer.Insert(L"background", PropertyValue::CreateInt32(n));
            answer.Insert(L"constructed", PropertyValue::CreateInt32(ctor_count));
            answer.Insert(L"launched", PropertyValue::CreateInt32(launched_count));
            e.Request().SendResponseAsync(answer).get();
            d.Complete();
        });
        args.TaskInstance().Canceled([deferral, k](IBackgroundTaskInstance const &, BackgroundTaskCancellationReason reason) {
            trace(k + " canceled");
            result(k + "_canceled", (int)reason);
            deferral.Complete();
        });
    }
};

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    main_tid = GetCurrentThreadId();
    auto app_id = query_app_id();
    own_family = query_family();
    role = app_id == L"Client" ? "client" : app_id == L"Provider" ? "provider" : app_id == L"Broken" ? "broken" :
           app_id == L"Slow" ? "slow" : app_id == L"Timer" ? "timer" : app_id == L"Lazy" ? "lazy" :
           app_id == L"Self" ? "self" : app_id == L"SelfUi" ? "selfui" : app_id == L"SelfBg" ? "selfbg" : "";
    if (role.empty()) return 2;
    /* as appsvc.exe: the main thread in the MTA (Application.Start runs the views on threads of their own) */
    init_apartment(apartment_type::multi_threaded);
    auto name = L"xaml-" + std::wstring(role.begin(), role.end()) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    try { if (!open_output(local_state(name))) return 3; }
    catch (hresult_error const &) { return 4; }
    trace("start " + role);
    info("pid %lu application %s command line %s", GetCurrentProcessId(), narrow(app_id).c_str(), narrow(GetCommandLineW()).c_str());
    /* each process writes a file of its own: a second process of the Self applications shows as a second file */
    if (role == "self") self_open_premain();
    try { Application::Start([](auto &&) { make<App>(); }); }
    catch (hresult_error const &e) { result(role + "_start_threw", hex(e.code())); }
    trace("Application.Start returned");
    return 0;
}
