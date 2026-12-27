/*
 * Wine Sounds and Audio Devices Control Panel Applet (mmsys.cpl)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 Sounds and Audio Devices
 * Control Panel applet, providing Volume, Sounds, and Audio device property pages.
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
#include <commdlg.h>
#include <cpl.h>
#include <shellapi.h>
#include <mmsystem.h>

#include "wexhost.h"
#include "resource.h"

static HINSTANCE g_hInstance = NULL;

/* bits of Applets\SysTray "Services" as on Windows: 1 power, 2 unplug or eject hardware, 4 volume; all on by default */
#define STSERVICE_VOLUME 0x00000004
#define STSERVICE_ALL    0x00000007
#define SYSTRAY_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray"

#define WM_AUDIO_CHANGED (WM_APP + 1)   /* from wexhost: a device, a volume or the default device changed */
#define MAX_DEVICES 32

/* the devices that there are, at most MAX_DEVICES */
static DWORD list_devices(DWORD kind, WEX_AUDIO_ITEM *items)
{
    DWORD count = 0, err = WexAudioList(kind, items, MAX_DEVICES, &count);

    return err && err != ERROR_MORE_DATA ? 0 : min(count, MAX_DEVICES);
}

static void device_name(const WEX_AUDIO_ITEM *item, WCHAR *buffer, int size)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, item->description[0] ? item->description : item->name, -1, buffer, size))
        buffer[size - 1] = 0;
}

static DWORD read_tray_services(void)
{
    DWORD services, size = sizeof(services);

    if (RegGetValueW(HKEY_CURRENT_USER, SYSTRAY_KEY, L"Services", RRF_RT_REG_DWORD, NULL, &services, &size))
        return STSERVICE_ALL;
    return services;
}

/* Page 1: Volume, of the default playback device */
static void show_volume(HWND hwnd)
{
    static const UINT controls[] = { IDC_VOL_SLIDER, IDC_VOL_MUTE, IDC_VOL_SYSTRAY, IDC_VOL_SPKR_VOL, IDC_VOL_SPKR_ADV };
    static WEX_AUDIO_ITEM devices[MAX_DEVICES];
    HWND slider = GetDlgItem(hwnd, IDC_VOL_SLIDER);
    WCHAR name[256], old[256];
    DWORD count = list_devices(WEX_AUDIO_PLAYBACK, devices), i;

    for (i = 0; i < ARRAYSIZE(controls); i++) EnableWindow(GetDlgItem(hwnd, controls[i]), count != 0);
    for (i = 0; i < count && !devices[i].is_default; i++) /* nothing */;
    if (i == count) i = 0;
    if (count) device_name(&devices[i], name, ARRAYSIZE(name));
    else LoadStringW(g_hInstance, IDS_NO_AUDIO_DEVICE, name, ARRAYSIZE(name));
    GetDlgItemTextW(hwnd, IDC_VOL_DEVICENAME, old, ARRAYSIZE(old));
    if (wcscmp(old, name)) SetDlgItemTextW(hwnd, IDC_VOL_DEVICENAME, name);
    if (GetCapture() == slider) return;   /* the user is moving it */
    SendMessageW(slider, TBM_SETPOS, TRUE, count ? devices[i].volume : 0);
    CheckDlgButton(hwnd, IDC_VOL_MUTE, count && devices[i].mute ? BST_CHECKED : BST_UNCHECKED);
}

static INT_PTR CALLBACK VolumePageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hName = GetDlgItem(hwnd, IDC_VOL_DEVICENAME);
        HWND hSlider = GetDlgItem(hwnd, IDC_VOL_SLIDER);
        HWND hSetup = GetDlgItem(hwnd, IDC_VOL_SPKR_SETUP);

        if (hSlider)
        {
            SendMessageW(hSlider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendMessageW(hSlider, TBM_SETPAGESIZE, 0, 10);
        }
        /* a device may have an & in its name */
        SetWindowLongW(hName, GWL_STYLE, GetWindowLongW(hName, GWL_STYLE) | SS_NOPREFIX);
        WexHostSubscribe(hwnd, WM_AUDIO_CHANGED, WEX_HOST_CHANGE_AUDIO);
        show_volume(hwnd);

        CheckDlgButton(hwnd, IDC_VOL_SYSTRAY, (read_tray_services() & STSERVICE_VOLUME) ? BST_CHECKED : BST_UNCHECKED);

        /* Populate speaker setup list */
        if (hSetup)
        {
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"Desktop stereo speakers");
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"Laptop stereo speakers");
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"Stereo headphones");
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"Quadraphonic speakers");
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"5.1 surround sound speakers");
            SendMessageW(hSetup, CB_ADDSTRING, 0, (LPARAM)L"7.1 home theater speakers");
            SendMessageW(hSetup, CB_SETCURSEL, 0, 0);
        }
        return TRUE;
    }

    case WM_AUDIO_CHANGED:
        show_volume(hwnd);
        return TRUE;

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        break;

    case WM_HSCROLL:
    {
        HWND hSlider = GetDlgItem(hwnd, IDC_VOL_SLIDER);
        if (hSlider && (HWND)lparam == hSlider)
        {
            WexAudioSetVolume(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT, (int)SendMessageW(hSlider, TBM_GETPOS, 0, 0),
                              WEX_AUDIO_KEEP_BALANCE);
        }
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_VOL_MUTE:
            if (HIWORD(wparam) == BN_CLICKED)
                WexAudioSetMute(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT, IsDlgButtonChecked(hwnd, IDC_VOL_MUTE) == BST_CHECKED);
            return TRUE;

        case IDC_VOL_SYSTRAY:
            if (HIWORD(wparam) == BN_CLICKED)
            {
                BOOL show_tray = (IsDlgButtonChecked(hwnd, IDC_VOL_SYSTRAY) == BST_CHECKED);
                HKEY hKey;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, SYSTRAY_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
                {
                    DWORD services = read_tray_services();
                    HWND tray = FindWindowW(L"Volume Tray Window", NULL);

                    if (show_tray) services |= STSERVICE_VOLUME;
                    else services &= ~STSERVICE_VOLUME;
                    RegSetValueExW(hKey, L"Services", 0, REG_DWORD, (const BYTE *)&services, sizeof(services));
                    RegCloseKey(hKey);
                    /* stobject's volume icon follows at once; without the message its timer finds the change */
                    if (tray) SendMessageTimeoutW(tray, WM_SETTINGCHANGE, 0, (LPARAM)L"Applets\\SysTray", SMTO_ABORTIFHUNG, 1000, NULL);
                }
            }
            return TRUE;

        case IDC_VOL_SPKR_VOL:
        case IDC_VOL_SPKR_ADV:
            ShellExecuteW(NULL, L"open", L"sndvol32.exe", NULL, NULL, SW_SHOWNORMAL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* Page 2: Sounds */
#define MAX_SOUND_EVENTS 128
#define MAX_SOUND_SCHEMES 64
#define APPEVENTS_SCHEMES_KEY L"AppEvents\\Schemes"
#define APPEVENTS_NAMES_KEY   L"AppEvents\\Schemes\\Names"
#define APPEVENTS_APPS_KEY    L"AppEvents\\Schemes\\Apps\\.Default"
#define APPEVENTS_LABELS_KEY  L"AppEvents\\EventLabels"

typedef struct
{
    WCHAR key[128];
    WCHAR label[128];
    WCHAR current[MAX_PATH];
    WCHAR saved[MAX_PATH];   /* what the registry has */
} SOUND_EVENT;

typedef struct
{
    WCHAR key[128];
    WCHAR display[128];
    BOOL is_builtin;
} SOUND_SCHEME;

static SOUND_EVENT g_events[MAX_SOUND_EVENTS];
static int g_event_count;
static SOUND_SCHEME g_schemes[MAX_SOUND_SCHEMES];
static int g_scheme_count;
static WCHAR g_active_scheme[128];
static WCHAR g_saved_scheme[128];   /* what the registry has */
static BOOL g_snd_dirty;
static BOOL g_snd_updating;
static WCHAR g_snd_none[64];

static BOOL is_none_sound(const WCHAR *s)
{
    return !s || !s[0] || !wcsicmp(s, g_snd_none);
}

static BOOL is_full_path(const WCHAR *path)
{
    if (!path || !path[0]) return FALSE;
    return (path[0] && path[1] == L':') || wcschr(path, L'\\') != NULL || wcschr(path, L'/') != NULL;
}

/* The file of a sound as winmm wants it: PlaySound opens the registry's string as it is, without variables and
 * without looking in the Media folder.  OUT holds MAX_PATH characters; FALSE when the path does not fit. */
static BOOL get_sound_path(const WCHAR *sound, WCHAR *out)
{
    WCHAR expanded[MAX_PATH], windir[MAX_PATH];
    DWORD len = ExpandEnvironmentStringsW(sound, expanded, ARRAY_SIZE(expanded));

    out[0] = 0;
    if (!len || len > ARRAY_SIZE(expanded)) return FALSE;
    if (is_full_path(expanded)) lstrcpyW(out, expanded);
    else
    {
        GetWindowsDirectoryW(windir, ARRAY_SIZE(windir));
        if (lstrlenW(windir) + lstrlenW(expanded) + 8 > MAX_PATH) return FALSE;
        swprintf(out, MAX_PATH, L"%s\\Media\\%s", windir, expanded);
    }
    return TRUE;
}

static const WCHAR *sound_basename(const WCHAR *path)
{
    const WCHAR *p = wcsrchr(path, L'\\');
    const WCHAR *q = wcsrchr(path, L'/');
    if (q && (!p || q > p)) p = q;
    return p ? p + 1 : path;
}

static BOOL read_reg_default_sz(HKEY root, const WCHAR *subkey, WCHAR *out, DWORD out_chars)
{
    DWORD size = out_chars * sizeof(WCHAR);
    BOOL found = !RegGetValueW(root, subkey, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, out, &size);

    if (!found) out[0] = 0;   /* a value of another type leaves its bytes in the buffer */
    return found;
}

static BOOL write_reg_default_sz(HKEY root, const WCHAR *subkey, const WCHAR *val)
{
    BOOL ret = FALSE;
    HKEY hkey;

    if (!RegCreateKeyExW(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &hkey, NULL))
    {
        ret = !RegSetValueExW(hkey, L"", 0, REG_EXPAND_SZ, (const BYTE *)val, (lstrlenW(val) + 1) * sizeof(WCHAR));
        RegCloseKey(hkey);
    }
    return ret;
}

/* The key that keeps the sounds of the default scheme.  Nothing writes the events' ".Default" keys here, and this page
 * must not either: winmm plays what is in them instead of ".Current". */
#define ORIGINAL_KEY L".Original"

/* the sounds of a scheme into the events; the caller shows and applies them */
static void read_scheme_sounds(const WCHAR *scheme)
{
    int i;

    for (i = 0; i < g_event_count; i++)
    {
        WCHAR subkey[384], *sound = g_events[i].current;

        sound[0] = 0;
        if (!wcsicmp(scheme, L".None")) continue;
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\%s", APPEVENTS_APPS_KEY, g_events[i].key, scheme);
        if (read_reg_default_sz(HKEY_CURRENT_USER, subkey, sound, MAX_PATH) || wcsicmp(scheme, L".Default")) continue;
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\" ORIGINAL_KEY, APPEVENTS_APPS_KEY, g_events[i].key);
        /* not kept yet: the default scheme is the one in use, or nothing is known of it */
        if (!read_reg_default_sz(HKEY_CURRENT_USER, subkey, sound, MAX_PATH) && !wcsicmp(g_saved_scheme, L".Default"))
            lstrcpyW(sound, g_events[i].saved);
    }
}

static void apply_sounds(void)
{
    WCHAR subkey[384], path[MAX_PATH];
    int i;

    for (i = 0; i < g_event_count; i++)
    {
        /* going away from the default sounds for the first time: keep them, or "Windows Default" had nothing to give */
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\" ORIGINAL_KEY, APPEVENTS_APPS_KEY, g_events[i].key);
        if (!wcsicmp(g_saved_scheme, L".Default") && !read_reg_default_sz(HKEY_CURRENT_USER, subkey, path, ARRAY_SIZE(path)))
            write_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].saved);

        if (!wcscmp(g_events[i].current, g_events[i].saved)) continue;
        if (!g_events[i].current[0] || !get_sound_path(g_events[i].current, path)) path[0] = 0;
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\.Current", APPEVENTS_APPS_KEY, g_events[i].key);
        if (write_reg_default_sz(HKEY_CURRENT_USER, subkey, path)) lstrcpyW(g_events[i].saved, g_events[i].current);
    }
    write_reg_default_sz(HKEY_CURRENT_USER, APPEVENTS_SCHEMES_KEY, g_active_scheme);
    lstrcpyW(g_saved_scheme, g_active_scheme);
}

static int find_scheme_index(const WCHAR *key)
{
    int i;
    for (i = 0; i < g_scheme_count; i++)
        if (!wcsicmp(g_schemes[i].key, key)) return i;
    return -1;
}

static void load_sound_schemes(HWND hwnd, const WCHAR *select_key)
{
    HWND hScheme = GetDlgItem(hwnd, IDC_SND_SCHEME);
    WCHAR default_label[128], none_label[128];
    HKEY hNames;
    DWORD idx;
    int i, sel = 0;

    LoadStringW(g_hInstance, IDS_SND_DEFAULT_SCHEME, default_label, ARRAY_SIZE(default_label));
    LoadStringW(g_hInstance, IDS_SND_NO_SOUNDS, none_label, ARRAY_SIZE(none_label));

    g_scheme_count = 0;
    lstrcpynW(g_schemes[g_scheme_count].key, L".Default", 128);
    lstrcpynW(g_schemes[g_scheme_count].display, default_label, 128);
    g_schemes[g_scheme_count].is_builtin = TRUE;
    g_scheme_count++;

    lstrcpynW(g_schemes[g_scheme_count].key, L".None", 128);
    lstrcpynW(g_schemes[g_scheme_count].display, none_label, 128);
    g_schemes[g_scheme_count].is_builtin = TRUE;
    g_scheme_count++;

    if (!RegOpenKeyExW(HKEY_CURRENT_USER, APPEVENTS_NAMES_KEY, 0, KEY_ENUMERATE_SUB_KEYS, &hNames))
    {
        for (idx = 0; g_scheme_count < MAX_SOUND_SCHEMES; idx++)
        {
            WCHAR name[128], subkey[256], disp[128];
            DWORD name_len = ARRAY_SIZE(name);

            if (RegEnumKeyExW(hNames, idx, name, &name_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            if (!wcsicmp(name, L".Default") || !wcsicmp(name, L".None"))
            {
                int existing = find_scheme_index(name);
                swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_NAMES_KEY, name);
                read_reg_default_sz(HKEY_CURRENT_USER, subkey, disp, ARRAY_SIZE(disp));
                if (existing >= 0 && disp[0])
                    lstrcpynW(g_schemes[existing].display, disp, 128);
                continue;
            }
            if (name[0] == L'.') continue;   /* .Current and the like: Delete must not reach them */
            lstrcpynW(g_schemes[g_scheme_count].key, name, 128);
            swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_NAMES_KEY, name);
            read_reg_default_sz(HKEY_CURRENT_USER, subkey, disp, ARRAY_SIZE(disp));
            lstrcpynW(g_schemes[g_scheme_count].display, disp[0] ? disp : name, 128);
            g_schemes[g_scheme_count].is_builtin = FALSE;
            g_scheme_count++;
        }
        RegCloseKey(hNames);
    }

    SendMessageW(hScheme, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < g_scheme_count; i++)
    {
        SendMessageW(hScheme, CB_ADDSTRING, 0, (LPARAM)g_schemes[i].display);
        if (select_key && !wcsicmp(g_schemes[i].key, select_key))
            sel = i;
    }
    SendMessageW(hScheme, CB_SETCURSEL, sel, 0);
    EnableWindow(GetDlgItem(hwnd, IDC_SND_DELETE), sel >= 0 && sel < g_scheme_count && !g_schemes[sel].is_builtin);
}

static void load_sound_events(void)
{
    /* the events of Windows; the registry has only those a theme or this page gave a sound */
    static const struct { const WCHAR *key; UINT label; } known[] = {
        { L"SystemAsterisk",    IDS_EVENT_ASTERISK },
        { L"Close",             IDS_EVENT_CLOSE },
        { L"SystemHand",        IDS_EVENT_HAND },
        { L".Default",          IDS_EVENT_DEFAULT },
        { L"DeviceConnect",     IDS_EVENT_CONNECT },
        { L"DeviceDisconnect",  IDS_EVENT_DISCONNECT },
        { L"SystemExclamation", IDS_EVENT_EXCLAMATION },
        { L"SystemExit",        IDS_EVENT_EXIT },
        { L"Maximize",          IDS_EVENT_MAXIMIZE },
        { L"MenuCommand",       IDS_EVENT_MENUCOMMAND },
        { L"MenuPopup",         IDS_EVENT_MENUPOPUP },
        { L"Minimize",          IDS_EVENT_MINIMIZE },
        { L"MailBeep",          IDS_EVENT_MAIL },
        { L"Open",              IDS_EVENT_OPEN },
        { L"AppGPFault",        IDS_EVENT_GPFAULT },
        { L"SystemQuestion",    IDS_EVENT_QUESTION },
        { L"RestoreDown",       IDS_EVENT_RESTOREDOWN },
        { L"RestoreUp",         IDS_EVENT_RESTOREUP },
        { L"SystemStart",       IDS_EVENT_START },
        { L"WindowsLogoff",     IDS_EVENT_LOGOFF },
        { L"WindowsLogon",      IDS_EVENT_LOGON },
    };
    HKEY hApps;
    DWORD idx;
    int i;

    for (i = 0; i < (int)ARRAY_SIZE(known); i++)
    {
        lstrcpyW(g_events[i].key, known[i].key);
        LoadStringW(g_hInstance, known[i].label, g_events[i].label, ARRAY_SIZE(g_events[i].label));
    }
    g_event_count = (int)ARRAY_SIZE(known);

    if (!RegOpenKeyExW(HKEY_CURRENT_USER, APPEVENTS_APPS_KEY, 0, KEY_ENUMERATE_SUB_KEYS, &hApps))
    {
        for (idx = 0; g_event_count < MAX_SOUND_EVENTS; idx++)
        {
            WCHAR key[128], subkey[300], label[128];
            DWORD key_len = ARRAY_SIZE(key);

            if (RegEnumKeyExW(hApps, idx, key, &key_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            for (i = 0; i < (int)ARRAY_SIZE(known); i++) if (!wcsicmp(key, known[i].key)) break;
            if (i < (int)ARRAY_SIZE(known)) continue;
            lstrcpyW(g_events[g_event_count].key, key);
            swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_LABELS_KEY, key);
            read_reg_default_sz(HKEY_CURRENT_USER, subkey, label, ARRAY_SIZE(label));
            lstrcpyW(g_events[g_event_count].label, label[0] ? label : key);
            g_event_count++;
        }
        RegCloseKey(hApps);
    }

    for (i = 0; i < g_event_count; i++)
    {
        WCHAR subkey[300];

        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\.Current", APPEVENTS_APPS_KEY, g_events[i].key);
        read_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current, MAX_PATH);
        lstrcpyW(g_events[i].saved, g_events[i].current);
    }
}

static void populate_sound_files_combo(HWND hwnd)
{
    HWND hFile = GetDlgItem(hwnd, IDC_SND_FILE);
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;

    SendMessageW(hFile, CB_RESETCONTENT, 0, 0);
    SendMessageW(hFile, CB_ADDSTRING, 0, (LPARAM)g_snd_none);
    GetWindowsDirectoryW(pattern, ARRAY_SIZE(pattern));
    lstrcatW(pattern, L"\\Media\\*.wav");
    hFind = FindFirstFileW(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                SendMessageW(hFile, CB_ADDSTRING, 0, (LPARAM)fd.cFileName);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
}

static void show_event_sound(HWND hwnd, int index)
{
    HWND hFile = GetDlgItem(hwnd, IDC_SND_FILE);
    g_snd_updating = TRUE;
    if (index >= 0 && index < g_event_count && g_events[index].current[0])
    {
        const WCHAR *val = g_events[index].current, *name = sound_basename(val);
        WCHAR media[MAX_PATH];
        int found = CB_ERR;

        /* the list has the names of the files in the Media folder */
        if (get_sound_path(name, media) && !wcsicmp(val, name == val ? name : media))
            found = (int)SendMessageW(hFile, CB_FINDSTRINGEXACT, -1, (LPARAM)name);
        SendMessageW(hFile, CB_SETCURSEL, found, 0);
        if (found == CB_ERR) SetWindowTextW(hFile, val);
    }
    else
        SendMessageW(hFile, CB_SETCURSEL, 0, 0);
    g_snd_updating = FALSE;
}

static void refresh_events_listview(HWND hwnd)
{
    HWND hEvents = GetDlgItem(hwnd, IDC_SND_EVENTS);
    int i;

    SendMessageW(hEvents, LVM_DELETEALLITEMS, 0, 0);
    for (i = 0; i < g_event_count; i++)
    {
        LVITEMW item;
        const WCHAR *disp = g_events[i].current[0] ? sound_basename(g_events[i].current) : g_snd_none;

        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.iSubItem = 0;
        item.pszText = g_events[i].label;
        SendMessageW(hEvents, LVM_INSERTITEMW, 0, (LPARAM)&item);

        item.iSubItem = 1;
        item.pszText = (LPWSTR)disp;
        SendMessageW(hEvents, LVM_SETITEMW, 0, (LPARAM)&item);
    }
    if (g_event_count > 0)
    {
        LVITEMW state;
        memset(&state, 0, sizeof(state));
        state.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        state.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(hEvents, LVM_SETITEMSTATE, 0, (LPARAM)&state);
        show_event_sound(hwnd, 0);
    }
}

static void set_event_sound(HWND hwnd, int sel, const WCHAR *path)
{
    HWND hEvents = GetDlgItem(hwnd, IDC_SND_EVENTS);
    LVITEMW item;
    const WCHAR *disp;

    if (sel < 0 || sel >= g_event_count) return;
    if (is_none_sound(path))
        g_events[sel].current[0] = 0;
    else
        lstrcpynW(g_events[sel].current, path, ARRAY_SIZE(g_events[sel].current));

    disp = g_events[sel].current[0] ? sound_basename(g_events[sel].current) : g_snd_none;
    memset(&item, 0, sizeof(item));
    item.mask = LVIF_TEXT;
    item.iItem = sel;
    item.iSubItem = 1;
    item.pszText = (LPWSTR)disp;
    SendMessageW(hEvents, LVM_SETITEMW, 0, (LPARAM)&item);
    g_snd_dirty = TRUE;
    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
}

static void scheme_message(HWND hwnd, UINT id)
{
    WCHAR text[128], caption[64];

    GetWindowTextW(hwnd, caption, ARRAY_SIZE(caption));
    LoadStringW(g_hInstance, id, text, ARRAY_SIZE(text));
    MessageBoxW(hwnd, text, caption, MB_OK | MB_ICONEXCLAMATION);
}

/* Save the sounds shown as a scheme.  The registry key gets the name without backslashes, which would make keys below
 * keys; the name itself is the value.  KEY holds 128 characters. */
static BOOL save_sound_scheme(const WCHAR *name, WCHAR *key)
{
    WCHAR subkey[384], *p;
    BOOL ret;
    int i;

    for (i = 0; i < g_scheme_count; i++)   /* saving under a name that exists replaces that scheme */
        if (!g_schemes[i].is_builtin && !wcsicmp(g_schemes[i].display, name)) break;
    lstrcpynW(key, i < g_scheme_count ? g_schemes[i].key : name, 128);
    for (p = key; *p; p++) if (*p == '\\') *p = '_';

    swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_NAMES_KEY, key);
    ret = write_reg_default_sz(HKEY_CURRENT_USER, subkey, name);
    for (i = 0; i < g_event_count && ret; i++)
    {
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\%s", APPEVENTS_APPS_KEY, g_events[i].key, key);
        ret = write_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current);
    }
    return ret;
}

static INT_PTR CALLBACK save_snd_scheme_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WCHAR *out = (WCHAR *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        out = (WCHAR *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        SetDlgItemTextW(hwnd, IDC_SND_SCHEMENAME, out);
        SendDlgItemMessageW(hwnd, IDC_SND_SCHEMENAME, EM_SETLIMITTEXT, 127, 0);
        SendDlgItemMessageW(hwnd, IDC_SND_SCHEMENAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(hwnd, IDC_SND_SCHEMENAME));
        return FALSE;

    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            WCHAR raw[128], *start, *end;
            int i;
            GetDlgItemTextW(hwnd, IDC_SND_SCHEMENAME, raw, ARRAY_SIZE(raw));
            start = raw;
            while (*start == L' ' || *start == L'\t') start++;
            end = start + wcslen(start);
            while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) *--end = 0;
            if (!start[0])
            {
                scheme_message(hwnd, IDS_SND_SCHEME_EMPTY);
                return TRUE;
            }
            for (i = 0; i < g_scheme_count; i++)
                if (g_schemes[i].is_builtin && !wcsicmp(start, g_schemes[i].display)) break;
            /* a key with a leading dot next to the schemes is not a scheme: .Default, .Current, .Original */
            if (start[0] == L'.' || i < g_scheme_count)
            {
                scheme_message(hwnd, IDS_SND_SCHEME_BUILTIN);
                return TRUE;
            }
            lstrcpynW(out, start, 128);
            EndDialog(hwnd, IDOK);
            return TRUE;
        }
        if (LOWORD(wparam) == IDCANCEL)
        {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void delete_scheme_event_keys(const WCHAR *scheme_key)
{
    int i;
    for (i = 0; i < g_event_count; i++)
    {
        WCHAR subkey[384];
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\%s", APPEVENTS_APPS_KEY, g_events[i].key, scheme_key);
        RegDeleteKeyW(HKEY_CURRENT_USER, subkey);
    }
    {
        WCHAR subkey[256];
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_NAMES_KEY, scheme_key);
        RegDeleteKeyW(HKEY_CURRENT_USER, subkey);
    }
}

static INT_PTR CALLBACK SoundsPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hEvents = GetDlgItem(hwnd, IDC_SND_EVENTS);
        LVCOLUMNW lvc = {0};

        LoadStringW(g_hInstance, IDS_SND_NONE, g_snd_none, ARRAY_SIZE(g_snd_none));
        g_snd_dirty = FALSE;
        read_reg_default_sz(HKEY_CURRENT_USER, APPEVENTS_SCHEMES_KEY, g_active_scheme, ARRAY_SIZE(g_active_scheme));
        if (!g_active_scheme[0]) lstrcpyW(g_active_scheme, L".Default");
        lstrcpyW(g_saved_scheme, g_active_scheme);

        load_sound_schemes(hwnd, g_active_scheme);
        populate_sound_files_combo(hwnd);
        load_sound_events();

        if (hEvents)
        {
            SendMessageW(hEvents, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);

            lvc.mask = LVCF_TEXT | LVCF_WIDTH;
            lvc.cx = 120;
            lvc.pszText = (LPWSTR)L"Event";
            SendMessageW(hEvents, LVM_INSERTCOLUMNW, 0, (LPARAM)&lvc);

            lvc.cx = 110;
            lvc.pszText = (LPWSTR)L"Sound";
            SendMessageW(hEvents, LVM_INSERTCOLUMNW, 1, (LPARAM)&lvc);

            refresh_events_listview(hwnd);
        }
        return TRUE;
    }

    case WM_NOTIFY:
    {
        LPNMHDR pnm = (LPNMHDR)lparam;
        if (pnm && pnm->idFrom == IDC_SND_EVENTS && pnm->code == LVN_ITEMCHANGED)
        {
            LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lparam;
            if ((pnmv->uNewState & LVIS_SELECTED) && !(pnmv->uOldState & LVIS_SELECTED))
                show_event_sound(hwnd, pnmv->iItem);
        }
        else if (pnm && pnm->code == PSN_APPLY && g_snd_dirty)
        {
            apply_sounds();
            g_snd_dirty = FALSE;
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_SND_SCHEME:
            if (HIWORD(wparam) == CBN_SELCHANGE)
            {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_SND_SCHEME, CB_GETCURSEL, 0, 0);

                if (sel >= 0 && sel < g_scheme_count)
                {
                    lstrcpynW(g_active_scheme, g_schemes[sel].key, ARRAY_SIZE(g_active_scheme));
                    read_scheme_sounds(g_active_scheme);
                    EnableWindow(GetDlgItem(hwnd, IDC_SND_DELETE), !g_schemes[sel].is_builtin);
                    refresh_events_listview(hwnd);
                    g_snd_dirty = TRUE;
                    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
                }
            }
            return TRUE;

        case IDC_SND_SAVEAS:
        {
            int sel = find_scheme_index(g_active_scheme);
            WCHAR name[128] = { 0 }, key[128];

            if (sel >= 0 && !g_schemes[sel].is_builtin) lstrcpyW(name, g_schemes[sel].display);
            if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_SND_SAVESCHEME),
                                hwnd, save_snd_scheme_proc, (LPARAM)name) == IDOK)
            {
                if (!save_sound_scheme(name, key))
                {
                    scheme_message(GetParent(hwnd), IDS_SND_SAVE_FAIL);
                    return TRUE;
                }
                lstrcpyW(g_active_scheme, key);
                load_sound_schemes(hwnd, g_active_scheme);
                g_snd_dirty = TRUE;
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            return TRUE;
        }

        case IDC_SND_DELETE:
        {
            int sel = (int)SendDlgItemMessageW(hwnd, IDC_SND_SCHEME, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < g_scheme_count && !g_schemes[sel].is_builtin)
            {
                delete_scheme_event_keys(g_schemes[sel].key);
                lstrcpyW(g_active_scheme, L".Default");
                read_scheme_sounds(g_active_scheme);
                load_sound_schemes(hwnd, g_active_scheme);
                refresh_events_listview(hwnd);
                SetFocus(GetDlgItem(hwnd, IDC_SND_SCHEME));   /* Delete had it and is gray now */
                g_snd_dirty = TRUE;
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            return TRUE;
        }

        case IDC_SND_FILE:
            if (!g_snd_updating && (HIWORD(wparam) == CBN_SELCHANGE || HIWORD(wparam) == CBN_EDITCHANGE))
            {
                int ev = (int)SendDlgItemMessageW(hwnd, IDC_SND_EVENTS, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
                WCHAR path[MAX_PATH] = { 0 };

                if (HIWORD(wparam) == CBN_SELCHANGE)
                {
                    int idx = (int)SendDlgItemMessageW(hwnd, IDC_SND_FILE, CB_GETCURSEL, 0, 0);
                    WCHAR name[MAX_PATH] = { 0 };

                    if (idx > 0)   /* 0 is (None) */
                    {
                        SendDlgItemMessageW(hwnd, IDC_SND_FILE, CB_GETLBTEXT, idx, (LPARAM)name);
                        get_sound_path(name, path);
                    }
                }
                else
                    GetDlgItemTextW(hwnd, IDC_SND_FILE, path, ARRAY_SIZE(path));
                set_event_sound(hwnd, ev, path);
            }
            return TRUE;

        case IDC_SND_PLAY:
        {
            WCHAR path[MAX_PATH], full[MAX_PATH];
            GetDlgItemTextW(hwnd, IDC_SND_FILE, path, ARRAY_SIZE(path));
            if (!is_none_sound(path) && get_sound_path(path, full))
                PlaySoundW(full, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
            return TRUE;
        }

        case IDC_SND_STOP:
            PlaySoundW(NULL, 0, 0);
            return TRUE;

        case IDC_SND_BROWSE:
        {
            OPENFILENAMEW ofn = {0};
            WCHAR file[MAX_PATH] = {0};
            int ev = (int)SendDlgItemMessageW(hwnd, IDC_SND_EVENTS, LVM_GETNEXTITEM, -1, LVNI_SELECTED);

            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Wave Files (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&ofn))
            {
                set_event_sound(hwnd, ev, file);
                show_event_sound(hwnd, ev);
            }
            return TRUE;
        }
        }
        break;
    }
    return FALSE;
}

/* Page 3: Audio. The default devices are the sound server's, which keeps them for the next session. */
struct device_combo
{
    DWORD kind;
    UINT id, volume_id;
    WEX_AUDIO_ITEM items[MAX_DEVICES];
    DWORD count;
    char chosen[256];   /* the server's name of a device that the user chose and has not applied; empty: none */
};
static struct device_combo g_combos[] = { { WEX_AUDIO_PLAYBACK, IDC_AUD_PLAYBACK, IDC_AUD_VOL_PLAY },
                                          { WEX_AUDIO_RECORDING, IDC_AUD_RECORD, IDC_AUD_VOL_REC } };

/* the default devices as they are now, but for a choice that is not applied yet; the others may come and go meanwhile */
static void show_devices(HWND hwnd, struct device_combo *combo)
{
    static WEX_AUDIO_ITEM items[MAX_DEVICES];
    HWND box = GetDlgItem(hwnd, combo->id);
    DWORD count = list_devices(combo->kind | WEX_AUDIO_OTHER_PORTS, items), i, j, same;
    int sel = -1, chosen = -1;
    WCHAR name[256], text[270];

    for (i = 0; i < count && count == combo->count; i++)
        if (strcmp(items[i].name, combo->items[i].name) || strcmp(items[i].description, combo->items[i].description)) break;
    if (i < count || count != combo->count)
    {
        SendMessageW(box, CB_SHOWDROPDOWN, FALSE, 0);
        SendMessageW(box, CB_RESETCONTENT, 0, 0);
        for (i = 0; i < count; i++)
        {
            device_name(&items[i], name, ARRAYSIZE(name));
            for (j = 0, same = 1; j < i; j++) same += !strcmp(items[j].description, items[i].description);
            if (same > 1) swprintf(text, ARRAYSIZE(text), L"%u- %s", same, name);   /* two of a kind, as Windows tells them apart */
            else lstrcpynW(text, name, ARRAYSIZE(text));
            SendMessageW(box, CB_ADDSTRING, 0, (LPARAM)text);
        }
        EnableWindow(box, count != 0);
        EnableWindow(GetDlgItem(hwnd, combo->volume_id), count != 0);
    }
    memcpy(combo->items, items, count * sizeof(*items));
    combo->count = count;
    for (i = 0; i < count; i++)
    {
        if (items[i].is_default) sel = i;
        if (combo->chosen[0] && !strcmp(items[i].name, combo->chosen)) chosen = i;
    }
    if (chosen < 0) combo->chosen[0] = 0;   /* it has gone */
    else sel = chosen;
    if (!SendMessageW(box, CB_GETDROPPEDSTATE, 0, 0) && SendMessageW(box, CB_GETCURSEL, 0, 0) != sel)
        SendMessageW(box, CB_SETCURSEL, sel, 0);
}

static void devices_changed(HWND hwnd)
{
    BOOL changed = g_combos[0].chosen[0] || g_combos[1].chosen[0];

    SendMessageW(GetParent(hwnd), changed ? PSM_CHANGED : PSM_UNCHANGED, (WPARAM)hwnd, 0);
}

static void choose_device(HWND hwnd, struct device_combo *combo)
{
    int sel = SendDlgItemMessageW(hwnd, combo->id, CB_GETCURSEL, 0, 0);

    if (sel < 0 || sel >= combo->count) return;
    lstrcpynA(combo->chosen, combo->items[sel].is_default ? "" : combo->items[sel].name, ARRAYSIZE(combo->chosen));
    devices_changed(hwnd);
}

static void apply_device(HWND hwnd, struct device_combo *combo)
{
    static WEX_AUDIO_ITEM items[MAX_DEVICES];
    DWORD err = ERROR_NOT_FOUND, count, i;

    if (!combo->chosen[0]) return;
    /* as they are now: another port of a card for playback may just have made the recording devices anew */
    count = list_devices(combo->kind | WEX_AUDIO_OTHER_PORTS, items);
    for (i = 0; i < count; i++)
        if (!strcmp(items[i].name, combo->chosen)) err = WexAudioSetDefault(combo->kind, items[i].index);
    combo->chosen[0] = 0;
    if (err) show_devices(hwnd, combo);   /* otherwise the server tells of the change */
}

static INT_PTR CALLBACK AudioPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hMidi = GetDlgItem(hwnd, IDC_AUD_MIDI);

        UINT i, n;

        for (i = 0; i < ARRAYSIZE(g_combos); i++)
        {
            /* gray until there is a device */
            EnableWindow(GetDlgItem(hwnd, g_combos[i].id), FALSE);
            EnableWindow(GetDlgItem(hwnd, g_combos[i].volume_id), FALSE);
            g_combos[i].count = 0;
            g_combos[i].chosen[0] = 0;
            show_devices(hwnd, &g_combos[i]);
        }
        WexHostSubscribe(hwnd, WM_AUDIO_CHANGED, WEX_HOST_CHANGE_AUDIO);
        n = midiOutGetNumDevs();
        for (i = 0; hMidi && i < n; i++)
        {
            MIDIOUTCAPSW caps;
            if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                SendMessageW(hMidi, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
        }
        if (hMidi) SendMessageW(hMidi, CB_SETCURSEL, 0, 0);
        return TRUE;
    }

    case WM_AUDIO_CHANGED:
    {
        BOOL chosen = g_combos[0].chosen[0] || g_combos[1].chosen[0];

        show_devices(hwnd, &g_combos[0]);
        show_devices(hwnd, &g_combos[1]);
        if (chosen) devices_changed(hwnd);
        return TRUE;
    }

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        break;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_AUD_PLAYBACK:
        case IDC_AUD_RECORD:
            /* the end of the list too: Esc takes back what the arrow keys chose in it */
            if (HIWORD(wparam) == CBN_SELCHANGE || HIWORD(wparam) == CBN_CLOSEUP)
                choose_device(hwnd, &g_combos[LOWORD(wparam) == IDC_AUD_RECORD]);
            return TRUE;
        case IDC_AUD_VOL_PLAY:
        case IDC_AUD_VOL_REC:
            ShellExecuteW(NULL, L"open", L"sndvol32.exe", LOWORD(wparam) == IDC_AUD_VOL_REC ? L"/r" : NULL, NULL, SW_SHOWNORMAL);
            return TRUE;
        }
        break;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code != PSN_APPLY) break;
        apply_device(hwnd, &g_combos[0]);
        apply_device(hwnd, &g_combos[1]);
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
        return TRUE;
    }
    return FALSE;
}

static void ShowAudioPropertySheet(HWND hwndParent, UINT page)
{
    PROPSHEETPAGEW psp[3] = {0};
    PROPSHEETHEADERW psh = {0};

    psp[0].dwSize = sizeof(PROPSHEETPAGEW);
    psp[0].hInstance = g_hInstance;
    psp[0].pszTemplate = MAKEINTRESOURCEW(IDD_PAGE_VOLUME);
    psp[0].pfnDlgProc = VolumePageProc;

    psp[1].dwSize = sizeof(PROPSHEETPAGEW);
    psp[1].hInstance = g_hInstance;
    psp[1].pszTemplate = MAKEINTRESOURCEW(IDD_PAGE_SOUNDS);
    psp[1].pfnDlgProc = SoundsPageProc;

    psp[2].dwSize = sizeof(PROPSHEETPAGEW);
    psp[2].hInstance = g_hInstance;
    psp[2].pszTemplate = MAKEINTRESOURCEW(IDD_PAGE_AUDIO);
    psp[2].pfnDlgProc = AudioPageProc;

    psh.dwSize = sizeof(PROPSHEETHEADERW);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hInstance;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPL_MMSYS);
    psh.pszCaption = L"Sounds and Audio Devices Properties";
    psh.nPages = 3;
    psh.nStartPage = page < 3 ? page : 0;
    psh.ppsp = psp;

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
            info->idIcon = IDI_CPL_MMSYS;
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
            info->hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_CPL_MMSYS));
            LoadStringW(g_hInstance, IDS_CPL_NAME, info->szName, ARRAYSIZE(info->szName));
            LoadStringW(g_hInstance, IDS_CPL_INFO, info->szInfo, ARRAYSIZE(info->szInfo));
            info->szHelpFile[0] = '\0';
        }
        return 0;
    }

    case CPL_DBLCLK:
        ShowAudioPropertySheet(hwnd, 0);
        return 0;

    case CPL_STARTWPARMSW:
        /* "control mmsys.cpl,,1" opens the Sounds tab, as on XP: the parameters are the page's number */
        ShowAudioPropertySheet(hwnd, lParam2 ? _wtoi((const WCHAR *)lParam2) : 0);
        return TRUE;   /* else CPL_DBLCLK follows, and the sheet opens a second time */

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
