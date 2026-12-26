/*
 * WineExplorer Desktop Environment - Shared Update UI Text & Formatting Helpers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WINE_WEXUPDATE_TEXT_H
#define __WINE_WEXUPDATE_TEXT_H

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include <wexhost.h>

#define WEX_UPDATE_UNAVAILABLE_TEXT \
    L"This version does not receive updates automatically yet."

#define WEX_UPDATE_ADMIN_REQUIRED_TEXT \
    L"Administrator permission is required to change Automatic Updates settings."

#define WEX_UPDATE_STALE_TEXT \
    L"No new update information has been received for more than 14 days."

#define WEX_UPDATE_TAKEN_BACK_TEXT \
    L"The last update was removed, and this computer has the version before it again. A newer update will be installed when there is one."

static inline const WCHAR *wex_update_day_name(DWORD day)
{
    static const WCHAR *const days[8] = {
        L"Every day",
        L"Every Sunday",
        L"Every Monday",
        L"Every Tuesday",
        L"Every Wednesday",
        L"Every Thursday",
        L"Every Friday",
        L"Every Saturday"
    };
    return day < 8 ? days[day] : days[0];
}

static inline void wex_update_format_hour(DWORD hour, WCHAR *out, DWORD count)
{
    SYSTEMTIME st = {0};

    if (hour > 23) hour = 3;
    st.wYear = 2026;
    st.wMonth = 1;
    st.wDay = 1;
    st.wHour = (WORD)hour;
    st.wMinute = 0;
    st.wSecond = 0;
    if (!GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, out, (int)count))
        swprintf(out, count, L"%02lu:00", (unsigned long)hour);
}

static inline void wex_update_format_size(UINT64 bytes, WCHAR *out, DWORD count)
{
    if (bytes == 0)
        lstrcpynW(out, L"0 KB", count);
    else if (bytes < 1024ULL * 1024ULL)
        swprintf(out, count, L"%lu KB", (unsigned long)((bytes + 1023ULL) / 1024ULL));
    else if (bytes < 1024ULL * 1024ULL * 1024ULL)
        swprintf(out, count, L"%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else
        swprintf(out, count, L"%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

static inline void wex_update_format_time(INT64 unix_secs, WCHAR *out, DWORD count)
{
    FILETIME ft, lft;
    SYSTEMTIME st;
    ULONGLONG ticks;
    WCHAR datebuf[64] = L"", timebuf[64] = L"";

    if (unix_secs <= 0)
    {
        lstrcpynW(out, L"Never", count);
        return;
    }
    ticks = ((ULONGLONG)unix_secs + 11644473600ULL) * 10000000ULL;
    ft.dwLowDateTime = (DWORD)ticks;
    ft.dwHighDateTime = (DWORD)(ticks >> 32);
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st))
    {
        lstrcpynW(out, L"Unknown", count);
        return;
    }
    if (GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, datebuf, ARRAYSIZE(datebuf), NULL) &&
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, timebuf, ARRAYSIZE(timebuf)))
    {
        swprintf(out, count, L"%ls %ls", datebuf, timebuf);
    }
    else
    {
        swprintf(out, count, L"%04u-%02u-%02u %02u:%02u",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    }
}

static inline void wex_update_utf8_to_wide(const char *src, WCHAR *dst, DWORD count)
{
    if (!count) return;
    dst[0] = 0;
    if (!src || !*src) return;
    if (!MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, count))
        dst[count - 1] = 0;
}

static inline void wex_update_error_sentence(const char *code, const char *detail, WCHAR *out, DWORD count)
{
    const WCHAR *msg;
    WCHAR wdetail[256] = L"";

    if (!code || !*code)
    {
        if (count) out[0] = 0;
        return;
    }
    if (!strcmp(code, "no_network"))
        msg = L"The computer could not reach the update server. Check your network connection and try again.";
    else if (!strcmp(code, "expired_index"))
        msg = L"The update information is out of date and was rejected. Check the system clock and network connection, then check for updates again.";
    else if (!strcmp(code, "bad_signature"))
        msg = L"The update signature could not be verified, so nothing was installed. Try again later or report the problem if it continues.";
    else if (!strcmp(code, "hash_mismatch"))
        msg = L"A downloaded update file did not match the signed list and was discarded. Check for updates to download it again.";
    else if (!strcmp(code, "disk_full"))
        msg = L"There is not enough free disk space to prepare updates. Free up space (at least twice the update size) and try again.";
    else if (!strcmp(code, "low_battery"))
        msg = L"The battery level is too low to prepare updates. Connect the computer to AC power or charge above 30 percent, then try again.";
    else if (!strcmp(code, "held_back"))
        msg = L"An update is waiting for a required system package that is not available yet. Check again later.";
    else if (!strcmp(code, "apt_locked"))
        msg = L"Another program is installing software. Try again in a few minutes.";
    else if (!strcmp(code, "debian_mirror"))
        msg = L"The system package mirror did not answer. Checks for WineExplorer updates still succeeded; try again later for dependencies.";
    else if (!strcmp(code, "not_authorized"))
        msg = L"Administrator permission is required to perform this action. Ask an administrator or enter administrator credentials when prompted.";
    else if (!strcmp(code, "cancelled"))
        msg = L"The last update operation was cancelled.";
    else if (!strcmp(code, "update_changed"))
        msg = L"This update is no longer offered. Check for updates to see what is available now.";
    else if (!strcmp(code, "taken_back"))
        msg = WEX_UPDATE_TAKEN_BACK_TEXT;
    else if (!strcmp(code, "service_busy"))
        msg = L"Another update operation is already in progress. Wait for it to finish and try again.";
    else
        msg = L"An unexpected error occurred in the update service. Try again later.";

    if (detail && *detail)
    {
        wex_update_utf8_to_wide(detail, wdetail, ARRAY_SIZE(wdetail));
        swprintf(out, count, L"%s (%s)", msg, wdetail);
    }
    else
    {
        lstrcpynW(out, msg, count);
    }
}

static inline const WCHAR *wex_update_action_error_sentence(DWORD err, const char *action)
{
    if (!action) action = "settings";
    switch (err)
    {
    case ERROR_SUCCESS:
        return L"";
    case ERROR_ACCESS_DENIED:
        if (!strcmp(action, "check"))
            return L"Administrator permission is required to check for updates.";
        if (!strcmp(action, "download"))
            return L"Administrator permission is required to download updates.";
        if (!strcmp(action, "install"))
            return L"Administrator permission is required to install updates.";
        if (!strcmp(action, "cancel"))
            return L"Administrator permission is required to cancel this update operation.";
        return L"Administrator permission is required to change Automatic Updates settings.";
    case ERROR_NOT_SUPPORTED:
        return WEX_UPDATE_UNAVAILABLE_TEXT;
    case ERROR_TIMEOUT:
        return L"The update service did not answer in time. Try again in a moment.";
    case ERROR_INVALID_PARAMETER:
        if (!strcmp(action, "settings"))
            return L"The selected update setting is not valid.";
        return L"The update service rejected the request.";
    case ERROR_CANCELLED:
        return L"The action was cancelled.";
    default:
        return L"The update service could not complete the request. Try again later.";
    }
}

static inline const WCHAR *wex_update_win32_error_sentence(DWORD err)
{
    return wex_update_action_error_sentence(err, "settings");
}

#endif /* __WINE_WEXUPDATE_TEXT_H */
