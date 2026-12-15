/*
 * WineExplorer app services probe: the full-trust companion (companion.exe)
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
 * A desktop program that calls app services (docs/uwp/APP_SERVICES.md, phase 2):
 *
 *   (started by FullTrustProcessLauncher, no arguments)    first:  output LocalState\companion-first.txt
 *   (the same, parameter group "Second": "second run")     second: output LocalState\companion-second.txt
 *   companion.exe unpackaged FAMILY OUTPUT                  a program without package identity
 *
 * Packaged, it connects to the provider's service and to the client application's own service (the Store's desktop
 * extension connects to the Store's), and leaves one connection open when it exits, so that the provider sees a
 * peer that ends without closing.
 */

#include "common.h"

using namespace probe;

static int open(hstring const &family, hstring const &name, AppServiceConnection *keep = nullptr)
{
    AppServiceConnection connection;
    connection.PackageFamilyName(family);
    connection.AppServiceName(name);
    int status = (int)connection.OpenAsync().get();
    if (keep) *keep = connection;
    return status;
}

static std::string field(AppServiceResponse const &response, wchar_t const *key)
{
    if (response.Status() != AppServiceResponseStatus::Success) return "status" + response_status(response);
    if (!response.Message().HasKey(key)) return "missing";
    return describe(response.Message().Lookup(key));
}

static AppServiceResponse hello(AppServiceConnection const &connection)
{
    ValueSet message;
    message.Insert(L"op", PropertyValue::CreateString(L"hello"));
    return connection.SendMessageAsync(message).get();
}

int wmain(int argc, wchar_t **argv)
{
    init_apartment(apartment_type::multi_threaded);
    own_family = query_family();
    std::string run;
    std::wstring target;
    if (argc == 4 && !wcscmp(argv[1], L"unpackaged"))
    {
        run = "unpackaged";
        target = argv[2];
        if (!open_output(argv[3])) return 3;
    }
    else
    {
        if (own_family.empty()) return 2;
        /* FullTrustProcessLauncher puts "/InvokerPRAID: <application id>" before the group's parameters */
        run = "first";
        for (int i = 1; i < argc; i++) if (!wcscmp(argv[i], L"second")) run = "second";
        /* LaunchFullTrustProcessForAppAsync(L"client"): the companion gets the application id as the caller wrote it */
        if (run == "first" && query_app_id() == L"client") run = "case";
        target = own_family;
        if (!open_output(local_state(L"companion-" + std::wstring(run.begin(), run.end()) + L".txt"))) return 3;
    }
    trace("start " + run);
    std::string args;
    for (int i = 1; i < argc; i++) args += (i > 1 ? " " : "") + narrow(argv[i]);
    info("arguments \"%s\"", args.c_str());
    result(run + "_identity", own_family.empty() ? "none" : "packaged");
    result(run + "_application", own_family.empty() ? "none" : narrow(query_app_id()));
    if (run != "unpackaged") result(run + "_arguments", "\"" + args + "\"");
    {
        /* a full-trust process has the package identity without an AppContainer, at the user's integrity level */
        HANDLE token = nullptr;
        DWORD is_container = 2, size = 0, level = 0;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        {
            if (!GetTokenInformation(token, TokenIsAppContainer, &is_container, sizeof(is_container), &size))
                is_container = 2;
            BYTE buffer[64];
            if (GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size))
            {
                auto label = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buffer);
                level = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
            }
            CloseHandle(token);
        }
        result(run + "_appcontainer", is_container == 2 ? "unknown" : is_container ? "yes" : "no");
        result(run + "_integrity_at_least_medium", level >= SECURITY_MANDATORY_MEDIUM_RID ? "yes" : "no");
    }

    try
    {
        hstring family = target.c_str();
        if (run == "unpackaged")
            result(run + "_open_unknown_family", open(L"WineExplorer.NoSuchPackage_0000000000000", L"com.wineexplorer.probe"));

        AppServiceConnection provider;
        result(run + "_open_probe", open(family, L"com.wineexplorer.probe", &provider));
        auto response = hello(provider);
        result(run + "_probe_hello", response_status(response));
        result(run + "_probe_sees_caller", field(response, L"caller"));
        result(run + "_probe_served_by", field(response, L"app"));

        AppServiceConnection self;
        result(run + "_open_client_self_service", open(family, L"com.wineexplorer.self", &self));
        auto self_response = hello(self);
        result(run + "_self_hello", response_status(self_response));
        result(run + "_self_served_by", field(self_response, L"app"));
        result(run + "_self_sees_caller", field(self_response, L"caller"));

        /* the provider connection is closed; the one to the client's service is left to the process exit */
        provider.Close();
    }
    catch (hresult_error const &e) { result(run + "_threw", hex(e.code())); }
    put("DONE");
    return 0;
}
