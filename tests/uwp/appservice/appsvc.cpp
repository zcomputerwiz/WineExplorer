/*
 * WineExplorer app services probe: the client and the provider (appsvc.exe)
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
 * One executable, two applications of the package (docs/uwp/APP_SERVICES.md, phase 2). A UWP launch passes no
 * command line: the application id selects the role, the output goes to the package's LocalState folder.
 *
 *   Client    runs the checks: opens connections to the Provider's service "com.wineexplorer.probe", exchanges
 *             messages, starts the full-trust companion, and serves "com.wineexplorer.self" in its own process
 *             (as the Store serves its desktop extension). The checks run only on a Launch activation.
 *   Provider  started by the system for the service (BackgroundActivated).
 *
 * Output: <role>-<pid>.txt, one file per process: the system may start more than one process of either application.
 *
 * Both roles serve requests the same way: "echo" (the message back, with the server's process id, application id,
 * caller family and connection number), "size", "defer", "noresponse", "callback" (a request back to the caller),
 * "respond_twice".
 */

#include "common.h"
#include <atomic>
#include <thread>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Background.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.UI.Core.h>

using namespace probe;
using namespace Windows::ApplicationModel;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Background;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::UI::Core;

static std::string role;
static std::wstring app_id;
static std::atomic<int> next_connection;

/* the connections this process serves: kept alive until the peer closes them */
struct served
{
    AppServiceConnection connection{ nullptr };
    BackgroundTaskDeferral deferral{ nullptr };
};
static std::mutex served_lock;
static std::map<int, served> serving;

static void finish_served(int id)
{
    std::lock_guard<std::mutex> guard(served_lock);
    auto it = serving.find(id);
    if (it == serving.end()) return;
    if (it->second.deferral) it->second.deferral.Complete();
    serving.erase(it);
    trace("deferral completed conn=" + std::to_string(id));
}

static ValueSet meta(int id, hstring const &caller)
{
    ValueSet set;
    set.Insert(L"pid", PropertyValue::CreateUInt32(GetCurrentProcessId()));
    set.Insert(L"app", PropertyValue::CreateString(app_id));
    set.Insert(L"caller", PropertyValue::CreateString(to_hstring(family_label(caller))));
    set.Insert(L"conn", PropertyValue::CreateInt32(id));
    return set;
}

static void respond(AppServiceRequest const &request, ValueSet const &message, std::string const &op)
{
    try
    {
        auto status = request.SendResponseAsync(message).get();
        trace("responded op=" + op + " status=" + std::to_string((int)status));
    }
    catch (hresult_error const &e)
    {
        trace("respond op=" + op + " threw " + hex(e.code()));
    }
}

static void handle_request(AppServiceConnection const &connection, int id, hstring const &caller,
                           AppServiceRequestReceivedEventArgs const &args)
{
    auto request = args.Request();
    auto message = request.Message();
    std::string op = message.HasKey(L"op") ? describe(message.Lookup(L"op")) : "none";
    if (op.rfind("String:\"", 0) == 0) op = op.substr(8, op.size() - 9);
    trace("request conn=" + std::to_string(id) + " op=" + op);

    if (op == "echo" || op == "hello")
    {
        auto reply = meta(id, caller);
        for (auto const &pair : message) if (pair.Key() != L"op") reply.Insert(pair.Key(), pair.Value());
        respond(request, reply, op);
    }
    else if (op == "size")
    {
        ValueSet reply;
        auto text = message.HasKey(L"data") ? message.Lookup(L"data").as<IPropertyValue>().GetString() : hstring();
        reply.Insert(L"len", PropertyValue::CreateUInt32(text.size()));
        respond(request, reply, op);
    }
    else if (op == "defer")
    {
        auto deferral = args.GetDeferral();
        std::thread([request, deferral, op] {
            Sleep(1000);
            ValueSet reply;
            reply.Insert(L"deferred", PropertyValue::CreateBoolean(true));
            respond(request, reply, op);
            deferral.Complete();
        }).detach();
    }
    else if (op == "noresponse")
    {
        /* returns without a response and without a deferral */
    }
    else if (op == "callback")
    {
        auto deferral = args.GetDeferral();
        std::thread([connection, request, deferral, op] {
            ValueSet ping, reply;
            ping.Insert(L"op", PropertyValue::CreateString(L"ping"));
            try
            {
                auto response = connection.SendMessageAsync(ping).get();
                reply.Insert(L"callback_status", PropertyValue::CreateInt32((int)response.Status()));
                if (response.Status() == AppServiceResponseStatus::Success && response.Message().HasKey(L"pong"))
                    reply.Insert(L"pong", response.Message().Lookup(L"pong"));
            }
            catch (hresult_error const &e)
            {
                reply.Insert(L"callback_hr", PropertyValue::CreateString(to_hstring(hex(e.code()))));
            }
            respond(request, reply, op);
            deferral.Complete();
        }).detach();
    }
    else if (op == "respond_twice")
    {
        ValueSet first, second;
        first.Insert(L"n", PropertyValue::CreateInt32(1));
        second.Insert(L"n", PropertyValue::CreateInt32(2));
        auto status1 = request.SendResponseAsync(first).get();
        std::string second_result;
        try { second_result = std::to_string((int)request.SendResponseAsync(second).get()); }
        catch (hresult_error const &e) { second_result = hex(e.code()); }
        result(role + "_respond_twice_first", (int)status1);
        result(role + "_respond_twice_second", second_result);
    }
    else if (op == "ping")
    {
        ValueSet reply;
        reply.Insert(L"pong", PropertyValue::CreateInt32(42));
        respond(request, reply, op);
    }
    else respond(request, ValueSet(), op);
}

/* a connection to a service of this application (the system activated it in the background for it) */
static void background_activated(BackgroundActivatedEventArgs const &args)
{
    auto instance = args.TaskInstance();
    auto details = instance.TriggerDetails().try_as<AppServiceTriggerDetails>();
    int id = ++next_connection;
    trace("BackgroundActivated conn=" + std::to_string(id));
    if (!details)
    {
        result(role + "_activation_without_app_service_details", 1);
        return;
    }
    auto caller = details.CallerPackageFamilyName();
    auto name = details.Name();
    info("conn=%d name=%s caller=%s remote=%d instance=%s", id, narrow(name).c_str(), family_label(caller).c_str(),
         (int)details.IsRemoteSystemConnection(), narrow(to_hstring(instance.InstanceId())).c_str());
    result(role + "_conn" + std::to_string(id) + "_service", narrow(name));
    result(role + "_conn" + std::to_string(id) + "_caller", family_label(caller));
    result(role + "_conn" + std::to_string(id) + "_remote", (int)details.IsRemoteSystemConnection());
    auto connection = details.AppServiceConnection();
    result(role + "_conn" + std::to_string(id) + "_connection_service_name", narrow(connection.AppServiceName()));
    result(role + "_conn" + std::to_string(id) + "_connection_family", family_label(connection.PackageFamilyName()));
    {
        std::lock_guard<std::mutex> guard(served_lock);
        serving[id] = { connection, instance.GetDeferral() };
    }
    instance.Canceled([id](IBackgroundTaskInstance const &, BackgroundTaskCancellationReason reason) {
        trace("Canceled conn=" + std::to_string(id) + " reason=" + std::to_string((int)reason));
        finish_served(id);
    });
    connection.RequestReceived([id, caller](AppServiceConnection const &sender, AppServiceRequestReceivedEventArgs const &request) {
        handle_request(sender, id, caller, request);
    });
    connection.ServiceClosed([id](AppServiceConnection const &, AppServiceClosedEventArgs const &closed) {
        trace("ServiceClosed conn=" + std::to_string(id) + " status=" + std::to_string((int)closed.Status()));
        result(role + "_conn" + std::to_string(id) + "_closed_status", (int)closed.Status());
        finish_served(id);
    });
}

/* ---- the client's checks ---- */

static int open(hstring const &family, hstring const &name, AppServiceConnection *keep = nullptr)
{
    AppServiceConnection connection;
    connection.PackageFamilyName(family);
    connection.AppServiceName(name);
    int status = (int)connection.OpenAsync().get();
    if (keep) *keep = connection;
    return status;
}

static AppServiceResponse send(AppServiceConnection const &connection, ValueSet const &message)
{
    return connection.SendMessageAsync(message).get();
}

static ValueSet op_message(wchar_t const *op)
{
    ValueSet set;
    set.Insert(L"op", PropertyValue::CreateString(op));
    return set;
}

static unsigned pid_of(AppServiceResponse const &response)
{
    if (response.Status() != AppServiceResponseStatus::Success || !response.Message().HasKey(L"pid")) return 0;
    return response.Message().Lookup(L"pid").as<IPropertyValue>().GetUInt32();
}

static std::string field(AppServiceResponse const &response, wchar_t const *key)
{
    if (response.Status() != AppServiceResponseStatus::Success) return "status" + response_status(response);
    if (!response.Message().HasKey(key)) return "missing";
    return describe(response.Message().Lookup(key));
}

static bool wait_for_line(std::wstring const &path, char const *needle, DWORD ms)
{
    for (DWORD waited = 0; waited < ms; waited += 200)
    {
        FILE *f = nullptr;
        if (!_wfopen_s(&f, path.c_str(), L"r") && f)
        {
            char line[1024];
            bool found = false;
            while (std::fgets(line, sizeof(line), f)) if (std::strstr(line, needle)) found = true;
            std::fclose(f);
            if (found) return true;
        }
        Sleep(200);
    }
    return false;
}

static void client_checks()
{
    hstring family = own_family.c_str(), probe = L"com.wineexplorer.probe";

    /* what an open answers for names that do not lead to a service */
    result("open_unknown_family", open(L"WineExplorer.NoSuchPackage_0000000000000", probe));
    result("open_unknown_name", open(family, L"com.wineexplorer.none"));
    result("open_name_of_another_application_case", open(family, L"COM.WINEEXPLORER.PROBE"));
    try { result("open_empty_name", open(family, L"")); }
    catch (hresult_error const &e) { result("open_empty_name", hex(e.code())); }
    try { result("open_empty_family", open(L"", probe)); }
    catch (hresult_error const &e) { result("open_empty_family", hex(e.code())); }
    try
    {
        AppServiceConnection unopened;
        unopened.PackageFamilyName(family);
        unopened.AppServiceName(probe);
        auto response = send(unopened, op_message(L"echo"));
        result("send_before_open", response_status(response));
    }
    catch (hresult_error const &e) { result("send_before_open", hex(e.code())); }

    /* the provider is started for the service */
    AppServiceConnection first;
    DWORD before = GetTickCount();
    result("open_probe", open(family, probe, &first));
    info("open_probe took %lu ms", GetTickCount() - before);
    first.RequestReceived([](AppServiceConnection const &sender, AppServiceRequestReceivedEventArgs const &args) {
        handle_request(sender, 0, L"", args);
    });
    std::atomic<int> first_closed{ -1 };
    first.ServiceClosed([&first_closed](AppServiceConnection const &, AppServiceClosedEventArgs const &closed) {
        first_closed = (int)closed.Status();
        trace("client: ServiceClosed of the first connection status=" + std::to_string(first_closed));
    });

    auto hello = send(first, op_message(L"echo"));
    result("echo_status", response_status(hello));
    unsigned provider_pid = pid_of(hello);
    info("provider_pid %u", provider_pid);
    result("provider_in_another_process", provider_pid && provider_pid != GetCurrentProcessId());
    result("provider_app", field(hello, L"app"));
    result("provider_sees_caller", field(hello, L"caller"));
    result("provider_conn", field(hello, L"conn"));

    /* each kind of value, alone in a message, and back */
    for (auto const &[key, value] : sample_values())
    {
        auto message = op_message(L"echo");
        try
        {
            message.Insert(L"v", value);
            auto response = send(first, message);
            bool same = response.Status() == AppServiceResponseStatus::Success && response.Message().HasKey(L"v") &&
                        describe(response.Message().Lookup(L"v")) == describe(value);
            bool present = response.Status() == AppServiceResponseStatus::Success && response.Message().HasKey(L"v");
            result("value_" + key, response_status(response) + (present ? (same ? " same" : " changed") : " absent"));
            if (present && !same) info("value %s sent %s got %s", key.c_str(), describe(value).c_str(),
                                       describe(response.Message().Lookup(L"v")).c_str());
        }
        catch (hresult_error const &e) { result("value_" + key, hex(e.code())); }
    }
    /* a key that is not a plain name */
    {
        auto message = op_message(L"echo");
        message.Insert(L"key with spaces ä", PropertyValue::CreateInt32(1));
        auto response = send(first, message);
        result("key_with_spaces", response_status(response) + " " +
               std::to_string(response.Status() == AppServiceResponseStatus::Success &&
                              response.Message().HasKey(L"key with spaces ä")));
    }

    /* message sizes: a string of N characters; 16 and 32 M characters (32 and 64 MB) only in a package built with
     * package.ps1 -LargeSizes, which puts the file large-sizes next to the executable */
    std::vector<uint32_t> sizes { 1024u, 16384u, 65536u, 262144u, 1048576u, 4194304u };
    {
        wchar_t path[MAX_PATH];
        DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring marker(path, len);
        marker = marker.substr(0, marker.find_last_of(L'\\') + 1) + L"large-sizes";
        if (len && len < MAX_PATH && GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            sizes.push_back(16777216u);
            sizes.push_back(33554432u);
        }
    }
    for (uint32_t chars : sizes)
    {
        auto message = op_message(L"size");
        message.Insert(L"data", PropertyValue::CreateString(hstring(std::wstring(chars, L'x'))));
        try
        {
            auto response = send(first, message);
            result("size_" + std::to_string(chars), response_status(response) + " " + field(response, L"len"));
        }
        catch (hresult_error const &e) { result("size_" + std::to_string(chars), hex(e.code())); }
    }

    /* a response after a deferral; none at all; the provider asking the client in the middle of a request */
    auto deferred = send(first, op_message(L"defer"));
    result("defer", response_status(deferred) + " " + field(deferred, L"deferred"));
    before = GetTickCount();
    auto none = send(first, op_message(L"noresponse"));
    result("noresponse", response_status(none) + " keys=" + std::to_string(none.Message() ? none.Message().Size() : 0));
    info("noresponse took %lu ms", GetTickCount() - before);
    auto callback = send(first, op_message(L"callback"));
    result("callback", response_status(callback) + " " + field(callback, L"callback_status") + " " + field(callback, L"pong"));
    auto twice = send(first, op_message(L"respond_twice"));
    result("respond_twice", response_status(twice) + " " + field(twice, L"n"));

    /* four requests at once on one connection */
    {
        std::vector<IAsyncOperation<AppServiceResponse>> pending;
        for (int i = 0; i < 4; i++)
        {
            auto message = op_message(L"echo");
            message.Insert(L"i", PropertyValue::CreateInt32(i));
            pending.push_back(first.SendMessageAsync(message));
        }
        int good = 0;
        for (int i = 0; i < 4; i++)
        {
            auto response = pending[i].get();
            if (field(response, L"i") == "Int32:" + std::to_string(i)) good++;
        }
        result("concurrent_requests_answered", good);
    }

    /* a second connection to the same service: the same provider process */
    AppServiceConnection second;
    result("open_probe_again", open(family, probe, &second));
    auto again = send(second, op_message(L"echo"));
    result("second_connection_same_provider_process", pid_of(again) == provider_pid);
    result("second_connection_conn", field(again, L"conn"));
    second.Close();
    try
    {
        auto after = send(second, op_message(L"echo"));
        result("send_after_close", response_status(after));
    }
    catch (hresult_error const &e) { result("send_after_close", hex(e.code())); }
    try { result("open_after_close", (int)second.OpenAsync().get()); }
    catch (hresult_error const &e) { result("open_after_close", hex(e.code())); }

    /* the service this application serves itself, as the Store does */
    AppServiceConnection self;
    result("open_self", open(family, L"com.wineexplorer.self", &self));
    auto self_echo = send(self, op_message(L"echo"));
    result("self_served_in_this_process", pid_of(self_echo) == GetCurrentProcessId());
    result("self_served_by", field(self_echo, L"app"));
    result("self_sees_caller", field(self_echo, L"caller"));

    /* the full-trust companion: it connects to the provider and to this application's own service */
    auto first_out = local_state(L"companion-first.txt"), second_out = local_state(L"companion-second.txt");
    DeleteFileW(first_out.c_str());
    DeleteFileW(second_out.c_str());
    try { FullTrustProcessLauncher::LaunchFullTrustProcessForCurrentAppAsync().get(); result("fulltrust_launch", "ok"); }
    catch (hresult_error const &e) { result("fulltrust_launch", hex(e.code())); }
    result("companion_first_done", wait_for_line(first_out, "DONE", 30000));
    try { FullTrustProcessLauncher::LaunchFullTrustProcessForCurrentAppAsync(L"Second").get(); result("fulltrust_launch_group", "ok"); }
    catch (hresult_error const &e) { result("fulltrust_launch_group", hex(e.code())); }
    result("companion_second_done", wait_for_line(second_out, "DONE", 30000));
    try { FullTrustProcessLauncher::LaunchFullTrustProcessForCurrentAppAsync(L"NoSuchGroup").get(); result("fulltrust_launch_unknown_group", "ok"); }
    catch (hresult_error const &e) { result("fulltrust_launch_unknown_group", hex(e.code())); }
    /* group ids are exact, application ids are not: "second" is unknown, "client" starts a companion (companion-case.txt) */
    try { FullTrustProcessLauncher::LaunchFullTrustProcessForCurrentAppAsync(L"second").get(); result("fulltrust_launch_group_other_case", "ok"); }
    catch (hresult_error const &e) { result("fulltrust_launch_group_other_case", hex(e.code())); }
    auto case_out = local_state(L"companion-case.txt");
    DeleteFileW(case_out.c_str());
    try { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"client").get(); result("fulltrust_launch_for_app_other_case", "ok"); }
    catch (hresult_error const &e) { result("fulltrust_launch_for_app_other_case", hex(e.code())); }
    result("companion_case_done", wait_for_line(case_out, "DONE", 30000));

    /* phase 5's open questions, only in a package built with package.ps1 -ExtraFullTrust (the file extra-fulltrust
     * next to the executable): a group id in another case, and the launches for an application of the package. The
     * companions these start write companion-<run>.txt again; their command lines are in those files. */
    {
        wchar_t path[MAX_PATH];
        DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring marker(path, len);
        marker = marker.substr(0, marker.find_last_of(L'\\') + 1) + L"extra-fulltrust";
        if (len && len < MAX_PATH && GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            auto attempt = [](const char *name, auto launch) {
                try { launch(); result(name, "ok"); }
                catch (hresult_error const &e) { result(name, hex(e.code())); }
                Sleep(3000);
            };
            attempt("extra_group_other_case", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForCurrentAppAsync(L"second").get(); });
            attempt("extra_for_app_client", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"Client").get(); });
            attempt("extra_for_app_client_group", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"Client", L"Second").get(); });
            attempt("extra_for_app_companion", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"Companion").get(); });
            attempt("extra_for_app_provider", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"Provider").get(); });
            attempt("extra_for_app_unknown", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"NoSuchApp").get(); });
            attempt("extra_for_app_client_case", [] { FullTrustProcessLauncher::LaunchFullTrustProcessForAppAsync(L"client").get(); });
        }
    }

    self.Close();
    first.Close();
    Sleep(1500);
    result("first_connection_closed_event_after_own_close", first_closed.load());
}

/* ---- the view (both roles run CoreApplication: the provider needs it to be activated in the background) ---- */

struct App : implements<App, IFrameworkViewSource, IFrameworkView>
{
    IFrameworkView CreateView() { trace("CreateView"); return *this; }
    void Initialize(CoreApplicationView const &view)
    {
        trace("Initialize");
        view.Activated([](CoreApplicationView const &, IActivatedEventArgs const &args) {
            trace("ViewActivated kind=" + std::to_string((int)args.Kind()));
            /* the checks run only in a client launched by the user (the runner), never in a process the system
             * started for a service */
            static std::atomic<bool> started;
            if (role != "client" || args.Kind() != ActivationKind::Launch || started.exchange(true)) return;
            auto dispatcher = CoreWindow::GetForCurrentThread().Dispatcher();
            std::thread([dispatcher] {
                init_apartment(apartment_type::multi_threaded);
                try { client_checks(); }
                catch (hresult_error const &e) { result("client_threw", hex(e.code())); }
                put("DONE");
                dispatcher.RunAsync(CoreDispatcherPriority::Normal, [] { CoreApplication::Exit(); });
            }).detach();
        });
        CoreApplication::Suspending([](IInspectable const &, SuspendingEventArgs const &) { trace("Suspending"); });
        CoreApplication::Resuming([](IInspectable const &, IInspectable const &) { trace("Resuming"); });
        CoreApplication::EnteredBackground([](IInspectable const &, EnteredBackgroundEventArgs const &) { trace("EnteredBackground"); });
        CoreApplication::LeavingBackground([](IInspectable const &, LeavingBackgroundEventArgs const &) { trace("LeavingBackground"); });
        CoreApplication::Exiting([](IInspectable const &, IInspectable const &) { trace("Exiting"); });
    }
    void SetWindow(CoreWindow const &window)
    {
        trace("SetWindow");
        window.VisibilityChanged([](CoreWindow const &, VisibilityChangedEventArgs const &args) {
            trace(args.Visible() ? "Visible=1" : "Visible=0");
        });
    }
    void Load(hstring const &entry) { trace("Load " + narrow(entry)); }
    void Run()
    {
        trace("Run");
        auto dispatcher = CoreWindow::GetForCurrentThread().Dispatcher();
        dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessUntilQuit);
        trace("Run returning");
    }
    void Uninitialize() { trace("Uninitialize"); }
};

int wmain()
{
    app_id = query_app_id();
    own_family = query_family();
    /* the provider's application id differs in some variants of the package (package.ps1 -ProviderId) */
    role = app_id == L"Client" ? "client" : !app_id.empty() ? "provider" : "";
    if (role.empty()) return 2;
    init_apartment(apartment_type::multi_threaded);
    /* one file per process: the system may start more than one process of either application */
    auto name = std::wstring(role.begin(), role.end()) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    if (!open_output(local_state(name))) return 3;
    trace("start " + role);
    info("pid %lu application %s command line %s", GetCurrentProcessId(), narrow(app_id).c_str(),
         narrow(GetCommandLineW()).c_str());
    CoreApplication::BackgroundActivated([](IInspectable const &, BackgroundActivatedEventArgs const &args) {
        background_activated(args);
    });
    try { CoreApplication::Run(make<App>()); }
    catch (hresult_error const &e) { result(role + "_run_threw", hex(e.code())); }
    trace("wmain returning");
    return 0;
}
