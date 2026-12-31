/*
 * WineExplorer Desktop Environment - Date & Time Page (timedate.cpl)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <wexhost.h>
#include "timedate.h"

static SYSTEMTIME g_selected_time;
static BOOL g_time_modified = FALSE;

static LRESULT CALLBACK dtp_subclass_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    HWND page;

    switch (uMsg)
    {
    case WM_SETFOCUS:
    case WM_LBUTTONDOWN:
        page = GetParent(hwnd);
        KillTimer(page, 1);
        SendDlgItemMessageW(page, IDC_CLOCK_CTRL, CLM_STOPCLOCK, 0, 0);
        break;

    case WM_KEYDOWN:
        if (wParam != VK_LEFT && wParam != VK_RIGHT && wParam != VK_TAB)
        {
            page = GetParent(hwnd);
            KillTimer(page, 1);
            SendDlgItemMessageW(page, IDC_CLOCK_CTRL, CLM_STOPCLOCK, 0, 0);
        }
        break;

    case WM_KILLFOCUS:
        page = GetParent(hwnd);
        if (!g_time_modified)
        {
            SendDlgItemMessageW(page, IDC_CLOCK_CTRL, CLM_STARTCLOCK, 0, 0);
            SetTimer(page, 1, 1000, NULL);
        }
        break;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

/* the month and the year above the calendar */
static void show_month(HWND hwnd, const SYSTEMTIME *time)
{
    WCHAR name[80];
    UINT i;

    if (!SendDlgItemMessageW(hwnd, IDC_MONTH, CB_GETCOUNT, 0, 0))
    {
        for (i = 0; i < 12; i++)
            if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SMONTHNAME1 + i, name, ARRAY_SIZE(name)))
                SendDlgItemMessageW(hwnd, IDC_MONTH, CB_ADDSTRING, 0, (LPARAM)name);
        SendDlgItemMessageW(hwnd, IDC_YEAR, EM_LIMITTEXT, 4, 0);
        SendDlgItemMessageW(hwnd, IDC_YEAR_UPDOWN, UDM_SETRANGE32, 1980, 2099);
    }
    SendDlgItemMessageW(hwnd, IDC_MONTH, CB_SETCURSEL, time->wMonth - 1, 0);
    if (GetDlgItemInt(hwnd, IDC_YEAR, NULL, FALSE) != time->wYear) SendDlgItemMessageW(hwnd, IDC_YEAR_UPDOWN, UDM_SETPOS32, 0, time->wYear);
}

INT_PTR CALLBACK dateandtime_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hDtp = GetDlgItem(hwnd, IDC_TIME_EDIT);

        GetLocalTime(&g_selected_time);
        g_time_modified = FALSE;

        show_month(hwnd, &g_selected_time);   /* the calendar begins with today */

        if (hDtp)
        {
            SendMessageW(hDtp, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&g_selected_time);
            SetWindowSubclass(hDtp, dtp_subclass_proc, 1, 0);
        }

        SetTimer(hwnd, 1, 1000 - g_selected_time.wMilliseconds, NULL);
        return TRUE;
    }

    case WM_TIMER:
    {
        HWND hDtp = GetDlgItem(hwnd, IDC_TIME_EDIT);
        if (!g_time_modified)
        {
            GetLocalTime(&g_selected_time);
            if (hDtp)
                SendMessageW(hDtp, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&g_selected_time);
        }
        SetTimer(hwnd, 1, 1000 - g_selected_time.wMilliseconds, NULL);
        return TRUE;
    }

    case WM_SYSCOLORCHANGE:   /* the property sheet tells the page, nobody tells the calendar */
        SendDlgItemMessageW(hwnd, IDC_MONTHCAL, msg, wparam, lparam);
        break;

    case WM_TIMECHANGE:
        if (!g_time_modified) SendDlgItemMessageW(hwnd, IDC_MONTHCAL, MCCM_RESET, 0, 0);
        break;

    case WM_COMMAND:
        if (wparam == MAKEWPARAM(IDC_MONTH, CBN_SELCHANGE))
            SendDlgItemMessageW(hwnd, IDC_MONTHCAL, MCCM_SETDATE,
                                MAKEWPARAM(-1, SendDlgItemMessageW(hwnd, IDC_MONTH, CB_GETCURSEL, 0, 0) + 1), MAKELPARAM(-1, 0));
        else if (wparam == MAKEWPARAM(IDC_YEAR, EN_CHANGE))   /* typed, or by the arrows */
        {
            UINT year = GetDlgItemInt(hwnd, IDC_YEAR, NULL, FALSE);
            if (year >= 1980 && year <= 2099)
                SendDlgItemMessageW(hwnd, IDC_MONTHCAL, MCCM_SETDATE, MAKEWPARAM(-1, -1), MAKELPARAM(year, 0));
        }
        else if (wparam == MAKEWPARAM(IDC_YEAR, EN_KILLFOCUS)) show_month(hwnd, &g_selected_time);
        break;

    case WM_NOTIFY:
    {
        NMHDR *nmhdr = (NMHDR *)lparam;
        if (!nmhdr) break;

        if (nmhdr->idFrom == IDC_MONTHCAL && nmhdr->code == MCCN_AUTOUPDATE)   /* today: at the start, at midnight */
        {
            const SYSTEMTIME *today = &((NMMCCAUTOUPDATE *)lparam)->SystemTime;

            g_selected_time.wYear = today->wYear;
            g_selected_time.wMonth = today->wMonth;
            g_selected_time.wDay = today->wDay;
            show_month(hwnd, today);
        }
        else if (nmhdr->idFrom == IDC_MONTHCAL && nmhdr->code == MCCN_SELCHANGE)
        {
            NMMCCSELCHANGE *sc = (NMMCCSELCHANGE *)lparam;
            if (sc->NewYear != g_selected_time.wYear ||
                sc->NewMonth != g_selected_time.wMonth ||
                sc->NewDay != g_selected_time.wDay)
            {
                g_selected_time.wYear = sc->NewYear;
                g_selected_time.wMonth = sc->NewMonth;
                g_selected_time.wDay = sc->NewDay;
                g_time_modified = TRUE;
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
        }
        else if (nmhdr->code == DTN_DATETIMECHANGE)
        {
            NMDATETIMECHANGE *dtc = (NMDATETIMECHANGE *)lparam;
            if (dtc->dwFlags == GDT_VALID)
            {
                if (dtc->st.wHour != g_selected_time.wHour ||
                    dtc->st.wMinute != g_selected_time.wMinute ||
                    dtc->st.wSecond != g_selected_time.wSecond)
                {
                    g_selected_time.wHour = dtc->st.wHour;
                    g_selected_time.wMinute = dtc->st.wMinute;
                    g_selected_time.wSecond = dtc->st.wSecond;
                    SendDlgItemMessageW(hwnd, IDC_CLOCK_CTRL, CLM_SETTIME, 0, (LPARAM)&dtc->st);
                    g_time_modified = TRUE;
                    KillTimer(hwnd, 1);
                    SendDlgItemMessageW(hwnd, IDC_CLOCK_CTRL, CLM_STOPCLOCK, 0, 0);
                    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
                }
            }
        }
        else if (nmhdr->code == PSN_APPLY)
        {
            HWND hCal = GetDlgItem(hwnd, IDC_MONTHCAL);
            HWND hDtp = GetDlgItem(hwnd, IDC_TIME_EDIT);
            SYSTEMTIME cur_st;

            if (!g_time_modified)
            {
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }

            if (hCal && SendMessageW(hCal, MCCM_GETDATE, (WPARAM)&cur_st, 0))
            {
                g_selected_time.wYear = cur_st.wYear;
                g_selected_time.wMonth = cur_st.wMonth;
                g_selected_time.wDay = cur_st.wDay;
            }

            if (hDtp && SendMessageW(hDtp, DTM_GETSYSTEMTIME, 0, (LPARAM)&cur_st) == GDT_VALID)
            {
                g_selected_time.wHour = cur_st.wHour;
                g_selected_time.wMinute = cur_st.wMinute;
                g_selected_time.wSecond = cur_st.wSecond;
                g_selected_time.wMilliseconds = 0;
            }

            /* Wall clock delta (chosen - now): independent of any difference between Wine's and the host's
             * idea of the zone/DST, so the clock ends up showing exactly what the user typed. */
            {
                SYSTEMTIME now;
                FILETIME ft_now, ft_new;
                ULARGE_INTEGER a, b;
                DWORD err;

                GetLocalTime(&now);
                SystemTimeToFileTime(&now, &ft_now);
                SystemTimeToFileTime(&g_selected_time, &ft_new);
                a.LowPart = ft_now.dwLowDateTime; a.HighPart = ft_now.dwHighDateTime;
                b.LowPart = ft_new.dwLowDateTime; b.HighPart = ft_new.dwHighDateTime;

                err = WexTimedateSetTime(GetParent(hwnd), ((INT64)b.QuadPart - (INT64)a.QuadPart) / 10, TRUE);
                if (err)
                {
                    if (err != ERROR_CANCELLED)
                        MessageBoxW(hwnd, err == ERROR_NOT_SUPPORTED ?
                                    L"The system time service is not available on this computer." :
                                    L"You do not have permission to change the system time.",
                                    L"Date and Time Properties", MB_OK | MB_ICONWARNING);
                    SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                    return TRUE;
                }
            }

            if (hCal) SendMessageW(hCal, MCCM_RESET, 0, 0);

            SendMessageTimeoutW(HWND_BROADCAST, WM_TIMECHANGE, 0, 0, SMTO_ABORTIFHUNG, 1000, NULL);

            SendDlgItemMessageW(hwnd, IDC_CLOCK_CTRL, CLM_STARTCLOCK, 0, 0);
            g_time_modified = FALSE;
            SetTimer(hwnd, 1, 1000, NULL);
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        break;
    }

    case WM_DESTROY:
    {
        HWND hDtp = GetDlgItem(hwnd, IDC_TIME_EDIT);
        KillTimer(hwnd, 1);
        if (hDtp)
            RemoveWindowSubclass(hDtp, dtp_subclass_proc, 1);
        break;
    }
    }
    return FALSE;
}
