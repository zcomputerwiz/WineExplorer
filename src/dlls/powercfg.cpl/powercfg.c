/*
 * Wine Power Options Control Panel Applet (powercfg.cpl)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 Power Options Control Panel
 * applet, featuring Power Schemes, Power Meter, Advanced, and Hibernate pages.
 * The settings are kept where XP keeps them (wexpowercfg.h); the shell's power
 * icon (stobject) applies them while the session runs.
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <commctrl.h>
#include <cpl.h>
#include <shellapi.h>
#include <wexhost.h>
#include <wexpowercfg.h>

#include "resource.h"

static HINSTANCE g_hInstance = NULL;

/* The pages, as "control powercfg.cpl,,N" names them; Power Meter is there only with a battery, as on XP */
enum { PAGE_SCHEMES, PAGE_METER, PAGE_ADVANCED, PAGE_HIBERNATE, PAGE_COUNT };

/* what this computer and session can do; read when the sheet opens */
static struct
{
    BOOL monitor;     /* the monitor's timeout (X11 with DPMS) */
    BOOL idle;        /* the idle time is known: standby and hibernation by themselves are possible */
    BOOL standby;     /* allowed without a password, which nobody would be there to type */
    BOOL hibernate;
    BOOL lock;
    BOOL has_battery;
    BOOL has_info;
    WEX_POWER_INFO info;
} g_can;

static BOOL can_do(DWORD action, BOOL password_is_fine)
{
    DWORD can = WEX_POWER_NO;

    if (WexPowerCan(action, &can)) return FALSE;
    return can == WEX_POWER_YES || (password_is_fine && can == WEX_POWER_CHALLENGE);
}

static BOOL read_battery(WEX_BATTERY *battery)
{
    SYSTEM_POWER_STATUS status;

    memset(battery, 0, sizeof(*battery));
    battery->seconds_to_empty = battery->seconds_to_full = -1;
    if (!WexBatteryGet(battery)) return battery->has_battery;
    /* without UPower: what Wine reads from the kernel */
    if (!GetSystemPowerStatus(&status) || status.BatteryFlag == BATTERY_FLAG_UNKNOWN ||
        (status.BatteryFlag & BATTERY_FLAG_NO_BATTERY)) return FALSE;
    battery->has_battery = TRUE;
    battery->on_battery = status.ACLineStatus != 1;
    battery->percent = min(status.BatteryLifePercent, 100);
    battery->state = status.BatteryFlag & BATTERY_FLAG_CHARGING ? 1 : battery->on_battery ? 2 : 4;
    if (battery->on_battery && status.BatteryLifeTime != ~0u) battery->seconds_to_empty = status.BatteryLifeTime;
    return TRUE;
}

static void read_abilities(void)
{
    WEX_BATTERY battery;

    memset(&g_can, 0, sizeof(g_can));
    g_can.idle = !WexIdleGet(NULL, &g_can.monitor);
    g_can.standby = can_do(WEX_POWER_SUSPEND, FALSE);
    g_can.hibernate = can_do(WEX_POWER_HIBERNATE, FALSE);
    g_can.lock = can_do(WEX_POWER_LOCK, FALSE);
    g_can.has_info = !WexPowerInfoGet(&g_can.info);
    g_can.has_battery = read_battery(&battery);
}

/* ---- Page 1: Power Schemes ---- */

static const WORD g_minutes[] = { 1, 2, 3, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 240, 300, 0 };

static struct wex_power_scheme g_schemes[WEX_POWER_SCHEMES_MAX];
static BOOL g_changed[WEX_POWER_SCHEMES_MAX];   /* edited here and not written yet */
static UINT g_scheme_count;
static UINT g_current;   /* index of the one shown */

static void add_timeout(HWND combo, DWORD seconds)
{
    DWORD minutes = seconds / 60;
    WCHAR text[32];
    int item;

    if (!seconds) lstrcpyW(text, L"Never");
    else if (minutes == 60) lstrcpyW(text, L"After 1 hour");
    else if (minutes && !(minutes % 60)) wsprintfW(text, L"After %u hours", minutes / 60);
    else if (seconds % 60) wsprintfW(text, L"After %u secs", seconds);
    else wsprintfW(text, minutes == 1 ? L"After %u min" : L"After %u mins", minutes);
    item = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text);
    SendMessageW(combo, CB_SETITEMDATA, item, seconds);
}

/* fills a list of times and chooses the one of the scheme, which another program may have set to any value */
static void show_timeout(HWND hwnd, int id, DWORD seconds, BOOL enable)
{
    HWND combo = GetDlgItem(hwnd, id);
    unsigned int i;
    int item, count;

    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < ARRAY_SIZE(g_minutes); i++) add_timeout(combo, g_minutes[i] * 60);
    count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
    for (item = 0; item < count; item++) if (SendMessageW(combo, CB_GETITEMDATA, item, 0) == seconds) break;
    if (item == count) add_timeout(combo, seconds);
    SendMessageW(combo, CB_SETCURSEL, item, 0);
    EnableWindow(combo, enable);
}

static DWORD chosen_timeout(HWND hwnd, int id)
{
    HWND combo = GetDlgItem(hwnd, id);
    int item = SendMessageW(combo, CB_GETCURSEL, 0, 0);

    return item < 0 ? 0 : SendMessageW(combo, CB_GETITEMDATA, item, 0);
}

static void show_scheme(HWND hwnd)
{
    const struct wex_power_scheme *scheme = &g_schemes[g_current];
    BOOL standby = g_can.idle && g_can.standby, hibernate = g_can.idle && g_can.hibernate;

    SendDlgItemMessageW(hwnd, IDC_SCHEME_LIST, CB_SETCURSEL, g_current, 0);
    show_timeout(hwnd, IDC_MONITOR_AC, scheme->policy.VideoTimeoutAc, g_can.monitor);
    show_timeout(hwnd, IDC_MONITOR_DC, scheme->policy.VideoTimeoutDc, g_can.monitor);
    show_timeout(hwnd, IDC_STANDBY_AC, scheme->policy.IdleTimeoutAc, standby);
    show_timeout(hwnd, IDC_STANDBY_DC, scheme->policy.IdleTimeoutDc, standby);
    /* the disks' spin-down belongs to the Linux system (hdparm, udisks); WS_DISABLED in the resource */
    show_timeout(hwnd, IDC_DISK_AC, scheme->policy.SpindownTimeoutAc, FALSE);
    show_timeout(hwnd, IDC_DISK_DC, scheme->policy.SpindownTimeoutDc, FALSE);
    /* a computer in standby does not wake up to hibernate: it is one or the other */
    show_timeout(hwnd, IDC_HIBERNATE_AC, scheme->hibernate_ac, hibernate && !(standby && scheme->policy.IdleTimeoutAc));
    show_timeout(hwnd, IDC_HIBERNATE_DC, scheme->hibernate_dc, hibernate && !(standby && scheme->policy.IdleTimeoutDc));
    /* XP keeps the last one, too */
    EnableWindow(GetDlgItem(hwnd, IDC_SCHEME_DELETE), g_scheme_count > 1);
    EnableWindow(GetDlgItem(hwnd, IDC_SCHEME_SAVEAS), g_scheme_count < WEX_POWER_SCHEMES_MAX);
}

static void fill_scheme_list(HWND hwnd)
{
    UINT i;

    SendDlgItemMessageW(hwnd, IDC_SCHEME_LIST, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < g_scheme_count; i++)
        SendDlgItemMessageW(hwnd, IDC_SCHEME_LIST, CB_ADDSTRING, 0, (LPARAM)g_schemes[i].name);
}

static void read_settings(HWND hwnd)
{
    struct wex_power_scheme *scheme = &g_schemes[g_current];
    BOOL standby = g_can.idle && g_can.standby;

    scheme->policy.VideoTimeoutAc = chosen_timeout(hwnd, IDC_MONITOR_AC);
    scheme->policy.VideoTimeoutDc = chosen_timeout(hwnd, IDC_MONITOR_DC);
    wex_power_set_idle(&scheme->policy, chosen_timeout(hwnd, IDC_STANDBY_AC), chosen_timeout(hwnd, IDC_STANDBY_DC));
    scheme->hibernate_ac = standby && scheme->policy.IdleTimeoutAc ? 0 : chosen_timeout(hwnd, IDC_HIBERNATE_AC);
    scheme->hibernate_dc = standby && scheme->policy.IdleTimeoutDc ? 0 : chosen_timeout(hwnd, IDC_HIBERNATE_DC);
}

static void report_error(HWND hwnd, LSTATUS err)
{
    WCHAR text[512], reason[300] = L"";

    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, reason, ARRAY_SIZE(reason), NULL);
    swprintf(text, ARRAY_SIZE(text), L"The power settings could not be saved. %s", reason);
    MessageBoxW(hwnd, text, L"Power Schemes", MB_OK | MB_ICONERROR);
}

/* the name typed in Save Scheme */
static INT_PTR CALLBACK SaveSchemeProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WCHAR *name = (WCHAR *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        SendDlgItemMessageW(hwnd, IDC_SAVE_NAME, EM_LIMITTEXT, ARRAY_SIZE(g_schemes[0].name) - 1, 0);
        SetDlgItemTextW(hwnd, IDC_SAVE_NAME, (WCHAR *)lparam);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_SAVE_NAME:
            if (HIWORD(wparam) == EN_CHANGE)
            {
                WCHAR text[ARRAY_SIZE(g_schemes[0].name)];

                GetDlgItemTextW(hwnd, IDC_SAVE_NAME, text, ARRAY_SIZE(text));
                EnableWindow(GetDlgItem(hwnd, IDOK), text[wcsspn(text, L" \t")] != 0);
            }
            return TRUE;
        case IDOK:
            GetDlgItemTextW(hwnd, IDC_SAVE_NAME, name, ARRAY_SIZE(g_schemes[0].name));
            /* fall through */
        case IDCANCEL:
            EndDialog(hwnd, LOWORD(wparam));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* Save As: the shown settings under another name, written at once; the scheme they came from gets its own back */
static void save_scheme_as(HWND hwnd)
{
    struct wex_power_scheme scheme = g_schemes[g_current];
    UINT i, id = 0;
    LSTATUS err;

    if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_SAVE_SCHEME), hwnd, SaveSchemeProc, (LPARAM)scheme.name) != IDOK)
        return;
    for (i = 0; i < g_scheme_count; i++)
    {
        if (!lstrcmpiW(g_schemes[i].name, scheme.name)) break;
        id = max(id, g_schemes[i].id + 1);
    }
    scheme.id = i < g_scheme_count ? g_schemes[i].id : id;
    if ((err = wex_power_write_scheme(&scheme)))
    {
        report_error(hwnd, err);
        return;
    }
    if (i != g_current && g_changed[g_current])
    {
        struct wex_power_scheme before;

        if (wex_power_read_scheme(g_schemes[g_current].id, &before)) g_schemes[g_current] = before;
        g_changed[g_current] = FALSE;
    }
    if (i == g_scheme_count) g_scheme_count++;
    g_schemes[i] = scheme;
    g_changed[i] = FALSE;
    g_current = i;
    fill_scheme_list(hwnd);
    show_scheme(hwnd);
    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
}

static void delete_scheme(HWND hwnd)
{
    WCHAR text[200], path[100];
    LSTATUS err;
    UINT id = g_schemes[g_current].id;

    swprintf(text, ARRAY_SIZE(text), L"Are you sure you want to delete the %s power scheme?", g_schemes[g_current].name);
    if (MessageBoxW(hwnd, text, L"Power Schemes", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    swprintf(path, ARRAY_SIZE(path), L"%s\\%u", WEX_POWERCFG_SCHEMES, id);
    if ((err = RegDeleteTreeW(HKEY_CURRENT_USER, path)))
    {
        report_error(hwnd, err);
        return;
    }
    g_scheme_count--;
    memmove(&g_schemes[g_current], &g_schemes[g_current + 1], (g_scheme_count - g_current) * sizeof(*g_schemes));
    memmove(&g_changed[g_current], &g_changed[g_current + 1], (g_scheme_count - g_current) * sizeof(*g_changed));
    g_changed[g_scheme_count] = FALSE;
    g_current = 0;
    if (wex_power_get_active() == id)
    {
        wex_power_set_active(g_schemes[0].id);
        wex_power_notify();
    }
    fill_scheme_list(hwnd);
    show_scheme(hwnd);
    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
}

static LSTATUS apply_schemes(void)
{
    LSTATUS err;
    UINT i;

    for (i = 0; i < g_scheme_count; i++)
    {
        if (!g_changed[i]) continue;
        if ((err = wex_power_write_scheme(&g_schemes[i]))) return err;
        g_changed[i] = FALSE;
    }
    if ((err = wex_power_set_active(g_schemes[g_current].id))) return err;
    wex_power_notify();
    return ERROR_SUCCESS;
}

static INT_PTR CALLBACK PowerSchemesPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    UINT i, active;
    LSTATUS err;

    switch (msg)
    {
    case WM_INITDIALOG:
        g_scheme_count = wex_power_read_schemes(g_schemes, ARRAY_SIZE(g_schemes));
        memset(g_changed, 0, sizeof(g_changed));
        active = wex_power_get_active();
        for (i = g_current = 0; i < g_scheme_count; i++) if (g_schemes[i].id == active) g_current = i;
        fill_scheme_list(hwnd);
        if (g_scheme_count) show_scheme(hwnd);
        /* a computer without a battery has one column, as on XP */
        if (!g_can.has_battery)
        {
            static const int battery_column[] = { IDC_LABEL_AC, IDC_LABEL_DC, IDC_MONITOR_DC, IDC_DISK_DC, IDC_STANDBY_DC,
                                                  IDC_HIBERNATE_DC };
            for (i = 0; i < ARRAY_SIZE(battery_column); i++) ShowWindow(GetDlgItem(hwnd, battery_column[i]), SW_HIDE);
        }
        return TRUE;

    case WM_COMMAND:
        if (!g_scheme_count) break;
        switch (LOWORD(wparam))
        {
        case IDC_SCHEME_LIST:
            if (HIWORD(wparam) != CBN_SELCHANGE) break;
            g_current = SendDlgItemMessageW(hwnd, IDC_SCHEME_LIST, CB_GETCURSEL, 0, 0);
            show_scheme(hwnd);
            SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            return TRUE;

        case IDC_MONITOR_AC: case IDC_MONITOR_DC: case IDC_STANDBY_AC: case IDC_STANDBY_DC:
        case IDC_HIBERNATE_AC: case IDC_HIBERNATE_DC:
            if (HIWORD(wparam) != CBN_SELCHANGE) break;
            read_settings(hwnd);
            g_changed[g_current] = TRUE;
            show_scheme(hwnd);
            SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            return TRUE;

        case IDC_SCHEME_SAVEAS:
            save_scheme_as(hwnd);
            return TRUE;

        case IDC_SCHEME_DELETE:
            delete_scheme(hwnd);
            return TRUE;
        }
        break;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code != PSN_APPLY || !g_scheme_count) break;
        if ((err = apply_schemes())) report_error(hwnd, err);
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, err ? PSNRET_INVALID_NOCHANGEPAGE : PSNRET_NOERROR);
        return TRUE;
    }
    return FALSE;
}

/* ---- Page 2: Power Meter ---- */

static void show_meter(HWND hwnd)
{
    static const WCHAR *const states[] = { L"Unknown", L"Charging", L"Discharging", L"Empty", L"Fully charged",
                                           L"Waiting to charge", L"Waiting to discharge" };   /* UPower's numbers */
    WEX_BATTERY battery;
    WCHAR text[64];
    int seconds;

    read_battery(&battery);
    SetDlgItemTextW(hwnd, IDC_METER_SOURCE, battery.on_battery ? L"Batteries" : L"AC power");
    SendDlgItemMessageW(hwnd, IDC_METER_PROGRESS, PBM_SETPOS, battery.percent, 0);
    wsprintfW(text, L"%u%%", battery.percent);
    SetDlgItemTextW(hwnd, IDC_METER_PERCENT, text);
    SetDlgItemTextW(hwnd, IDC_METER_CAPACITY, text);
    SetDlgItemTextW(hwnd, IDC_METER_DETAILS, states[battery.state < ARRAY_SIZE(states) ? battery.state : 0]);
    seconds = battery.on_battery ? battery.seconds_to_empty : battery.seconds_to_full;
    if (seconds > 0) wsprintfW(text, L"%d:%02d hours", seconds / 3600, seconds / 60 % 60);
    else lstrcpyW(text, L"Unknown");
    SetDlgItemTextW(hwnd, IDC_METER_TIME_LABEL, battery.on_battery ? L"Time remaining:" : L"Time to full charge:");
    SetDlgItemTextW(hwnd, IDC_METER_TIME, text);
}

#define WM_METER_CHANGED (WM_APP + 1)

static INT_PTR CALLBACK PowerMeterPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
        SendDlgItemMessageW(hwnd, IDC_METER_PROGRESS, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        show_meter(hwnd);
        if (WexHostSubscribe(hwnd, WM_METER_CHANGED, WEX_HOST_CHANGE_POWER)) SetTimer(hwnd, 1, 5000, NULL);
        return TRUE;

    case WM_METER_CHANGED:
    case WM_TIMER:
        if (IsWindowVisible(hwnd)) show_meter(hwnd);
        return TRUE;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code == PSN_SETACTIVE) show_meter(hwnd);
        break;
    }
    return FALSE;
}

/* ---- Page 3: Advanced ---- */

/* logind's word for what a button does, in XP's words */
static const WCHAR *button_action(const char *action)
{
    static const struct { const char *name; const WCHAR *text; } actions[] =
    {
        { "ignore", L"Do nothing" }, { "poweroff", L"Shut down" }, { "halt", L"Shut down" }, { "reboot", L"Restart" },
        { "suspend", L"Stand by" }, { "hibernate", L"Hibernate" }, { "lock", L"Lock the computer" },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(actions); i++) if (!strcmp(action, actions[i].name)) return actions[i].text;
    return NULL;
}

/* what the button does now, to read only: logind's settings are the administrator's, for the whole computer */
static void show_button(HWND hwnd, int id, const char *action)
{
    const WCHAR *text = button_action(action);
    WCHAR other[64];

    if (!text)
    {
        /* "suspend-then-hibernate" and what a later systemd brings */
        if (!MultiByteToWideChar(CP_UTF8, 0, action, -1, other, ARRAY_SIZE(other)) || !other[0]) lstrcpyW(other, L"Unknown");
        text = other;
    }
    SendDlgItemMessageW(hwnd, id, CB_ADDSTRING, 0, (LPARAM)text);
    SendDlgItemMessageW(hwnd, id, CB_SETCURSEL, 0, 0);
}

static INT_PTR CALLBACK AdvancedPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    GLOBAL_USER_POWER_POLICY global;
    LSTATUS err;

    switch (msg)
    {
    case WM_INITDIALOG:
        wex_power_read_global(&global, g_can.has_battery);
        CheckDlgButton(hwnd, IDC_ADV_SYSTRAY_ICON,
                       global.GlobalFlags & EnableSysTrayBatteryMeter ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_ADV_PASSWORD,
                       g_can.lock && (global.GlobalFlags & EnablePasswordLogon) ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(hwnd, IDC_ADV_PASSWORD), g_can.lock);
        show_button(hwnd, IDC_ADV_PWRBTN, g_can.info.power_key);
        show_button(hwnd, IDC_ADV_LID, g_can.info.lid_switch);
        if (!g_can.info.has_lid)
        {
            ShowWindow(GetDlgItem(hwnd, IDC_ADV_LID_LABEL), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, IDC_ADV_LID), SW_HIDE);
        }
        if (!g_can.has_info) SetDlgItemTextW(hwnd, IDC_ADV_NOTE, L"The Linux system does not say what the buttons do.");
        return TRUE;

    case WM_COMMAND:
        if ((LOWORD(wparam) == IDC_ADV_SYSTRAY_ICON || LOWORD(wparam) == IDC_ADV_PASSWORD) && HIWORD(wparam) == BN_CLICKED)
        {
            SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            return TRUE;
        }
        break;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code != PSN_APPLY) break;
        wex_power_read_global(&global, g_can.has_battery);
        global.GlobalFlags &= ~EnableSysTrayBatteryMeter;
        if (IsDlgButtonChecked(hwnd, IDC_ADV_SYSTRAY_ICON) == BST_CHECKED) global.GlobalFlags |= EnableSysTrayBatteryMeter;
        if (g_can.lock)   /* a gray box says nothing about what the user wants */
        {
            global.GlobalFlags &= ~EnablePasswordLogon;
            if (IsDlgButtonChecked(hwnd, IDC_ADV_PASSWORD) == BST_CHECKED) global.GlobalFlags |= EnablePasswordLogon;
        }
        if ((err = wex_power_write_global(&global))) report_error(hwnd, err);
        else wex_power_notify();
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, err ? PSNRET_INVALID_NOCHANGEPAGE : PSNRET_NOERROR);
        return TRUE;
    }
    return FALSE;
}

/* ---- Page 4: Hibernate ---- */

static INT_PTR CALLBACK HibernatePageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    MEMORYSTATUSEX mem = { sizeof(mem) };
    ULARGE_INTEGER free_bytes, total_bytes;
    WCHAR str[64];

    if (msg != WM_INITDIALOG) return FALSE;

    /* the box shows whether the computer can hibernate; WS_DISABLED in the resource */
    CheckDlgButton(hwnd, IDC_HIB_ENABLE, can_do(WEX_POWER_HIBERNATE, TRUE) ? BST_CHECKED : BST_UNCHECKED);
    if (GlobalMemoryStatusEx(&mem))
    {
        wsprintfW(str, L"%lu MB", (DWORD)(mem.ullTotalPhys / (1024 * 1024)));
        SetDlgItemTextW(hwnd, IDC_HIB_REQUIRED_SPACE, str);
    }
    if (GetDiskFreeSpaceExW(NULL, &free_bytes, &total_bytes, NULL))
    {
        wsprintfW(str, L"%lu MB", (DWORD)(free_bytes.QuadPart / (1024 * 1024)));
        SetDlgItemTextW(hwnd, IDC_HIB_FREE_SPACE, str);
    }
    return TRUE;
}

static void ShowPowerPropertySheet(HWND hwndParent, UINT start)
{
    static const struct { int template; DLGPROC proc; } pages[PAGE_COUNT] =
    {
        { IDD_PAGE_POWERSCHEMES, PowerSchemesPageProc },
        { IDD_PAGE_POWERMETER,   PowerMeterPageProc },
        { IDD_PAGE_ADVANCED,     AdvancedPageProc },
        { IDD_PAGE_HIBERNATE,    HibernatePageProc },
    };
    PROPSHEETPAGEW psp[PAGE_COUNT] = {0};
    PROPSHEETHEADERW psh = {0};
    UINT i;

    read_abilities();
    psh.dwSize = sizeof(PROPSHEETHEADERW);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hInstance;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPL_POWER);
    psh.pszCaption = L"Power Options Properties";
    psh.ppsp = psp;
    for (i = 0; i < PAGE_COUNT; i++)
    {
        if (i == PAGE_METER && !g_can.has_battery) continue;
        if (i == start) psh.nStartPage = psh.nPages;
        psp[psh.nPages].dwSize = sizeof(PROPSHEETPAGEW);
        psp[psh.nPages].hInstance = g_hInstance;
        psp[psh.nPages].pszTemplate = MAKEINTRESOURCEW(pages[i].template);
        psp[psh.nPages].pfnDlgProc = pages[i].proc;
        psh.nPages++;
    }

    PropertySheetW(&psh);
}

LONG WINAPI CPlApplet(HWND hwnd, UINT uMsg, LPARAM lParam1, LPARAM lParam2)
{
    switch (uMsg)
    {
    case CPL_INIT:
        return TRUE;

    case CPL_GETCOUNT:
        return 1;

    case CPL_INQUIRE:
    {
        CPLINFO *info = (CPLINFO *)lParam2;
        if (info)
        {
            info->idIcon = IDI_CPL_POWER;
            info->idName = IDS_CPL_NAME;
            info->idInfo = IDS_CPL_INFO;
            info->lData = 0;
        }
        return 0;
    }

    case CPL_NEWINQUIRE:
    {
        NEWCPLINFOW *info = (NEWCPLINFOW *)lParam2;
        if (info)
        {
            info->dwSize = sizeof(NEWCPLINFOW);
            info->dwFlags = 0;
            info->dwHelpContext = 0;
            info->lData = 0;
            info->hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_CPL_POWER));
            LoadStringW(g_hInstance, IDS_CPL_NAME, info->szName, ARRAYSIZE(info->szName));
            LoadStringW(g_hInstance, IDS_CPL_INFO, info->szInfo, ARRAYSIZE(info->szInfo));
            info->szHelpFile[0] = '\0';
        }
        return 0;
    }

    case CPL_DBLCLK:
        ShowPowerPropertySheet(hwnd, PAGE_SCHEMES);
        return 0;

    case CPL_STARTWPARMSW:
    {
        /* "control powercfg.cpl,,1" opens the Power Meter tab: the parameters are the page's number */
        const WCHAR *params = (const WCHAR *)lParam2;
        UINT page = PAGE_SCHEMES;

        if (params) while (*params == ' ' || *params == ',') params++;
        if (params && *params >= '0' && *params <= '9') page = wcstoul(params, NULL, 10);
        ShowPowerPropertySheet(hwnd, page);
        return TRUE;   /* else control.exe sends CPL_DBLCLK, and the sheet opens a second time */
    }

    case CPL_STOP:
    case CPL_EXIT:
        return 0;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
