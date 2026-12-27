/*
 * The power schemes where Windows XP keeps them, HKEY_CURRENT_USER\Control Panel\PowerCfg: powercfg.cpl changes
 * them, stobject (which runs as long as the shell) applies the active one
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/*
 * CurrentPowerPolicy (REG_SZ): the number of the active scheme.
 * PowerPolicies\N: Name (REG_SZ), Policies (REG_BINARY, USER_POWER_POLICY; the timeouts are in seconds, 0 is never).
 * GlobalPowerPolicy: Policies (REG_BINARY, GLOBAL_USER_POWER_POLICY), of which GlobalFlags is used.
 * XP has the hibernation timeouts in the machine's half of the policy, which a user may not write; here they are
 * HibernateTimeoutAc and HibernateTimeoutDc (REG_DWORD) next to the scheme's Policies. Header only.
 */

#ifndef __WEXPOWERCFG_H
#define __WEXPOWERCFG_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winternl.h>   /* NTSTATUS, which powrprof.h uses */
#include <powrprof.h>

#define WEX_POWERCFG_KEY  L"Control Panel\\PowerCfg"
#define WEX_POWERCFG_SCHEMES WEX_POWERCFG_KEY L"\\PowerPolicies"
#define WEX_POWERCFG_GLOBAL  WEX_POWERCFG_KEY L"\\GlobalPowerPolicy"
#define WEX_POWER_SCHEMES_MAX 64

/* stobject's window of the power icon: WEX_WM_POWER_APPLY posted there applies the settings again. A message of our own,
 * because WM_SETTINGCHANGE can only be sent (PostMessage refuses messages with a pointer). */
#define WEX_POWER_TRAY_CLASS L"Power Tray Window"
#define WEX_WM_POWER_APPLY   (WM_APP + 222)

struct wex_power_scheme
{
    UINT id;
    WCHAR name[64];
    USER_POWER_POLICY policy;
    DWORD hibernate_ac, hibernate_dc;   /* seconds */
};

static inline void wex_power_notify(void)
{
    HWND tray = FindWindowW( WEX_POWER_TRAY_CLASS, NULL );
    if (tray) PostMessageW( tray, WEX_WM_POWER_APPLY, 0, 0 );
}

/* the action that belongs to the standby timeouts; call it after changing them */
static inline void wex_power_set_idle( USER_POWER_POLICY *policy, ULONG ac, ULONG dc )
{
    policy->IdleTimeoutAc = ac;
    policy->IdleTimeoutDc = dc;
    policy->IdleAc.Action = ac ? PowerActionSleep : PowerActionNone;
    policy->IdleDc.Action = dc ? PowerActionSleep : PowerActionNone;
}

static inline LSTATUS wex_power_write_scheme( const struct wex_power_scheme *scheme )
{
    WCHAR path[100];
    LSTATUS ret;
    HKEY key;

    swprintf( path, ARRAY_SIZE(path), L"%s\\%u", WEX_POWERCFG_SCHEMES, scheme->id );
    if ((ret = RegCreateKeyExW( HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL ))) return ret;
    ret = RegSetValueExW( key, L"Name", 0, REG_SZ, (const BYTE *)scheme->name, (lstrlenW( scheme->name ) + 1) * sizeof(WCHAR) );
    if (!ret) ret = RegSetValueExW( key, L"Policies", 0, REG_BINARY, (const BYTE *)&scheme->policy, sizeof(scheme->policy) );
    if (!ret) ret = RegSetValueExW( key, L"HibernateTimeoutAc", 0, REG_DWORD, (const BYTE *)&scheme->hibernate_ac, sizeof(DWORD) );
    if (!ret) ret = RegSetValueExW( key, L"HibernateTimeoutDc", 0, REG_DWORD, (const BYTE *)&scheme->hibernate_dc, sizeof(DWORD) );
    RegCloseKey( key );
    return ret;
}

static inline BOOL wex_power_read_scheme( UINT id, struct wex_power_scheme *scheme )
{
    WCHAR path[100];
    DWORD size, type;
    BOOL ret;
    HKEY key;

    memset( scheme, 0, sizeof(*scheme) );
    scheme->id = id;
    swprintf( path, ARRAY_SIZE(path), L"%s\\%u", WEX_POWERCFG_SCHEMES, id );
    if (RegOpenKeyExW( HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE, &key )) return FALSE;
    size = sizeof(scheme->name) - sizeof(WCHAR);
    ret = !RegQueryValueExW( key, L"Name", NULL, &type, (BYTE *)scheme->name, &size ) && type == REG_SZ && scheme->name[0];
    size = sizeof(scheme->policy);
    if (ret) ret = !RegQueryValueExW( key, L"Policies", NULL, &type, (BYTE *)&scheme->policy, &size ) &&
                   type == REG_BINARY && size == sizeof(scheme->policy);
    size = sizeof(DWORD);
    if (RegQueryValueExW( key, L"HibernateTimeoutAc", NULL, &type, (BYTE *)&scheme->hibernate_ac, &size ) ||
        type != REG_DWORD) scheme->hibernate_ac = 0;
    size = sizeof(DWORD);
    if (RegQueryValueExW( key, L"HibernateTimeoutDc", NULL, &type, (BYTE *)&scheme->hibernate_dc, &size ) ||
        type != REG_DWORD) scheme->hibernate_dc = 0;
    RegCloseKey( key );
    return ret;
}

/* XP's six schemes, written the first time; afterwards only the registry counts, so that a deleted one stays deleted */
static inline void wex_power_create_schemes(void)
{
    static const struct
    {
        const WCHAR *name;
        struct { BYTE video, disk, standby, throttle; } ac, dc;   /* minutes */
    } schemes[] =
    {
        { L"Home/Office Desk",         { 20,  0,  0, PO_THROTTLE_ADAPTIVE }, {  5, 10,  5, PO_THROTTLE_ADAPTIVE } },
        { L"Portable/Laptop",          { 15, 30, 20, PO_THROTTLE_ADAPTIVE }, {  5,  5,  5, PO_THROTTLE_ADAPTIVE } },
        { L"Presentation",             {  0,  0,  0, PO_THROTTLE_ADAPTIVE }, {  0,  5, 15, PO_THROTTLE_ADAPTIVE } },
        { L"Always On",                { 20,  0,  0, PO_THROTTLE_NONE },     { 15, 30,  0, PO_THROTTLE_NONE } },
        { L"Minimal Power Management", { 15,  0,  0, PO_THROTTLE_ADAPTIVE }, {  5, 15,  5, PO_THROTTLE_ADAPTIVE } },
        { L"Max Battery",              { 15,  0, 20, PO_THROTTLE_ADAPTIVE }, {  1,  3,  2, PO_THROTTLE_DEGRADE } },
    };
    struct wex_power_scheme scheme;
    DWORD count = 0;
    unsigned int i;
    HKEY key;

    if (!RegOpenKeyExW( HKEY_CURRENT_USER, WEX_POWERCFG_SCHEMES, 0, KEY_QUERY_VALUE, &key ))
    {
        RegQueryInfoKeyW( key, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL );
        RegCloseKey( key );
        if (count) return;
    }
    for (i = 0; i < ARRAY_SIZE(schemes); i++)
    {
        memset( &scheme, 0, sizeof(scheme) );
        scheme.id = i;
        lstrcpynW( scheme.name, schemes[i].name, ARRAY_SIZE(scheme.name) );
        scheme.policy.Revision = 1;
        wex_power_set_idle( &scheme.policy, schemes[i].ac.standby * 60, schemes[i].dc.standby * 60 );
        scheme.policy.IdleSensitivityAc = scheme.policy.IdleSensitivityDc = 50;
        scheme.policy.ThrottlePolicyAc = schemes[i].ac.throttle;
        scheme.policy.ThrottlePolicyDc = schemes[i].dc.throttle;
        scheme.policy.MaxSleepAc = scheme.policy.MaxSleepDc = PowerSystemSleeping3;
        scheme.policy.VideoTimeoutAc = schemes[i].ac.video * 60;
        scheme.policy.VideoTimeoutDc = schemes[i].dc.video * 60;
        scheme.policy.SpindownTimeoutAc = schemes[i].ac.disk * 60;
        scheme.policy.SpindownTimeoutDc = schemes[i].dc.disk * 60;
        wex_power_write_scheme( &scheme );
    }
}

/* every scheme, in the order of their numbers */
static inline UINT wex_power_read_schemes( struct wex_power_scheme *schemes, UINT max )
{
    UINT count = 0, id, i, j;
    WCHAR name[16], *end;
    DWORD size;
    HKEY key;

    wex_power_create_schemes();
    if (RegOpenKeyExW( HKEY_CURRENT_USER, WEX_POWERCFG_SCHEMES, 0, KEY_ENUMERATE_SUB_KEYS, &key )) return 0;
    for (i = 0; count < max; i++)
    {
        size = ARRAY_SIZE(name);
        if (RegEnumKeyExW( key, i, name, &size, NULL, NULL, NULL, NULL ) == ERROR_NO_MORE_ITEMS) break;
        id = wcstoul( name, &end, 10 );
        if (end == name || *end || !wex_power_read_scheme( id, &schemes[count] )) continue;
        for (j = count; j && schemes[j - 1].id > schemes[j].id; j--)
        {
            struct wex_power_scheme swap = schemes[j];
            schemes[j] = schemes[j - 1];
            schemes[j - 1] = swap;
        }
        count++;
    }
    RegCloseKey( key );
    return count;
}

static inline UINT wex_power_get_active(void)
{
    WCHAR text[16] = L"";
    DWORD size = sizeof(text) - sizeof(WCHAR);

    if (RegGetValueW( HKEY_CURRENT_USER, WEX_POWERCFG_KEY, L"CurrentPowerPolicy", RRF_RT_REG_SZ, NULL, text, &size )) return 0;
    return wcstoul( text, NULL, 10 );
}

static inline LSTATUS wex_power_set_active( UINT id )
{
    WCHAR text[16];

    swprintf( text, ARRAY_SIZE(text), L"%u", id );
    return RegSetKeyValueW( HKEY_CURRENT_USER, WEX_POWERCFG_KEY, L"CurrentPowerPolicy", REG_SZ, text,
                            (lstrlenW( text ) + 1) * sizeof(WCHAR) );
}

/* Advanced page: EnableSysTrayBatteryMeter (Always show icon on the taskbar), EnablePasswordLogon (Prompt for password
 * when computer resumes from standby). A new user has the password prompt, and the icon on a computer with a battery. */
static inline void wex_power_read_global( GLOBAL_USER_POWER_POLICY *policy, BOOL has_battery )
{
    DWORD size = sizeof(*policy);

    if (!RegGetValueW( HKEY_CURRENT_USER, WEX_POWERCFG_GLOBAL, L"Policies", RRF_RT_REG_BINARY, NULL, policy, &size ) &&
        size == sizeof(*policy)) return;
    memset( policy, 0, sizeof(*policy) );
    policy->Revision = 1;
    policy->GlobalFlags = EnablePasswordLogon | (has_battery ? EnableSysTrayBatteryMeter : 0);
}

static inline LSTATUS wex_power_write_global( const GLOBAL_USER_POWER_POLICY *policy )
{
    return RegSetKeyValueW( HKEY_CURRENT_USER, WEX_POWERCFG_GLOBAL, L"Policies", REG_BINARY, policy, sizeof(*policy) );
}

#endif
