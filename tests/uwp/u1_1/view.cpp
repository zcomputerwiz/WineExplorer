/*
 * WineExplorer U1.1 packaged view lifecycle probe
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
 * A native UWP application: it calls CoreApplication.Run with an IFrameworkViewSource of its own, records what
 * happens (TRACE lines with the time and the thread, INFO lines) and checks what was observed on Windows 11
 * (PASS and FAIL lines, compared, in sorted order, with expected-MODE.txt).
 *
 * A UWP launch passes no command line. The application id that was activated selects the mode, the output goes to
 * %LOCALAPPDATA%\view-MODE.txt (the package's own folder inside an AppContainer):
 *
 *   View        positive: multithreaded apartment; the view ends with CoreApplication.Exit
 *   ViewReturn  return:   multithreaded apartment; the view returns from Run
 *   ViewSta     sta:      single-threaded apartment
 *
 * CoreApplication.Run does not return to the calling thread in the first two modes: the process ends once the view
 * is finished, so every check of them is made by a callback.
 */

#include <windows.h>
#include <winioctl.h>
#include <appmodel.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <clocale>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Storage.FileProperties.h>
#include <winrt/Windows.Storage.Search.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.ApplicationModel.Resources.h>
#include <winrt/Windows.ApplicationModel.Resources.Core.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Input.h>
#include <winrt/Windows.UI.Input.h>
#include <d3d11.h>
#include <dxgi1_2.h>

using namespace winrt;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::UI::Core;

static int failures;
static std::mutex lock;
static std::vector<std::string> events;     /* the lifecycle events, in order */
static std::vector<std::string> order;      /* the dispatcher batch, in order */
static DWORD main_thread, view_thread, start_tick;
/* suspend mode: where and how the lifetime events arrived */
static DWORD suspending_thread, resuming_thread;
static long long suspending_deadline = -1;
static std::wstring package_full_name, application_id;
static std::string mode;
static bool presenting() { return mode == "present" || mode == "suspend"; }

static void put(std::string const &line)
{
    std::fputs((line + "\n").c_str(), stdout);   /* one write per line: a terminated process keeps whole lines */
}

static void check(char const *name, bool passed)
{
    put(std::string(passed ? "PASS " : "FAIL ") + name);
    if (!passed) ++failures;
}

static void info(char const *fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    put(std::string("INFO ") + line);
}

static char const *thread_name()
{
    DWORD id = GetCurrentThreadId();
    return id == main_thread ? "main" : id == view_thread ? "view" : "other";
}

static void record(std::string const &name)
{
    std::lock_guard<std::mutex> guard(lock);
    events.push_back(name);
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%5lu ", (unsigned long)(GetTickCount() - start_tick));
    put(std::string("TRACE ") + stamp + name + " thread=" + thread_name());
}

static int position(std::vector<std::string> const &list, std::string const &name)
{
    for (size_t i = 0; i < list.size(); ++i) if (list[i] == name) return (int)i;
    return -1;
}

static int count(std::vector<std::string> const &list, std::string const &name)
{
    int n = 0;
    for (auto const &item : list) if (item == name) ++n;
    return n;
}

static std::string join(std::vector<std::string> const &list)
{
    std::string all;
    for (auto const &item : list) all += item + " ";
    return all;
}

static std::string hex(HRESULT hr)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08lX", (unsigned long)hr);
    return text;
}

static void pump(CoreDispatcher const &dispatcher, DWORD milliseconds)
{
    DWORD start = GetTickCount();
    do
    {
        dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
        Sleep(10);
    } while (GetTickCount() - start < milliseconds);
}

/* the index of the first recorded event that starts with prefix, at or after start; -1 when none */
static int find_event(std::string const &prefix, int start = 0)
{
    for (size_t i = start < 0 ? 0 : start; i < events.size(); ++i)
        if (events[i].compare(0, prefix.size(), prefix) == 0) return (int)i;
    return -1;
}

/* a key press as Windows 11 raised it (tests/uwp/u1_1/README.md): KeyDown, then for a character key
 * CharacterReceived, then KeyUp; the checks are on the recorded events, so they hold for a run that was typed by hand
 * and for one with injected input */
static void check_key(char const *name, int vk, int scan, int extended, int character)
{
    char down[96], up[96], chr[48];
    std::snprintf(down, sizeof(down), "KeyDown vk=%d scan=%d extended=%d repeat=1 down=0 released=0", vk, scan, extended);
    std::snprintf(up, sizeof(up), "KeyUp vk=%d scan=%d extended=%d repeat=1 down=1 released=1", vk, scan, extended);
    std::snprintf(chr, sizeof(chr), "CharacterReceived code=%d", character);
    std::lock_guard<std::mutex> guard(lock);
    int d = find_event(down), c = character ? find_event(chr, d) : -1, u = find_event(up, d);
    bool ok = d >= 0 && u > d && (character ? (c > d && c < u) : true);
    if (!character && d >= 0 && u > d)
        for (size_t i = d; i < (size_t)u; ++i)
            if (events[i].compare(0, 17, "CharacterReceived") == 0) ok = false;   /* no character for a function key */
    check(name, ok);
}

static void present_checks()
{
    {
        std::lock_guard<std::mutex> guard(lock);
        int visible = find_event("Visible=1"), activated = find_event("WindowActivated"), input = find_event("InputEnabled=1");
        check("activate_raises_visible_activated_inputenabled_in_order",
              visible >= 0 && activated > visible && input > activated);
        check("no_size_changed_without_resizing", find_event("SizeChanged") < 0);
        int entered = find_event("PointerEntered");
        check("pointer_entered_before_first_move", entered >= 0 && entered < find_event("PointerMoved"));
        int pressed = find_event("PointerPressed id=1");
        int left = -1;
        for (size_t i = 0; i < events.size(); ++i)
            if (events[i].compare(0, 14, "PointerPressed") == 0 && events[i].find("left=1") != std::string::npos) { left = (int)i; break; }
        int released = left < 0 ? -1 : find_event("PointerReleased", left);
        check("left_button_press_and_release", left >= 0 && released > left && events[released].find("left=0") != std::string::npos);
        check("pointer_is_a_mouse_with_id_1", pressed >= 0 && events[pressed].find("device=2") != std::string::npos);
        bool right = false;
        for (auto const &e : events)
            if (e.compare(0, 14, "PointerPressed") == 0 && e.find("left=0") != std::string::npos) right = true;
        check("right_button_press", right);
        bool wheel = false;
        for (auto const &e : events)
            if (e.compare(0, 19, "PointerWheelChanged") == 0 && (e.find("wheel=120") != std::string::npos || e.find("wheel=-120") != std::string::npos)) wheel = true;
        check("wheel_notch_is_120", wheel);
    }
    check_key("key_a", 65, 30, 0, 97);
    check_key("key_shift_b", 66, 48, 0, 66);
    check_key("key_enter", 13, 28, 0, 13);
    check_key("key_left_is_extended_without_character", 37, 75, 1, 0);
    check_key("key_f5_without_character", 116, 63, 0, 0);
    /* the dispatcher's AcceleratorKeyActivated (Windows 10 19045, lab VM): raised first for every key and character
     * message, a character with its code as the virtual key; Alt+1 raises SystemKeyDown (4), SystemCharacter (6) and
     * SystemKeyUp (5) with the menu key down, and no window key event at all, not even KeyUp for the Alt key */
    int acc_down = find_event("Accelerator type=0 vk=65 scan=30 extended=0 repeat=1 menu=0 down=0 released=0");
    check("accelerator_keydown_before_window_keydown", acc_down >= 0 && find_event("KeyDown vk=65 ", acc_down) > acc_down);
    int acc_char = find_event("Accelerator type=2 vk=97 scan=30 ", acc_down);
    check("accelerator_character_before_character_received",
          acc_char >= 0 && find_event("CharacterReceived code=97", acc_char) > acc_char);
    int acc_up = find_event("Accelerator type=1 vk=65 scan=30 extended=0 repeat=1 menu=0 down=1 released=1", acc_down);
    check("accelerator_keyup_before_window_keyup", acc_up >= 0 && find_event("KeyUp vk=65 ", acc_up) > acc_up);
    int sys_down = find_event("Accelerator type=4 vk=49 scan=2 extended=0 repeat=1 menu=1 down=0 released=0");
    int sys_char = find_event("Accelerator type=6 vk=49 scan=2 ", sys_down);
    int sys_up = find_event("Accelerator type=5 vk=49 scan=2 extended=0 repeat=1 menu=1 down=1 released=1", sys_down);
    check("alt_1_is_system_keydown_character_keyup", sys_down >= 0 && sys_char > sys_down && sys_up > sys_char);
    check("alt_is_a_system_key_released_as_a_key", find_event("Accelerator type=4 vk=18 scan=56 ") >= 0 &&
          find_event("Accelerator type=1 vk=18 scan=56 extended=0 repeat=1 menu=0 down=1 released=1", sys_up) > sys_up);
    check("no_window_key_events_for_system_keys",
          find_event("KeyDown vk=49 ") < 0 && find_event("KeyUp vk=49 ") < 0 && find_event("CharacterReceived code=49") < 0 &&
          find_event("KeyDown vk=18 ") < 0 && find_event("KeyUp vk=18 ") < 0);
    /* handled accelerator events (the handler handles these three): a key-down holds back KeyDown and the character, but
     * not KeyUp; a character and a key-up hold back only their own event */
    check("handled_keydown_has_no_keydown_and_no_character",
          find_event("Accelerator type=0 vk=88 ") >= 0 && find_event("KeyDown vk=88 ") < 0 &&
          find_event("Accelerator type=2 vk=120 ") < 0 && find_event("CharacterReceived code=120") < 0 &&
          find_event("KeyUp vk=88 ") >= 0);
    check("handled_character_is_not_received",
          find_event("KeyDown vk=89 ") >= 0 && find_event("Accelerator type=2 vk=121 ") >= 0 &&
          find_event("CharacterReceived code=121") < 0 && find_event("KeyUp vk=89 ") >= 0);
    check("handled_keyup_has_no_keyup",
          find_event("KeyDown vk=90 ") >= 0 && find_event("CharacterReceived code=122") >= 0 &&
          find_event("Accelerator type=1 vk=90 ") >= 0 && find_event("KeyUp vk=90 ") < 0);
    /* X again and W in one burst: W, pressed before X is processed, keeps its character */
    check("key_after_a_handled_keydown_has_its_character",
          find_event("KeyDown vk=87 ") >= 0 && find_event("CharacterReceived code=119") >= 0);
}

template <typename F> static std::wstring query(F call)
{
    UINT32 size = 0;
    if (call(&size, nullptr) != ERROR_INSUFFICIENT_BUFFER || !size) return {};
    std::vector<wchar_t> buffer(size);
    if (call(&size, buffer.data()) != ERROR_SUCCESS) return {};
    return buffer.data();
}

/* pkgapi mode: what the package APIs return for this process, recorded as INFO lines (no window, no Run; unattended) */
static std::string wide_to_utf8(wchar_t const *text)
{
    return text ? to_string(hstring(text)) : std::string("(null)");
}

/* pkgapi mode: the checks, from what Windows 11 returned (INFO lines of run_pkgapi, tests/uwp/u1_1/README.md) */
static std::vector<BYTE> package_info_bytes(UINT32 flags, UINT32 &count, LONG &rc_size, LONG &rc)
{
    UINT32 length = 0;
    count = 99;
    rc_size = GetCurrentPackageInfo(flags, &length, nullptr, &count);
    std::vector<BYTE> buffer(length ? length : 1);
    UINT32 got = length;
    rc = rc_size == ERROR_INSUFFICIENT_BUFFER ? GetCurrentPackageInfo(flags, &got, buffer.data(), &count) : rc_size;
    buffer.resize(got);
    return buffer;
}

static void pkgapi_checks()
{
    auto full = query([](UINT32 *n, PWSTR p) { return GetCurrentPackageFullName(n, p); });
    auto family = query([](UINT32 *n, PWSTR p) { return GetCurrentPackageFamilyName(n, p); });
    auto path = query([](UINT32 *n, PWSTR p) { return GetCurrentPackagePath(n, p); });
    UINT32 count = 0;
    LONG rc_size = 0, rc = 0;

    /* GetCurrentPackageInfo: no filter is the head of the graph; DIRECT alone is the (empty) dependencies */
    auto none = package_info_bytes(0, count, rc_size, rc);
    check("package_info_size_query_is_insufficient_buffer", rc_size == ERROR_INSUFFICIENT_BUFFER);
    check("package_info_unfiltered_is_the_head", rc == ERROR_SUCCESS && count == 1);
    if (rc == ERROR_SUCCESS && count == 1)
    {
        auto *info = reinterpret_cast<PACKAGE_INFO *>(none.data());
        check("package_info_names", full == info->packageFullName && family == info->packageFamilyName && path == info->path);
        auto const &id = info->packageId;
        check("package_info_id", std::wstring(id.name) == L"WineExplorer.U1View" && id.processorArchitecture != 0xffff &&
              id.version.Major == 1 && id.version.Minor == 0 && id.version.Build == 0 && id.version.Revision == 0 &&
              std::wstring(id.publisherId).size() == 13 && family.find(id.publisherId) != std::wstring::npos &&
              id.resourceId == nullptr);
        check("package_info_publisher_is_the_manifest_publisher", id.publisher && std::wstring(id.publisher) == L"CN=WineExplorer U1 Oracle");
        check("package_info_flags", info->flags == 0x10);
    }
    UINT32 head_count = 0, direct_count = 0, both_count = 0;
    LONG rc_a = 0, rc_b = 0;
    auto head = package_info_bytes(PACKAGE_FILTER_HEAD, head_count, rc_a, rc_b);
    check("package_info_head", rc_b == ERROR_SUCCESS && head_count == 1 && head.size() == none.size());
    auto direct = package_info_bytes(PACKAGE_FILTER_DIRECT, direct_count, rc_a, rc_b);
    check("package_info_direct_alone_is_empty_success", rc_a == ERROR_SUCCESS && direct_count == 0 && direct.size() <= 1);
    package_info_bytes(PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, both_count, rc_a, rc_b);
    check("package_info_head_and_direct", rc_b == ERROR_SUCCESS && both_count == 1);
    package_info_bytes(0x80000000, count, rc_a, rc_b);
    check("package_info_unknown_flags_are_ignored", rc_a == ERROR_INSUFFICIENT_BUFFER);
    UINT32 length = 0;
    check("package_info_null_length_is_invalid", GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, nullptr, nullptr, &count) == ERROR_INVALID_PARAMETER);
    check("package_info_size_query_without_count", GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, &length, nullptr, nullptr) == ERROR_INSUFFICIENT_BUFFER);
    check("package_name_null_length", GetCurrentPackageFullName(nullptr, nullptr) == ERROR_INVALID_PARAMETER);
    length = 1;
    check("package_name_length_without_buffer_is_invalid", GetCurrentPackageFullName(&length, nullptr) == ERROR_INVALID_PARAMETER);

    /* through a package info reference */
    PACKAGE_INFO_REFERENCE reference = nullptr;
    check("open_package_info", OpenPackageInfoByFullName(full.c_str(), 0, &reference) == ERROR_SUCCESS && reference);
    if (reference)
    {
        length = 0; count = 0;
        LONG r = GetPackageApplicationIds(reference, &length, nullptr, &count);
        std::vector<BYTE> buffer(length ? length : 1);
        if (r == ERROR_INSUFFICIENT_BUFFER) r = GetPackageApplicationIds(reference, &length, buffer.data(), &count);
        bool ids_ok = r == ERROR_SUCCESS && count == 15;
        std::vector<std::wstring> seen;
        for (UINT32 i = 0; ids_ok && i < count; ++i) seen.push_back(reinterpret_cast<PCWSTR *>(buffer.data())[i]);
        for (wchar_t const *app : { L"View", L"ViewSta", L"ViewReturn", L"ViewPresent", L"ViewSuspend", L"ViewPkgapi",
                                    L"ViewAppdata", L"ViewStorage", L"ViewResources", L"ViewSettingsA",
                                    L"ViewSettingsB", L"ViewSettingsRead", L"ViewSettingsW1", L"ViewSettingsW2",
                                    L"ViewSettingsCount" })
            if (std::find(seen.begin(), seen.end(), family + L"!" + app) == seen.end()) ids_ok = false;
        check("application_ids_are_all_applications_of_the_package", ids_ok);
        length = 0; count = 0;
        check("package_info_by_reference_size_query", GetPackageInfo(reference, PACKAGE_FILTER_HEAD, &length, nullptr, &count) == ERROR_INSUFFICIENT_BUFFER && count == 1);
        check("close_package_info", ClosePackageInfo(reference) == ERROR_SUCCESS);
    }
    wchar_t const *unknown_full = L"Nope.Package_1.0.0.0_x64__0123456789abc";
    check("open_unknown_package_is_not_found", OpenPackageInfoByFullName(unknown_full, 0, &reference) == ERROR_NOT_FOUND);
    check("open_garbage_is_invalid", OpenPackageInfoByFullName(L"garbage", 0, &reference) == ERROR_INVALID_PARAMETER);
    check("open_null_is_invalid", OpenPackageInfoByFullName(nullptr, 0, &reference) == ERROR_INVALID_PARAMETER);

    /* identity conversions */
    length = 0;
    PackageIdFromFullName(full.c_str(), PACKAGE_INFORMATION_BASIC, &length, nullptr);
    std::vector<BYTE> id_buffer(length ? length : 1);
    LONG r = PackageIdFromFullName(full.c_str(), PACKAGE_INFORMATION_BASIC, &length, id_buffer.data());
    check("package_id_from_full_name", r == ERROR_SUCCESS);
    if (r == ERROR_SUCCESS)
    {
        auto *id = reinterpret_cast<PACKAGE_ID *>(id_buffer.data());
        auto name_from_id = query([&](UINT32 *n, PWSTR p) { return PackageFullNameFromId(id, n, p); });
        auto family_from_id = query([&](UINT32 *n, PWSTR p) { return PackageFamilyNameFromId(id, n, p); });
        check("full_name_from_id_round_trip", name_from_id == full);
        check("family_name_from_id", family_from_id == family);
        UINT32 name_len = 0, pub_len = 0;
        r = PackageNameAndPublisherIdFromFamilyName(family.c_str(), &name_len, nullptr, &pub_len, nullptr);
        std::vector<wchar_t> pname(name_len ? name_len : 1), ppub(pub_len ? pub_len : 1);
        bool split_ok = r == ERROR_INSUFFICIENT_BUFFER &&
            PackageNameAndPublisherIdFromFamilyName(family.c_str(), &name_len, pname.data(), &pub_len, ppub.data()) == ERROR_SUCCESS &&
            std::wstring(pname.data()) == L"WineExplorer.U1View" && std::wstring(ppub.data()) == id->publisherId;
        check("name_and_publisher_id_from_family_name", split_ok);
    }
    length = 0;
    check("package_id_from_garbage_is_invalid", PackageIdFromFullName(L"garbage", 0, &length, nullptr) == ERROR_INVALID_PARAMETER);
    UINT32 n = 0;
    check("family_name_from_null_id_is_invalid", PackageFamilyNameFromId(nullptr, &n, nullptr) == ERROR_INVALID_PARAMETER);
    check("parse_aumid_garbage_is_invalid", ParseApplicationUserModelId(L"garbage", &n, nullptr, &n, nullptr) == ERROR_INVALID_PARAMETER);
    check("family_split_garbage_is_invalid", PackageNameAndPublisherIdFromFamilyName(L"garbage", &n, nullptr, &n, nullptr) == ERROR_INVALID_PARAMETER);
    UINT32 pn = 0, pp = 0;
    check("family_split_of_an_uninstalled_family", PackageNameAndPublisherIdFromFamilyName(L"Nope.Package_0123456789abc", &pn, nullptr, &pp, nullptr) == ERROR_INSUFFICIENT_BUFFER);

    /* the user model id */
    auto aumid = query([](UINT32 *k, PWSTR p) { return GetCurrentApplicationUserModelId(k, p); });
    UINT32 fl = 0, al = 0;
    r = ParseApplicationUserModelId(aumid.c_str(), &fl, nullptr, &al, nullptr);
    std::vector<wchar_t> pf(fl ? fl : 1), pa(al ? al : 1);
    bool parse_ok = r == ERROR_INSUFFICIENT_BUFFER &&
        ParseApplicationUserModelId(aumid.c_str(), &fl, pf.data(), &al, pa.data()) == ERROR_SUCCESS &&
        std::wstring(pf.data()) == family && std::wstring(pa.data()) == L"ViewPkgapi";
    check("parse_application_user_model_id", parse_ok);
    auto aumid_of_process = query([](UINT32 *k, PWSTR p) { return GetApplicationUserModelId(GetCurrentProcess(), k, p); });
    check("application_user_model_id_of_the_process", aumid_of_process == aumid);

    /* paths and families */
    auto by_name = query([&](UINT32 *k, PWSTR p) { return GetPackagePathByFullName(full.c_str(), k, p); });
    auto staged = query([&](UINT32 *k, PWSTR p) { return GetStagedPackagePathByFullName(full.c_str(), k, p); });
    check("package_path_by_full_name", by_name == path && staged == path);
    length = 0;
    check("package_path_of_unknown_is_not_found", GetPackagePathByFullName(unknown_full, &length, nullptr) == ERROR_NOT_FOUND);
    UINT32 packages = 0, buffer_len = 0;
    r = GetPackagesByPackageFamily(family.c_str(), &packages, nullptr, &buffer_len, nullptr);
    std::vector<PWSTR> names(packages ? packages : 1);
    std::vector<wchar_t> text(buffer_len ? buffer_len : 1);
    bool family_ok = r == ERROR_INSUFFICIENT_BUFFER && packages == 1 &&
        GetPackagesByPackageFamily(family.c_str(), &packages, names.data(), &buffer_len, text.data()) == ERROR_SUCCESS &&
        packages == 1 && std::wstring(names[0]) == full;
    check("packages_by_package_family", family_ok);
    packages = 0; buffer_len = 0;
    r = FindPackagesByPackageFamily(family.c_str(), PACKAGE_FILTER_HEAD | PACKAGE_INFORMATION_BASIC, &packages, nullptr, &buffer_len, nullptr, nullptr);
    check("find_packages_by_package_family", r == ERROR_INSUFFICIENT_BUFFER && packages == 1);
    packages = 0; buffer_len = 0;
    r = GetPackagesByPackageFamily(L"Nope.Package_0123456789abc", &packages, nullptr, &buffer_len, nullptr);
    check("packages_of_an_uninstalled_family_is_empty", r == ERROR_SUCCESS && packages == 0 && buffer_len == 0);
    check("packages_of_garbage_family_is_invalid", GetPackagesByPackageFamily(L"garbage", &packages, nullptr, &buffer_len, nullptr) == ERROR_INVALID_PARAMETER);
}

/* every type of a setting, as text, so that what is read can be compared with what was written */
static std::string text_of(double v) { char b[64]; std::snprintf(b, sizeof(b), "%.17g", v); return b; }
static std::string text_of(float v) { return text_of((double)v); }
static std::string text_of(bool v) { return v ? "true" : "false"; }
static std::string text_of(char16_t v) { return std::to_string((unsigned)v); }
static std::string text_of(hstring const &v) { return "'" + to_string(v) + "'"; }
static std::string text_of(guid const &v) { return to_string(to_hstring(v)); }
static std::string text_of(Windows::Foundation::DateTime const &v) { return std::to_string(v.time_since_epoch().count()); }
static std::string text_of(Windows::Foundation::TimeSpan const &v) { return std::to_string(v.count()); }
static std::string text_of(Windows::Foundation::Point const &v) { return text_of(v.X) + "," + text_of(v.Y); }
static std::string text_of(Windows::Foundation::Size const &v) { return text_of(v.Width) + "," + text_of(v.Height); }
static std::string text_of(Windows::Foundation::Rect const &v) { return text_of(v.X) + "," + text_of(v.Y) + "," + text_of(v.Width) + "," + text_of(v.Height); }
template <typename T> static std::string text_of(T v) { return std::to_string(v); }
template <typename T> static std::string text_of_array(com_array<T> const &v)
{
    std::string r = "[" + std::to_string(v.size()) + "]";
    for (auto const &x : v) r += " " + text_of(x);
    return r;
}

static std::string describe_value(Windows::Foundation::IInspectable const &object)
{
    using Windows::Foundation::PropertyType;
    auto v = object.try_as<Windows::Foundation::IPropertyValue>();
    if (!v) return object ? "no property value" : "null";
    std::string type = std::to_string((int)v.Type()) + ":";
    try
    {
        switch (v.Type())
        {
        case PropertyType::UInt8: return type + text_of(v.GetUInt8());
        case PropertyType::Int16: return type + text_of(v.GetInt16());
        case PropertyType::UInt16: return type + text_of(v.GetUInt16());
        case PropertyType::Int32: return type + text_of(v.GetInt32());
        case PropertyType::UInt32: return type + text_of(v.GetUInt32());
        case PropertyType::Int64: return type + text_of(v.GetInt64());
        case PropertyType::UInt64: return type + text_of(v.GetUInt64());
        case PropertyType::Single: return type + text_of(v.GetSingle());
        case PropertyType::Double: return type + text_of(v.GetDouble());
        case PropertyType::Char16: return type + text_of(v.GetChar16());
        case PropertyType::Boolean: return type + text_of(v.GetBoolean());
        case PropertyType::String: return type + text_of(v.GetString());
        case PropertyType::DateTime: return type + text_of(v.GetDateTime());
        case PropertyType::TimeSpan: return type + text_of(v.GetTimeSpan());
        case PropertyType::Guid: return type + text_of(v.GetGuid());
        case PropertyType::Point: return type + text_of(v.GetPoint());
        case PropertyType::Size: return type + text_of(v.GetSize());
        case PropertyType::Rect: return type + text_of(v.GetRect());
        case PropertyType::UInt8Array: { com_array<uint8_t> a; v.GetUInt8Array(a); return type + text_of_array(a); }
        case PropertyType::Int16Array: { com_array<int16_t> a; v.GetInt16Array(a); return type + text_of_array(a); }
        case PropertyType::UInt16Array: { com_array<uint16_t> a; v.GetUInt16Array(a); return type + text_of_array(a); }
        case PropertyType::Int32Array: { com_array<int32_t> a; v.GetInt32Array(a); return type + text_of_array(a); }
        case PropertyType::UInt32Array: { com_array<uint32_t> a; v.GetUInt32Array(a); return type + text_of_array(a); }
        case PropertyType::Int64Array: { com_array<int64_t> a; v.GetInt64Array(a); return type + text_of_array(a); }
        case PropertyType::UInt64Array: { com_array<uint64_t> a; v.GetUInt64Array(a); return type + text_of_array(a); }
        case PropertyType::SingleArray: { com_array<float> a; v.GetSingleArray(a); return type + text_of_array(a); }
        case PropertyType::DoubleArray: { com_array<double> a; v.GetDoubleArray(a); return type + text_of_array(a); }
        case PropertyType::Char16Array: { com_array<char16_t> a; v.GetChar16Array(a); return type + text_of_array(a); }
        case PropertyType::BooleanArray: { com_array<bool> a; v.GetBooleanArray(a); return type + text_of_array(a); }
        case PropertyType::StringArray: { com_array<hstring> a; v.GetStringArray(a); return type + text_of_array(a); }
        case PropertyType::DateTimeArray: { com_array<Windows::Foundation::DateTime> a; v.GetDateTimeArray(a); return type + text_of_array(a); }
        case PropertyType::TimeSpanArray: { com_array<Windows::Foundation::TimeSpan> a; v.GetTimeSpanArray(a); return type + text_of_array(a); }
        case PropertyType::GuidArray: { com_array<guid> a; v.GetGuidArray(a); return type + text_of_array(a); }
        case PropertyType::PointArray: { com_array<Windows::Foundation::Point> a; v.GetPointArray(a); return type + text_of_array(a); }
        case PropertyType::SizeArray: { com_array<Windows::Foundation::Size> a; v.GetSizeArray(a); return type + text_of_array(a); }
        case PropertyType::RectArray: { com_array<Windows::Foundation::Rect> a; v.GetRectArray(a); return type + text_of_array(a); }
        default: return type + "?";
        }
    }
    catch (hresult_error const &e) { char b[32]; std::snprintf(b, sizeof(b), "error %08x", (unsigned)e.code()); return type + b; }
}

static std::vector<std::pair<hstring, Windows::Foundation::IInspectable>> typed_values()
{
    using V = Windows::Foundation::PropertyValue;
    using namespace Windows::Foundation;
    guid const g1{ 0x12345678, 0x9abc, 0xdef0, { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef } }, g2{};
    DateTime const d1{ TimeSpan{ 133500000000000001 } }, d2{ TimeSpan{ 0 } };
    std::vector<std::pair<hstring, IInspectable>> r;
    r.emplace_back(L"UInt8", V::CreateUInt8(200)); r.emplace_back(L"Int16", V::CreateInt16(-32768)); r.emplace_back(L"UInt16", V::CreateUInt16(65535));
    r.emplace_back(L"Int32", V::CreateInt32(-2147483647 - 1)); r.emplace_back(L"UInt32", V::CreateUInt32(4294967295u));
    r.emplace_back(L"Int64", V::CreateInt64(-9223372036854775807ll - 1)); r.emplace_back(L"UInt64", V::CreateUInt64(18446744073709551615ull));
    r.emplace_back(L"Single", V::CreateSingle(0.1f)); r.emplace_back(L"Double", V::CreateDouble(0.1)); r.emplace_back(L"Char16", V::CreateChar16(u'\x20ac'));
    r.emplace_back(L"Boolean", V::CreateBoolean(false)); r.emplace_back(L"String", V::CreateString(L"a:b\r\n\x20ac 3:x")); r.emplace_back(L"StringEmpty", V::CreateString(L""));
    r.emplace_back(L"DateTime", V::CreateDateTime(d1)); r.emplace_back(L"TimeSpan", V::CreateTimeSpan(TimeSpan{ -36000000001 })); r.emplace_back(L"Guid", V::CreateGuid(g1));
    r.emplace_back(L"Point", V::CreatePoint(Point{ 0.1f, -2.0f })); r.emplace_back(L"Size", V::CreateSize(Size{ 3.5f, 1e10f })); r.emplace_back(L"Rect", V::CreateRect(Rect{ -1.0f, 0.3f, 640.0f, 480.0f }));
    r.emplace_back(L"UInt8Array", V::CreateUInt8Array({ 0, 1, 127, 255 })); r.emplace_back(L"Int16Array", V::CreateInt16Array({ -1, 2 })); r.emplace_back(L"UInt16Array", V::CreateUInt16Array({ 1, 65535 }));
    r.emplace_back(L"Int32Array", V::CreateInt32Array({ -1, 2, 3 })); r.emplace_back(L"UInt32Array", V::CreateUInt32Array({ 1, 4294967295u })); r.emplace_back(L"Int64Array", V::CreateInt64Array({ -1, 1ll << 40 }));
    r.emplace_back(L"UInt64Array", V::CreateUInt64Array({ 1, 1ull << 63 })); r.emplace_back(L"SingleArray", V::CreateSingleArray({ 0.1f, -2.0f })); r.emplace_back(L"DoubleArray", V::CreateDoubleArray({ 0.1, -2.0 }));
    r.emplace_back(L"Char16Array", V::CreateChar16Array({ u'a', u'\x20ac' })); r.emplace_back(L"BooleanArray", V::CreateBooleanArray({ true, false, true }));
    r.emplace_back(L"StringArray", V::CreateStringArray({ L"one", L"", L"3:x\x20ac" })); r.emplace_back(L"DateTimeArray", V::CreateDateTimeArray({ d1, d2 }));
    r.emplace_back(L"TimeSpanArray", V::CreateTimeSpanArray({ TimeSpan{ 1 }, TimeSpan{ -1 } })); r.emplace_back(L"GuidArray", V::CreateGuidArray({ g1, g2 }));
    r.emplace_back(L"PointArray", V::CreatePointArray({ Point{ 1, 2 }, Point{ 3, 4 } })); r.emplace_back(L"SizeArray", V::CreateSizeArray({ Size{ 1, 2 } })); r.emplace_back(L"RectArray", V::CreateRectArray({ Rect{ 1, 2, 3, 4 } }));
    return r;
}

/* written in the first run, read in every run */
static void check_typed_values(Windows::Storage::ApplicationDataContainer const &settings, bool write)
{
    auto values = settings.CreateContainer(L"Types", Windows::Storage::ApplicationDataCreateDisposition::Always).Values();
    /* A program that has set a locale with a decimal comma writes, one without it reads. The locale of ucrtbase, which the
     * system's modules use; this program has a C runtime of its own. */
    using setlocale_type = char *(__cdecl *)(int, char const *);
    auto set = reinterpret_cast<setlocale_type>(GetProcAddress(LoadLibraryExW(L"ucrtbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "setlocale"));
    if (write) check("a_locale_with_a_decimal_comma_is_set", set && set(LC_ALL, "de-DE"));
    for (auto const &[name, value] : typed_values())
    {
        std::string wanted = describe_value(value), got;
        try
        {
            if (write) values.Insert(name, value);
            got = describe_value(values.TryLookup(name));
        }
        catch (hresult_error const &e) { char b[32]; std::snprintf(b, sizeof(b), "error %08x", (unsigned)e.code()); got = b; }
        if (got != wanted) info("setting %s: wrote %s, read %s", to_string(name).c_str(), wanted.c_str(), got.c_str());
        check(("settings_type_" + to_string(name)).c_str(), got == wanted);
    }
    /* an array without items is refused, and nothing is left of it */
    for (auto const &[name, value] : { std::pair{ L"UInt8ArrayEmpty", Windows::Foundation::PropertyValue::CreateUInt8Array({}) },
                                       std::pair{ L"StringArrayEmpty", Windows::Foundation::PropertyValue::CreateStringArray({}) } })
    {
        HRESULT hr = S_OK;
        try { values.Insert(name, value); } catch (hresult_error const &e) { hr = e.code(); }
        if (hr != HRESULT_FROM_WIN32(ERROR_INCORRECT_SIZE)) info("setting %s: %08x", to_string(name).c_str(), (unsigned)hr);
        check(("settings_refuse_" + to_string(name)).c_str(), hr == HRESULT_FROM_WIN32(ERROR_INCORRECT_SIZE) && !values.HasKey(name));
    }
    if (!write) return;
    set(LC_ALL, "C");
    {
        using V = Windows::Foundation::PropertyValue;
        /* the largest that is taken, the first that is refused, and its error */
        auto limit = [&](char const *what, unsigned most, HRESULT error, auto make) {
            auto attempt = [&](unsigned n) { try { values.Insert(L"Limit", make(n)); return S_OK; } catch (hresult_error const &e) { return (HRESULT)e.code(); } };
            HRESULT below = attempt(most), above = attempt(most + 1);
            if (below != S_OK || above != error) info("limit %s: %u gives %08x, %u gives %08x", what, most, (unsigned)below, most + 1, (unsigned)above);
            check((std::string("settings_limit_") + what).c_str(), below == S_OK && above == error);
        };
        HRESULT const value_size = HRESULT_FROM_WIN32(ERROR_STATE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);
        HRESULT const composite_size = HRESULT_FROM_WIN32(ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);
        limit("string", 4095, value_size, [](unsigned n) { return V::CreateString(hstring(std::wstring(n, L'x'))); });
        limit("bytes", 8192, value_size, [](unsigned n) { return V::CreateUInt8Array(std::vector<uint8_t>(n, 1)); });
        limit("int64_array", 1024, value_size, [](unsigned n) { return V::CreateInt64Array(std::vector<int64_t>(n, 1)); });
        limit("string_array", 315, value_size, [](unsigned n) { return V::CreateStringArray(std::vector<hstring>(n, L"0123456789")); });
        limit("composite_string", 4095, value_size, [](unsigned n) { Windows::Storage::ApplicationDataCompositeValue c; c.Insert(L"a", V::CreateString(hstring(std::wstring(n, L'x')))); return c.as<Windows::Foundation::IInspectable>(); });
        limit("composite_strings", 32, composite_size, [](unsigned n) { Windows::Storage::ApplicationDataCompositeValue c; for (unsigned i = 0; i < n; i++) c.Insert(to_hstring(i), V::CreateString(hstring(std::wstring(1000, L'x')))); return c.as<Windows::Foundation::IInspectable>(); });
        for (unsigned length : { 5u, 6u, 7u, 8u, 9u, 10u })
        {
            /* where the program may be off by a few bytes: names of several lengths */
            unsigned const each = (12 + (length + 1) * 2 + 4 + 7) & ~7u, most = (65536 - 8) / each;
            limit(("composite_integers_" + std::to_string(length)).c_str(), most, composite_size, [length](unsigned n) { Windows::Storage::ApplicationDataCompositeValue c; for (unsigned i = 0; i < n; i++) { std::wstring name = std::to_wstring(10000 + i); name.resize(length, L'k'); c.Insert(hstring(name), V::CreateInt32(1)); } return c.as<Windows::Foundation::IInspectable>(); });
        }
        values.Insert(L"Limit", V::CreateString(L"small"));
        try { values.Insert(L"Limit", V::CreateString(hstring(std::wstring(5000, L'x')))); } catch (hresult_error const &) {}
        check("settings_a_refused_value_leaves_the_old_one", unbox_value_or<hstring>(values.TryLookup(L"Limit"), L"") == L"small");
        values.Remove(L"Limit");
        HRESULT name_errors[2] = { S_OK, S_OK };
        for (unsigned n = 0; n < 2; n++)
        {
            hstring key(std::wstring(254 + n, L'k'));
            try { values.Insert(key, V::CreateInt32(1)); values.Remove(key); } catch (hresult_error const &e) { name_errors[n] = e.code(); }
        }
        check("settings_limit_name", name_errors[0] == S_OK && name_errors[1] == HRESULT_FROM_WIN32(ERROR_STATE_SETTING_NAME_SIZE_LIMIT_EXCEEDED));
    }
    try { values.Insert(L"Objects", Windows::Foundation::PropertyValue::CreateInspectableArray({ box_value(1) })); info("an array of objects can be stored"); }
    catch (hresult_error const &e) { info("an array of objects: %08x", (unsigned)e.code()); }
    try { values.Insert(L"Nothing", nullptr); info("null can be stored, has key %d", values.HasKey(L"Nothing")); }
    catch (hresult_error const &e) { info("null: %08x", (unsigned)e.code()); }
}

/* appdata mode: Windows.Storage.ApplicationData of this package (unattended; run twice in one installation: the second
 * run sees what the first one stored). The checks are from what Windows 11 did (tests/uwp/u1_1/README.md). */
static std::wstring env_value(wchar_t const *name)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    GetEnvironmentVariableW(name, buffer, ARRAYSIZE(buffer));
    return buffer;
}

static bool exists_path(std::wstring const &path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool make_junction(std::wstring const &link, std::wstring const &target)
{
    struct junction_reparse_buffer
    {
        ULONG ReparseTag;
        USHORT ReparseDataLength;
        USHORT Reserved;
        USHORT SubstituteNameOffset;
        USHORT SubstituteNameLength;
        USHORT PrintNameOffset;
        USHORT PrintNameLength;
        WCHAR PathBuffer[1];
    };
    std::wstring subst = L"\\??\\" + target;
    size_t subst_bytes = subst.size() * sizeof(WCHAR);
    size_t print_bytes = target.size() * sizeof(WCHAR);
    size_t path_bytes = subst_bytes + sizeof(WCHAR) + print_bytes + sizeof(WCHAR);
    size_t header_bytes = offsetof(junction_reparse_buffer, SubstituteNameOffset);
    size_t data_bytes = (offsetof(junction_reparse_buffer, PathBuffer) - header_bytes) + path_bytes;
    size_t total_bytes = header_bytes + data_bytes;
    if (total_bytes > 16 * 1024)
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }

    std::vector<BYTE> raw(total_bytes, 0);
    auto *buf = reinterpret_cast<junction_reparse_buffer *>(raw.data());
    buf->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    buf->ReparseDataLength = (USHORT)data_bytes;
    buf->Reserved = 0;
    buf->SubstituteNameOffset = 0;
    buf->SubstituteNameLength = (USHORT)subst_bytes;
    buf->PrintNameOffset = (USHORT)(subst_bytes + sizeof(WCHAR));
    buf->PrintNameLength = (USHORT)print_bytes;
    std::memcpy(buf->PathBuffer, subst.c_str(), subst_bytes + sizeof(WCHAR));
    std::memcpy(reinterpret_cast<BYTE *>(buf->PathBuffer) + buf->PrintNameOffset,
                target.c_str(), print_bytes + sizeof(WCHAR));

    if (!CreateDirectoryW(link.c_str(), nullptr))
        return false;
    HANDLE dir = CreateFileW(link.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (dir == INVALID_HANDLE_VALUE)
        return false;
    DWORD returned = 0;
    BOOL ok = DeviceIoControl(dir, FSCTL_SET_REPARSE_POINT, raw.data(), (DWORD)total_bytes, nullptr, 0, &returned, nullptr);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(dir);
    if (!ok)
        SetLastError(err);
    return ok != FALSE;
}

/* MapChanged events seen by run_appdata, from whichever thread raises them */
static std::mutex map_log_mutex;
static std::vector<std::string> map_log_events;
static DWORD map_log_thread;

static void map_log_event(char const *what, Windows::Foundation::Collections::IMapChangedEventArgs<hstring> const &args)
{
    char line[200];
    int change = -1;
    hstring key;

    if (!args)
    {
        std::snprintf(line, sizeof(line), "mapchanged %s args null %s", what,
                      GetCurrentThreadId() == map_log_thread ? "same-thread" : "other-thread");
        std::lock_guard<std::mutex> lock(map_log_mutex);
        map_log_events.push_back(line);
        return;
    }
    try { change = (int)args.CollectionChange(); } catch (hresult_error const &) {}
    try { key = args.Key(); } catch (hresult_error const &) { key = L"(no key)"; }
    std::snprintf(line, sizeof(line), "mapchanged %s change %d key '%ls' %s", what, change, key.c_str(),
                  GetCurrentThreadId() == map_log_thread ? "same-thread" : "other-thread");
    std::lock_guard<std::mutex> lock(map_log_mutex);
    map_log_events.push_back(line);
}

static void run_appdata()
{
    using namespace Windows::Storage;
    using namespace Windows::Foundation;
    auto family = query([](UINT32 *n, PWSTR p) { return GetCurrentPackageFamilyName(n, p); });
    auto data = ApplicationData::Current();
    std::wstring local_path(data.LocalFolder().Path()), temp_path(data.TemporaryFolder().Path()),
                 roaming_path(data.RoamingFolder().Path()), cache_path(data.LocalCacheFolder().Path());
    info("LocalFolder %s", to_string(hstring(local_path)).c_str());
    info("TemporaryFolder %s", to_string(hstring(temp_path)).c_str());
    info("RoamingFolder %s", to_string(hstring(roaming_path)).c_str());
    info("LocalCacheFolder %s", to_string(hstring(cache_path)).c_str());
    info("Version %u, RoamingStorageQuota %llu", data.Version(), (unsigned long long)data.RoamingStorageQuota());

    /* the folders are in the package's own directory, named by the family; they exist */
    auto suffix = [&](wchar_t const *leaf) { return std::wstring(L"\\Packages\\") + family + L"\\" + leaf; };
    auto ends_with = [](std::wstring const &s, std::wstring const &e) {
        return s.size() >= e.size() && _wcsicmp(s.c_str() + s.size() - e.size(), e.c_str()) == 0; };
    check("local_folder_is_LocalState_of_the_family", ends_with(local_path, suffix(L"LocalState")));
    check("temporary_folder_is_TempState_of_the_family", ends_with(temp_path, suffix(L"TempState")));
    check("roaming_folder_is_RoamingState_of_the_family", ends_with(roaming_path, suffix(L"RoamingState")));
    check("local_cache_folder_is_LocalCache_of_the_family", ends_with(cache_path, suffix(L"LocalCache")));
    check("the_folders_exist", exists_path(local_path) && exists_path(temp_path) && exists_path(roaming_path) && exists_path(cache_path));
    check("local_folder_name", data.LocalFolder().Name() == L"LocalState");
    check("current_is_a_singleton", ApplicationData::Current() == data);
    check("shared_local_folder_not_available", [&] { try { return data.SharedLocalFolder() == nullptr; } catch (hresult_error const &) { return true; } }());

    /* a file written through the folder is there for Win32 too, and survives into the second run */
    int runs = 0;
    {
        auto counter = local_path + L"\\runs.txt";
        FILE *f = _wfopen(counter.c_str(), L"r");
        if (f) { std::fscanf(f, "%d", &runs); std::fclose(f); }
        f = _wfopen(counter.c_str(), L"w");
        if (f) { std::fprintf(f, "%d", runs + 1); std::fclose(f); }
    }
    info("this is run %d", runs + 1);
    {
        /* files are made with Win32 here: StorageFile and FileIO are other APIs (not covered by this mode) */
        auto hello = local_path + L"\\hello.txt";
        FILE *f = _wfopen(hello.c_str(), L"w");
        if (f) { std::fputs("hello from the package", f); std::fclose(f); }
        check("file_created_in_local_folder_is_visible_to_win32", exists_path(hello));
    }

    /* settings: typed values, containers, persistence */
    auto settings = data.LocalSettings();
    check("settings_locality_is_local", settings.Locality() == ApplicationDataLocality::Local);
    check("roaming_settings_locality_is_roaming", data.RoamingSettings().Locality() == ApplicationDataLocality::Roaming);
    auto values = settings.Values();
    if (runs == 0)
    {
        values.Insert(L"int", Windows::Foundation::PropertyValue::CreateInt32(-7));
        values.Insert(L"text", Windows::Foundation::PropertyValue::CreateString(L"value"));
        values.Insert(L"flag", Windows::Foundation::PropertyValue::CreateBoolean(true));
        values.Insert(L"real", Windows::Foundation::PropertyValue::CreateDouble(2.5));
        auto container = settings.CreateContainer(L"Sub", ApplicationDataCreateDisposition::Always);
        container.Values().Insert(L"inner", Windows::Foundation::PropertyValue::CreateString(L"nested"));
        Windows::Storage::ApplicationDataCompositeValue composite;
        composite.Insert(L"a", Windows::Foundation::PropertyValue::CreateInt32(1));
        composite.Insert(L"b", Windows::Foundation::PropertyValue::CreateString(L"two"));
        values.Insert(L"composite", composite);
    }
    check("settings_int", unbox_value_or<int32_t>(values.Lookup(L"int"), 0) == -7);
    check("settings_string", unbox_value_or<hstring>(values.Lookup(L"text"), L"") == L"value");
    check("settings_bool", unbox_value_or<bool>(values.Lookup(L"flag"), false));
    check("settings_double", unbox_value_or<double>(values.Lookup(L"real"), 0.0) == 2.5);
    check("settings_size_is_five", values.Size() == 5);
    check("settings_container_exists", settings.Containers().HasKey(L"Sub") &&
          unbox_value_or<hstring>(settings.Containers().Lookup(L"Sub").Values().Lookup(L"inner"), L"") == L"nested");
    auto composite = values.Lookup(L"composite").try_as<ApplicationDataCompositeValue>();
    check("settings_composite", composite && unbox_value_or<int32_t>(composite.Lookup(L"a"), 0) == 1 &&
          unbox_value_or<hstring>(composite.Lookup(L"b"), L"") == L"two");
    check("settings_missing_key_is_not_found", !values.HasKey(L"nothing") && values.TryLookup(L"nothing") == nullptr);
    check("settings_persist_between_runs", runs == 0 || values.HasKey(L"int"));
    check_typed_values(settings, runs == 0);
    check("roaming_settings_are_separate", !data.RoamingSettings().Values().HasKey(L"int"));
    check("local_cache_folder_is_separate", exists_path(cache_path) && !exists_path(cache_path + L"\\hello.txt"));
    check("data_changed_can_be_signalled", [&] { try { data.SignalDataChanged(); return true; } catch (hresult_error const &) { return false; } }());

    /* MapChanged of the settings, a container's settings and a composite value (measured on Windows 11, README) */
    {
        using map_type = Windows::Foundation::Collections::IObservableMap<hstring, Windows::Foundation::IInspectable>;
        using args_type = Windows::Foundation::Collections::IMapChangedEventArgs<hstring>;
        map_log_thread = GetCurrentThreadId();
        auto add = [&](char const *what, map_type const &target, event_token &token)
        {
            try
            {
                token = target.MapChanged([what](map_type const &, args_type const &args) { map_log_event(what, args); });
                info("mapchanged %s add ok", what);
                return true;
            }
            catch (hresult_error const &e) { info("mapchanged %s add hr %08x", what, (unsigned)e.code()); return false; }
        };
        /* the events since the last call: how many, and whether every one had null arguments on this thread (Windows 11
         * raises each at once, on the caller's thread, with null IMapChangedEventArgs) */
        auto flush = [&](char const *step, unsigned expected)
        {
            Sleep(300);
            std::vector<std::string> events;
            {
                std::lock_guard<std::mutex> lock(map_log_mutex);
                events.swap(map_log_events);
            }
            info("mapchanged after %s: %u events", step, (unsigned)events.size());
            bool shape = true;
            for (auto const &e : events)
            {
                info("%s", e.c_str());
                if (e.find("args null same-thread") == std::string::npos) shape = false;
            }
            return events.size() == expected && shape;
        };
        info("mapchanged identity: Values twice from one container %s, LocalSettings twice %s, Values of two LocalSettings %s",
             settings.Values() == settings.Values() ? "same" : "different",
             data.LocalSettings() == data.LocalSettings() ? "same" : "different",
             data.LocalSettings().Values() == data.LocalSettings().Values() ? "same" : "different");
        event_token t_values{}, t_container{}, t_composite{};
        bool on_values = add("values", values, t_values);
        check("settings_mapchanged_can_be_added", on_values);
        if (on_values)
        {
            values.Insert(L"evt", Windows::Foundation::PropertyValue::CreateInt32(1));
            check("settings_mapchanged_insert_raises_one_event", flush("insert", 1));
            values.Insert(L"evt", Windows::Foundation::PropertyValue::CreateInt32(2));
            check("settings_mapchanged_replace_raises_one_event", flush("replace", 1));
            values.Remove(L"evt");
            check("settings_mapchanged_remove_raises_one_event", flush("remove", 1));
            data.LocalSettings().Values().Insert(L"evt2", Windows::Foundation::PropertyValue::CreateInt32(3));
            data.LocalSettings().Values().Remove(L"evt2");
            check("settings_mapchanged_not_raised_for_another_values_object", flush("another Values object", 0));
            values.MapChanged(t_values);
            values.Insert(L"evt3", Windows::Foundation::PropertyValue::CreateInt32(4));
            check("settings_mapchanged_not_raised_after_removal", flush("after removal", 0));
            values.Remove(L"evt3");
        }
        auto container = settings.CreateContainer(L"Events", ApplicationDataCreateDisposition::Always);
        auto container_values = container.Values();
        if (add("container", container_values, t_container))
        {
            container_values.Clear();
            unsigned clear0 = (unsigned)(Sleep(300), map_log_events.size());
            flush("container clear of 0 items", clear0);
            container_values.Insert(L"c", Windows::Foundation::PropertyValue::CreateInt32(1));
            check("container_mapchanged_insert_raises_one_event", flush("container insert", 1));
            container_values.Clear();
            unsigned clear1 = (unsigned)(Sleep(300), map_log_events.size());
            flush("container clear of 1 item", clear1);
            container_values.Insert(L"c", Windows::Foundation::PropertyValue::CreateInt32(1));
            container_values.Insert(L"d", Windows::Foundation::PropertyValue::CreateInt32(2));
            flush("container insert of 2", 2);
            container_values.Clear();
            unsigned clear2 = (unsigned)(Sleep(300), map_log_events.size());
            flush("container clear of 2 items", clear2);
            info("mapchanged clear events: 0 items %u, 1 item %u, 2 items %u", clear0, clear1, clear2);
            check("container_mapchanged_clear_raises_one_event_per_item_and_one_more", clear0 == 1 && clear1 == 2 && clear2 == 3);
            container_values.MapChanged(t_container);
        }
        settings.DeleteContainer(L"Events");
        Windows::Storage::ApplicationDataCompositeValue composite2;
        bool on_composite = add("composite", composite2, t_composite);
        check("composite_mapchanged_can_be_added", on_composite);
        if (on_composite)
        {
            composite2.Insert(L"x", Windows::Foundation::PropertyValue::CreateInt32(1));
            check("composite_mapchanged_insert_raises_one_event", flush("composite insert", 1));
            composite2.Insert(L"x", Windows::Foundation::PropertyValue::CreateInt32(2));
            check("composite_mapchanged_replace_raises_one_event", flush("composite replace", 1));
            composite2.Remove(L"x");
            check("composite_mapchanged_remove_raises_one_event", flush("composite remove", 1));
            composite2.Insert(L"x", Windows::Foundation::PropertyValue::CreateInt32(1));
            composite2.Insert(L"y", Windows::Foundation::PropertyValue::CreateInt32(2));
            flush("composite insert of 2", 2);
            composite2.Clear();
            unsigned cclear = (unsigned)(Sleep(300), map_log_events.size());
            flush("composite clear of 2 items", cclear);
            info("mapchanged composite clear events: 2 items %u", cclear);
            check("composite_mapchanged_clear_raises_one_event_per_item_and_one_more", cclear == 3);
            composite2.MapChanged(t_composite);
        }
    }

    /* ClearAsync(Local) removes the local files and settings of the package */
    if (runs >= 1)
    {
        std::wstring target_dir = std::wstring(data.TemporaryFolder().Path()) + L"\\u1_link_target";
        std::wstring target_file = target_dir + L"\\keep.txt";
        std::wstring link_dir = local_path + L"\\linked";
        std::wstring link_file = link_dir + L"\\keep.txt";

        if (!CreateDirectoryW(target_dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            info("link target CreateDirectoryW failed err %lu", (unsigned long)GetLastError());
        HANDLE keep = CreateFileW(target_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (keep != INVALID_HANDLE_VALUE)
        {
            static char const content[] = "keep";
            DWORD written = 0;
            WriteFile(keep, content, sizeof(content) - 1, &written, nullptr);
            CloseHandle(keep);
        }
        else
            info("link target CreateFileW failed err %lu", (unsigned long)GetLastError());

        bool linked = make_junction(link_dir, target_dir);
        if (linked)
            info("junction target file visible through link before clear: %d",
                 GetFileAttributesW(link_file.c_str()) != INVALID_FILE_ATTRIBUTES ? 1 : 0);
        else
        {
            DWORD err = GetLastError();
            RemoveDirectoryW(link_dir.c_str());
            info("make_junction failed err %lu; link case skipped", (unsigned long)err);
        }

        data.ClearAsync(ApplicationDataLocality::Local).get();
        check("clear_removes_local_files", !exists_path(local_path + L"\\hello.txt") && exists_path(local_path));
        check("clear_removes_local_settings", data.LocalSettings().Values().Size() == 0);

        if (linked)
        {
            bool target_exists = exists_path(target_file);
            bool link_exists = exists_path(link_dir);
            info("after clear: target file exists: %d, link exists: %d", target_exists ? 1 : 0, link_exists ? 1 : 0);
            check("clear_keeps_a_junction_targets_files", target_exists);
            check("clear_removes_the_junction", !link_exists);
        }

        if (exists_path(link_dir))
            RemoveDirectoryW(link_dir.c_str());
        DeleteFileW(target_file.c_str());
        RemoveDirectoryW(target_dir.c_str());
    }
    put("READY");
    put("Uninitialize");
}

/* settingsa, settingsb, settingsread modes: three unattended processes sharing LocalSettings of this package.
 * Process A clears the marker and the test keys, writes set_a, prints WAITING, and polls TemporaryFolder for
 * settings_b_done. Process B checks set_a, writes set_b, and creates settings_b_done. Process A then inspects
 * its held Values object and a freshly obtained Values object, writes set_a2 through the held object, and checks
 * that set_b is still present. Finally, the reader checks all three values, tests replacing an Int32 value with a
 * DateTime in key "when", verifies the other keys remain, and cleans up the test keys and marker file. */
static void run_settings_a()
{
    using namespace Windows::Storage;
    using namespace Windows::Foundation;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_b_done";
    if (exists_path(marker)) DeleteFileW(marker.c_str());

    auto values = data.LocalSettings().Values();
    for (wchar_t const *key : { L"set_a", L"set_a2", L"set_b", L"comp_b", L"when" })
        if (values.HasKey(key)) values.Remove(key);
    try { data.LocalSettings().DeleteContainer(L"shared"); }
    catch (hresult_error const &) {}

    values.Insert(L"set_a", PropertyValue::CreateInt32(1));
    check("a_reads_its_own_value", values.HasKey(L"set_a") &&
          unbox_value_or<int32_t>(values.TryLookup(L"set_a"), 0) == 1);

    put("WAITING");
    DWORD start = GetTickCount();
    bool seen = exists_path(marker);
    while (!seen && GetTickCount() - start < 30000)
    {
        Sleep(100);
        seen = exists_path(marker);
    }
    info("marker seen: %d after %u ms", seen ? 1 : 0, (unsigned)(GetTickCount() - start));
    check("a_was_signalled_by_b", seen);

    bool held_has_b = values.HasKey(L"set_b");
    auto fresh = data.LocalSettings().Values();
    bool fresh_has_b = fresh.HasKey(L"set_b");
    info("a's held Values has set_b: %d", held_has_b ? 1 : 0);
    info("a's new Values has set_b: %d", fresh_has_b ? 1 : 0);
    check("a_sees_b_value_through_held_values", held_has_b &&
          unbox_value_or<int32_t>(values.TryLookup(L"set_b"), 0) == 1);
    check("a_sees_b_value_through_new_values", fresh_has_b &&
          unbox_value_or<int32_t>(fresh.TryLookup(L"set_b"), 0) == 1);

    bool has_container = data.LocalSettings().Containers().HasKey(L"shared");
    info("a sees b's container: %d", has_container ? 1 : 0);
    check("a_sees_b_container", has_container);

    int32_t in_b = 0;
    try
    {
        auto shared = data.LocalSettings().CreateContainer(L"shared", ApplicationDataCreateDisposition::Existing);
        in_b = unbox_value_or<int32_t>(shared.Values().TryLookup(L"in_b"), 0);
    }
    catch (hresult_error const &) {}
    check("a_sees_b_container_value", in_b == 7);

    auto comp_obj = values.TryLookup(L"comp_b");
    auto comp = comp_obj ? comp_obj.try_as<ApplicationDataCompositeValue>() : nullptr;
    int32_t comp_n = 0;
    bool comp_n_ok = false;
    hstring comp_s;
    bool comp_s_ok = false;
    if (comp)
    {
        auto n_obj = comp.TryLookup(L"n");
        auto n_prop = n_obj ? n_obj.try_as<IPropertyValue>() : nullptr;
        if (n_prop && n_prop.Type() == PropertyType::Int32)
        {
            comp_n = n_prop.GetInt32();
            comp_n_ok = true;
        }
        auto s_obj = comp.TryLookup(L"s");
        auto s_prop = s_obj ? s_obj.try_as<IPropertyValue>() : nullptr;
        if (s_prop && s_prop.Type() == PropertyType::String)
        {
            comp_s = s_prop.GetString();
            comp_s_ok = true;
        }
    }
    info("a's held Values comp_b: %s n=%d (int32 %d) s='%ls' (string %d)",
         comp ? "composite" : "null", comp_n, comp_n_ok ? 1 : 0, comp_s.c_str(), comp_s_ok ? 1 : 0);
    check("a_sees_b_composite", comp && comp_n_ok && comp_n == 3 && comp_s_ok && comp_s == L"x");

    values.Insert(L"set_a2", PropertyValue::CreateInt32(2));
    auto after = data.LocalSettings().Values();
    check("a_still_sees_b_value_after_its_second_write", after.HasKey(L"set_b"));
    put("READY");
    put("Uninitialize");
}

static void run_settings_b()
{
    using namespace Windows::Storage;
    using namespace Windows::Foundation;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_b_done";
    auto values = data.LocalSettings().Values();
    bool has_a = values.HasKey(L"set_a");
    info("b's Values has set_a: %d", has_a ? 1 : 0);
    check("b_sees_a_value", has_a && unbox_value_or<int32_t>(values.TryLookup(L"set_a"), 0) == 1);

    values.Insert(L"set_b", PropertyValue::CreateInt32(1));
    check("b_reads_its_own_value", values.HasKey(L"set_b") &&
          unbox_value_or<int32_t>(values.TryLookup(L"set_b"), 0) == 1);

    auto shared = data.LocalSettings().CreateContainer(L"shared", ApplicationDataCreateDisposition::Always);
    shared.Values().Insert(L"in_b", PropertyValue::CreateInt32(7));
    ApplicationDataCompositeValue comp;
    comp.Insert(L"n", PropertyValue::CreateInt32(3));
    comp.Insert(L"s", PropertyValue::CreateString(L"x"));
    values.Insert(L"comp_b", comp);
    check("b_made_a_container_and_a_composite",
          data.LocalSettings().Containers().HasKey(L"shared") && values.HasKey(L"comp_b"));

    HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    check("b_made_the_marker", exists_path(marker));
    put("READY");
    put("Uninitialize");
}

static void run_settings_read()
{
    using namespace Windows::Storage;
    using namespace Windows::Foundation;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_b_done";
    auto values = data.LocalSettings().Values();
    bool has_a = values.HasKey(L"set_a"), has_a2 = values.HasKey(L"set_a2"), has_b = values.HasKey(L"set_b");
    info("reader: set_a %d, set_a2 %d, set_b %d", has_a ? 1 : 0, has_a2 ? 1 : 0, has_b ? 1 : 0);
    check("reader_has_a_first_value", has_a && unbox_value_or<int32_t>(values.TryLookup(L"set_a"), 0) == 1);
    check("reader_has_a_second_value", has_a2 && unbox_value_or<int32_t>(values.TryLookup(L"set_a2"), 0) == 2);
    check("reader_has_b_value", has_b && unbox_value_or<int32_t>(values.TryLookup(L"set_b"), 0) == 1);

    values.Insert(L"when", PropertyValue::CreateInt32(5));
    winrt::Windows::Foundation::DateTime fixed{ winrt::Windows::Foundation::TimeSpan{ 133801632000000000LL } };
    int32_t hr = 0;
    try { values.Insert(L"when", PropertyValue::CreateDateTime(fixed)); }
    catch (hresult_error const &e) { hr = e.code(); }
    info("DateTime insert: 0x%08X", (unsigned)hr);

    auto fresh = data.LocalSettings().Values();
    bool has_when = fresh.HasKey(L"when");
    int when_type = -1;
    int64_t ticks = 0;
    if (has_when)
    {
        auto obj = fresh.TryLookup(L"when");
        auto prop = obj ? obj.try_as<IPropertyValue>() : nullptr;
        if (prop)
        {
            when_type = (int)prop.Type();
            if (when_type == (int)PropertyType::DateTime) ticks = prop.GetDateTime().time_since_epoch().count();
        }
    }
    info("after the DateTime insert: when exists %d, type %d", has_when ? 1 : 0, when_type);
    info("the DateTime read back: %lld", (long long)ticks);
    check("datetime_insert_succeeds", hr == 0);
    check("datetime_value_is_stored", has_when && when_type == (int)PropertyType::DateTime);
    check("datetime_value_reads_back", ticks == 133801632000000000LL);
    check("datetime_insert_keeps_the_other_values",
          fresh.HasKey(L"set_a") && fresh.HasKey(L"set_a2") && fresh.HasKey(L"set_b"));

    /* three behaviours of one process, in a container of their own: is a composite value looked up twice one
     * object, do names differ by case, is the empty name a name */
    try { data.LocalSettings().DeleteContainer(L"probe"); }
    catch (hresult_error const &) {}
    try
    {
        auto probe = data.LocalSettings().CreateContainer(L"probe", ApplicationDataCreateDisposition::Always).Values();
        ApplicationDataCompositeValue made;
        made.Insert(L"n", PropertyValue::CreateInt32(1));
        probe.Insert(L"comp", made);
        auto first = probe.Lookup(L"comp").try_as<ApplicationDataCompositeValue>();
        auto second = probe.Lookup(L"comp").try_as<ApplicationDataCompositeValue>();
        bool same = first && second && winrt::get_abi(first) == winrt::get_abi(second);
        bool same_as_made = first && winrt::get_abi(first) == winrt::get_abi(made);
        if (first) first.Insert(L"extra", PropertyValue::CreateInt32(2));
        made.Insert(L"late", PropertyValue::CreateInt32(3));
        auto third = probe.Lookup(L"comp").try_as<ApplicationDataCompositeValue>();
        bool sees_extra = third && third.HasKey(L"extra"), sees_late = third && third.HasKey(L"late");
        info("composite looked up twice: same object %d, the inserted object %d; a change without Insert is seen: "
             "through the looked-up object %d, through the inserted object %d", same ? 1 : 0, same_as_made ? 1 : 0,
             sees_extra ? 1 : 0, sees_late ? 1 : 0);
        check("composite_lookups_are_separate_objects", !same && !same_as_made);
        check("composite_change_without_insert_is_not_stored", !sees_extra && !sees_late);
        probe.Remove(L"comp");

        probe.Insert(L"Key", PropertyValue::CreateInt32(1));
        bool lower = probe.HasKey(L"key"), upper = probe.HasKey(L"KEY");
        int32_t through_lower = unbox_value_or<int32_t>(probe.TryLookup(L"key"), -1);
        bool replaced = probe.Insert(L"KEY", PropertyValue::CreateInt32(2));
        uint32_t size = probe.Size();
        int32_t first_now = unbox_value_or<int32_t>(probe.TryLookup(L"Key"), -1);
        info("names by case: HasKey(key) %d, HasKey(KEY) %d, Lookup(key) %d; Insert(KEY) replaced %d, Size %u, "
             "Lookup(Key) %d", lower ? 1 : 0, upper ? 1 : 0, (int)through_lower, replaced ? 1 : 0, (unsigned)size,
             (int)first_now);
        check("names_ignore_case", lower && upper && through_lower == 1 && replaced && size == 1 && first_now == 2);
        std::wstring held;
        for (auto const &pair : probe) held += std::wstring(pair.Key()) + L"|";
        info("names by case: the container holds %ls", held.c_str());
        check("name_keeps_its_first_spelling", held == L"Key|");
        probe.Clear();

        int32_t insert_hr = 0, has_hr = 0, lookup_hr = 0, remove_hr = 0;
        bool has_empty = false;
        try { probe.Insert(L"", PropertyValue::CreateInt32(9)); }
        catch (hresult_error const &e) { insert_hr = e.code(); }
        try { has_empty = probe.HasKey(L""); }
        catch (hresult_error const &e) { has_hr = e.code(); }
        try { probe.Lookup(L""); }
        catch (hresult_error const &e) { lookup_hr = e.code(); }
        try { probe.Remove(L""); }
        catch (hresult_error const &e) { remove_hr = e.code(); }
        info("the empty name: Insert 0x%08X, HasKey 0x%08X (%d), Lookup 0x%08X, Remove 0x%08X, Size %u",
             (unsigned)insert_hr, (unsigned)has_hr, has_empty ? 1 : 0, (unsigned)lookup_hr, (unsigned)remove_hr,
             (unsigned)probe.Size());
        check("empty_name_is_refused", (unsigned)insert_hr == 0x800700A1u && !has_empty && probe.Size() == 0);
    }
    catch (hresult_error const &e) { info("the probes threw 0x%08X", (unsigned)e.code()); check("probes_ran", false); }
    try { data.LocalSettings().DeleteContainer(L"probe"); }
    catch (hresult_error const &) {}

    for (wchar_t const *key : { L"set_a", L"set_a2", L"set_b", L"comp_b", L"when" })
        if (fresh.HasKey(key)) fresh.Remove(key);
    try { data.LocalSettings().DeleteContainer(L"shared"); }
    catch (hresult_error const &) {}
    if (exists_path(marker)) DeleteFileW(marker.c_str());
    put("READY");
    put("Uninitialize");
}

/* settingsw1, settingsw2, settingscount modes: concurrent stress test sharing LocalSettings. */
static const int settings_stress_count = 1000;
static const int settings_pre_count = 200;     /* keys w2 inserts before the start and w1 removes in its loop */

static uint64_t filetime_to_u64(FILETIME const &ft)
{
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

static uint64_t now_filetime()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return filetime_to_u64(ft);
}

static uint64_t file_write_time(std::wstring const &path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return filetime_to_u64(data.ftLastWriteTime);
}

static void remove_stress_keys(Windows::Foundation::Collections::IPropertySet const &values)
{
    wchar_t key[32];
    for (wchar_t const *prefix : { L"w1_", L"w2_" })
    {
        for (int i = 0; i < settings_stress_count; ++i)
        {
            std::swprintf(key, ARRAYSIZE(key), L"%ls%04d", prefix, i);
            if (values.HasKey(key)) values.Remove(key);
        }
        for (wchar_t const *suffix : { L"start", L"end" })
        {
            std::wstring full = std::wstring(prefix) + suffix;
            if (values.HasKey(full)) values.Remove(full);
        }
    }
    for (int i = 0; i < settings_pre_count; ++i)
    {
        std::swprintf(key, ARRAYSIZE(key), L"pre_%04d", i);
        if (values.HasKey(key)) values.Remove(key);
    }
}

static int stress_loop(Windows::Foundation::Collections::IPropertySet const &values,
                       wchar_t const *prefix, uint64_t go, bool remove_pre)
{
    using namespace Windows::Foundation;
    for (;;)
    {
        uint64_t now = now_filetime();
        if (now >= go) break;
        if (go - now > 200000) Sleep(1);
    }
    uint64_t start = now_filetime();
    wchar_t key[32];
    for (int i = 0; i < settings_stress_count; ++i)
    {
        std::swprintf(key, ARRAYSIZE(key), L"%ls%04d", prefix, i);
        values.Insert(key, PropertyValue::CreateInt32(i));
        if (remove_pre && i < settings_pre_count)
        {
            std::swprintf(key, ARRAYSIZE(key), L"pre_%04d", i);
            if (values.HasKey(key)) values.Remove(key);
        }
    }
    uint64_t end = now_filetime();
    int64_t start_ms = (int64_t)(start - go) / 10000;
    int64_t end_ms = (int64_t)(end - go) / 10000;
    values.Insert(std::wstring(prefix) + L"start", PropertyValue::CreateInt64(start_ms));
    values.Insert(std::wstring(prefix) + L"end", PropertyValue::CreateInt64(end_ms));
    info("%ls loop from %lld ms to %lld ms after the start time", prefix, (long long)start_ms, (long long)end_ms);

    int present = 0;
    for (int i = 0; i < settings_stress_count; ++i)
    {
        std::swprintf(key, ARRAYSIZE(key), L"%ls%04d", prefix, i);
        if (values.HasKey(key)) ++present;
    }
    return present;
}

static void run_settings_w1()
{
    using namespace Windows::Storage;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_w_go";
    if (exists_path(marker)) DeleteFileW(marker.c_str());

    auto values = data.LocalSettings().Values();
    remove_stress_keys(values);

    put("WAITING");
    DWORD start = GetTickCount();
    uint64_t marker_time = file_write_time(marker);
    while (!marker_time && GetTickCount() - start < 30000)
    {
        Sleep(5);
        marker_time = file_write_time(marker);
    }
    bool seen = marker_time != 0;
    info("marker seen: %d after %u ms", seen ? 1 : 0, (unsigned)(GetTickCount() - start));
    check("w1_was_started", seen);
    if (seen)
    {
        uint64_t go = marker_time + 5000000ULL;
        int present = stress_loop(values, L"w1_", go, true);
        info("w1 present %d of %d", present, settings_stress_count);
        check("w1_has_its_values", present == settings_stress_count);
    }
    else
        check("w1_has_its_values", false);
    put("READY");
    put("Uninitialize");
}

static void run_settings_w2()
{
    using namespace Windows::Storage;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_w_go";
    {
        auto early = data.LocalSettings().Values();
        wchar_t key[32];
        for (int i = 0; i < settings_pre_count; ++i)
        {
            std::swprintf(key, ARRAYSIZE(key), L"pre_%04d", i);
            early.Insert(key, Windows::Foundation::PropertyValue::CreateInt32(i));
        }
    }
    HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        static char const byte = '1';
        DWORD written = 0;
        WriteFile(file, &byte, 1, &written, nullptr);
        CloseHandle(file);
    }
    check("w2_made_the_marker", exists_path(marker));
    uint64_t go = file_write_time(marker) + 5000000ULL;
    auto values = data.LocalSettings().Values();
    int present = stress_loop(values, L"w2_", go, false);
    info("w2 present %d of %d", present, settings_stress_count);
    check("w2_has_its_values", present == settings_stress_count);
    put("READY");
    put("Uninitialize");
}

static void run_settings_count()
{
    using namespace Windows::Storage;
    auto data = ApplicationData::Current();
    std::wstring marker = std::wstring(data.TemporaryFolder().Path()) + L"\\settings_w_go";
    auto values = data.LocalSettings().Values();
    wchar_t key[32];
    int w1 = 0, w2 = 0, pre = 0;
    for (int i = 0; i < settings_pre_count; ++i)
    {
        std::swprintf(key, ARRAYSIZE(key), L"pre_%04d", i);
        if (values.HasKey(key)) ++pre;
    }
    info("removed keys still present: %d of %d", pre, settings_pre_count);
    for (int i = 0; i < settings_stress_count; ++i)
    {
        std::swprintf(key, ARRAYSIZE(key), L"w1_%04d", i);
        if (values.HasKey(key)) ++w1;
        std::swprintf(key, ARRAYSIZE(key), L"w2_%04d", i);
        if (values.HasKey(key)) ++w2;
    }
    info("w1 present %d of %d, w2 present %d of %d", w1, settings_stress_count, w2, settings_stress_count);
    int64_t start1 = unbox_value_or<int64_t>(values.TryLookup(L"w1_start"), -1);
    int64_t end1 = unbox_value_or<int64_t>(values.TryLookup(L"w1_end"), -1);
    int64_t start2 = unbox_value_or<int64_t>(values.TryLookup(L"w2_start"), -1);
    int64_t end2 = unbox_value_or<int64_t>(values.TryLookup(L"w2_end"), -1);
    int64_t overlap_start = start1 > start2 ? start1 : start2;
    int64_t overlap_end = end1 < end2 ? end1 : end2;
    int64_t overlap = overlap_end > overlap_start ? overlap_end - overlap_start : 0;
    info("the loops overlapped for %lld ms", (long long)overlap);
    /* without an overlap the row shows nothing about two writers at once */
    check("count_loops_overlapped", overlap > 0);
    check("count_has_all_w1_values", w1 == settings_stress_count);
    check("count_has_all_w2_values", w2 == settings_stress_count);
    check("count_has_none_of_the_removed_values", pre == 0);
    remove_stress_keys(values);
    if (exists_path(marker)) DeleteFileW(marker.c_str());
    put("READY");
    put("Uninitialize");
}

/* storage mode: StorageFolder, StorageFile and FileIO in the LocalState folder of this package (unattended). The checks
 * are from what Windows 11 did (tests/uwp/u1_1/README.md). */
static std::vector<BYTE> read_file_bytes(std::wstring const &path)
{
    std::vector<BYTE> bytes;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return bytes;
    DWORD size = GetFileSize(file, nullptr), got = 0;
    bytes.resize(size);
    if (size) ReadFile(file, bytes.data(), size, &got, nullptr);
    CloseHandle(file);
    bytes.resize(got);
    return bytes;
}

template <typename F> static int32_t hresult_of(F call)
{
    try { call(); return 0; }
    catch (hresult_error const &e) { return e.code(); }
}

/* The change tracker of the music library (capability musicLibrary): only this package's own tracking, which is switched off
 * again. What a first read gives is information: a system that was not watching has to say that changes were lost. */
static void check_change_tracker()
{
    using namespace Windows::Storage;
    try
    {
        auto library = StorageLibrary::GetLibraryAsync(KnownLibraryId::Music).get();
        auto tracker = library.ChangeTracker();
        check("change_tracker_of_a_library", tracker != nullptr);
        if (!tracker) return;
        check("change_tracker_enable", hresult_of([&] { tracker.Enable(); }) == 0);
        auto reader = tracker.GetChangeReader();
        check("change_reader", reader != nullptr);
        auto changes = reader.ReadBatchAsync().get();
        info("change tracker: %u changes at the first read", changes.Size());
        for (auto const &change : changes)
        {
            info("change: type %d, path %s", (int)change.ChangeType(), change.Path().empty() ? "empty" : "set");
            break;
        }
        auto again = reader.ReadBatchAsync().get();
        check("change_reader_gives_the_same_until_accepted", again.Size() == changes.Size());
        info("change tracker: last change id %llu", (unsigned long long)reader.GetLastChangeId());
        check("change_reader_accept", hresult_of([&] { reader.AcceptChangesAsync().get(); }) == 0);
        check("change_reader_is_empty_after_accept", tracker.GetChangeReader().ReadBatchAsync().get().Size() == 0);
        check("change_tracker_reset", hresult_of([&] { tracker.Reset(); }) == 0);
        check("change_reader_is_empty_after_reset", tracker.GetChangeReader().ReadBatchAsync().get().Size() == 0);
        info("change tracker: last change id after a reset %llu", (unsigned long long)tracker.GetChangeReader().GetLastChangeId());
        tracker = nullptr;
        library = nullptr;
        /* the reader outlives its tracker */
        check("change_reader_without_its_tracker", reader.ReadBatchAsync().get().Size() == 0);
        reader = nullptr;
        tracker = StorageLibrary::GetLibraryAsync(KnownLibraryId::Music).get().ChangeTracker();
        check("change_tracker_disable", hresult_of([&] { tracker.Disable(); }) == 0);
    }
    catch (hresult_error const &e)
    {
        info("change tracker: exception 0x%08X", (unsigned)e.code());
        check("change_tracker_throws_no_exception", false);
    }
}

static void run_storage()
{
    using namespace Windows::Storage;
    using namespace Windows::Storage::Streams;
    using namespace Windows::Foundation;
    auto data = ApplicationData::Current();
    data.ClearAsync(ApplicationDataLocality::Local).get();
    StorageFolder root = data.LocalFolder();
    std::wstring root_path(root.Path());

    /* creating, collisions, names */
    StorageFile a = root.CreateFileAsync(L"a.txt").get();
    check("create_file_returns_the_file", a.Name() == L"a.txt" && std::wstring(a.Path()) == root_path + L"\\a.txt");
    check("create_file_exists_on_disk", GetFileAttributesW((root_path + L"\\a.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    info("DisplayName: %s", to_string(a.DisplayName()).c_str());
    check("file_type", a.FileType() == L".txt");
    check("file_content_type_text", a.ContentType() == L"text/plain");
    check("file_is_a_file", a.IsOfType(StorageItemTypes::File) && !a.IsOfType(StorageItemTypes::Folder) && a.IsAvailable());
    check("file_attributes_normal", (a.Attributes() & FileAttributes::Directory) != FileAttributes::Directory);
    check("file_date_created_is_set", a.DateCreated().time_since_epoch().count() > 0);
    check("create_file_default_is_fail_if_exists", hresult_of([&] { root.CreateFileAsync(L"a.txt").get(); }) == (int32_t)0x800700B7);
    check("create_file_fail_if_exists", hresult_of([&] { root.CreateFileAsync(L"a.txt", CreationCollisionOption::FailIfExists).get(); }) == (int32_t)0x800700B7);
    auto unique = root.CreateFileAsync(L"a.txt", CreationCollisionOption::GenerateUniqueName).get();
    info("unique name: %s", to_string(unique.Name()).c_str());
    check("create_file_generate_unique_name", unique.Name() == L"a (2).txt");
    auto open_if = root.CreateFileAsync(L"a.txt", CreationCollisionOption::OpenIfExists).get();
    check("create_file_open_if_exists", open_if.Name() == L"a.txt");
    auto replaced = root.CreateFileAsync(L"a.txt", CreationCollisionOption::ReplaceExisting).get();
    check("create_file_replace_existing", replaced.Name() == L"a.txt");
    /* a name with a backslash is a relative path: the folders in between are created */
    check("create_file_with_a_relative_path_creates_the_folders", hresult_of([&] { root.CreateFileAsync(L"bad\\name.txt").get(); }) == 0 &&
          GetFileAttributesW((root_path + L"\\bad\\name.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    root.GetFolderAsync(L"bad").get().DeleteAsync().get();
    check("create_file_empty_name_is_invalid", hresult_of([&] { root.CreateFileAsync(L"").get(); }) != 0);

    /* getting */
    auto got = root.GetFileAsync(L"a.txt").get();
    check("get_file", got.Name() == L"a.txt");
    info("GetFileAsync(missing) = 0x%08X", (unsigned)hresult_of([&] { root.GetFileAsync(L"missing.txt").get(); }));
    check("get_file_missing_is_file_not_found", hresult_of([&] { root.GetFileAsync(L"missing.txt").get(); }) == (int32_t)0x80070002);
    check("storage_file_from_path", StorageFile::GetFileFromPathAsync(root_path + L"\\a.txt").get().Name() == L"a.txt");
    info("GetFileFromPathAsync(relative) = 0x%08X", (unsigned)hresult_of([&] { StorageFile::GetFileFromPathAsync(L"a.txt").get(); }));
    check("storage_file_from_missing_path", hresult_of([&] { StorageFile::GetFileFromPathAsync(root_path + L"\\missing.txt").get(); }) == (int32_t)0x80070002);

    /* folders */
    StorageFolder sub = root.CreateFolderAsync(L"sub").get();
    check("create_folder", sub.Name() == L"sub" && std::wstring(sub.Path()) == root_path + L"\\sub" && sub.IsOfType(StorageItemTypes::Folder));
    check("create_folder_default_is_fail_if_exists", hresult_of([&] { root.CreateFolderAsync(L"sub").get(); }) == (int32_t)0x800700B7);
    check("create_folder_open_if_exists", root.CreateFolderAsync(L"sub", CreationCollisionOption::OpenIfExists).get().Name() == L"sub");
    check("get_folder", root.GetFolderAsync(L"sub").get().Name() == L"sub");
    check("get_folder_missing_is_file_not_found", hresult_of([&] { root.GetFolderAsync(L"nothing").get(); }) == (int32_t)0x80070002);
    auto inner = sub.CreateFileAsync(L"inner.dat").get();
    check("get_item_returns_file_or_folder", root.GetItemAsync(L"sub").get().IsOfType(StorageItemTypes::Folder) &&
          root.GetItemAsync(L"a.txt").get().IsOfType(StorageItemTypes::File));
    check("try_get_item_missing_is_null", root.TryGetItemAsync(L"nothing").get() == nullptr);

    /* listing */
    auto files = root.GetFilesAsync().get();
    std::vector<std::wstring> names;
    for (auto const &f : files) names.push_back(std::wstring(f.Name()));
    info("files: %zu", names.size());
    for (auto const &n : names) info("  file %s", to_string(hstring(n)).c_str());
    check("get_files_lists_the_files_only", names.size() == 2);
    auto folders = root.GetFoldersAsync().get();
    check("get_folders_lists_the_folders_only", folders.Size() == 1 && folders.GetAt(0).Name() == L"sub");
    auto items = root.GetItemsAsync().get();
    check("get_items_lists_both", items.Size() == 3);
    check("files_are_sorted_by_name", names.size() == 2 && names[0] == L"a (2).txt" && names[1] == L"a.txt");

    /* FileIO: text */
    std::wstring accented = std::wstring(L"hello ") + wchar_t(0xE9) + wchar_t(0x4E16);
    FileIO::WriteTextAsync(a, accented).get();
    auto bytes = read_file_bytes(root_path + L"\\a.txt");
    std::string hex;
    for (auto b : bytes) { char t[4]; std::snprintf(t, sizeof(t), "%02X", b); hex += t; }
    info("WriteTextAsync default bytes: %s", hex.c_str());
    check("write_text_default_is_utf8_without_bom", bytes.size() >= 3 && bytes[0] == 'h' && bytes[6] == 0xC3 && bytes[7] == 0xA9 && bytes.size() == 11);
    check("read_text_round_trip", FileIO::ReadTextAsync(a).get() == hstring(accented));
    FileIO::WriteTextAsync(a, L"AB", UnicodeEncoding::Utf16LE).get();
    bytes = read_file_bytes(root_path + L"\\a.txt");
    hex.clear();
    for (auto b : bytes) { char t[4]; std::snprintf(t, sizeof(t), "%02X", b); hex += t; }
    info("WriteTextAsync Utf16LE bytes: %s", hex.c_str());
    check("write_text_utf16le_has_a_bom", bytes.size() == 6 && bytes[0] == 0xFF && bytes[1] == 0xFE && bytes[2] == 'A' && bytes[3] == 0);
    check("read_text_utf16le", FileIO::ReadTextAsync(a, UnicodeEncoding::Utf16LE).get() == L"AB");
    FileIO::WriteTextAsync(a, L"line1").get();
    FileIO::AppendTextAsync(a, L"+more").get();
    check("append_text", FileIO::ReadTextAsync(a).get() == L"line1+more");
    {
        auto lines = single_threaded_vector<hstring>({ L"one", L"two", L"three" });
        FileIO::WriteLinesAsync(a, lines).get();
        bytes = read_file_bytes(root_path + L"\\a.txt");
        hex.clear();
        for (auto b : bytes) { char t[4]; std::snprintf(t, sizeof(t), "%02X", b); hex += t; }
        info("WriteLinesAsync bytes: %s", hex.c_str());
        check("write_lines_uses_crlf", std::string(bytes.begin(), bytes.end()) == "one\r\ntwo\r\nthree\r\n");
        auto read = FileIO::ReadLinesAsync(a).get();
        check("read_lines", read.Size() == 3 && read.GetAt(0) == L"one" && read.GetAt(2) == L"three");
        FileIO::AppendLinesAsync(a, single_threaded_vector<hstring>({ L"four" })).get();
        check("append_lines", FileIO::ReadLinesAsync(a).get().Size() == 4);
    }
    check("read_text_of_an_empty_file", FileIO::ReadTextAsync(inner).get() == L"");
    /* a UTF-8 file with a BOM is read without it */
    {
        BYTE with_bom[] = { 0xEF, 0xBB, 0xBF, 'h', 'i' };
        auto path = root_path + L"\\bom.txt";
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD w; WriteFile(h, with_bom, sizeof(with_bom), &w, nullptr); CloseHandle(h);
        auto bom = StorageFile::GetFileFromPathAsync(path).get();
        check("read_text_strips_a_utf8_bom", FileIO::ReadTextAsync(bom).get() == L"hi");
        BYTE utf16[] = { 0xFF, 0xFE, 'o', 0, 'k', 0 };
        h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        WriteFile(h, utf16, sizeof(utf16), &w, nullptr); CloseHandle(h);
        check("read_text_detects_a_utf16_bom", FileIO::ReadTextAsync(bom).get() == L"ok");
    }

    /* FileIO: bytes and buffers */
    {
        std::vector<uint8_t> raw{ 1, 2, 3, 250, 0, 7 };
        FileIO::WriteBytesAsync(a, raw).get();
        bytes = read_file_bytes(root_path + L"\\a.txt");
        check("write_bytes", bytes == std::vector<BYTE>(raw.begin(), raw.end()));
        auto buffer = FileIO::ReadBufferAsync(a).get();
        check("read_buffer_length", buffer.Length() == 6);
        auto reader = DataReader::FromBuffer(buffer);
        check("read_buffer_content", reader.ReadByte() == 1 && reader.ReadByte() == 2);
    }

    /* PathIO */
    root.CreateFileAsync(L"p.txt").get();
    PathIO::WriteTextAsync(root_path + L"\\p.txt", L"by path").get();
    check("path_io_round_trip", PathIO::ReadTextAsync(root_path + L"\\p.txt").get() == L"by path");

    /* properties, rename, copy, move, delete */
    auto props = a.GetBasicPropertiesAsync().get();
    check("basic_properties_size", props.Size() == 6);
    a.RenameAsync(L"renamed.txt").get();
    check("rename", a.Name() == L"renamed.txt" && GetFileAttributesW((root_path + L"\\renamed.txt").c_str()) != INVALID_FILE_ATTRIBUTES &&
          GetFileAttributesW((root_path + L"\\a.txt").c_str()) == INVALID_FILE_ATTRIBUTES);
    check("rename_collision_fails_by_default", hresult_of([&] { a.RenameAsync(L"p.txt").get(); }) == (int32_t)0x800700B7);
    auto copy = a.CopyAsync(sub).get();
    check("copy_to_folder", copy.Name() == L"renamed.txt" && std::wstring(copy.Path()) == root_path + L"\\sub\\renamed.txt");
    check("copy_collision_fails_by_default", hresult_of([&] { a.CopyAsync(sub).get(); }) == (int32_t)0x800700B7);
    auto copy2 = a.CopyAsync(sub, L"copied.txt").get();
    check("copy_with_a_new_name", copy2.Name() == L"copied.txt");
    a.MoveAsync(sub, L"moved.txt").get();
    check("move_updates_the_file", a.Name() == L"moved.txt" && std::wstring(a.Path()) == root_path + L"\\sub\\moved.txt" &&
          GetFileAttributesW((root_path + L"\\renamed.txt").c_str()) == INVALID_FILE_ATTRIBUTES);
    copy.DeleteAsync().get();
    check("delete_file", GetFileAttributesW((root_path + L"\\sub\\renamed.txt").c_str()) == INVALID_FILE_ATTRIBUTES);
    check("delete_again_is_file_not_found", hresult_of([&] { copy.DeleteAsync().get(); }) == (int32_t)0x80070002);
    sub.DeleteAsync().get();
    check("delete_folder_with_content", GetFileAttributesW((root_path + L"\\sub").c_str()) == INVALID_FILE_ATTRIBUTES);
    check("unique_file_still_there", GetFileAttributesW((root_path + L"\\a (2).txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    check("storage_file_is_not_a_folder_path", hresult_of([&] { StorageFile::GetFileFromPathAsync(root_path).get(); }) != 0);

    /* application URIs */
    {
        auto uri = Uri(L"ms-appdata:///local/p.txt");
        auto by_uri = StorageFile::GetFileFromApplicationUriAsync(uri).get();
        check("get_file_from_ms_appdata_uri", by_uri.Name() == L"p.txt" && std::wstring(by_uri.Path()) == root_path + L"\\p.txt");
        auto missing = Uri(L"ms-appx:///view.exe");
        auto exe = StorageFile::GetFileFromApplicationUriAsync(missing).get();
        check("get_file_from_ms_appx_uri", exe.Name() == L"view.exe");
    }

    /* streams of a file */
    try
    {
        auto show = [&](char const *what, int32_t hr) { info("%s: 0x%08X", what, (unsigned)hr); return hr; };
        StorageFile s = root.CreateFileAsync(L"s.bin", CreationCollisionOption::ReplaceExisting).get();
        std::wstring s_path = root_path + L"\\s.bin";
        IRandomAccessStream stream = s.OpenAsync(FileAccessMode::ReadWrite).get();
        check("stream_of_a_new_file_is_empty", stream.Size() == 0 && stream.Position() == 0 && stream.CanRead() && stream.CanWrite());
        {
            DataWriter writer(stream);
            writer.WriteBytes(std::vector<uint8_t>{ 1, 2, 3, 4, 5 });
            writer.WriteString(L"hey");
            check("data_writer_unstored_length", writer.UnstoredBufferLength() == 8);
            uint32_t stored = writer.StoreAsync().get();
            check("data_writer_store_async", stored == 8);
            check("data_writer_flush_async", writer.FlushAsync().get());
            writer.DetachStream();
        }
        info("after the store: size %llu position %llu on disk %zu", (unsigned long long)stream.Size(),
             (unsigned long long)stream.Position(), read_file_bytes(s_path).size());
        check("stream_size_and_position_after_write", stream.Size() == 8 && stream.Position() == 8 && read_file_bytes(s_path).size() == 8);
        stream.Seek(0);
        {
            DataReader reader(stream);
            uint32_t loaded = reader.LoadAsync(100).get();
            check("data_reader_load_async", loaded == 8 && reader.UnconsumedBufferLength() == 8);
            std::vector<uint8_t> five(5);
            reader.ReadBytes(five);
            check("data_reader_bytes_and_string", five[0] == 1 && five[4] == 5 && reader.ReadString(3) == L"hey");
            reader.DetachStream();
        }
        info("after the load: position %llu", (unsigned long long)stream.Position());
        stream.Size(4);
        info("after Size(4): size %llu position %llu", (unsigned long long)stream.Size(), (unsigned long long)stream.Position());
        check("stream_set_size_truncates_and_keeps_the_position", stream.Size() == 4 && stream.Position() == 8);
        show("GetOutputStreamAt(2) write", hresult_of([&] {
            auto out = stream.GetOutputStreamAt(2);
            Buffer b(2);
            b.Length(2);
            b.data()[0] = 'x'; b.data()[1] = 'y';
            uint32_t n = out.WriteAsync(b).get();
            bool flushed = out.FlushAsync().get();
            info("GetOutputStreamAt write: %u bytes, flush %d, stream size %llu position %llu", n, (int)flushed,
                 (unsigned long long)stream.Size(), (unsigned long long)stream.Position());
            check("output_stream_at_writes_and_keeps_the_position", n == 2 && flushed && stream.Size() == 4 && stream.Position() == 8);
        }));
        show("GetInputStreamAt(1) read", hresult_of([&] {
            auto in = stream.GetInputStreamAt(1);
            Buffer b(16);
            auto got = in.ReadAsync(b, 16, InputStreamOptions::None).get();
            info("GetInputStreamAt read: %u bytes, stream position %llu", got.Length(), (unsigned long long)stream.Position());
            check("input_stream_at_reads_from_the_position", got.Length() == 3 && got.data()[0] == 2 && got.data()[1] == 'x' && got.data()[2] == 'y' && stream.Position() == 8);
        }));
        show("CloneStream", hresult_of([&] {
            auto clone = stream.CloneStream();
            check("clone_starts_at_the_beginning", clone.Size() == 4 && clone.Position() == 0 && clone.CanWrite());
            clone.Close();
        }));
        check("second_read_write_stream_is_a_sharing_violation",
              show("OpenAsync(ReadWrite) while a ReadWrite stream is open", hresult_of([&] { s.OpenAsync(FileAccessMode::ReadWrite).get(); })) == (int32_t)0x80070020);
        check("read_stream_while_a_read_write_stream_is_open",
              show("OpenAsync(Read) while a ReadWrite stream is open", hresult_of([&] { s.OpenAsync(FileAccessMode::Read).get().Close(); })) == 0);
        check("file_io_reads_while_a_read_write_stream_is_open",
              show("ReadBufferAsync while a ReadWrite stream is open", hresult_of([&] { FileIO::ReadBufferAsync(s).get(); })) == 0);
        show("ReadAsync past the end", hresult_of([&] {
            stream.Seek(100);
            Buffer b(4);
            auto got = stream.ReadAsync(b, 4, InputStreamOptions::None).get();
            check("read_past_the_end_is_empty", got.Length() == 0);
        }));
        check("read_count_over_the_capacity_is_invalid", show("ReadAsync with a count over the capacity",
              hresult_of([&] { Buffer b(2); stream.Seek(0); stream.ReadAsync(b, 4, InputStreamOptions::None).get(); })) == (int32_t)0x80070057);
        stream.Close();
        check("closed_stream_fails", show("Size of a closed stream", hresult_of([&] { (void)stream.Size(); })) == (int32_t)0x80000013);
        check("close_twice_is_fine", show("Close of a closed stream", hresult_of([&] { stream.Close(); })) == 0);
        {
            auto on_disk = read_file_bytes(s_path);
            check("stream_content_on_disk", on_disk == std::vector<BYTE>({ 1, 2, 'x', 'y' }));
        }

        IRandomAccessStream ro = s.OpenAsync(FileAccessMode::Read).get();
        check("read_stream", ro.CanRead() && !ro.CanWrite() && ro.Size() == 4 && ro.Position() == 0);
        check("read_stream_cannot_be_written", show("WriteAsync on a Read stream", hresult_of([&] {
            Buffer b(1);
            b.Length(1);
            ro.WriteAsync(b).get(); })) == (int32_t)0x80070005);
        show("Size(2) on a Read stream", hresult_of([&] { ro.Size(2); }));
        info("after Size(2) on a Read stream: size %llu on disk %zu", (unsigned long long)ro.Size(), read_file_bytes(s_path).size());
        check("two_read_streams", show("OpenAsync(Read) while a Read stream is open", hresult_of([&] { s.OpenAsync(FileAccessMode::Read).get().Close(); })) == 0);
        check("read_write_stream_while_a_read_stream_is_open",
              show("OpenAsync(ReadWrite) while a Read stream is open", hresult_of([&] { s.OpenAsync(FileAccessMode::ReadWrite).get().Close(); })) == 0);
        check("file_io_writes_while_a_read_stream_is_open",
              show("WriteBytesAsync while a Read stream is open", hresult_of([&] { FileIO::WriteBytesAsync(s, std::vector<uint8_t>{ 1, 2, 'x', 'y' }).get(); })) == 0);
        info("content type of s.bin: '%s'", to_string(s.ContentType()).c_str());
        ro.Close();

        show("OpenReadAsync", hresult_of([&] {
            auto typed = s.OpenReadAsync().get();
            info("OpenReadAsync: content type '%s' size %llu can write %d", to_string(typed.ContentType()).c_str(),
                 (unsigned long long)typed.Size(), (int)typed.CanWrite());
            check("open_read_async", typed.Size() == 4 && typed.CanRead() && !typed.CanWrite());
            typed.Close();
        }));
        show("OpenSequentialReadAsync", hresult_of([&] {
            auto sequential = s.OpenSequentialReadAsync().get();
            Buffer b(16);
            auto got = sequential.ReadAsync(b, 16, InputStreamOptions::None).get();
            check("open_sequential_read_async", got.Length() == 4 && got.data()[3] == 'y');
            sequential.Close();
        }));
        show("OpenTransactedWriteAsync", hresult_of([&] {
            auto transaction = s.OpenTransactedWriteAsync().get();
            auto ts = transaction.Stream();
            info("transaction stream: size %llu position %llu", (unsigned long long)ts.Size(), (unsigned long long)ts.Position());
            DataWriter writer(ts);
            writer.WriteString(L"new");
            writer.StoreAsync().get();
            writer.DetachStream();
            info("before the commit: on disk %zu bytes, stream size %llu", read_file_bytes(s_path).size(), (unsigned long long)ts.Size());
            transaction.CommitAsync().get();
            transaction.Close();
            auto on_disk = read_file_bytes(s_path);
            std::string text(on_disk.begin(), on_disk.end());
            check("transacted_write_starts_from_the_content_and_commits", text == "newy");
        }));
        show("OpenReadAsync of a text file", hresult_of([&] {
            auto text_file = root.GetFileAsync(L"p.txt").get();
            auto typed = text_file.OpenReadAsync().get();
            info("OpenReadAsync of p.txt: content type '%s'", to_string(typed.ContentType()).c_str());
            typed.Close();
        }));
        check("stream_of_a_deleted_file_is_file_not_found", show("OpenAsync of a deleted file", hresult_of([&] {
            auto gone = root.CreateFileAsync(L"gone.bin").get();
            DeleteFileW((root_path + L"\\gone.bin").c_str());
            gone.OpenAsync(FileAccessMode::Read).get();
        })) == (int32_t)0x80070002);
    }
    catch (hresult_error const &e) { info("streams: exception 0x%08X", (unsigned)e.code()); check("streams_no_exception", false); }

    /* IStorageItem2 (GetParentAsync, IsEqual) and the publisher cache folders, as Windows 11 did (README) */
    {
        root.CreateFileAsync(L"f.txt", CreationCollisionOption::ReplaceExisting).get();
        root.CreateFileAsync(L"f2.txt", CreationCollisionOption::ReplaceExisting).get();
        root.CreateFolderAsync(L"psub", CreationCollisionOption::OpenIfExists).get().CreateFileAsync(L"g.txt", CreationCollisionOption::ReplaceExisting).get();
        auto pf = [&] { return root.GetFileAsync(L"f.txt").get(); };
        auto exists = [](std::wstring const &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
        /* the parent, or null; *hr is the error of GetParentAsync */
        auto parent_of = [&](char const *what, IStorageItem const &item, int32_t *hr)
        {
            StorageFolder parent{ nullptr };
            *hr = hresult_of([&] { parent = item.as<IStorageItem2>().GetParentAsync().get(); });
            info("parent of %s: hr 0x%08X %s '%s'", what, (unsigned)*hr, parent ? "folder" : "null",
                 parent ? to_string(parent.Path()).c_str() : "");
            return parent;
        };
        auto equal = [&](IStorageItem const &a, IStorageItem const &b, int32_t *hr)
        {
            bool same = false;
            *hr = hresult_of([&] { same = a.as<IStorageItem2>().IsEqual(b); });
            return same;
        };
        int32_t hr = 0, hr2 = 0;
        check("storage_items_have_istorageitem2", (bool)pf().try_as<IStorageItem2>() && (bool)root.try_as<IStorageItem2>());
        auto pa = parent_of("f.txt in LocalState", pf(), &hr);
        check("parent_of_a_file_is_its_folder", !hr && pa && std::wstring(pa.Path()) == root_path);
        auto pi = parent_of("g.txt in psub", root.GetFolderAsync(L"psub").get().GetFileAsync(L"g.txt").get(), &hr);
        check("parent_of_a_file_in_a_subfolder", !hr && pi && std::wstring(pi.Path()) == root_path + L"\\psub");
        auto ps = parent_of("psub in LocalState", root.GetFolderAsync(L"psub").get(), &hr);
        check("parent_of_a_subfolder", !hr && ps && std::wstring(ps.Path()) == root_path);
        bool none = !parent_of("LocalState", root, &hr) && !hr;
        none = !parent_of("TemporaryFolder", data.TemporaryFolder(), &hr) && !hr && none;
        none = !parent_of("LocalCacheFolder", data.LocalCacheFolder(), &hr) && !hr && none;
        none = !parent_of("InstalledLocation", Windows::ApplicationModel::Package::Current().InstalledLocation(), &hr) && !hr && none;
        check("parent_of_the_package_folders_is_null", none);
        /* an AppContainer cannot open C:\ (E_ACCESSDENIED on Windows); Wine has no such check: info only */
        info("GetFolderFromPathAsync(C:\\) hr 0x%08X", (unsigned)hresult_of([&] { StorageFolder::GetFolderFromPathAsync(L"C:\\").get(); }));

        auto a1 = pf();
        check("is_equal_same_file", equal(a1, pf(), &hr) && !hr);
        check("is_equal_other_file_is_false", !equal(a1, root.GetFileAsync(L"f2.txt").get(), &hr) && !hr);
        check("is_equal_same_folder", equal(root, data.LocalFolder(), &hr) && !hr && pa && equal(root, pa, &hr2) && !hr2);
        check("is_equal_ignores_case", equal(a1, StorageFile::GetFileFromPathAsync(root_path + L"\\F.TXT").get(), &hr) && !hr);
        check("is_equal_folder_and_file_is_false", !equal(root.GetFolderAsync(L"psub").get(), a1, &hr) && !hr);
        check("is_equal_null_is_invalid_arg", hresult_of([&] { a1.as<IStorageItem2>().IsEqual(nullptr); }) == (int32_t)0x80070057);

        /* the package declares one publisher cache folder, pcache (AppxManifest.xml): installing creates it */
        std::wstring family(Windows::ApplicationModel::Package::Current().Id().FamilyName());
        /* AppData\Local of the user, from LocalState's path (LOCALAPPDATA differs inside an AppContainer) */
        std::wstring local = root_path.substr(0, root_path.find(L"\\Packages\\"));
        std::wstring publishers = local + L"\\Publishers\\" + family.substr(family.rfind(L'_') + 1);
        StorageFolder cache{ nullptr };
        hr = hresult_of([&] { cache = data.GetPublisherCacheFolder(L"pcache"); });
        info("GetPublisherCacheFolder(pcache): hr 0x%08X '%s'", (unsigned)hr, cache ? to_string(cache.Path()).c_str() : "");
        check("publisher_cache_folder_path", !hr && cache && std::wstring(cache.Path()) == publishers + L"\\pcache");
        check("declared_publisher_cache_folder_exists", cache && exists(std::wstring(cache.Path())));
        if (cache)
        {
            check("publisher_cache_folder_is_writable", !hresult_of([&] { cache.CreateFileAsync(L"p.txt", CreationCollisionOption::ReplaceExisting).get(); }));
            check("parent_of_a_publisher_cache_folder_is_null", !parent_of("pcache", cache, &hr) && !hr);
            check("publisher_cache_folder_name_ignores_case", [&] { auto c = data.GetPublisherCacheFolder(L"PCACHE"); return c && c.as<IStorageItem2>().IsEqual(cache); }());
            check("clear_publisher_cache_folder", !hresult_of([&] { data.ClearPublisherCacheFolderAsync(L"pcache").get(); }) &&
                  exists(std::wstring(cache.Path())) && !exists(std::wstring(cache.Path()) + L"\\p.txt"));
        }
        StorageFolder other{ nullptr };
        hr = hresult_of([&] { other = data.GetPublisherCacheFolder(L"x"); });
        check("undeclared_publisher_cache_folder_is_given_but_does_not_exist",
              !hr && other && std::wstring(other.Path()) == publishers + L"\\x" && !exists(publishers + L"\\x"));
        check("publisher_cache_folder_empty_name_is_invalid_arg", hresult_of([&] { data.GetPublisherCacheFolder(L""); }) == (int32_t)0x80070057);
        hr = hresult_of([&] { data.ClearPublisherCacheFolderAsync(L"x").get(); });
        info("ClearPublisherCacheFolderAsync(x): hr 0x%08X, folder %s", (unsigned)hr, exists(publishers + L"\\x") ? "exists" : "missing");
        check("clear_undeclared_publisher_cache_folder_is_path_not_found", hr == (int32_t)0x80070003);
    }

    /* file queries (Windows.Storage.Search) on a folder of its own, which is not indexed:
     * q\{b.txt (0 bytes), a.txt (12), C.log (2), sub\{d.txt, e.log, inner\}, empty\}, modified in the order b, a, C */
    try
    {
        using namespace Windows::Storage::Search;
        auto q = root.CreateFolderAsync(L"q", CreationCollisionOption::ReplaceExisting).get();
        for (auto n : { L"b.txt", L"a.txt", L"C.log" }) q.CreateFileAsync(n).get();
        auto qs = q.CreateFolderAsync(L"sub").get();
        qs.CreateFileAsync(L"d.txt").get();
        qs.CreateFileAsync(L"e.log").get();
        qs.CreateFolderAsync(L"inner").get();
        q.CreateFolderAsync(L"empty").get();
        /* apart by more than the time granularity of a file system */
        Sleep(50);
        FileIO::WriteTextAsync(q.GetFileAsync(L"a.txt").get(), L"aaaaaaaaaaaa").get();
        Sleep(50);
        FileIO::WriteTextAsync(q.GetFileAsync(L"C.log").get(), L"cc").get();

        auto names_of = [](auto const &items)
        {
            std::string s;
            for (auto const &i : items) { if (!s.empty()) s += ","; s += to_string(i.Name()); }
            return s;
        };
        auto paths_of = [&](auto const &items)
        {
            std::string s;
            for (auto const &i : items)
            {
                if (!s.empty()) s += ",";
                std::wstring p(i.Path());
                s += to_string(p.substr(p.find(L"\\q\\") + 3));
            }
            return s;
        };
        auto sort_of = [](QueryOptions const &o)
        {
            std::string s;
            for (auto const &e : o.SortOrder()) s += to_string(e.PropertyName) + (e.AscendingOrder ? "+ " : "- ");
            return s;
        };
        auto types = [](std::initializer_list<hstring> list) { return single_threaded_vector<hstring>(std::vector<hstring>(list)); };
        int32_t const invalid = (int32_t)0x80070057;

        check("query_supported_common_file_queries", q.IsCommonFileQuerySupported(CommonFileQuery::DefaultQuery) &&
              q.IsCommonFileQuerySupported(CommonFileQuery::OrderByName) && q.IsCommonFileQuerySupported(CommonFileQuery::OrderBySearchRank) &&
              !q.IsCommonFileQuerySupported(CommonFileQuery::OrderByTitle) && !q.IsCommonFileQuerySupported(CommonFileQuery::OrderByMusicProperties) &&
              !q.IsCommonFileQuerySupported(CommonFileQuery::OrderByDate));
        check("query_supported_common_folder_queries", q.IsCommonFolderQuerySupported(CommonFolderQuery::DefaultQuery) &&
              !q.IsCommonFolderQuerySupported(CommonFolderQuery::GroupByYear) && !q.IsCommonFolderQuerySupported(CommonFolderQuery::GroupByType));
        check("query_indexed_state_is_not_indexed", q.GetIndexedStateAsync().get() == IndexedState::NotIndexed);

        /* QueryOptions */
        QueryOptions def;
        check("query_options_defaults", def.FolderDepth() == FolderDepth::Shallow && def.IndexerOption() == IndexerOption::DoNotUseIndexer &&
              def.DateStackOption() == DateStackOption::None && def.FileTypeFilter().Size() == 0 && sort_of(def) == "System.ItemNameDisplay+ " &&
              def.UserSearchFilter().empty() && def.ApplicationSearchFilter().empty() && def.GroupPropertyName().empty() && q.AreQueryOptionsSupported(def));
        check("query_options_vector_class_names", get_class_name(def.SortOrder()) == L"Windows.Storage.Search.SortEntryVector" &&
              get_class_name(def.FileTypeFilter()) == L"Windows.Storage.Pickers.FileExtensionVector");
        static const struct { CommonFileQuery query; FolderDepth depth; IndexerOption indexer; const char *sort; } file_options[] =
        {
            { CommonFileQuery::DefaultQuery, FolderDepth::Shallow, IndexerOption::DoNotUseIndexer, "System.ItemNameDisplay+ " },
            { CommonFileQuery::OrderByName, FolderDepth::Deep, IndexerOption::UseIndexerWhenAvailable, "System.ItemNameDisplay+ " },
            { CommonFileQuery::OrderByTitle, FolderDepth::Deep, IndexerOption::OnlyUseIndexer, "System.Title+ " },
            { CommonFileQuery::OrderByMusicProperties, FolderDepth::Deep, IndexerOption::OnlyUseIndexer,
              "System.Music.DisplayArtist+ System.Music.AlbumTitle+ System.Music.TrackNumber+ System.Title+ " },
            { CommonFileQuery::OrderBySearchRank, FolderDepth::Deep, IndexerOption::UseIndexerWhenAvailable,
              "System.Search.Rank- System.DateModified- System.ItemNameDisplay+ " },
            { CommonFileQuery::OrderByDate, FolderDepth::Deep, IndexerOption::OnlyUseIndexer, "System.ItemDate- " },
        };
        bool same = true;
        for (auto const &f : file_options)
        {
            QueryOptions o(f.query, types({ L".txt" }));
            if (o.FolderDepth() != f.depth || o.IndexerOption() != f.indexer || o.FileTypeFilter().Size() != 1 || sort_of(o) != f.sort)
            {
                info("QueryOptions(%d): depth %d indexer %d sort '%s'", (int)f.query, (int)o.FolderDepth(), (int)o.IndexerOption(), sort_of(o).c_str());
                same = false;
            }
        }
        check("query_options_of_common_file_queries", same);
        static const struct { int query; const wchar_t *group; DateStackOption stack; const char *sort; } folder_options[] =
        {
            { 100, L"System.ItemDate", DateStackOption::Year, "System.ItemDate- " },
            { 101, L"System.ItemDate", DateStackOption::Month, "System.ItemDate- " },
            { 102, L"System.Music.DisplayArtist", DateStackOption::None, "System.Music.DisplayArtist+ " },
            { 103, L"System.Music.AlbumTitle", DateStackOption::None, "System.Music.AlbumTitle+ System.Music.DisplayArtist+ " },
            { 104, L"System.Music.AlbumArtist", DateStackOption::None, "System.Music.AlbumArtist+ " },
            { 105, L"System.Music.Composer", DateStackOption::None, "System.Music.Composer+ " },
            { 106, L"System.Music.Genre", DateStackOption::None, "System.Music.Genre+ " },
            { 107, L"System.Media.Year", DateStackOption::None, "System.Media.Year- " },
            { 108, L"System.Rating", DateStackOption::None, "System.Rating- " },
            { 109, L"System.Keywords", DateStackOption::None, "System.Keywords+ " },
            { 110, L"System.Author", DateStackOption::None, "System.Author+ " },
            { 111, L"System.ItemTypeText", DateStackOption::None, "System.ItemTypeText+ " },
        };
        same = true;
        for (auto const &f : folder_options)
        {
            QueryOptions o((CommonFolderQuery)f.query);
            if (o.FolderDepth() != FolderDepth::Deep || o.IndexerOption() != IndexerOption::OnlyUseIndexer || o.GroupPropertyName() != f.group ||
                o.DateStackOption() != f.stack || sort_of(o) != f.sort)
            {
                info("QueryOptions(folder %d): depth %d indexer %d group '%s' datestack %d sort '%s'", f.query, (int)o.FolderDepth(),
                     (int)o.IndexerOption(), to_string(o.GroupPropertyName()).c_str(), (int)o.DateStackOption(), sort_of(o).c_str());
                same = false;
            }
        }
        check("query_options_of_folder_groupings", same);
        check("query_options_of_the_default_folder_query", [&] { QueryOptions o(CommonFolderQuery::DefaultQuery);
              return o.FolderDepth() == FolderDepth::Shallow && o.GroupPropertyName().empty() && o.SortOrder().Size() == 1; }());
        check("query_file_type_without_a_dot_is_invalid_arg",
              hresult_of([&] { QueryOptions(CommonFileQuery::DefaultQuery, types({ L"txt" })); }) == invalid &&
              hresult_of([&] { QueryOptions o; o.FileTypeFilter().Append(L"txt"); }) == invalid);
        check("query_file_type_star_and_null_are_accepted", !hresult_of([&] { QueryOptions(CommonFileQuery::DefaultQuery, types({ L"*" })); }) &&
              !hresult_of([&] { QueryOptions(CommonFileQuery::DefaultQuery, nullptr); }));

        /* the folder's own queries */
        check("query_get_files", names_of(q.GetFilesAsync().get()) == "a.txt,b.txt,C.log" &&
              names_of(q.GetFilesAsync(CommonFileQuery::DefaultQuery).get()) == "a.txt,b.txt,C.log");
        check("query_get_files_order_by_name_is_deep", paths_of(q.GetFilesAsync(CommonFileQuery::OrderByName).get()) ==
              "a.txt,b.txt,C.log,sub\\d.txt,sub\\e.log");
        check("query_get_files_unsupported_is_invalid_arg", hresult_of([&] { q.GetFilesAsync(CommonFileQuery::OrderByDate); }) == invalid);
        check("query_get_files_pages", names_of(q.GetFilesAsync(CommonFileQuery::DefaultQuery, 1, 2).get()) == "b.txt,C.log" &&
              q.GetFilesAsync(CommonFileQuery::DefaultQuery, 5, 2).get().Size() == 0);
        check("query_get_folders", names_of(q.GetFoldersAsync(CommonFolderQuery::DefaultQuery).get()) == "empty,sub" &&
              hresult_of([&] { q.GetFoldersAsync(CommonFolderQuery::GroupByType); }) == invalid);
        check("query_get_items_lists_folders_first", names_of(q.GetItemsAsync().get()) == "empty,sub,a.txt,b.txt,C.log" &&
              names_of(q.GetItemsAsync(1, 2).get()) == "sub,a.txt");

        /* StorageFileQueryResult */
        auto r = q.CreateFileQuery();
        check("file_query_result", get_class_name(r) == L"Windows.Storage.Search.StorageFileQueryResult" && r.Folder().as<IStorageItem2>().IsEqual(q) &&
              r.GetItemCountAsync().get() == 3 && names_of(r.GetFilesAsync().get()) == "a.txt,b.txt,C.log");
        check("file_query_result_pages", names_of(r.GetFilesAsync(1, 1).get()) == "b.txt" && r.GetFilesAsync(0, 0).get().Size() == 0 &&
              r.GetFilesAsync(9, 1).get().Size() == 0);
        check("file_query_current_options_are_copies", [&] { auto o = r.GetCurrentQueryOptions();
              return o != r.GetCurrentQueryOptions() && o.FolderDepth() == FolderDepth::Shallow && o.SortOrder().Size() == 1; }());
        /* the first item whose shown name (without the extension) is not before the value; "b" < "B" < "C" */
        check("find_start_index_compares_shown_names", r.FindStartIndexAsync(box_value(L"b")).get() == 1 &&
              r.FindStartIndexAsync(box_value(L"bb")).get() == 2 && r.FindStartIndexAsync(box_value(L"B")).get() == 2 &&
              r.FindStartIndexAsync(box_value(L"zz")).get() == UINT32_MAX && r.FindStartIndexAsync(box_value(L"c.log")).get() == UINT32_MAX &&
              r.FindStartIndexAsync(box_value(1)).get() == 0);
        check("unsupported_query_is_made_and_fails_when_read", [&] { auto x = q.CreateFileQuery(CommonFileQuery::OrderByDate);
              return hresult_of([&] { x.GetFilesAsync().get(); }) == invalid && hresult_of([&] { x.GetItemCountAsync().get(); }) == invalid; }());

        /* sorting and filters */
        auto sorted = [&](const wchar_t *prop, bool ascending)
        {
            QueryOptions o;
            o.SortOrder().Clear();
            o.SortOrder().Append(SortEntry{ prop, ascending });
            return names_of(q.CreateFileQueryWithOptions(o).GetFilesAsync().get());
        };
        check("query_sort_by_size", sorted(L"System.Size", false) == "a.txt,C.log,b.txt" && sorted(L"System.Size", true) == "b.txt,C.log,a.txt");
        check("query_sort_by_name_descending", sorted(L"System.ItemNameDisplay", false) == "C.log,b.txt,a.txt");
        check("query_sort_by_date_modified", sorted(L"System.DateModified", false) == "C.log,a.txt,b.txt");
        check("query_sort_by_other_properties_fails_when_read", hresult_of([&] { sorted(L"System.FileName", false); }) == invalid &&
              hresult_of([&] { sorted(L"System.ItemTypeText", true); }) == invalid);
        check("query_without_a_sort_is_by_name", [&] { QueryOptions o; o.SortOrder().Clear();
              return names_of(q.CreateFileQueryWithOptions(o).GetFilesAsync().get()) == "a.txt,b.txt,C.log"; }());
        check("query_sort_entries_after_the_name_change_nothing", [&] {
              QueryOptions size, name;
              size.SortOrder().Append(SortEntry{ L"System.Size", true });
              name.SortOrder().Append(SortEntry{ L"System.ItemNameDisplay", false });
              return names_of(q.CreateFileQueryWithOptions(size).GetFilesAsync().get()) == "a.txt,b.txt,C.log" &&
                     names_of(q.CreateFileQueryWithOptions(name).GetFilesAsync().get()) == "a.txt,b.txt,C.log"; }());
        QueryOptions deep_txt(CommonFileQuery::DefaultQuery, types({ L".txt" }));
        deep_txt.FolderDepth(FolderDepth::Deep);
        check("query_deep_file_types", [&] { auto x = q.CreateFileQueryWithOptions(deep_txt);
              return paths_of(x.GetFilesAsync().get()) == "a.txt,b.txt,sub\\d.txt" && x.GetItemCountAsync().get() == 3; }());
        check("query_file_types_ignore_case",
              names_of(q.CreateFileQueryWithOptions(QueryOptions(CommonFileQuery::DefaultQuery, types({ L".LOG" }))).GetFilesAsync().get()) == "C.log");
        check("query_user_search_filter", [&] { QueryOptions o; o.UserSearchFilter(L"a");
              return names_of(q.CreateFileQueryWithOptions(o).GetFilesAsync().get()) == "a.txt"; }());
        check("query_application_search_filter", [&] { QueryOptions o; o.ApplicationSearchFilter(L"System.FileName:~<\"b\"");
              return names_of(q.CreateFileQueryWithOptions(o).GetFilesAsync().get()) == "b.txt"; }());
        check("query_null_options_is_pointer_error", hresult_of([&] { q.CreateFileQueryWithOptions(nullptr); }) == (int32_t)0x80004003);
        {
            auto x = q.CreateFileQuery();
            x.GetFilesAsync().get();
            std::atomic<int> changed{ 0 };
            auto token = x.OptionsChanged([&](auto &&, auto &&) { changed++; });
            x.ApplyNewQueryOptions(deep_txt);
            auto files = paths_of(x.GetFilesAsync().get());
            Sleep(200);
            check("apply_new_query_options", files == "a.txt,b.txt,sub\\d.txt" && changed == 1);
            x.OptionsChanged(token);
        }

        /* folders and items */
        auto fr = q.CreateFolderQuery();
        check("folder_query_result", get_class_name(fr) == L"Windows.Storage.Search.StorageFolderQueryResult" && fr.GetItemCountAsync().get() == 2 &&
              names_of(fr.GetFoldersAsync().get()) == "empty,sub");
        check("folder_query_deep_sorts_across_levels", [&] { QueryOptions o(CommonFolderQuery::DefaultQuery); o.FolderDepth(FolderDepth::Deep);
              return names_of(q.CreateFolderQueryWithOptions(o).GetFoldersAsync().get()) == "empty,inner,sub"; }());
        check("folder_query_grouping_fails_when_read",
              hresult_of([&] { q.CreateFolderQuery(CommonFolderQuery::GroupByMonth).GetFoldersAsync().get(); }) == invalid);
        auto ir = q.CreateItemQuery();
        check("item_query_result", get_class_name(ir) == L"Windows.Storage.Search.StorageItemQueryResult" && ir.GetItemCountAsync().get() == 5 &&
              names_of(ir.GetItemsAsync().get()) == "empty,sub,a.txt,b.txt,C.log");
        check("item_query_deep_lists_all_folders_first", [&] { QueryOptions o; o.FolderDepth(FolderDepth::Deep);
              return paths_of(q.CreateItemQueryWithOptions(o).GetItemsAsync().get()) == "empty,sub\\inner,sub,a.txt,b.txt,C.log,sub\\d.txt,sub\\e.log"; }());
        check("item_query_file_types_apply_to_files_only",
              paths_of(q.CreateItemQueryWithOptions(QueryOptions(CommonFileQuery::DefaultQuery, types({ L".txt" }))).GetItemsAsync().get()) ==
              "empty,sub,a.txt,b.txt");

        /* ContentsChanged: once, from another thread, after a file is added */
        {
            auto x = q.CreateFileQuery();
            std::atomic<int> fired{ 0 };
            std::atomic<DWORD> thread{ 0 };
            auto token = x.ContentsChanged([&](auto &&, auto &&) { fired++; thread = GetCurrentThreadId(); });
            x.GetFilesAsync().get();
            q.CreateFileAsync(L"new.txt").get();
            for (int i = 0; i < 100 && !fired; i++) Sleep(20);
            Sleep(500);
            info("ContentsChanged: %d events", (int)fired);
            check("contents_changed_once_after_adding_a_file", fired == 1 && thread != GetCurrentThreadId());
            x.ContentsChanged(token);
        }
    }
    catch (hresult_error const &e)
    {
        info("queries: exception 0x%08X '%s'", (unsigned)e.code(), to_string(e.message()).c_str());
        check("queries_throw_no_exception", false);
    }

    /* thumbnails: icons for a text file and a folder, a 300x200 bitmap, an empty (unreadable) bitmap */
    try
    {
        using namespace Windows::Storage::FileProperties;
        auto th = root.CreateFolderAsync(L"th", CreationCollisionOption::ReplaceExisting).get();
        auto text = th.CreateFileAsync(L"t.txt").get();
        FileIO::WriteTextAsync(text, L"hello").get();
        auto folder = th.CreateFolderAsync(L"sub").get();
        auto empty = th.CreateFileAsync(L"e.bmp").get();
        auto picture = th.CreateFileAsync(L"p.bmp").get();
        {
            std::vector<uint8_t> bmp(54 + 900 * 200);
            BITMAPFILEHEADER file = { 0x4d42, (DWORD)bmp.size(), 0, 0, 54 };
            BITMAPINFOHEADER bih = { sizeof(bih), 300, 200, 1, 24 };
            memcpy(bmp.data(), &file, sizeof(file));
            memcpy(bmp.data() + sizeof(file), &bih, sizeof(bih));
            for (size_t i = 54; i < bmp.size(); i += 3) bmp[i + 2] = 0xff;
            FileIO::WriteBytesAsync(picture, bmp).get();
        }
        auto describe = [](StorageItemThumbnail const &t)
        {
            char s[160];
            if (!t) return std::string("null");
            snprintf(s, sizeof(s), "%s %ux%u %s %llu", t.Type() == ThumbnailType::Icon ? "icon" : "image", t.OriginalWidth(),
                     t.OriginalHeight(), to_string(t.ContentType()).c_str(), (unsigned long long)t.Size());
            return std::string(s);
        };
        auto icon = [](UINT32 n) { return "icon " + std::to_string(n) + "x" + std::to_string(n) + " image/bmp " + std::to_string(150 + n * n * 4); };

        auto t = text.GetThumbnailAsync(ThumbnailMode::ListView).get();
        info("thumbnail(text, list): %s", describe(t).c_str());
        check("thumbnail_class_and_list_view_icon", get_class_name(t) == L"Windows.Storage.FileProperties.StorageItemThumbnail" &&
              describe(t) == icon(40) && t.Position() == 0 && t.CanRead() && !t.CanWrite() && !t.ReturnedSmallerCachedSize());
        check("thumbnail_default_sizes_of_the_modes", describe(text.GetThumbnailAsync(ThumbnailMode::DocumentsView).get()) == icon(40) &&
              describe(text.GetThumbnailAsync(ThumbnailMode::PicturesView).get()) == icon(190) &&
              describe(text.GetThumbnailAsync(ThumbnailMode::SingleItem).get()) == icon(256));
        check("thumbnail_sizes_asked_and_limit", describe(text.GetThumbnailAsync(ThumbnailMode::ListView, 16).get()) == icon(16) &&
              describe(text.GetThumbnailAsync(ThumbnailMode::SingleItem, 100, ThumbnailOptions::ResizeThumbnail).get()) == icon(100) &&
              describe(text.GetThumbnailAsync(ThumbnailMode::ListView, 2000).get()) == icon(1600));
        {
            Buffer buffer(150);
            t.ReadAsync(buffer, 150, InputStreamOptions::None).get();
            auto p = buffer.data();
            auto file = (BITMAPFILEHEADER const *)p;
            auto v5 = (BITMAPV5HEADER const *)(p + sizeof(BITMAPFILEHEADER));
            auto masks = (DWORD const *)(v5 + 1);
            check("thumbnail_bitmap_layout", buffer.Length() == 150 && file->bfType == 0x4d42 && file->bfOffBits == 150 &&
                  file->bfSize == 6550 && v5->bV5Size == 124 && v5->bV5Width == 40 && v5->bV5Height == 40 && v5->bV5BitCount == 32 &&
                  v5->bV5Compression == BI_BITFIELDS && v5->bV5RedMask == 0xff0000 && v5->bV5AlphaMask == 0xff000000 &&
                  v5->bV5CSType == LCS_WINDOWS_COLOR_SPACE && masks[0] == 0xff && masks[1] == 0xff00 && masks[2] == 0xff0000 &&
                  t.Position() == 150);
        }
        check("thumbnail_is_read_only_and_clones_as_a_thumbnail",
              hresult_of([&] { t.WriteAsync(Buffer(4)).get(); }) == (int32_t)0x80030005 &&
              get_class_name(t.CloneStream()) == L"Windows.Storage.FileProperties.StorageItemThumbnail" && t.CloneStream().Size() == 6550);
        /* a packaged process gets the error from the operation (an unpackaged one from the call) */
        auto invalid = (int32_t)0x80070057;
        check("thumbnail_bad_mode_size_or_option_fails_when_read",
              hresult_of([&] { text.GetThumbnailAsync((ThumbnailMode)6, 100, ThumbnailOptions::None); }) == 0 &&
              hresult_of([&] { text.GetThumbnailAsync((ThumbnailMode)6, 100, ThumbnailOptions::None).get(); }) == invalid &&
              hresult_of([&] { text.GetThumbnailAsync(ThumbnailMode::SingleItem, 100, (ThumbnailOptions)8).get(); }) == invalid &&
              hresult_of([&] { text.GetThumbnailAsync(ThumbnailMode::ListView, 2000, ThumbnailOptions::ResizeThumbnail).get(); }) == invalid);
        check("thumbnail_of_a_folder", describe(folder.GetThumbnailAsync(ThumbnailMode::ListView).get()) == icon(40) &&
              !folder.GetThumbnailAsync(ThumbnailMode::PicturesView).get() && !folder.GetThumbnailAsync(ThumbnailMode::VideosView).get());
        auto p64 = picture.GetThumbnailAsync(ThumbnailMode::SingleItem, 64, ThumbnailOptions::ResizeThumbnail).get();
        info("thumbnail(picture, 64 resize): %s", describe(p64).c_str());
        check("thumbnail_of_a_picture_is_scaled", p64 && p64.Type() == ThumbnailType::Image && p64.OriginalWidth() == 64 &&
              p64.OriginalHeight() == 43 && [&] { auto x = picture.GetThumbnailAsync(ThumbnailMode::SingleItem, 1000).get();
              return x && x.Type() == ThumbnailType::Image && x.OriginalWidth() == 300 && x.OriginalHeight() == 200; }());
        check("thumbnail_of_an_unreadable_picture", !empty.GetThumbnailAsync(ThumbnailMode::ListView).get() &&
              describe(empty.GetThumbnailAsync(ThumbnailMode::SingleItem).get()) == icon(256));
    }
    catch (hresult_error const &e)
    {
        info("thumbnails: exception 0x%08X '%s'", (unsigned)e.code(), to_string(e.message()).c_str());
        check("thumbnails_throw_no_exception", false);
    }

    /* pickers: defaults, the values they refuse, and a pick from this thread, which has no window to own the dialog */
    try
    {
        using namespace Windows::Storage::Pickers;
        using Windows::Foundation::Collections::IIterable;
        using Windows::Foundation::Collections::IKeyValuePair;
        using Windows::Foundation::Collections::IVector;
        auto try_hr = [](auto call) -> int32_t { try { call(); return 0; } catch (hresult_error const &e) { return e.code(); } };
        auto invalid = (int32_t)0x80070057, fail = (int32_t)0x80004005;
        auto no_window = (int32_t)0x80070578;
        /* the call's error, or else the operation's: the call returns and the operation fails without a window */
        auto pick = [&](auto start) -> std::pair<int32_t, int32_t> {
            try
            {
                auto op = start();
                auto status = op.wait_for(std::chrono::seconds(5));
                if (status == AsyncStatus::Started) { op.Cancel(); return { 0, 1 }; }
                return { 0, status == AsyncStatus::Error ? (int32_t)op.ErrorCode() : 0 };
            }
            catch (hresult_error const &e) { return { e.code(), 0 }; }
        };
        auto list = [](std::initializer_list<hstring> v) { auto c = single_threaded_vector<hstring>(); for (auto &s : v) c.Append(s); return c; };

        FileOpenPicker open;
        check("picker_open_defaults", open.ViewMode() == PickerViewMode::List &&
              open.SuggestedStartLocation() == PickerLocationId::DocumentsLibrary && open.CommitButtonText().empty() &&
              open.FileTypeFilter().Size() == 0 && open.SettingsIdentifier().empty() &&
              get_class_name(open) == L"Windows.Storage.Pickers.FileOpenPicker" &&
              get_class_name(open.FileTypeFilter()) == L"Windows.Storage.Pickers.FileExtensionVector");
        check("picker_open_needs_a_file_type", pick([&] { return open.PickSingleFileAsync(); }).first == fail &&
              pick([&] { return open.PickMultipleFilesAsync(); }).first == fail);
        bool extensions = true;
        for (auto [f, hr] : std::initializer_list<std::pair<wchar_t const *, int32_t>>{ { L"txt", invalid }, { L".txt", 0 }, { L"*", 0 },
             { L"*.txt", invalid }, { L"", invalid }, { L".", 0 }, { L".t xt", 0 }, { L".TXT", 0 }, { L".tar.gz", invalid } })
        {
            int32_t got = try_hr([&] { open.FileTypeFilter().Append(f); });
            if (got != hr) { info("filter append '%s' = 0x%08X", to_string(hstring(f)).c_str(), (unsigned)got); extensions = false; }
        }
        check("picker_file_types_are_star_or_one_dot_extensions", extensions && open.FileTypeFilter().Size() == 5 &&
              try_hr([&] { open.FileTypeFilter().InsertAt(0, L"txt"); }) == invalid &&
              try_hr([&] { open.FileTypeFilter().SetAt(0, L"txt"); }) == invalid &&
              try_hr([&] { open.FileTypeFilter().ReplaceAll({ L"txt" }); }) == 0);
        auto view_hr = try_hr([&] { open.ViewMode((PickerViewMode)7); });
        auto start_99 = try_hr([&] { open.SuggestedStartLocation((PickerLocationId)99); });
        auto start_minus = try_hr([&] { open.SuggestedStartLocation((PickerLocationId)-1); });
        auto start_unspecified = try_hr([&] { open.SuggestedStartLocation(PickerLocationId::Unspecified); });
        check("picker_view_and_start_location_are_checked", view_hr == invalid && start_99 == invalid &&
              start_minus == invalid && start_unspecified == invalid &&
              open.SuggestedStartLocation() == PickerLocationId::DocumentsLibrary);
        auto commit_hr = try_hr([&] { open.CommitButtonText(L"Go"); });
        auto settings_hr = try_hr([&] { open.SettingsIdentifier(L"a b"); }) | try_hr([&] { open.SettingsIdentifier(L"a\\b"); }) |
                           try_hr([&] { open.SettingsIdentifier(hstring(std::wstring(100, L'a'))); });
        check("picker_commit_text_and_settings_take_any_string", commit_hr == 0 && settings_hr == 0 &&
              open.CommitButtonText() == L"Go" && open.SettingsIdentifier() == hstring(std::wstring(100, L'a')));
        FileOpenPicker open2;
        open2.FileTypeFilter().Append(L".txt");
        auto single = pick([&] { return open2.PickSingleFileAsync(); });
        auto multiple = pick([&] { return open2.PickMultipleFilesAsync(); });
        check("picker_open_without_a_window_fails_in_the_operation", single.first == 0 && single.second == no_window &&
              multiple.first == 0 && multiple.second == no_window);

        FileSavePicker save;
        auto choices = save.FileTypeChoices();
        check("picker_save_defaults", save.SuggestedStartLocation() == PickerLocationId::DocumentsLibrary &&
              save.CommitButtonText().empty() && choices.Size() == 0 && save.DefaultFileExtension().empty() &&
              save.SuggestedFileName().empty() && !save.SuggestedSaveFile() && save.SettingsIdentifier().empty() &&
              get_class_name(save) == L"Windows.Storage.Pickers.FileSavePicker" &&
              get_class_name(choices) == L"Windows.Storage.Pickers.FilePickerFileTypesOrderedMap");
        check("picker_save_needs_a_choice", pick([&] { return save.PickSaveFileAsync(); }).first == fail);
        auto text_hr = try_hr([&] { choices.Insert(L"Text", list({ L"txt" })); });
        auto empty_hr = try_hr([&] { choices.Insert(L"Empty", list({})); });
        auto unnamed_hr = try_hr([&] { choices.Insert(L"", list({ L".a" })); });
        auto star_hr = try_hr([&] { choices.Insert(L"Star", list({ L"*" })); });
        auto text2_hr = try_hr([&] { choices.Insert(L"Text2", list({ L".txt" })); });
        check("picker_save_choices_are_checked", text_hr == invalid && empty_hr == fail && unnamed_hr == 0 && star_hr == invalid &&
              text2_hr == 0 && choices.Size() == 2 && !choices.HasKey(L"Text") && choices.HasKey(L"") &&
              choices.Lookup(L"Text2").Size() == 1 &&
              get_class_name(choices.Lookup(L"Text2")) == L"Windows.Storage.Pickers.FileExtensionVector" &&
              try_hr([&] { choices.Lookup(L"Text2").Append(L"x"); }) == invalid);
        check("picker_save_choices_are_not_iterable", try_hr([&] { choices.First(); }) == (int32_t)0x80004002 &&
              !choices.try_as<IIterable<IKeyValuePair<hstring, IVector<hstring>>>>() &&
              try_hr([&] { choices.GetView(); }) == (int32_t)0x80004001);
        auto again_hr = try_hr([&] { choices.Insert(L"Text2", list({ L".md" })); });
        auto size_after_again = choices.Size();
        auto first_after_again = choices.Lookup(L"Text2").GetAt(0);
        auto remove_hr = try_hr([&] { choices.Remove(L"Text2"); });
        auto size_after_remove = choices.Size();
        auto first_after_remove = choices.Lookup(L"Text2").GetAt(0);
        check("picker_save_choices_append_a_name_given_again", again_hr == 0 && size_after_again == 3 &&
              first_after_again == L".txt" && remove_hr == 0 && size_after_remove == 2 && first_after_remove == L".md" &&
              try_hr([&] { choices.Remove(L""); }) == 0 && try_hr([&] { choices.Remove(L"none"); }) == fail);
        auto ext_bad = try_hr([&] { save.DefaultFileExtension(L"txt"); });
        auto ext_good = try_hr([&] { save.DefaultFileExtension(L".txt"); });
        auto ext_now = save.DefaultFileExtension();
        check("picker_save_default_extension_is_checked_and_kept", ext_bad == invalid && ext_good == 0 && ext_now == L".txt");
        auto names = try_hr([&] { save.SuggestedFileName(L"a\\b"); }) | try_hr([&] { save.SuggestedFileName(L"a?.txt"); }) |
                     try_hr([&] { save.SuggestedFileName(L"note"); }) | try_hr([&] { save.SuggestedSaveFile(nullptr); }) |
                     try_hr([&] { save.SuggestedSaveFile(a); });
        check("picker_save_suggestions_take_anything", names == 0 && save.SuggestedFileName() == L"note" &&
              try_hr([&] { save.SuggestedStartLocation((PickerLocationId)99); }) == invalid);
        FileSavePicker save2;
        save2.FileTypeChoices().Insert(L"Text", list({ L".txt" }));
        auto saved = pick([&] { return save2.PickSaveFileAsync(); });
        check("picker_save_without_a_window_fails_in_the_operation", saved.first == 0 && saved.second == no_window);

        FolderPicker folder;
        check("picker_folder_defaults", folder.ViewMode() == PickerViewMode::List &&
              folder.SuggestedStartLocation() == PickerLocationId::DocumentsLibrary && folder.CommitButtonText().empty() &&
              folder.FileTypeFilter().Size() == 0 && folder.SettingsIdentifier().empty() &&
              get_class_name(folder) == L"Windows.Storage.Pickers.FolderPicker");
        auto folder_pick = pick([&] { return folder.PickSingleFolderAsync(); });
        check("picker_folder_needs_no_file_type", folder_pick.first == 0 && folder_pick.second == no_window &&
              try_hr([&] { folder.FileTypeFilter().Append(L"txt"); }) == invalid);
    }
    catch (hresult_error const &e)
    {
        info("pickers: exception 0x%08X '%s'", (unsigned)e.code(), to_string(e.message()).c_str());
        check("pickers_throw_no_exception", false);
    }
    check_change_tracker();
    data.ClearAsync(ApplicationDataLocality::Local).get();
    put("READY");
    put("Uninitialize");
}

/* resources mode: package resources (MRT) through resources.pri: ResourceLoader, ResourceManager, ResourceContext,
 * candidates and qualifiers. The strings are in tests/uwp/u1_1/resources, the images are made by package.ps1. The
 * checks are from what Windows 11 did (tests/uwp/u1_1/README.md). */
static void run_resources()
{
    using namespace Windows::ApplicationModel::Resources;
    using namespace Windows::ApplicationModel::Resources::Core;
    using namespace Windows::Foundation;
    auto text = [](hstring const &s) { return to_string(s); };
    auto value = [](ResourceCandidate const &c) { return c ? c.ValueAsString() : hstring(L"(null)"); };
    auto attempt = [&](char const *what, auto call) -> std::string {
        try { std::string v = text(call()); info("%s = '%s'", what, v.c_str()); return v; }
        catch (hresult_error const &e) { info("%s threw 0x%08X", what, (unsigned)e.code()); return "!" + hex(e.code()); }
    };
    std::string name = text(Windows::ApplicationModel::Package::Current().Id().Name());
    std::string root = text(Windows::ApplicationModel::Package::Current().InstalledLocation().Path());
    auto with = [&](wchar_t const *qualifier, wchar_t const *v, wchar_t const *resource) {
        ResourceContext c = ResourceContext::GetForViewIndependentUse();
        c.QualifierValues().Insert(qualifier, v);
        auto r = text(value(ResourceManager::Current().MainResourceMap().GetValue(resource, c)));
        info("GetValue(%s, %s=%s) = '%s'", to_string(hstring(resource)).c_str(), to_string(hstring(qualifier)).c_str(), to_string(hstring(v)).c_str(), r.c_str());
        return r;
    };

    /* ResourceLoader: names are relative to its map (Resources by default), a leading slash makes them absolute;
     * MakePri turns the dots of a .resw name into slashes; missing names give an empty string */
    ResourceLoader loader = ResourceLoader::GetForViewIndependentUse();
    check("loader_get_string", attempt("GetString(Greeting)", [&] { return loader.GetString(L"Greeting"); }) == "Hello");
    check("loader_dots_of_the_resw_are_slashes",
          attempt("GetString(Button.Content)", [&] { return loader.GetString(L"Button.Content"); }) == "" &&
          attempt("GetString(Button/Content)", [&] { return loader.GetString(L"Button/Content"); }) == "Press me");
    check("loader_non_ascii", loader.GetString(L"Accented") == hstring(std::wstring(L"caf") + wchar_t(0xE9) + L" " + wchar_t(0x4E16)));
    check("loader_missing_is_empty", attempt("GetString(Missing)", [&] { return loader.GetString(L"Missing"); }) == "");
    check("loader_names_are_relative_to_its_map",
          attempt("GetString(Resources/Greeting)", [&] { return loader.GetString(L"Resources/Greeting"); }) == "" &&
          attempt("GetString(/Resources/Greeting)", [&] { return loader.GetString(L"/Resources/Greeting"); }) == "Hello");
    check("loader_empty_name_is_invalid", attempt("GetString(empty)", [&] { return loader.GetString(L""); }) == "!0x80070057");
    check("loader_is_case_insensitive", attempt("GetString(greeting)", [&] { return loader.GetString(L"greeting"); }) == "Hello");
    check("loader_of_another_map",
          attempt("Other: GetString(Title)", [&] { return ResourceLoader::GetForViewIndependentUse(L"Other").GetString(L"Title"); }) == "Other title" &&
          attempt("Other: GetString(Greeting)", [&] { return ResourceLoader::GetForViewIndependentUse(L"Other").GetString(L"Greeting"); }) == "" &&
          attempt("Resources: GetString(Greeting)", [&] { return ResourceLoader::GetForViewIndependentUse(L"Resources").GetString(L"Greeting"); }) == "Hello");
    check("loader_of_a_missing_map_fails",
          attempt("Nope: GetString(Title)", [&] { return ResourceLoader::GetForViewIndependentUse(L"Nope").GetString(L"Title"); }) == "!0x80073B1F");
    check("loader_string_for_uri",
          attempt("GetStringForUri(ms-resource:///Resources/Greeting)", [&] { return loader.GetStringForUri(Uri(L"ms-resource:///Resources/Greeting")); }) == "Hello" &&
          attempt("GetStringForUri(ms-resource:Greeting)", [&] { return loader.GetStringForUri(Uri(L"ms-resource:Greeting")); }) == "Hello" &&
          attempt("GetStringForUri(ms-resource:///Other/Title)", [&] { return loader.GetStringForUri(Uri(L"ms-resource:///Other/Title")); }) == "Other title" &&
          attempt("GetStringForUri(ms-resource://name/Resources/Greeting)", [&] {
              return loader.GetStringForUri(Uri(hstring(L"ms-resource://") + Windows::ApplicationModel::Package::Current().Id().Name() + L"/Resources/Greeting")); }) == "Hello");
    check("loader_string_for_reference",
          attempt("GetStringForReference(ms-resource:///Resources/Greeting)", [&] { return ResourceLoader::GetStringForReference(Uri(L"ms-resource:///Resources/Greeting")); }) == "Hello");
    check("loader_constructors",
          attempt("ResourceLoader().GetString(Greeting)", [&] { return ResourceLoader().GetString(L"Greeting"); }) == "Hello" &&
          attempt("ResourceLoader(Other).GetString(Title)", [&] { return ResourceLoader(L"Other").GetString(L"Title"); }) == "Other title");

    /* ResourceManager and the main map: the strings and every file of the package */
    ResourceManager manager = ResourceManager::Current();
    ResourceMap map = manager.MainResourceMap();
    info("MainResourceMap.Size = %u", map.Size());
    for (auto const &pair : map) info("  key '%s' uri '%s' candidates %u", text(pair.Key()).c_str(),
                                      text(pair.Value().Uri().AbsoluteUri()).c_str(), pair.Value().Candidates().Size());
    check("main_map_uri", map.Uri().AbsoluteUri() == to_hstring("ms-resource://" + name + "/"));
    check("main_map_holds_strings_and_files", map.Size() == 10 && map.HasKey(L"Files/view.exe") && map.HasKey(L"Files/Assets/pic.png"));
    check("all_resource_maps_is_the_package", manager.AllResourceMaps().Size() == 1 && manager.AllResourceMaps().HasKey(to_hstring(name)));
    check("main_map_has_strings", map.HasKey(L"Resources/Greeting") && map.HasKey(L"Other/Title") && !map.HasKey(L"Resources/Missing"));
    check("main_map_get_value", attempt("GetValue(Resources/Greeting)", [&] { return value(map.GetValue(L"Resources/Greeting")); }) == "Hello");
    check("main_map_name_forms",
          attempt("GetValue(/Resources/Greeting)", [&] { return value(map.GetValue(L"/Resources/Greeting")); }) == "Hello" &&
          attempt("GetValue(ms-resource:///Resources/Greeting)", [&] { return value(map.GetValue(L"ms-resource:///Resources/Greeting")); }) == "Hello");
    check("main_map_missing_is_null",
          attempt("GetValue(Greeting)", [&] { return value(map.GetValue(L"Greeting")); }) == "(null)" &&
          attempt("GetValue(Resources/Missing)", [&] { return value(map.GetValue(L"Resources/Missing")); }) == "(null)");
    check("subtree",
          attempt("GetSubtree(Resources).GetValue(Greeting)", [&] { return value(map.GetSubtree(L"Resources").GetValue(L"Greeting")); }) == "Hello" &&
          attempt("GetSubtree(Resources).Uri", [&] { return map.GetSubtree(L"Resources").Uri().AbsoluteUri(); }) == "ms-resource://" + name + "/Resources/");
    check("subtree_of_nothing_is_null", !map.GetSubtree(L"Nope"));
    check("file_resource_is_a_path_in_the_package",
          attempt("GetValue(Files/Assets/pic.png)", [&] { return value(map.GetValue(L"Files/Assets/pic.png")); }) == root + "\\Assets\\pic.scale-100.png" &&
          map.GetValue(L"Files/Assets/pic.png").Kind() == ResourceCandidateKind::File &&
          attempt("GetValue(Files/logo.png)", [&] { return value(map.GetValue(L"Files/logo.png")); }) == root + "\\logo.png");
    check("file_resource_name_has_no_qualifier",
          attempt("GetValue(Files/Assets/pic.scale-200.png)", [&] { return value(map.GetValue(L"Files/Assets/pic.scale-200.png")); }) == "(null)");

    /* the default context */
    ResourceContext context = ResourceContext::GetForViewIndependentUse();
    for (auto const &pair : context.QualifierValues()) info("default qualifier %s = '%s'", text(pair.Key()).c_str(), text(pair.Value()).c_str());
    {
        std::string langs;
        for (auto const &l : context.Languages()) langs += text(l) + " ";
        info("default context languages: %s", langs.c_str());
    }
    check("default_context_qualifiers", context.QualifierValues().Size() == 12 && context.QualifierValues().HasKey(L"Language") &&
          context.QualifierValues().HasKey(L"Scale") && context.QualifierValues().HasKey(L"DeviceFamily") &&
          context.QualifierValues().Lookup(L"Contrast") == L"standard");

    /* candidates */
    NamedResource greeting = map.Lookup(L"Resources/Greeting");
    std::string seen;
    for (auto const &c : greeting.Candidates())
    {
        std::string qualifiers;
        for (auto const &q : c.Qualifiers())
            qualifiers += text(q.QualifierName()) + "=" + text(q.QualifierValue()) + (q.IsDefault() ? " default" : "") + "; ";
        info("  candidate '%s' kind %d default %d: %s", text(c.ValueAsString()).c_str(), (int)c.Kind(), (int)c.IsDefault(), qualifiers.c_str());
        seen += text(c.ValueAsString()) + "|" + qualifiers;
    }
    check("string_candidates_and_qualifiers", greeting.Candidates().Size() == 2 &&
          seen == "Hello|Language=en-US default; Hallo|Language=de-DE; ");
    check("named_resource_resolve", greeting.Resolve().ValueAsString() == L"Hello" && greeting.Resolve().Kind() == ResourceCandidateKind::String);
    check("named_resource_resolve_all", greeting.ResolveAll().Size() == 2);
    check("named_resource_uri", greeting.Uri().AbsoluteUri() == to_hstring("ms-resource://" + name + "/Resources/Greeting"));
    {
        NamedResource pic = map.Lookup(L"Files/Assets/pic.png");
        std::string files;
        for (auto const &c : pic.Candidates())
        {
            for (auto const &q : c.Qualifiers()) files += text(q.QualifierName()) + "=" + text(q.QualifierValue()) + " ";
            files += text(c.ValueAsString()).substr(root.size()) + "; ";
        }
        info("pic candidates: %s", files.c_str());
        check("file_candidates_and_qualifiers", files == "Scale=100 \\Assets\\pic.scale-100.png; Scale=200 \\Assets\\pic.scale-200.png; ");
        check("file_candidate_as_storage_file", attempt("pic GetValueAsFileAsync", [&] { return pic.Resolve().GetValueAsFileAsync().get().Path(); }) ==
              root + "\\Assets\\pic.scale-100.png");
    }

    /* contexts: the language picks a candidate (a neutral or other region of the same language matches), the scale
     * picks the next bigger image, else the biggest */
    check("context_language", with(L"Language", L"de-DE", L"Resources/Greeting") == "Hallo");
    check("context_falls_back_to_the_default_language", with(L"Language", L"de-DE", L"Resources/Farewell") == "Goodbye");
    check("context_language_matches_neutral_and_regions", with(L"Language", L"de", L"Resources/Greeting") == "Hallo" &&
          with(L"Language", L"de-AT", L"Resources/Greeting") == "Hallo");
    check("context_language_list", with(L"Language", L"fr-FR;de-DE", L"Resources/Greeting") == "Hallo");
    check("context_unknown_language_gives_the_default", with(L"Language", L"ja-JP", L"Resources/Greeting") == "Hello");
    check("context_scale", with(L"Scale", L"200", L"Files/Assets/pic.png") == root + "\\Assets\\pic.scale-200.png" &&
          with(L"Scale", L"100", L"Files/Assets/pic.png") == root + "\\Assets\\pic.scale-100.png");
    check("context_scale_rounds_up", with(L"Scale", L"150", L"Files/Assets/pic.png") == root + "\\Assets\\pic.scale-200.png" &&
          with(L"Scale", L"400", L"Files/Assets/pic.png") == root + "\\Assets\\pic.scale-200.png");
    check("default_context_is_not_changed", attempt("GetValue(Resources/Greeting) default context",
          [&] { return value(map.GetValue(L"Resources/Greeting")); }) == "Hello");
    check("context_languages_property", attempt("Languages=de-DE then GetValue", [&] {
        ResourceContext c = ResourceContext::GetForViewIndependentUse();
        c.Languages(single_threaded_vector<hstring>({ L"de-DE" }).GetView());
        return value(map.GetValue(L"Resources/Greeting", c)); }) == "Hallo");
    check("unknown_qualifier_can_be_set", attempt("Insert(Bogus)", [&] {
        ResourceContext c = ResourceContext::GetForViewIndependentUse(); c.QualifierValues().Insert(L"Bogus", L"x"); return hstring(L"ok"); }) == "ok");
    check("new_context_has_the_defaults", attempt("ResourceContext() Greeting", [&] { ResourceContext c; return value(map.GetValue(L"Resources/Greeting", c)); }) == "Hello");
    /* every GetForViewIndependentUse is the same context: the loader sees the language set above */
    check("view_independent_context_is_shared", attempt("loader after the context changes", [&] {
        return ResourceLoader::GetForViewIndependentUse().GetString(L"Greeting"); }) == "Hallo");
    put("READY");
    put("Uninitialize");
}

static void run_pkgapi()
{
    auto show = [](char const *name, LONG rc) { info("%s -> %ld", name, (long)rc); };

    UINT32 count = 0, length = 0;
    struct { UINT32 flags; char const *name; } variants[] = {
        { 0, "none" }, { PACKAGE_FILTER_HEAD, "HEAD" }, { PACKAGE_FILTER_DIRECT, "DIRECT" },
        { PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, "HEAD|DIRECT" }, { PACKAGE_FILTER_HEAD | PACKAGE_INFORMATION_FULL, "HEAD|FULL" },
        { PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_FILTER_RESOURCE | PACKAGE_FILTER_BUNDLE, "all filters" } };
    for (auto const &v : variants)
    {
        length = 0; count = 99;
        LONG rc = GetCurrentPackageInfo(v.flags, &length, nullptr, &count);
        info("GetCurrentPackageInfo(%s) size query -> %ld, length %u, count %u", v.name, (long)rc, length, count);
        if (rc != ERROR_INSUFFICIENT_BUFFER) continue;
        std::vector<BYTE> buffer(length);
        UINT32 got = length;
        rc = GetCurrentPackageInfo(v.flags, &got, buffer.data(), &count);
        info("GetCurrentPackageInfo(%s) -> %ld, length %u, count %u", v.name, (long)rc, got, count);
        if (rc != ERROR_SUCCESS) continue;
        auto *infos = reinterpret_cast<PACKAGE_INFO *>(buffer.data());
        for (UINT32 i = 0; i < count; ++i)
        {
            info("  [%u] flags %#x path %s", i, infos[i].flags, wide_to_utf8(infos[i].path).c_str());
            info("  [%u] full %s family %s", i, wide_to_utf8(infos[i].packageFullName).c_str(), wide_to_utf8(infos[i].packageFamilyName).c_str());
            auto const &id = infos[i].packageId;
            info("  [%u] id name %s publisher %s publisherId %s arch %u version %u.%u.%u.%u resource %s", i, wide_to_utf8(id.name).c_str(),
                 wide_to_utf8(id.publisher).c_str(), wide_to_utf8(id.publisherId).c_str(), id.processorArchitecture, id.version.Major,
                 id.version.Minor, id.version.Build, id.version.Revision, wide_to_utf8(id.resourceId).c_str());
        }
    }

    /* the same through the package info reference */
    auto full = query([](UINT32 *n, PWSTR p) { return GetCurrentPackageFullName(n, p); });
    PACKAGE_INFO_REFERENCE reference = nullptr;
    LONG rc = OpenPackageInfoByFullName(full.c_str(), 0, &reference);
    show("OpenPackageInfoByFullName", rc);
    if (rc == ERROR_SUCCESS)
    {
        length = 0; count = 99;
        rc = GetPackageInfo(reference, PACKAGE_FILTER_HEAD, &length, nullptr, &count);
        info("GetPackageInfo(HEAD) size query -> %ld, length %u, count %u", (long)rc, length, count);
        length = 0; count = 99;
        rc = GetPackageApplicationIds(reference, &length, nullptr, &count);
        info("GetPackageApplicationIds size query -> %ld, length %u, count %u", (long)rc, length, count);
        if (rc == ERROR_INSUFFICIENT_BUFFER)
        {
            std::vector<BYTE> buffer(length);
            rc = GetPackageApplicationIds(reference, &length, buffer.data(), &count);
            info("GetPackageApplicationIds -> %ld, count %u", (long)rc, count);
            auto *ids = reinterpret_cast<PCWSTR *>(buffer.data());
            for (UINT32 i = 0; rc == ERROR_SUCCESS && i < count; ++i) info("  application id %s", wide_to_utf8(ids[i]).c_str());
        }
        show("ClosePackageInfo", ClosePackageInfo(reference));
    }

    /* identity conversions */
    length = 0;
    rc = PackageIdFromFullName(full.c_str(), PACKAGE_INFORMATION_BASIC, &length, nullptr);
    info("PackageIdFromFullName(basic) size query -> %ld, length %u", (long)rc, length);
    std::vector<BYTE> id_buffer(length);
    rc = PackageIdFromFullName(full.c_str(), PACKAGE_INFORMATION_BASIC, &length, id_buffer.data());
    info("PackageIdFromFullName(basic) -> %ld", (long)rc);
    if (rc == ERROR_SUCCESS)
    {
        auto *id = reinterpret_cast<PACKAGE_ID *>(id_buffer.data());
        UINT32 n = 0;
        rc = PackageFullNameFromId(id, &n, nullptr);
        info("PackageFullNameFromId size query -> %ld, length %u", (long)rc, n);
        std::vector<wchar_t> text(n ? n : 1);
        rc = PackageFullNameFromId(id, &n, text.data());
        info("PackageFullNameFromId -> %ld, %s", (long)rc, wide_to_utf8(text.data()).c_str());
        n = 0;
        rc = PackageFamilyNameFromId(id, &n, nullptr);
        info("PackageFamilyNameFromId size query -> %ld, length %u", (long)rc, n);
        std::vector<wchar_t> family(n ? n : 1);
        rc = PackageFamilyNameFromId(id, &n, family.data());
        info("PackageFamilyNameFromId -> %ld, %s", (long)rc, wide_to_utf8(family.data()).c_str());
        UINT32 name_len = 0, publisher_len = 0;
        rc = PackageNameAndPublisherIdFromFamilyName(family.data(), &name_len, nullptr, &publisher_len, nullptr);
        info("PackageNameAndPublisherIdFromFamilyName size query -> %ld, %u, %u", (long)rc, name_len, publisher_len);
        std::vector<wchar_t> pname(name_len ? name_len : 1), ppub(publisher_len ? publisher_len : 1);
        rc = PackageNameAndPublisherIdFromFamilyName(family.data(), &name_len, pname.data(), &publisher_len, ppub.data());
        info("PackageNameAndPublisherIdFromFamilyName -> %ld, %s / %s", (long)rc, wide_to_utf8(pname.data()).c_str(), wide_to_utf8(ppub.data()).c_str());

        UINT32 packages = 0, buffer_len = 0;
        rc = GetPackagesByPackageFamily(family.data(), &packages, nullptr, &buffer_len, nullptr);
        info("GetPackagesByPackageFamily size query -> %ld, packages %u, buffer %u", (long)rc, packages, buffer_len);
        packages = 0; buffer_len = 0;
        rc = FindPackagesByPackageFamily(family.data(), PACKAGE_FILTER_HEAD | PACKAGE_INFORMATION_BASIC, &packages, nullptr, &buffer_len, nullptr, nullptr);
        info("FindPackagesByPackageFamily size query -> %ld, packages %u, buffer %u", (long)rc, packages, buffer_len);
    }

    /* paths */
    length = 0;
    rc = GetPackagePathByFullName(full.c_str(), &length, nullptr);
    info("GetPackagePathByFullName size query -> %ld, length %u", (long)rc, length);
    if (rc == ERROR_INSUFFICIENT_BUFFER)
    {
        std::vector<wchar_t> path(length);
        rc = GetPackagePathByFullName(full.c_str(), &length, path.data());
        info("GetPackagePathByFullName -> %ld, %s", (long)rc, wide_to_utf8(path.data()).c_str());
    }
    length = 0;
    rc = GetStagedPackagePathByFullName(full.c_str(), &length, nullptr);
    info("GetStagedPackagePathByFullName size query -> %ld, length %u", (long)rc, length);
    length = 0;
    rc = GetCurrentApplicationUserModelId(&length, nullptr);
    info("GetCurrentApplicationUserModelId size query -> %ld, length %u", (long)rc, length);
    if (rc == ERROR_INSUFFICIENT_BUFFER)
    {
        std::vector<wchar_t> aumid(length);
        rc = GetCurrentApplicationUserModelId(&length, aumid.data());
        info("GetCurrentApplicationUserModelId -> %ld, %s", (long)rc, wide_to_utf8(aumid.data()).c_str());
        UINT32 f = 0, a = 0;
        rc = ParseApplicationUserModelId(aumid.data(), &f, nullptr, &a, nullptr);
        info("ParseApplicationUserModelId size query -> %ld, %u, %u", (long)rc, f, a);
    }
    length = 0;
    rc = GetApplicationUserModelId(GetCurrentProcess(), &length, nullptr);
    info("GetApplicationUserModelId(process) size query -> %ld, length %u", (long)rc, length);
    length = 0;
    rc = GetPackageFamilyNameFromToken(nullptr, &length, nullptr);
    info("GetPackageFamilyNameFromToken(null) -> %ld", (long)rc);
    length = 0;
    rc = GetPackageFullName(nullptr, &length, nullptr);
    info("GetPackageFullName(null) -> %ld", (long)rc);
    length = 0;
    rc = GetCurrentPackageFullName(nullptr, nullptr);
    info("GetCurrentPackageFullName(null,null) -> %ld", (long)rc);
    /* names that are not installed, and invalid arguments */
    {
        wchar_t const *unknown_full = L"Nope.Package_1.0.0.0_x64__0123456789abc";
        wchar_t const *unknown_family = L"Nope.Package_0123456789abc";
        PACKAGE_INFO_REFERENCE ref = nullptr;
        info("OpenPackageInfoByFullName(unknown) -> %ld", (long)OpenPackageInfoByFullName(unknown_full, 0, &ref));
        info("OpenPackageInfoByFullName(garbage) -> %ld", (long)OpenPackageInfoByFullName(L"garbage", 0, &ref));
        info("OpenPackageInfoByFullName(null) -> %ld", (long)OpenPackageInfoByFullName(nullptr, 0, &ref));
        length = 0;
        info("GetPackagePathByFullName(unknown) -> %ld", (long)GetPackagePathByFullName(unknown_full, &length, nullptr));
        info("  length %u", length);
        length = 0;
        info("GetStagedPackagePathByFullName(unknown) -> %ld", (long)GetStagedPackagePathByFullName(unknown_full, &length, nullptr));
        UINT32 packages = 7, buffer_len = 7;
        LONG r2 = GetPackagesByPackageFamily(unknown_family, &packages, nullptr, &buffer_len, nullptr);
        info("GetPackagesByPackageFamily(unknown) -> %ld, packages %u, buffer %u", (long)r2, packages, buffer_len);
        packages = 7; buffer_len = 7;
        r2 = FindPackagesByPackageFamily(unknown_family, PACKAGE_FILTER_HEAD, &packages, nullptr, &buffer_len, nullptr, nullptr);
        info("FindPackagesByPackageFamily(unknown) -> %ld, packages %u, buffer %u", (long)r2, packages, buffer_len);
        packages = 7; buffer_len = 7;
        r2 = GetPackagesByPackageFamily(L"garbage", &packages, nullptr, &buffer_len, nullptr);
        info("GetPackagesByPackageFamily(garbage) -> %ld", (long)r2);
        length = 0; count = 7;
        info("GetCurrentPackageInfo(bad flags) -> %ld", (long)GetCurrentPackageInfo(0x80000000, &length, nullptr, &count));
        length = 0;
        info("GetCurrentPackageInfo(null count) -> %ld", (long)GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, &length, nullptr, nullptr));
        info("GetCurrentPackageInfo(null length) -> %ld", (long)GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, nullptr, nullptr, &count));
        length = 4; BYTE tiny[4];
        info("GetCurrentPackageInfo(small buffer) -> %ld, length %u", (long)GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, &length, tiny, &count), length);
        length = 1;
        info("GetCurrentPackageFullName(length 1, null buffer) -> %ld, length %u", (long)GetCurrentPackageFullName(&length, nullptr), length);
        UINT32 id_len = 0;
        info("PackageIdFromFullName(garbage) -> %ld", (long)PackageIdFromFullName(L"garbage", 0, &id_len, nullptr));
        UINT32 n = 0;
        info("PackageFamilyNameFromId(null) -> %ld", (long)PackageFamilyNameFromId(nullptr, &n, nullptr));
        info("ParseApplicationUserModelId(garbage) -> %ld", (long)ParseApplicationUserModelId(L"garbage", &n, nullptr, &n, nullptr));
        info("PackageNameAndPublisherIdFromFamilyName(garbage) -> %ld", (long)PackageNameAndPublisherIdFromFamilyName(L"garbage", &n, nullptr, &n, nullptr));
        UINT32 pn = 0, pp = 0;
        info("PackageNameAndPublisherIdFromFamilyName(unknown) -> %ld", (long)PackageNameAndPublisherIdFromFamilyName(unknown_family, &pn, nullptr, &pp, nullptr));
    }
    pkgapi_checks();
    put("READY");
    put("Uninitialize");
}

/* the 3D part of the present mode: a swap chain for the CoreWindow, five presented frames, a pixel read back */
static void present_frames(CoreWindow const &window, CoreDispatcher const &dispatcher, com_ptr<ID3D11Device> const &device,
                           com_ptr<ID3D11DeviceContext> const &context)
{
    HRESULT hr;
    auto dxgi = device.as<IDXGIDevice>();
    com_ptr<IDXGIAdapter> adapter;
    com_ptr<IDXGIFactory2> factory;
    check_hresult(dxgi->GetAdapter(adapter.put()));
    check_hresult(adapter->GetParent(IID_PPV_ARGS(factory.put())));

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    com_ptr<IDXGISwapChain1> chain;
    hr = factory->CreateSwapChainForCoreWindow(device.get(), static_cast<IUnknown *>(get_abi(window)), &desc, nullptr,
                                               chain.put());
    put("HRESULT CreateSwapChainForCoreWindow " + hex(hr));
    if (FAILED(hr)) return;
    DXGI_SWAP_CHAIN_DESC1 got = {};
    chain->GetDesc1(&got);
    info("swap chain: %ux%u format %u buffers %u", got.Width, got.Height, (unsigned)got.Format, got.BufferCount);
    info("after create: visible=%d", (int)window.Visible());

    bool pixels_ok = true;
    for (int frame = 0; frame < 5; ++frame)
    {
        com_ptr<ID3D11Texture2D> back;
        com_ptr<ID3D11RenderTargetView> view;
        check_hresult(chain->GetBuffer(0, IID_PPV_ARGS(back.put())));
        check_hresult(device->CreateRenderTargetView(back.get(), nullptr, view.put()));
        float color[4] = { 0.1f * frame, 0.3f, 0.6f, 1.f };
        context->ClearRenderTargetView(view.get(), color);

        /* screenshots do not capture a composed swap chain: read a pixel back before presenting */
        D3D11_TEXTURE2D_DESC td;
        back->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        com_ptr<ID3D11Texture2D> staging;
        if (SUCCEEDED(device->CreateTexture2D(&td, nullptr, staging.put())))
        {
            context->CopyResource(staging.get(), back.get());
            D3D11_MAPPED_SUBRESOURCE map;
            if (SUCCEEDED(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &map)))
            {
                auto pixel = static_cast<unsigned char const *>(map.pData);   /* B G R A */
                int want_r = (int)(color[0] * 255.f + 0.5f);
                if (std::abs(pixel[0] - 153) > 2 || std::abs(pixel[1] - 77) > 2 || std::abs(pixel[2] - want_r) > 2) pixels_ok = false;
                if (frame == 4) info("pixel after the last clear: B=%d G=%d R=%d A=%d", pixel[0], pixel[1], pixel[2], pixel[3]);
                context->Unmap(staging.get(), 0);
            }
            else pixels_ok = false;
        }
        else pixels_ok = false;
        hr = chain->Present(1, 0);
        char text[64];
        std::snprintf(text, sizeof(text), "Present %d %s", frame, hex(hr).c_str());
        record(text);
        pump(dispatcher, 100);
    }
    check("back_buffer_holds_the_cleared_colour", pixels_ok);
}

/* what Windows 11 did when the process lifetime manager suspended and resumed the view (plm.exe, or the window
 * minimized and restored by hand): tests/uwp/u1_1/README.md */
static void suspend_checks()
{
    std::lock_guard<std::mutex> guard(lock);
    int suspending = ::position(events, "Suspending"), resuming = ::position(events, "Resuming");
    int deferral = ::position(events, "Suspending deferral completing");
    check("suspending_raised_once", count(events, "Suspending") == 1);
    check("suspending_on_the_view_thread", suspending_thread == view_thread);
    check("suspending_deadline_is_about_5_s", suspending_deadline > 4000 && suspending_deadline <= 5000);
    check("suspending_deferral_completes_from_another_thread", deferral > suspending);
    check("resuming_after_the_suspension", resuming > deferral && deferral > 0);
    check("resuming_on_the_view_thread", resuming_thread == view_thread);
    int leaving = ::position(events, "LeavingBackground"), run = ::position(events, "Run"), visible = ::position(events, "Visible=1");
    check("leaving_background_at_launch_before_visible", leaving > run && leaving < visible);
    /* a hidden window enters the background before the suspension; a shown one leaves it after the resume */
    int entered = ::position(events, "EnteredBackground");
    check("entered_background_only_before_the_suspension", entered < 0 || entered < suspending);
    info("events: %s", join(events).c_str());
}

static void run_present(CoreWindow const &window)
{
    CoreDispatcher dispatcher = window.Dispatcher();
    auto bounds = window.Bounds();
    info("before: visible=%d bounds=%.0fx%.0f at %.0f,%.0f", (int)window.Visible(), bounds.Width, bounds.Height,
         bounds.X, bounds.Y);
    window.Activate();
    pump(dispatcher, 500);
    info("after Activate and 500 ms: visible=%d", (int)window.Visible());

    com_ptr<ID3D11Device> device;
    com_ptr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put());
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put());
    put("HRESULT D3D11CreateDevice " + hex(hr));
    if (SUCCEEDED(hr)) present_frames(window, dispatcher, device, context);
    else info("no 3D device: the swap chain and the pixel check are skipped");
    info("after presenting: visible=%d", (int)window.Visible());
    pump(dispatcher, 3000);   /* the window is still opening on screen */
    auto now = window.Bounds();
    info("bounds now %.0fx%.0f at %.0f,%.0f", now.Width, now.Height, now.X, now.Y);
    auto position = window.PointerPosition();
    info("pointer position %.0f,%.0f", position.X, position.Y);
    put("READY");
    /* input injected by the host, or typed and clicked by hand (run-present.ps1 -Manual), arrives here */
    if (mode == "suspend")
    {
        /* suspended by the process lifetime manager (minimized by hand, or plm.exe suspend), then resumed: wait for the
         * Resuming event and 3 s more, 4 minutes at most */
        DWORD start = GetTickCount(), resumed = 0;
        while (GetTickCount() - start < 240000 && (!resumed || GetTickCount() - resumed < 3000))
        {
            pump(dispatcher, 100);
            std::lock_guard<std::mutex> guard(lock);
            if (!resumed && ::position(events, "Resuming") >= 0) resumed = GetTickCount();
        }
    }
    else pump(dispatcher, 30000);
    info("end: visible=%d", (int)window.Visible());
    if (mode == "present") present_checks();
    if (mode == "suspend") suspend_checks();
    CoreApplication::Exit();
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessUntilQuit);
}

static void run_checks(CoreWindow const &window)
{
    CoreDispatcher dispatcher = window.Dispatcher();
    auto bounds = window.Bounds();
    info("window before Activate: visible=%d bounds=%.0fx%.0f at %.0f,%.0f", (int)window.Visible(), bounds.Width,
         bounds.Height, bounds.X, bounds.Y);

    check("dispatcher_access_on_view_thread", dispatcher.HasThreadAccess());
    check("window_invisible_before_activate", !window.Visible());

    /* from another thread: no access, no window, and ProcessEvents is refused */
    bool other_access = true, other_window_is_null = false;
    int32_t other_hr = 0;
    std::thread([&] {
        other_access = dispatcher.HasThreadAccess();
        other_window_is_null = CoreWindow::GetForCurrentThread() == nullptr;
        try { dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent); }
        catch (hresult_error const &e) { other_hr = e.code(); }
    }).join();
    check("dispatcher_no_access_from_other_thread", !other_access);
    check("no_window_on_other_thread", other_window_is_null);
    check("process_events_refused_on_other_thread", (uint32_t)other_hr == 0x8001010E);

    /* Activate: on an unlocked desktop it shows the window (Visible=1, WindowActivated, InputEnabled, no
     * SizeChanged); with the desktop locked the window stays invisible and nothing is raised. What happens
     * depends on the desktop, so it is observed here and asserted in the present mode only. */
    window.Activate();
    pump(dispatcher, 1000);
    info("after Activate and 1 s: visible=%d", (int)window.Visible());
    {
        std::lock_guard<std::mutex> guard(lock);
        info("window events after Activate: Visible=1 x%d, WindowActivated x%d, SizeChanged x%d", count(events, "Visible=1"),
             count(events, "WindowActivated"), count(events, "SizeChanged"));
    }

    /* the application cannot close the window of its view */
    int32_t close_hr = 0;
    try { window.Close(); }
    catch (hresult_error const &e) { close_hr = e.code(); }
    check("close_is_refused", (uint32_t)close_hr == 0x8000000E);
    {
        std::lock_guard<std::mutex> guard(lock);
        check("window_not_closed_by_close", count(events, "Closed") == 0);
    }

    /* priorities: the highest first, in order of queueing within one priority; idle last */
    auto mark = [](char const *name) { return [name] { std::lock_guard<std::mutex> guard(lock); order.push_back(name); }; };
    dispatcher.RunAsync(CoreDispatcherPriority::Low, mark("low"));
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("normal1"));
    dispatcher.RunAsync(CoreDispatcherPriority::High, mark("high"));
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("normal2"));
    dispatcher.RunIdleAsync([](IdleDispatchedHandlerArgs const &args) {
        std::lock_guard<std::mutex> guard(lock);
        order.push_back(args.IsDispatcherIdle() ? "idle(idle)" : "idle(busy)");
    });
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    {
        std::lock_guard<std::mutex> guard(lock);
        info("dispatch order: %s", join(order).c_str());
        check("dispatch_priority_order", order == std::vector<std::string>{"high", "normal1", "normal2", "low", "idle(idle)"});
        order.clear();
    }

    /* ProcessOneIfPresent returns at once with nothing queued; with two items queued it runs both */
    DWORD start = GetTickCount();
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessOneIfPresent);
    check("process_one_if_present_does_not_wait", GetTickCount() - start < 1000);
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("a"));
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("b"));
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessOneIfPresent);
    {
        std::lock_guard<std::mutex> guard(lock);
        info("after ProcessOneIfPresent with a and b queued: [%s]", join(order).c_str());
        check("process_one_if_present_runs_the_pending_items", order == std::vector<std::string>{"a", "b"});
    }
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    {
        std::lock_guard<std::mutex> guard(lock);
        check("process_all_if_present_after_that_runs_nothing", order.size() == 2);
        order.clear();
    }

    /* RunAsync from another thread runs on the view thread, and its Completed handler too */
    DWORD worker_id = 0, callback_thread = 0;
    bool completed_on_view_thread = false;
    Windows::Foundation::IAsyncAction from_worker{ nullptr };
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread worker([&] {
        worker_id = GetCurrentThreadId();
        from_worker = dispatcher.RunAsync(CoreDispatcherPriority::Normal, [&] { callback_thread = GetCurrentThreadId(); });
        from_worker.Completed([&](Windows::Foundation::IAsyncAction const &, Windows::Foundation::AsyncStatus) {
            completed_on_view_thread = GetCurrentThreadId() == view_thread;
        });
        SetEvent(ready);
    });
    WaitForSingleObject(ready, 10000);
    worker.join();
    CloseHandle(ready);
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    check("run_async_from_other_thread_runs_on_view_thread", callback_thread == view_thread && callback_thread != worker_id);
    check("run_async_action_completes", from_worker && from_worker.Status() == Windows::Foundation::AsyncStatus::Completed);
    check("run_async_completed_handler_on_view_thread", completed_on_view_thread);

    /* ProcessOneAndAllPending with nothing queued: observed, not asserted (it returned at once here, and waited
     * for an event in another run) */
    {
        DWORD begin = GetTickCount();
        dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending);
        info("ProcessOneAndAllPending with nothing queued: %lu ms", (unsigned long)(GetTickCount() - begin));
    }

    /* items queued by a running item run in the same pass, the highest priority first */
    {
        std::lock_guard<std::mutex> guard(lock);
        order.clear();
    }
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, [&, dispatcher] {
        { std::lock_guard<std::mutex> guard(lock); order.push_back("n1"); }
        dispatcher.RunAsync(CoreDispatcherPriority::High, mark("high-from-n1"));
        dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("normal-from-n1"));
    });
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, mark("n2"));
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    {
        std::lock_guard<std::mutex> guard(lock);
        info("queued by a running item, one ProcessAllIfPresent: [%s]", join(order).c_str());
        check("items_queued_by_a_running_item_run_by_priority",
              order == std::vector<std::string>{"n1", "high-from-n1", "n2", "normal-from-n1"});
        order.clear();
    }

    /* a canceled action does not run */
    bool canceled_ran = false;
    auto canceled = dispatcher.RunAsync(CoreDispatcherPriority::Normal, [&] { canceled_ran = true; });
    canceled.Cancel();
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    check("canceled_action_does_not_run", !canceled_ran && canceled.Status() == Windows::Foundation::AsyncStatus::Canceled);

    /* the end: positive ends the application with CoreApplication.Exit from a dispatcher callback, return
     * returns from Run; a watchdog (in Run) reports a view that does not end */
    if (mode == "return") return;
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, [] {
        try { CoreApplication::Exit(); record("Exit returned"); }
        catch (hresult_error const &e)
        {
            char text[64];
            std::snprintf(text, sizeof(text), "Exit threw 0x%08X", (unsigned)e.code());
            record(text);
        }
    });
    dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessUntilQuit);
    record("ProcessUntilQuit returned");
}

struct App : implements<App, IFrameworkViewSource, IFrameworkView>
{
    IFrameworkView CreateView()
    {
        record("CreateView");
        return *this;
    }

    void Initialize(CoreApplicationView const &view)
    {
        view_thread = GetCurrentThreadId();
        record("Initialize");
        check("callbacks_not_on_the_calling_thread", view_thread != main_thread);
        view.Activated([](CoreApplicationView const &, IActivatedEventArgs const &args) {
            record("ViewActivated");
            auto launch = args.try_as<ILaunchActivatedEventArgs>();
            check("launch_activation_kind", args.Kind() == ActivationKind::Launch);
            info("previous execution state: %d", (int)args.PreviousExecutionState());   /* 0 on a first launch, not stable on Windows */
            check("launch_arguments_are_the_activation_arguments", launch &&
                  to_string(launch.Arguments()).find(to_string(hstring(package_full_name))) != std::string::npos);
            check("launch_tile_id_is_the_application_id", launch && launch.TileId() == hstring(application_id));
            check("launch_has_a_splash_screen", args.SplashScreen() != nullptr);
            info("activation: arguments=\"%s\" tile=\"%s\"", launch ? to_string(launch.Arguments()).c_str() : "",
                 launch ? to_string(launch.TileId()).c_str() : "");
        });
        CoreApplication::Exiting([](IInspectable const &, IInspectable const &) {
            record("Exiting");
            /* in the return mode the process may end before this runs, so only Exit's Exiting is asserted */
            if (mode == "return") return;
            std::lock_guard<std::mutex> guard(lock);
            check("exiting_raised_on_the_calling_thread", GetCurrentThreadId() == main_thread);
            check("exiting_raised_before_the_window_closes", position(events, "Closed") < 0);
        });
        CoreApplication::Suspending([](IInspectable const &, Windows::ApplicationModel::SuspendingEventArgs const &args) {
            if (!presenting()) { record("Suspending"); return; }
            /* present mode: what the suspension carries (measured by hand: minimize the window, wait, restore it) */
            auto operation = args.SuspendingOperation();
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(operation.Deadline() - winrt::clock::now()).count();
            char text[96];
            std::snprintf(text, sizeof(text), "Suspending deadline_in=%lld ms", (long long)left);
            suspending_thread = GetCurrentThreadId();
            suspending_deadline = left;
            record(text);
            record("Suspending");
            auto deferral = operation.GetDeferral();   /* the application is not suspended until this completes */
            std::thread([deferral] { Sleep(1500); record("Suspending deferral completing"); deferral.Complete(); }).detach();
        });
        CoreApplication::Resuming([](IInspectable const &, IInspectable const &) { resuming_thread = GetCurrentThreadId(); record("Resuming"); });
        CoreApplication::EnteredBackground([](IInspectable const &, Windows::ApplicationModel::EnteredBackgroundEventArgs const &) {
            record("EnteredBackground");
        });
        CoreApplication::LeavingBackground([](IInspectable const &, Windows::ApplicationModel::LeavingBackgroundEventArgs const &) {
            record("LeavingBackground");
        });
        check("view_is_main", view.IsMain());
        check("view_is_not_hosted", !view.IsHosted());
    }

    void SetWindow(CoreWindow const &window)
    {
        record("SetWindow");
        check("set_window_is_window_of_thread", window == CoreWindow::GetForCurrentThread());
        window.Activated([](CoreWindow const &, WindowActivatedEventArgs const &args) {
            record(args.WindowActivationState() == CoreWindowActivationState::CodeActivated ? "WindowActivated" :
                   args.WindowActivationState() == CoreWindowActivationState::PointerActivated ? "WindowActivated(pointer)" : "WindowDeactivated");
        });
        window.VisibilityChanged([](CoreWindow const &, VisibilityChangedEventArgs const &args) {
            record(args.Visible() ? "Visible=1" : "Visible=0");
        });
        window.Closed([](CoreWindow const &, CoreWindowEventArgs const &) {
            record("Closed");   /* after Exit the process may end at any time: observed, not asserted */
        });
        window.SizeChanged([](CoreWindow const &, WindowSizeChangedEventArgs const &args) {
            record("SizeChanged");
            info("SizeChanged: %.0fx%.0f", args.Size().Width, args.Size().Height);
        });
        if (presenting())
        {
            auto pointer = [](char const *name) {
                return [name](CoreWindow const &, PointerEventArgs const &args) {
                    auto point = args.CurrentPoint();
                    char text[160];
                    std::snprintf(text, sizeof(text), "%s id=%u pos=%.0f,%.0f device=%d left=%d wheel=%d mods=%u", name,
                                  point.PointerId(), point.Position().X, point.Position().Y,
                                  (int)point.PointerDevice().PointerDeviceType(), (int)point.Properties().IsLeftButtonPressed(),
                                  point.Properties().MouseWheelDelta(), (unsigned)args.KeyModifiers());
                    record(text);
                };
            };
            window.PointerEntered(pointer("PointerEntered"));
            window.PointerExited(pointer("PointerExited"));
            window.PointerMoved(pointer("PointerMoved"));
            window.PointerPressed(pointer("PointerPressed"));
            window.PointerReleased(pointer("PointerReleased"));
            window.PointerWheelChanged(pointer("PointerWheelChanged"));
            window.PointerCaptureLost(pointer("PointerCaptureLost"));
            auto key = [](char const *name) {
                return [name](CoreWindow const &, KeyEventArgs const &args) {
                    auto status = args.KeyStatus();
                    char text[160];
                    std::snprintf(text, sizeof(text), "%s vk=%d scan=%u extended=%d repeat=%u down=%d released=%d", name,
                                  (int)args.VirtualKey(), status.ScanCode, (int)status.IsExtendedKey, status.RepeatCount,
                                  (int)status.WasKeyDown, (int)status.IsKeyReleased);
                    record(text);
                };
            };
            window.KeyDown(key("KeyDown"));
            window.KeyUp(key("KeyUp"));
            window.CharacterReceived([](CoreWindow const &, CharacterReceivedEventArgs const &args) {
                char text[64];
                std::snprintf(text, sizeof(text), "CharacterReceived code=%u", args.KeyCode());
                record(text);
            });
            window.Dispatcher().AcceleratorKeyActivated([](CoreDispatcher const &, AcceleratorKeyEventArgs const &args) {
                auto status = args.KeyStatus();
                char text[160];
                std::snprintf(text, sizeof(text), "Accelerator type=%d vk=%d scan=%u extended=%d repeat=%u menu=%d down=%d released=%d",
                              (int)args.EventType(), (int)args.VirtualKey(), status.ScanCode, (int)status.IsExtendedKey,
                              status.RepeatCount, (int)status.IsMenuKeyDown, (int)status.WasKeyDown, (int)status.IsKeyReleased);
                record(text);
                /* what a handled accelerator event holds back: the key-down of X, the character y, the key-up of Z */
                auto type = args.EventType();
                int vk = (int)args.VirtualKey();
                if ((type == CoreAcceleratorKeyEventType::KeyDown && vk == 'X') ||
                    (type == CoreAcceleratorKeyEventType::Character && vk == 'y') ||
                    (type == CoreAcceleratorKeyEventType::KeyUp && vk == 'Z'))
                {
                    args.Handled(true);
                    record("Handled");
                }
            });
            window.InputEnabled([](CoreWindow const &, InputEnabledEventArgs const &args) {
                record(args.InputEnabled() ? "InputEnabled=1" : "InputEnabled=0");
            });
        }
    }

    void Load(hstring const &entry_point)
    {
        record("Load");
        check("load_gets_the_manifest_entry_point", entry_point == L"view.App");
    }

    void Run()
    {
        record("Run");
        {
            std::lock_guard<std::mutex> guard(lock);
            check("launch_activation_before_run", count(events, "ViewActivated") == 1);
        }
        {
            std::lock_guard<std::mutex> guard(lock);
            int create = position(events, "CreateView"), init = position(events, "Initialize"),
                set = position(events, "SetWindow"), load = position(events, "Load"),
                activated = position(events, "ViewActivated"), run = position(events, "Run");
            check("lifecycle_order", create >= 0 && create < init && init < set && set < load && load < activated &&
                  activated < run);
            check("lifecycle_each_callback_once", count(events, "CreateView") == 1 && count(events, "Initialize") == 1 &&
                  count(events, "SetWindow") == 1 && count(events, "Load") == 1 && count(events, "Run") == 1);
        }
        check("view_current_is_main_view", CoreApplication::GetCurrentView() == CoreApplication::MainView());
        std::thread([] {
            Sleep(presenting() ? 100000 : 8000);
            put("TRACE WATCHDOG: the process was still running after Run");
            ExitProcess(3);
        }).detach();
        try
        {
            if (presenting()) run_present(CoreWindow::GetForCurrentThread());
            else run_checks(CoreWindow::GetForCurrentThread());
        }
        catch (hresult_error const &e)
        {
            char text[64];
            std::snprintf(text, sizeof(text), "run_checks threw 0x%08X", (unsigned)e.code());
            record(text);
        }
        record("Run returning");
    }

    void Uninitialize()
    {
        record("Uninitialize");   /* after Run returns the process may end at any time: observed, not asserted */
    }
};

static std::wstring query_full_name()
{
    UINT32 length = 0;
    if (GetCurrentPackageFullName(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !length) return {};
    std::vector<wchar_t> buffer(length);
    if (GetCurrentPackageFullName(&length, buffer.data()) != ERROR_SUCCESS) return {};
    return buffer.data();
}

int wmain(int argc, wchar_t **argv)
{
    std::wstring out;
    package_full_name = query_full_name();
    if (argc == 4 && wcscmp(argv[1], L"unpackaged") == 0)
    {
        mode = "unpackaged";
        out = argv[2];
    }
    else
    {
        UINT32 length = 0;
        if (GetCurrentApplicationUserModelId(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER) return 2;
        std::vector<wchar_t> aumid(length);
        if (GetCurrentApplicationUserModelId(&length, aumid.data()) != ERROR_SUCCESS) return 2;
        std::wstring id = aumid.data();
        application_id = id.substr(id.find(L'!') + 1);
        mode = application_id == L"ViewSta" ? "sta" : application_id == L"ViewReturn" ? "return" :
               application_id == L"ViewStorage" ? "storage" : application_id == L"ViewResources" ? "resources" :
               application_id == L"ViewSettingsA" ? "settingsa" : application_id == L"ViewSettingsB" ? "settingsb" :
               application_id == L"ViewSettingsRead" ? "settingsread" :
               application_id == L"ViewSettingsW1" ? "settingsw1" :
               application_id == L"ViewSettingsW2" ? "settingsw2" :
               application_id == L"ViewSettingsCount" ? "settingscount" :
               application_id == L"ViewAppdata" ? "appdata" :
               application_id == L"ViewPkgapi" ? "pkgapi" : application_id == L"ViewPresent" ? "present" :
               application_id == L"ViewSuspend" ? "suspend" : application_id == L"View" ? "positive" : "";
        wchar_t dir[MAX_PATH];
        if (mode.empty() || !GetEnvironmentVariableW(L"LOCALAPPDATA", dir, ARRAYSIZE(dir))) return 2;
        out = std::wstring(dir) + L"\\view-" + std::wstring(mode.begin(), mode.end()) + L".txt";
    }
    if (!_wfreopen(out.c_str(), L"w", stdout)) return 3;
    setvbuf(stdout, nullptr, _IONBF, 0);
    main_thread = GetCurrentThreadId();
    start_tick = GetTickCount();

    init_apartment(mode == "sta" ? apartment_type::single_threaded : apartment_type::multi_threaded);
    if (mode == "unpackaged")
    {
        /* Windows terminates an unpackaged process that calls CoreApplication.Run (fast fail), so this control
         * is only run on Wine */
        check("no_package_identity", package_full_name.empty());
        HRESULT hr = S_OK;
        try { CoreApplication::Run(make<App>()); }
        catch (hresult_error const &e) { hr = e.code(); }
        put("HRESULT run_unpackaged " + hex(hr));
        check("run_unpackaged_fails", FAILED(hr));
        std::lock_guard<std::mutex> guard(lock);
        check("run_unpackaged_calls_nothing", events.empty());
        return failures ? 1 : 0;
    }

    if (mode == "pkgapi" || mode == "appdata" || mode == "storage" || mode == "resources" ||
        mode == "settingsa" || mode == "settingsb" || mode == "settingsread" ||
        mode == "settingsw1" || mode == "settingsw2" || mode == "settingscount")
    {
        check("package_identity", !package_full_name.empty());
        try
        {
            if (mode == "pkgapi") run_pkgapi();
            else if (mode == "storage") run_storage();
            else if (mode == "resources") run_resources();
            else if (mode == "settingsa") run_settings_a();
            else if (mode == "settingsb") run_settings_b();
            else if (mode == "settingsread") run_settings_read();
            else if (mode == "settingsw1") run_settings_w1();
            else if (mode == "settingsw2") run_settings_w2();
            else if (mode == "settingscount") run_settings_count();
            else run_appdata();
        }
        catch (hresult_error const &e) { info("threw 0x%08X", (unsigned)e.code()); check("no_exception", false); put("READY"); put("Uninitialize"); }
        return 0;
    }
    check("package_identity", !package_full_name.empty());
    info("package full name: %s", to_string(hstring(package_full_name)).c_str());
    HRESULT hr = S_OK;
    try { CoreApplication::Run(make<App>()); }
    catch (hresult_error const &e) { hr = e.code(); }
    /* only reached when Run fails: in a single-threaded apartment, or if the view failed */
    info("CoreApplication.Run returned %s on thread %s", hex(hr).c_str(), thread_name());
    if (mode == "sta")
    {
        put("HRESULT run_sta " + hex(hr));
        check("run_in_sta_fails", FAILED(hr));
        std::lock_guard<std::mutex> guard(lock);
        check("run_in_sta_calls_nothing", events.empty());
    }
    else check("run_does_not_return_after_a_view", false);
    info("wmain returning %d", failures ? 1 : 0);
    return failures ? 1 : 0;
}
