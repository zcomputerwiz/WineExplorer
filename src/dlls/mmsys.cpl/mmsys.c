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

#include "resource.h"

static HINSTANCE g_hInstance = NULL;

#define STSERVICE_VOLUME 0x00000001

/* Helper to execute host command asynchronously */
static void run_cmd_async(const char *cmd)
{
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    char cmd_line[512];

    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    snprintf(cmd_line, sizeof(cmd_line), "sh -c \"%s\" 2>/dev/null", cmd);
    if (CreateProcessA(NULL, cmd_line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

/* Helper to execute host command and capture output */
static BOOL run_cmd_capture(const char *cmd, char *out_buf, DWORD max_len)
{
    HANDLE hReadPipe, hWritePipe;
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd_line[512];
    DWORD bytes_read = 0;
    BOOL success = FALSE;

    if (!out_buf || max_len == 0) return FALSE;
    out_buf[0] = '\0';

    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) return FALSE;
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.hStdError = hWritePipe;
    si.hStdOutput = hWritePipe;
    si.dwFlags |= STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    memset(&pi, 0, sizeof(pi));
    snprintf(cmd_line, sizeof(cmd_line), "sh -c \"%s\"", cmd);

    if (CreateProcessA(NULL, cmd_line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        CloseHandle(hWritePipe);
        hWritePipe = NULL;

        if (WaitForSingleObject(pi.hProcess, 800) == WAIT_OBJECT_0)
        {
            ReadFile(hReadPipe, out_buf, max_len - 1, &bytes_read, NULL);
            if (bytes_read > 0)
            {
                out_buf[bytes_read] = '\0';
                success = TRUE;
            }
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    if (hWritePipe) CloseHandle(hWritePipe);
    CloseHandle(hReadPipe);
    return success;
}

static int get_audio_volume(BOOL *out_muted)
{
    char buf[256];
    int vol = 75;
    BOOL muted = FALSE;

    /* Check PipeWire */
    if (run_cmd_capture("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", buf, sizeof(buf)))
    {
        char *p = strstr(buf, "Volume:");
        if (p)
        {
            float val = 0.0f;
            if (sscanf(p + 7, "%f", &val) == 1)
                vol = (int)(val * 100.0f + 0.5f);
        }
        muted = (strstr(buf, "[MUTED]") != NULL);
    }
    else if (run_cmd_capture("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null", buf, sizeof(buf)))
    {
        char *pct = strchr(buf, '%');
        if (pct)
        {
            char *p = pct - 1;
            while (p > buf && (*p >= '0' && *p <= '9')) p--;
            vol = atoi(p + 1);
        }
        if (run_cmd_capture("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null", buf, sizeof(buf)))
            muted = (strstr(buf, "yes") != NULL);
    }
    else
    {
        DWORD dwVol = 0;
        if (waveOutGetVolume(0, &dwVol) == MMSYSERR_NOERROR)
            vol = (int)((LOWORD(dwVol) * 100) / 0xFFFF);
    }

    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    if (out_muted) *out_muted = muted;
    return vol;
}

static void set_audio_volume(int vol)
{
    char cmd[256];
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;

    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %.2f 2>/dev/null || "
                               "pactl set-sink-volume @DEFAULT_SINK@ %d%% 2>/dev/null || "
                               "amixer sset Master %d%% 2>/dev/null",
             (float)vol / 100.0f, vol, vol);
    run_cmd_async(cmd);

    {
        DWORD raw = (vol * 0xFFFF) / 100;
        waveOutSetVolume(0, MAKELONG(raw, raw));
    }
}

static void set_audio_mute(BOOL mute)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "wpctl set-mute @DEFAULT_AUDIO_SINK@ %d 2>/dev/null || "
                               "pactl set-sink-mute @DEFAULT_SINK@ %d 2>/dev/null || "
                               "amixer sset Master %s 2>/dev/null",
             mute ? 1 : 0, mute ? 1 : 0, mute ? "mute" : "unmute");
    run_cmd_async(cmd);

    if (mute)
        waveOutSetVolume(0, 0);
}

/* Page 1: Volume */
static INT_PTR CALLBACK VolumePageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        BOOL muted = FALSE;
        int vol = get_audio_volume(&muted);
        HWND hSlider = GetDlgItem(hwnd, IDC_VOL_SLIDER);
        HWND hSetup = GetDlgItem(hwnd, IDC_VOL_SPKR_SETUP);

        if (hSlider)
        {
            SendMessageW(hSlider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendMessageW(hSlider, TBM_SETPAGESIZE, 0, 10);
            SendMessageW(hSlider, TBM_SETPOS, TRUE, vol);
        }

        CheckDlgButton(hwnd, IDC_VOL_MUTE, muted ? BST_CHECKED : BST_UNCHECKED);

        /* Read tray service flag */
        {
            HKEY hKey;
            DWORD services = STSERVICE_VOLUME;
            DWORD size = sizeof(services);
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray",
                              0, KEY_READ, &hKey) == ERROR_SUCCESS)
            {
                RegQueryValueExW(hKey, L"Services", NULL, NULL, (LPBYTE)&services, &size);
                RegCloseKey(hKey);
            }
            CheckDlgButton(hwnd, IDC_VOL_SYSTRAY, (services & STSERVICE_VOLUME) ? BST_CHECKED : BST_UNCHECKED);
        }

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

    case WM_HSCROLL:
    {
        HWND hSlider = GetDlgItem(hwnd, IDC_VOL_SLIDER);
        if (hSlider && (HWND)lparam == hSlider)
        {
            int vol = (int)SendMessageW(hSlider, TBM_GETPOS, 0, 0);
            set_audio_volume(vol);
        }
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_VOL_MUTE:
            if (HIWORD(wparam) == BN_CLICKED)
            {
                BOOL mute = (IsDlgButtonChecked(hwnd, IDC_VOL_MUTE) == BST_CHECKED);
                set_audio_mute(mute);
            }
            return TRUE;

        case IDC_VOL_SYSTRAY:
            if (HIWORD(wparam) == BN_CLICKED)
            {
                BOOL show_tray = (IsDlgButtonChecked(hwnd, IDC_VOL_SYSTRAY) == BST_CHECKED);
                HKEY hKey;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray",
                                   0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS)
                {
                    DWORD services = STSERVICE_VOLUME;
                    DWORD size = sizeof(services);
                    RegQueryValueExW(hKey, L"Services", NULL, NULL, (LPBYTE)&services, &size);
                    if (show_tray) services |= STSERVICE_VOLUME;
                    else services &= ~STSERVICE_VOLUME;
                    RegSetValueExW(hKey, L"Services", 0, REG_DWORD, (const BYTE *)&services, sizeof(services));
                    RegCloseKey(hKey);
                    /* Notify volumetray immediately instead of waiting for its poll timer */
                    SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Applets\\SysTray");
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

static const WCHAR *sound_basename(const WCHAR *path)
{
    const WCHAR *p = wcsrchr(path, L'\\');
    const WCHAR *q = wcsrchr(path, L'/');
    if (q && (!p || q > p)) p = q;
    return p ? p + 1 : path;
}

static void read_reg_default_sz(HKEY root, const WCHAR *subkey, WCHAR *out, DWORD out_chars)
{
    DWORD size = out_chars * sizeof(WCHAR);
    out[0] = 0;
    RegGetValueW(root, subkey, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, out, &size);
}

static void write_reg_default_sz(HKEY root, const WCHAR *subkey, const WCHAR *val)
{
    HKEY hkey;
    if (!RegCreateKeyExW(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &hkey, NULL))
    {
        RegSetValueExW(hkey, L"", 0, REG_EXPAND_SZ, (const BYTE *)val, (lstrlenW(val) + 1) * sizeof(WCHAR));
        RegCloseKey(hkey);
    }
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
    static const struct { const WCHAR *key; const WCHAR *label; } fallback[] = {
        { L"SystemAsterisk",    L"Asterisk" },
        { L"Close",             L"Close Program" },
        { L"SystemHand",        L"Critical Stop" },
        { L".Default",          L"Default Beep" },
        { L"DeviceConnect",     L"Device Connect" },
        { L"DeviceDisconnect",  L"Device Disconnect" },
        { L"SystemExclamation", L"Exclamation" },
        { L"SystemExit",        L"Exit Windows" },
        { L"Maximize",          L"Maximize" },
        { L"MenuCommand",       L"Menu Command" },
        { L"MenuPopup",         L"Menu Popup" },
        { L"Minimize",          L"Minimize" },
        { L"MailBeep",          L"New Mail Notification" },
        { L"Open",              L"Open Program" },
        { L"AppGPFault",        L"Program Error" },
        { L"SystemQuestion",    L"Question" },
        { L"RestoreDown",       L"Restore Down" },
        { L"RestoreUp",         L"Restore Up" },
        { L"SystemStart",       L"Start Windows" },
        { L"WindowsLogoff",     L"Windows Logoff" },
        { L"WindowsLogon",      L"Windows Logon" },
    };
    HKEY hApps;
    DWORD idx;
    int i;

    g_event_count = 0;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, APPEVENTS_APPS_KEY, 0, KEY_ENUMERATE_SUB_KEYS, &hApps))
    {
        for (idx = 0; g_event_count < MAX_SOUND_EVENTS; idx++)
        {
            WCHAR key[128], subkey[300], label[128];
            DWORD key_len = ARRAY_SIZE(key);

            if (RegEnumKeyExW(hApps, idx, key, &key_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            lstrcpynW(g_events[g_event_count].key, key, 128);
            swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_LABELS_KEY, key);
            read_reg_default_sz(HKEY_CURRENT_USER, subkey, label, ARRAY_SIZE(label));
            lstrcpynW(g_events[g_event_count].label, label[0] ? label : key, 128);
            swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\.Current", APPEVENTS_APPS_KEY, key);
            read_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[g_event_count].current, MAX_PATH);
            g_event_count++;
        }
        RegCloseKey(hApps);
    }

    if (g_event_count == 0)
    {
        for (i = 0; i < (int)ARRAY_SIZE(fallback); i++)
        {
            lstrcpynW(g_events[i].key, fallback[i].key, 128);
            lstrcpynW(g_events[i].label, fallback[i].label, 128);
            g_events[i].current[0] = 0;
        }
        g_event_count = (int)ARRAY_SIZE(fallback);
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
        const WCHAR *val = g_events[index].current;
        if (SendMessageW(hFile, CB_FINDSTRINGEXACT, -1, (LPARAM)val) == CB_ERR)
            SetWindowTextW(hFile, val);
        else
            SendMessageW(hFile, CB_SELECTSTRING, -1, (LPARAM)val);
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

static INT_PTR CALLBACK save_snd_scheme_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WCHAR *out = (WCHAR *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        out = (WCHAR *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        if (out && out[0] && wcscmp(out, L".Default") && wcscmp(out, L".None"))
            SetDlgItemTextW(hwnd, IDC_SND_SCHEMENAME, out);
        SendDlgItemMessageW(hwnd, IDC_SND_SCHEMENAME, EM_SETLIMITTEXT, 127, 0);
        SendDlgItemMessageW(hwnd, IDC_SND_SCHEMENAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(hwnd, IDC_SND_SCHEMENAME));
        return FALSE;

    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            WCHAR raw[128], *start, *end, msg_text[128];
            GetDlgItemTextW(hwnd, IDC_SND_SCHEMENAME, raw, ARRAY_SIZE(raw));
            start = raw;
            while (*start == L' ' || *start == L'\t') start++;
            end = start + wcslen(start);
            while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) *--end = 0;
            if (!start[0])
            {
                LoadStringW(g_hInstance, IDS_SND_SCHEME_EMPTY, msg_text, ARRAY_SIZE(msg_text));
                MessageBoxW(hwnd, msg_text, L"Save Scheme As", MB_OK | MB_ICONEXCLAMATION);
                return TRUE;
            }
            if (!wcsicmp(start, L".Default") || !wcsicmp(start, L".None"))
            {
                LoadStringW(g_hInstance, IDS_SND_SCHEME_BUILTIN, msg_text, ARRAY_SIZE(msg_text));
                MessageBoxW(hwnd, msg_text, L"Save Scheme As", MB_OK | MB_ICONEXCLAMATION);
                return TRUE;
            }
            if (out) lstrcpynW(out, start, 128);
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
            int i;
            write_reg_default_sz(HKEY_CURRENT_USER, APPEVENTS_SCHEMES_KEY, g_active_scheme);
            for (i = 0; i < g_event_count; i++)
            {
                WCHAR subkey[384];
                swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\.Current", APPEVENTS_APPS_KEY, g_events[i].key);
                write_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current);
            }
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
                int i;

                if (sel >= 0 && sel < g_scheme_count)
                {
                    lstrcpynW(g_active_scheme, g_schemes[sel].key, ARRAY_SIZE(g_active_scheme));
                    for (i = 0; i < g_event_count; i++)
                    {
                        if (!wcsicmp(g_active_scheme, L".None"))
                            g_events[i].current[0] = 0;
                        else
                        {
                            WCHAR subkey[384];
                            swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\%s",
                                     APPEVENTS_APPS_KEY, g_events[i].key, g_active_scheme);
                            read_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current, MAX_PATH);
                        }
                    }
                    EnableWindow(GetDlgItem(hwnd, IDC_SND_DELETE), !g_schemes[sel].is_builtin);
                    refresh_events_listview(hwnd);
                    g_snd_dirty = TRUE;
                    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
                }
            }
            return TRUE;

        case IDC_SND_SAVEAS:
        {
            WCHAR name[128];

            lstrcpynW(name, g_active_scheme, ARRAY_SIZE(name));
            if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_SND_SAVESCHEME),
                                hwnd, save_snd_scheme_proc, (LPARAM)name) == IDOK)
            {
                WCHAR subkey[384];
                int i;

                swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s", APPEVENTS_NAMES_KEY, name);
                write_reg_default_sz(HKEY_CURRENT_USER, subkey, name);
                for (i = 0; i < g_event_count; i++)
                {
                    swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\%s",
                             APPEVENTS_APPS_KEY, g_events[i].key, name);
                    write_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current);
                }
                lstrcpynW(g_active_scheme, name, ARRAY_SIZE(g_active_scheme));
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
                int i;
                delete_scheme_event_keys(g_schemes[sel].key);
                lstrcpyW(g_active_scheme, L".Default");
                for (i = 0; i < g_event_count; i++)
                {
                    WCHAR subkey[384];
                    swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\.Default", APPEVENTS_APPS_KEY, g_events[i].key);
                    read_reg_default_sz(HKEY_CURRENT_USER, subkey, g_events[i].current, MAX_PATH);
                }
                load_sound_schemes(hwnd, g_active_scheme);
                refresh_events_listview(hwnd);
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
                    if (idx >= 0) SendDlgItemMessageW(hwnd, IDC_SND_FILE, CB_GETLBTEXT, idx, (LPARAM)path);
                }
                else
                    GetDlgItemTextW(hwnd, IDC_SND_FILE, path, ARRAY_SIZE(path));
                set_event_sound(hwnd, ev, path);
            }
            return TRUE;

        case IDC_SND_PLAY:
        {
            WCHAR path[MAX_PATH], expanded[MAX_PATH];
            GetDlgItemTextW(hwnd, IDC_SND_FILE, path, ARRAY_SIZE(path));
            if (!is_none_sound(path))
            {
                ExpandEnvironmentStringsW(path, expanded, ARRAY_SIZE(expanded));
                if (is_full_path(expanded))
                    PlaySoundW(expanded, NULL, SND_FILENAME | SND_ASYNC);
                else
                {
                    WCHAR fullpath[MAX_PATH];
                    GetWindowsDirectoryW(fullpath, ARRAY_SIZE(fullpath));
                    lstrcatW(fullpath, L"\\Media\\");
                    lstrcatW(fullpath, expanded);
                    PlaySoundW(fullpath, NULL, SND_FILENAME | SND_ASYNC);
                }
            }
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
                g_snd_updating = TRUE;
                SetDlgItemTextW(hwnd, IDC_SND_FILE, file);
                g_snd_updating = FALSE;
                set_event_sound(hwnd, ev, file);
            }
            return TRUE;
        }
        }
        break;
    }
    return FALSE;
}

/* Page 3: Audio */
static INT_PTR CALLBACK AudioPageProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hPlay = GetDlgItem(hwnd, IDC_AUD_PLAYBACK);
        HWND hRec = GetDlgItem(hwnd, IDC_AUD_RECORD);
        HWND hMidi = GetDlgItem(hwnd, IDC_AUD_MIDI);

        UINT i, n;

        /* Real devices as reported by winmm; an empty list means the host has none */
        n = waveOutGetNumDevs();
        for (i = 0; hPlay && i < n; i++)
        {
            WAVEOUTCAPSW caps;
            if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                SendMessageW(hPlay, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
        }
        n = waveInGetNumDevs();
        for (i = 0; hRec && i < n; i++)
        {
            WAVEINCAPSW caps;
            if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                SendMessageW(hRec, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
        }
        n = midiOutGetNumDevs();
        for (i = 0; hMidi && i < n; i++)
        {
            MIDIOUTCAPSW caps;
            if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                SendMessageW(hMidi, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
        }
        if (hPlay) SendMessageW(hPlay, CB_SETCURSEL, 0, 0);
        if (hRec) SendMessageW(hRec, CB_SETCURSEL, 0, 0);
        if (hMidi) SendMessageW(hMidi, CB_SETCURSEL, 0, 0);
        return TRUE;
    }

    case WM_COMMAND:
        if (LOWORD(wparam) == IDC_AUD_VOL_PLAY || LOWORD(wparam) == IDC_AUD_VOL_REC)
        {
            ShellExecuteW(NULL, L"open", L"sndvol32.exe", NULL, NULL, SW_SHOWNORMAL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void ShowAudioPropertySheet(HWND hwndParent)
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
    case CPL_STARTWPARMSW:
        ShowAudioPropertySheet(hwnd);
        return 0;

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
