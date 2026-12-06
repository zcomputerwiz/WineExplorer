/*
 * WineExplorer app services probe: output and value helpers shared by appsvc.exe and companion.exe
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
 * Output: one file per process, unbuffered, one whole line per write (a process may end at any time). RESULT lines
 * are what was measured and must be the same on every run (the expected lists are the sorted RESULT lines of the
 * Windows runs); INFO and EVENT lines carry times, process ids and order, and are not compared.
 */

#pragma once

#include <windows.h>
#include <appmodel.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <share.h>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.AppService.h>
#include <winrt/Windows.Storage.h>

using namespace winrt;
using namespace Windows::Foundation;
using namespace Windows::Foundation::Collections;
using namespace Windows::ApplicationModel::AppService;

namespace probe {

inline std::mutex out_lock;
inline FILE *out_file;
inline DWORD start_tick = GetTickCount();
inline std::wstring own_family;   /* the package family of this process, empty without identity */

inline void put(std::string const &line)
{
    std::lock_guard<std::mutex> guard(out_lock);
    if (!out_file) return;
    std::fputs((line + "\n").c_str(), out_file);
}

inline void result(std::string const &key, std::string const &value) { put("RESULT " + key + " " + value); }
inline void result(std::string const &key, long long value) { result(key, std::to_string(value)); }

inline void info(char const *fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    put(std::string("INFO +") + std::to_string(GetTickCount() - start_tick) + "ms " + line);
}

inline void trace(std::string const &name)
{
    put("EVENT +" + std::to_string(GetTickCount() - start_tick) + "ms tid=" + std::to_string(GetCurrentThreadId()) +
        " " + name);
}

inline std::string hex(HRESULT hr)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", (unsigned)hr);
    return text;
}

inline std::string narrow(std::wstring_view text) { return to_string(text); }

/* a package family as it may be compared across machines: this package's own family is "<own>" */
inline std::string family_label(hstring const &family)
{
    if (family.empty()) return "<none>";
    if (!own_family.empty() && _wcsicmp(family.c_str(), own_family.c_str()) == 0) return "<own>";
    return narrow(family);
}

inline bool open_output(std::wstring const &path)
{
    /* shared for reading: the runner copies the files of processes that are still alive */
    if (!(out_file = _wfsopen(path.c_str(), L"w", _SH_DENYNO))) return false;
    setvbuf(out_file, nullptr, _IONBF, 0);
    return true;
}

/* the package's LocalState folder: shared by every process of the package, AppContainer or full trust */
inline std::wstring local_state(std::wstring const &name)
{
    return std::wstring(Windows::Storage::ApplicationData::Current().LocalFolder().Path()) + L"\\" + name;
}

inline std::wstring query_family()
{
    UINT32 length = 0;
    if (GetCurrentPackageFamilyName(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !length) return {};
    std::vector<wchar_t> buffer(length);
    if (GetCurrentPackageFamilyName(&length, buffer.data()) != ERROR_SUCCESS) return {};
    return buffer.data();
}

inline std::wstring query_app_id()
{
    UINT32 length = 0;
    if (GetCurrentApplicationUserModelId(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !length) return {};
    std::vector<wchar_t> buffer(length);
    if (GetCurrentApplicationUserModelId(&length, buffer.data()) != ERROR_SUCCESS) return {};
    std::wstring id = buffer.data();
    return id.substr(id.find(L'!') + 1);
}

/* a value as text, with its type: "Int32:-5", "String:\"x\"", "set{a=...,b=...}", "null" */
inline std::string describe(IInspectable const &value);

template <typename T, typename F> std::string join_array(com_array<T> const &items, F each)
{
    std::string text = "[";
    for (uint32_t i = 0; i < items.size(); i++) text += (i ? "," : "") + each(items[i]);
    return text + "]";
}

inline std::string describe(IInspectable const &value)
{
    if (!value) return "null";
    if (auto set = value.try_as<IPropertySet>())
    {
        std::vector<std::pair<std::string, std::string>> items;
        for (auto const &pair : set) items.emplace_back(narrow(pair.Key()), describe(pair.Value()));
        std::sort(items.begin(), items.end());
        std::string text = "set{";
        for (size_t i = 0; i < items.size(); i++) text += (i ? "," : "") + items[i].first + "=" + items[i].second;
        return text + "}";
    }
    auto pv = value.try_as<IPropertyValue>();
    if (!pv) return "object:" + narrow(get_class_name(value));
    char text[160];
    auto num = [](auto v) { return std::to_string(v); };
    switch (pv.Type())
    {
    case PropertyType::UInt8: return "UInt8:" + num(pv.GetUInt8());
    case PropertyType::Int16: return "Int16:" + num(pv.GetInt16());
    case PropertyType::UInt16: return "UInt16:" + num(pv.GetUInt16());
    case PropertyType::Int32: return "Int32:" + num(pv.GetInt32());
    case PropertyType::UInt32: return "UInt32:" + num(pv.GetUInt32());
    case PropertyType::Int64: return "Int64:" + num(pv.GetInt64());
    case PropertyType::UInt64: return "UInt64:" + num(pv.GetUInt64());
    case PropertyType::Single: std::snprintf(text, sizeof(text), "Single:%g", pv.GetSingle()); return text;
    case PropertyType::Double: std::snprintf(text, sizeof(text), "Double:%g", pv.GetDouble()); return text;
    case PropertyType::Char16: return "Char16:" + num((int)pv.GetChar16());
    case PropertyType::Boolean: return std::string("Boolean:") + (pv.GetBoolean() ? "true" : "false");
    case PropertyType::String: return "String:\"" + narrow(pv.GetString()) + "\"";
    case PropertyType::Guid:
    {
        auto g = pv.GetGuid();
        std::snprintf(text, sizeof(text), "Guid:%08lx-%04x", (unsigned long)g.Data1, g.Data2);
        return text;
    }
    case PropertyType::DateTime: return "DateTime:" + num(pv.GetDateTime().time_since_epoch().count());
    case PropertyType::TimeSpan: return "TimeSpan:" + num(pv.GetTimeSpan().count());
    case PropertyType::Point: std::snprintf(text, sizeof(text), "Point:%g,%g", pv.GetPoint().X, pv.GetPoint().Y); return text;
    case PropertyType::Size: std::snprintf(text, sizeof(text), "Size:%g,%g", pv.GetSize().Width, pv.GetSize().Height); return text;
    case PropertyType::Rect:
    {
        auto r = pv.GetRect();
        std::snprintf(text, sizeof(text), "Rect:%g,%g,%g,%g", r.X, r.Y, r.Width, r.Height);
        return text;
    }
    case PropertyType::UInt8Array: { com_array<uint8_t> a; pv.GetUInt8Array(a); return "UInt8Array:" + join_array(a, [&](uint8_t v) { return num(v); }); }
    case PropertyType::Int32Array: { com_array<int32_t> a; pv.GetInt32Array(a); return "Int32Array:" + join_array(a, [&](int32_t v) { return num(v); }); }
    case PropertyType::DoubleArray: { com_array<double> a; pv.GetDoubleArray(a); return "DoubleArray:" + join_array(a, [&](double v) { return num(v); }); }
    case PropertyType::BooleanArray: { com_array<bool> a; pv.GetBooleanArray(a); return "BooleanArray:" + join_array(a, [&](bool v) { return std::string(v ? "true" : "false"); }); }
    case PropertyType::StringArray: { com_array<hstring> a; pv.GetStringArray(a); return "StringArray:" + join_array(a, [&](hstring const &v) { return "\"" + narrow(v) + "\""; }); }
    case PropertyType::InspectableArray: { com_array<IInspectable> a; pv.GetInspectableArray(a); return "InspectableArray:" + join_array(a, [&](IInspectable const &v) { return describe(v); }); }
    default: return "type" + num((int)pv.Type());
    }
}

/* the values a message is sent with, one at a time: what crosses the process boundary and comes back the same */
inline std::vector<std::pair<std::string, IInspectable>> sample_values()
{
    ValueSet nested;
    nested.Insert(L"inner", PropertyValue::CreateInt32(7));
    nested.Insert(L"text", PropertyValue::CreateString(L"nested"));
    ValueSet deeper;
    deeper.Insert(L"level2", nested);
    return {
        { "uint8", PropertyValue::CreateUInt8(200) },
        { "int16", PropertyValue::CreateInt16(-1234) },
        { "uint16", PropertyValue::CreateUInt16(54321) },
        { "int32", PropertyValue::CreateInt32(-123456789) },
        { "uint32", PropertyValue::CreateUInt32(3000000000u) },
        { "int64", PropertyValue::CreateInt64(-1234567890123LL) },
        { "uint64", PropertyValue::CreateUInt64(12345678901234567890ULL) },
        { "single", PropertyValue::CreateSingle(1.5f) },
        { "double", PropertyValue::CreateDouble(-2.25) },
        { "char16", PropertyValue::CreateChar16(L'Z') },
        { "boolean", PropertyValue::CreateBoolean(true) },
        { "string", PropertyValue::CreateString(L"héllo wörld") },
        { "empty_string", PropertyValue::CreateString(L"") },
        { "guid", PropertyValue::CreateGuid(guid{ 0x12345678, 0x9abc, 0xdef0, { 1, 2, 3, 4, 5, 6, 7, 8 } }) },
        { "datetime", PropertyValue::CreateDateTime(DateTime{ TimeSpan{ 132000000000000000LL } }) },
        { "timespan", PropertyValue::CreateTimeSpan(TimeSpan{ 12345678 }) },
        { "point", PropertyValue::CreatePoint(Point{ 1.5f, 2.5f }) },
        { "size", PropertyValue::CreateSize(Size{ 3.0f, 4.0f }) },
        { "rect", PropertyValue::CreateRect(Rect{ 1.0f, 2.0f, 3.0f, 4.0f }) },
        { "uint8_array", PropertyValue::CreateUInt8Array({ 0, 1, 255 }) },
        { "int32_array", PropertyValue::CreateInt32Array({ 1, -2, 3 }) },
        { "double_array", PropertyValue::CreateDoubleArray({ 0.5, -1.0 }) },
        { "boolean_array", PropertyValue::CreateBooleanArray({ true, false }) },
        { "string_array", PropertyValue::CreateStringArray({ L"a", L"", L"c" }) },
        { "empty_int32_array", PropertyValue::CreateInt32Array({}) },
        { "value_set", nested },
        { "nested_value_set", deeper },
        { "null", nullptr },
        { "uri_object", Uri(L"https://example.com/") },
    };
}

inline std::string response_status(AppServiceResponse const &response) { return std::to_string((int)response.Status()); }

}  // namespace probe
