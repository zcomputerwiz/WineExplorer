/*
 * Wine Sound Volume Control (sndvol32.exe)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Windows XP's Volume Control: a mixer window with a strip for each control, the recording window (/r), and the
 * small slider of the taskbar's speaker (/t). The controls are the ones the session's sound server has (wexhost):
 * a playback device is "Volume Control", what the programs play is "Wave", each recording device has a strip.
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
#include <shellapi.h>
#include <wexhost.h>

#include "resource.h"

#define WM_AUDIO_CHANGED (WM_APP + 1)
#define MAX_DEVICES 16
#define MAX_STREAMS 64
#define MAX_STRIPS  (MAX_DEVICES + 1)

/* the strips the user turned off in Properties: a value with the control's name for each */
#define HIDDEN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\Volume Control\\Hidden"

static HINSTANCE g_hInstance = NULL;

/* one control of the mixer, as the sound server has it now */
struct control
{
    DWORD kind, index;    /* for the WexAudioSet calls */
    WCHAR title[128];
    WCHAR key[256];       /* its name in HIDDEN_KEY */
    BOOL enabled;         /* "Wave" has nothing to set while no program plays */
    BOOL can_balance, mute, selected;
    int volume, balance;
};

struct strip
{
    HWND hwnd;
    struct control control;
};

static struct strip g_strips[MAX_STRIPS];
static int g_strip_count;
static BOOL g_recording;
static char g_chosen[256];         /* the playback device chosen in Properties; empty: the default one */
static WCHAR g_device_name[256];   /* for the status bar */
static HWND g_status;

/* ---- the sound server ---- */

static DWORD list_devices(DWORD kind, WEX_AUDIO_ITEM *items, DWORD max, DWORD *count)
{
    DWORD err = WexAudioList(kind, items, max, count);

    *count = min(*count, max);
    return err == ERROR_MORE_DATA ? ERROR_SUCCESS : err;
}

static void to_wide(const char *text, WCHAR *buffer, int size)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, buffer, size)) buffer[size - 1] = 0;
}

static void set_from_item(struct control *control, const WEX_AUDIO_ITEM *item, DWORD kind)
{
    memset(control, 0, sizeof(*control));
    control->kind = kind;
    control->index = item->index;
    control->enabled = TRUE;
    control->can_balance = item->can_balance;
    control->mute = item->mute;
    control->volume = item->volume;
    control->balance = item->balance;
}

/* Volume Control: the chosen playback device, or the default one; Wave: all streams of all programs */
static int read_playback(struct control *controls)
{
    static WEX_AUDIO_ITEM devices[MAX_DEVICES], streams[MAX_STREAMS];
    const WEX_AUDIO_ITEM *device = NULL;
    struct control *wave = &controls[1];
    DWORD count, i;

    g_device_name[0] = 0;
    if (list_devices(WEX_AUDIO_PLAYBACK, devices, ARRAY_SIZE(devices), &count) || !count) return 0;
    for (i = 0; i < count; i++) if (g_chosen[0] && !strcmp(devices[i].name, g_chosen)) device = &devices[i];
    for (i = 0; i < count && !device; i++) if (devices[i].is_default) device = &devices[i];
    if (!device) device = &devices[0];
    to_wide(device->description, g_device_name, ARRAY_SIZE(g_device_name));

    set_from_item(&controls[0], device, WEX_AUDIO_PLAYBACK);
    lstrcpyW(controls[0].title, L"Volume Control");
    lstrcpyW(controls[0].key, L"Volume Control");

    memset(wave, 0, sizeof(*wave));
    wave->kind = WEX_AUDIO_STREAM;
    wave->index = WEX_AUDIO_DEFAULT;
    lstrcpyW(wave->title, L"Wave");
    lstrcpyW(wave->key, L"Wave");
    if (!list_devices(WEX_AUDIO_STREAM, streams, ARRAY_SIZE(streams), &count) && count)
    {
        wave->enabled = wave->mute = TRUE;
        for (i = 0; i < count; i++)
        {
            /* the loudest one stands for all; muted when every one is */
            if (!streams[i].mute) wave->mute = FALSE;
            if (streams[i].can_balance) wave->can_balance = TRUE;
            if (i && (int)streams[i].volume <= wave->volume) continue;
            wave->volume = streams[i].volume;
            wave->balance = streams[i].balance;
        }
    }
    return 2;
}

static int read_recording(struct control *controls)
{
    static WEX_AUDIO_ITEM devices[MAX_DEVICES];
    DWORD count, i, j;

    lstrcpyW(g_device_name, L"All recording devices");
    if (list_devices(WEX_AUDIO_RECORDING, devices, ARRAY_SIZE(devices), &count)) return 0;
    for (i = 0; i < count; i++)
    {
        BOOL alone = TRUE;

        set_from_item(&controls[i], &devices[i], WEX_AUDIO_RECORDING);
        controls[i].selected = devices[i].is_default && !devices[i].mute;
        to_wide(devices[i].name, controls[i].key, ARRAY_SIZE(controls[i].key));
        /* XP's name of the line, unless two devices would have the same */
        for (j = 0; j < count; j++) if (j != i && devices[j].line == devices[i].line) alone = FALSE;
        if (alone && devices[i].line == WEX_AUDIO_LINE_MICROPHONE) lstrcpyW(controls[i].title, L"Microphone");
        else if (alone && devices[i].line == WEX_AUDIO_LINE_LINEIN) lstrcpyW(controls[i].title, L"Line In");
        else to_wide(devices[i].description, controls[i].title, ARRAY_SIZE(controls[i].title));
    }
    return count;
}

static int read_controls(BOOL recording, struct control *controls)
{
    return recording ? read_recording(controls) : read_playback(controls);
}

/* ---- which strips are shown ---- */

static BOOL is_hidden(const WCHAR *key)
{
    DWORD value = 0, size = sizeof(value);

    return !RegGetValueW(HKEY_CURRENT_USER, HIDDEN_KEY, key, RRF_RT_REG_DWORD, NULL, &value, &size) && value;
}

static void set_hidden(const WCHAR *key, BOOL hidden)
{
    DWORD value = 1;

    if (hidden) RegSetKeyValueW(HKEY_CURRENT_USER, HIDDEN_KEY, key, REG_DWORD, &value, sizeof(value));
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, HIDDEN_KEY, key);
}

/* ---- a strip ---- */

static void show_strip(struct strip *strip, const struct control *control)
{
    HWND balance = GetDlgItem(strip->hwnd, IDC_STRIP_BALANCE), volume = GetDlgItem(strip->hwnd, IDC_STRIP_VOLUME);
    int kept = strip->control.balance;

    strip->control = *control;
    /* a device at volume 0 has no balance; the slider keeps the one it had, for when the volume comes back */
    if (!control->volume) strip->control.balance = kept;
    SendMessageW(volume, TBM_SETPOS, TRUE, 100 - control->volume);
    SendMessageW(balance, TBM_SETPOS, TRUE, strip->control.balance);
    EnableWindow(volume, control->enabled);
    EnableWindow(balance, control->enabled && control->can_balance);
    EnableWindow(GetDlgItem(strip->hwnd, IDC_STRIP_MUTE), control->enabled);
    CheckDlgButton(strip->hwnd, IDC_STRIP_MUTE, control->mute ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(strip->hwnd, IDC_STRIP_SELECT, control->selected ? BST_CHECKED : BST_UNCHECKED);
}

static INT_PTR CALLBACK StripDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct strip *strip = (struct strip *)GetWindowLongPtrW(hwnd, DWLP_USER);
    struct control *control;
    HWND item;
    BOOL on;

    switch (msg)
    {
    case WM_INITDIALOG:
        strip = (struct strip *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        SetDlgItemTextW(hwnd, IDC_STRIP_NAME, strip->control.title);
        item = GetDlgItem(hwnd, IDC_STRIP_BALANCE);
        SendMessageW(item, TBM_SETRANGEMIN, FALSE, -100);
        SendMessageW(item, TBM_SETRANGEMAX, FALSE, 100);
        SendMessageW(item, TBM_SETTICFREQ, 100, 0);   /* the ends and the middle */
        SendMessageW(item, TBM_SETLINESIZE, 0, 10);
        SendMessageW(item, TBM_SETPAGESIZE, 0, 25);
        item = GetDlgItem(hwnd, IDC_STRIP_VOLUME);
        SendMessageW(item, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
        SendMessageW(item, TBM_SETTICFREQ, 20, 0);
        SendMessageW(item, TBM_SETLINESIZE, 0, 2);
        SendMessageW(item, TBM_SETPAGESIZE, 0, 20);
        /* XP's recording window has Select where the playback window has Mute */
        ShowWindow(GetDlgItem(hwnd, strip->control.kind == WEX_AUDIO_RECORDING ? IDC_STRIP_MUTE : IDC_STRIP_SELECT), SW_HIDE);
        if (strip->control.kind == WEX_AUDIO_PLAYBACK) SetDlgItemTextW(hwnd, IDC_STRIP_MUTE, L"&Mute all");
        return FALSE;

    case WM_HSCROLL:
    case WM_VSCROLL:
        control = &strip->control;
        control->volume = 100 - (int)SendDlgItemMessageW(hwnd, IDC_STRIP_VOLUME, TBM_GETPOS, 0, 0);
        control->balance = (int)SendDlgItemMessageW(hwnd, IDC_STRIP_BALANCE, TBM_GETPOS, 0, 0);
        WexAudioSetVolume(control->kind, control->index, control->volume, control->balance);
        /* what the server made of it, also when it refused */
        if (LOWORD(wparam) == TB_ENDTRACK) PostMessageW(GetParent(hwnd), WM_AUDIO_CHANGED, 0, 0);
        return TRUE;

    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED) break;
        control = &strip->control;
        on = IsDlgButtonChecked(hwnd, LOWORD(wparam)) == BST_CHECKED;
        if (LOWORD(wparam) == IDC_STRIP_MUTE) WexAudioSetMute(control->kind, control->index, on);
        else if (LOWORD(wparam) == IDC_STRIP_SELECT)
        {
            /* programs record from the selected device; without its mark they hear nothing from it */
            if (on) WexAudioSetDefault(control->kind, control->index);
            WexAudioSetMute(control->kind, control->index, !on);
        }
        else break;
        PostMessageW(GetParent(hwnd), WM_AUDIO_CHANGED, 0, 0);
        return TRUE;
    }
    return FALSE;
}

/* ---- the mixer window ---- */

/* the window is as wide as its strips */
static void layout(HWND hwnd)
{
    RECT strip = { 0, 0, 64, 156 }, rect, status, client;
    int i, width, height;

    MapDialogRect(hwnd, &strip);
    width = strip.right * max(g_strip_count, 1);
    for (i = 0; i < g_strip_count; i++)
    {
        SetWindowPos(g_strips[i].hwnd, NULL, i * strip.right, 0, strip.right, strip.bottom, SWP_NOZORDER | SWP_SHOWWINDOW);
        /* a line between two strips, none at the right edge */
        ShowWindow(GetDlgItem(g_strips[i].hwnd, IDC_STRIP_LINE), i < g_strip_count - 1 ? SW_SHOW : SW_HIDE);
    }
    GetWindowRect(g_status, &status);
    height = strip.bottom + status.bottom - status.top;
    SetRect(&rect, 0, 0, width, height);
    AdjustWindowRectEx(&rect, GetWindowLongW(hwnd, GWL_STYLE), TRUE, GetWindowLongW(hwnd, GWL_EXSTYLE));
    SetWindowPos(hwnd, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER);
    /* with a single strip the menu may take a second line */
    GetClientRect(hwnd, &client);
    if (client.bottom < height)
        SetWindowPos(hwnd, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top + height - client.bottom,
                     SWP_NOMOVE | SWP_NOZORDER);
    SendMessageW(g_status, WM_SIZE, 0, 0);   /* it places itself at the bottom */
}

static void refresh(HWND hwnd)
{
    static struct control controls[MAX_STRIPS];
    int count, i, shown = 0;
    BOOL same;

    count = read_controls(g_recording, controls);
    for (i = 0; i < count; i++) if (!is_hidden(controls[i].key)) controls[shown++] = controls[i];
    if (!shown) shown = count;   /* the only one left that was not hidden is gone */

    same = shown == g_strip_count;
    for (i = 0; same && i < shown; i++)
        same = controls[i].kind == g_strips[i].control.kind && !wcscmp(controls[i].key, g_strips[i].control.key) &&
               !wcscmp(controls[i].title, g_strips[i].control.title);
    if (!same)
    {
        /* a slider that is dragged keeps its window; its TB_ENDTRACK comes back here */
        for (i = 0; i < g_strip_count; i++) if (IsChild(g_strips[i].hwnd, GetCapture())) return;
        for (i = 0; i < g_strip_count; i++) DestroyWindow(g_strips[i].hwnd);
        for (g_strip_count = i = 0; i < shown; i++)
        {
            g_strips[i].control = controls[i];
            g_strips[i].hwnd = CreateDialogParamW(g_hInstance, MAKEINTRESOURCEW(IDD_STRIP), hwnd, StripDlgProc,
                                                  (LPARAM)&g_strips[i]);
            if (!g_strips[i].hwnd) break;
            g_strip_count++;
        }
        layout(hwnd);
    }
    for (i = 0; i < g_strip_count; i++)
        if (!IsChild(g_strips[i].hwnd, GetCapture())) show_strip(&g_strips[i], &controls[i]);

    SetWindowTextW(hwnd, g_recording ? L"Recording Control" : L"Volume Control");
    SetWindowTextW(g_status, count ? g_device_name : L"No sound device");
}

/* ---- Properties ---- */

struct properties
{
    WEX_AUDIO_ITEM devices[MAX_DEVICES];
    DWORD device_count;
    struct control controls[MAX_STRIPS];
    int count;
    BOOL recording;
};

/* the list of the controls that the chosen kind has, each with a box for whether it is shown */
static void set_checked(HWND list, int item, BOOL checked)
{
    LVITEMW state = { 0 };

    state.stateMask = LVIS_STATEIMAGEMASK;
    state.state = INDEXTOSTATEIMAGEMASK(checked ? 2 : 1);
    SendMessageW(list, LVM_SETITEMSTATE, item, (LPARAM)&state);
}

static BOOL is_checked(HWND list, int item)
{
    return (SendMessageW(list, LVM_GETITEMSTATE, item, LVIS_STATEIMAGEMASK) >> 12) == 2;
}

static void show_properties(HWND hwnd, struct properties *props)
{
    HWND list = GetDlgItem(hwnd, IDC_PROP_CONTROLS), combo = GetDlgItem(hwnd, IDC_PROP_DEVICE);
    LVITEMW item = { LVIF_TEXT };
    WCHAR name[256];
    DWORD i;
    int j;

    /* Playback is for one device at a time; Recording has all of them side by side, to select one */
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    if (props->recording)
    {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"All recording devices");
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
    }
    else for (i = 0; i < props->device_count; i++)
    {
        const WEX_AUDIO_ITEM *device = &props->devices[i];

        to_wide(device->description, name, ARRAY_SIZE(name));
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)name);
        if (g_chosen[0] ? !strcmp(device->name, g_chosen) : device->is_default) SendMessageW(combo, CB_SETCURSEL, i, 0);
    }
    if (SendMessageW(combo, CB_GETCURSEL, 0, 0) == CB_ERR) SendMessageW(combo, CB_SETCURSEL, 0, 0);
    EnableWindow(combo, !props->recording && props->device_count > 1);

    SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);
    props->count = read_controls(props->recording, props->controls);
    for (j = 0; j < props->count; j++)
    {
        item.iItem = j;
        item.pszText = props->controls[j].title;
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        set_checked(list, j, !is_hidden(props->controls[j].key));
    }
}

static BOOL any_checked(HWND hwnd, const struct properties *props)
{
    HWND list = GetDlgItem(hwnd, IDC_PROP_CONTROLS);
    int i;

    for (i = 0; i < props->count; i++) if (is_checked(list, i)) return TRUE;
    return FALSE;
}

static INT_PTR CALLBACK PropertiesDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    static struct properties props;
    LVCOLUMNW column = { LVCF_WIDTH };
    HWND list = GetDlgItem(hwnd, IDC_PROP_CONTROLS);
    DWORD count;
    RECT rect;
    int i;

    switch (msg)
    {
    case WM_INITDIALOG:
        SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_CHECKBOXES, LVS_EX_CHECKBOXES);
        GetClientRect(list, &rect);
        column.cx = rect.right - GetSystemMetrics(SM_CXVSCROLL);
        SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
        list_devices(WEX_AUDIO_PLAYBACK, props.devices, ARRAY_SIZE(props.devices), &props.device_count);
        EnableWindow(GetDlgItem(hwnd, IDC_PROP_PLAYBACK), props.device_count != 0);
        WexAudioList(WEX_AUDIO_RECORDING, NULL, 0, &count);
        EnableWindow(GetDlgItem(hwnd, IDC_PROP_RECORDING), count != 0);
        props.recording = g_recording;
        CheckRadioButton(hwnd, IDC_PROP_PLAYBACK, IDC_PROP_OTHER, props.recording ? IDC_PROP_RECORDING : IDC_PROP_PLAYBACK);
        show_properties(hwnd, &props);
        EnableWindow(GetDlgItem(hwnd, IDOK), any_checked(hwnd, &props));
        return TRUE;

    case WM_NOTIFY:
        /* a window without any strip is of no use */
        if (((NMHDR *)lparam)->idFrom == IDC_PROP_CONTROLS && ((NMHDR *)lparam)->code == LVN_ITEMCHANGED)
            EnableWindow(GetDlgItem(hwnd, IDOK), any_checked(hwnd, &props));
        break;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_PROP_PLAYBACK:
        case IDC_PROP_RECORDING:
            if (HIWORD(wparam) != BN_CLICKED || props.recording == (LOWORD(wparam) == IDC_PROP_RECORDING)) break;
            props.recording = !props.recording;
            show_properties(hwnd, &props);
            /* a list without any mark sends no LVN_ITEMCHANGED that would say so */
            EnableWindow(GetDlgItem(hwnd, IDOK), any_checked(hwnd, &props));
            return TRUE;

        case IDOK:
            for (i = 0; i < props.count; i++) set_hidden(props.controls[i].key, !is_checked(list, i));
            g_recording = props.recording;
            i = SendDlgItemMessageW(hwnd, IDC_PROP_DEVICE, CB_GETCURSEL, 0, 0);
            if (!g_recording && i >= 0 && i < props.device_count)
                lstrcpynA(g_chosen, props.devices[i].is_default ? "" : props.devices[i].name, sizeof(g_chosen));
            /* fall through */
        case IDCANCEL:
            EndDialog(hwnd, LOWORD(wparam));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static INT_PTR CALLBACK MainDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    MSG next;

    switch (msg)
    {
    case WM_INITDIALOG:
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_MIXER)));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_MIXER)));
        g_status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, NULL, g_hInstance, NULL);
        WexHostSubscribe(hwnd, WM_AUDIO_CHANGED, WEX_HOST_CHANGE_AUDIO);
        layout(hwnd);
        refresh(hwnd);
        if (g_strip_count) SetFocus(GetDlgItem(g_strips[0].hwnd, IDC_STRIP_VOLUME));
        return FALSE;

    case WM_AUDIO_CHANGED:
        while (PeekMessageW(&next, hwnd, WM_AUDIO_CHANGED, WM_AUDIO_CHANGED, PM_REMOVE)) /* one look for all */
        {
            if (next.message != WM_QUIT) continue;   /* comes through every filter */
            PostQuitMessage((int)next.wParam);
            return TRUE;
        }
        refresh(hwnd);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDM_PROPERTIES:
            if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_PROPERTIES), hwnd, PropertiesDlgProc, 0) == IDOK)
                refresh(hwnd);
            return TRUE;

        case IDM_EXIT:
        case IDCANCEL:
            EndDialog(hwnd, IDOK);
            return TRUE;

        case IDM_ABOUT:
            ShellAboutW(hwnd, L"Volume Control", L"WineExplorer Desktop Environment",
                        LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_MIXER)));
            return TRUE;
        }
        break;

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        break;
    }

    return FALSE;
}

/* ---- the taskbar's slider (/t) ---- */

static void show_tray_volume(HWND hwnd)
{
    static struct control controls[MAX_STRIPS];
    HWND slider = GetDlgItem(hwnd, IDC_TRAY_VOLUME_SLIDER), mute = GetDlgItem(hwnd, IDC_TRAY_VOLUME_MUTE);
    int count = read_playback(controls);

    EnableWindow(slider, count);
    EnableWindow(mute, count);
    if (!count || GetCapture() == slider) return;
    SendMessageW(slider, TBM_SETPOS, TRUE, 100 - controls[0].volume);
    SendMessageW(mute, BM_SETCHECK, controls[0].mute ? BST_CHECKED : BST_UNCHECKED, 0);
}

static INT_PTR CALLBACK TrayDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    HWND slider = GetDlgItem(hwnd, IDC_TRAY_VOLUME_SLIDER);
    POINT pt;
    RECT rc;

    switch (msg)
    {
    case WM_INITDIALOG:
        SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageW(slider, TBM_SETPAGESIZE, 0, 10);
        WexHostSubscribe(hwnd, WM_AUDIO_CHANGED, WEX_HOST_CHANGE_AUDIO);
        show_tray_volume(hwnd);

        /* Position dialog near cursor */
        GetCursorPos(&pt);
        GetWindowRect(hwnd, &rc);
        SetWindowPos(hwnd, HWND_TOPMOST, pt.x - (rc.right - rc.left) / 2, pt.y - (rc.bottom - rc.top) - 4, 0, 0,
                     SWP_NOSIZE | SWP_SHOWWINDOW);
        return TRUE;

    case WM_AUDIO_CHANGED:
        show_tray_volume(hwnd);
        return TRUE;

    case WM_VSCROLL:
        if ((HWND)lparam != slider) break;
        WexAudioSetVolume(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT, 100 - (int)SendMessageW(slider, TBM_GETPOS, 0, 0),
                          WEX_AUDIO_KEEP_BALANCE);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_TRAY_VOLUME_MUTE:
            if (HIWORD(wparam) == BN_CLICKED)
                WexAudioSetMute(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT,
                                IsDlgButtonChecked(hwnd, IDC_TRAY_VOLUME_MUTE) == BST_CHECKED);
            return TRUE;

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;

    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) break;
        EndDialog(hwnd, IDOK);
        return TRUE;

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        break;
    }

    return FALSE;
}

/* the dialogs have window classes of their own, as XP's, by which other programs find them */
static void register_dialog_class(const WCHAR *name)
{
    WNDCLASSW wc;

    GetClassInfoW(NULL, (const WCHAR *)WC_DIALOG, &wc);
    wc.style &= ~CS_GLOBALCLASS;
    wc.hInstance = g_hInstance;
    wc.lpszClassName = name;
    RegisterClassW(&wc);
}

/* TRUE when the command line has the switch, in either case and with either sign */
static BOOL has_switch(const WCHAR *line, WCHAR letter)
{
    const WCHAR *p;

    for (p = line; p && *p; p++)
        if ((*p == '/' || *p == '-') && (p == line || p[-1] == ' ') && towlower(p[1]) == letter && (!p[2] || p[2] == ' '))
            return TRUE;
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    INITCOMMONCONTROLSEX icex = { sizeof(icex), ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    DWORD playback, recording, err;

    g_hInstance = hInstance;
    InitCommonControlsEx(&icex);
    register_dialog_class(L"Volume Control");
    register_dialog_class(L"Tray Volume");

    if (has_switch(lpCmdLine, 't'))
    {
        DialogBoxW(hInstance, MAKEINTRESOURCEW(IDD_TRAYMASTER), NULL, TrayDlgProc);
        return 0;
    }

    err = WexAudioList(WEX_AUDIO_PLAYBACK, NULL, 0, &playback);
    WexAudioList(WEX_AUDIO_RECORDING, NULL, 0, &recording);
    if (!playback && !recording)
    {
        /* XP's own message at this point; a mixer without a device has nothing to show */
        MessageBoxW(NULL, err == ERROR_NOT_SUPPORTED ?
                    L"The sound service of this computer is not running. This program will now close." :
                    L"There are no active mixer devices available. This program will now close.",
                    L"Volume Control", MB_OK | MB_ICONWARNING);
        return 1;
    }
    g_recording = !playback || (recording && has_switch(lpCmdLine, 'r'));
    DialogBoxW(hInstance, MAKEINTRESOURCEW(IDD_MIXER_MAIN), NULL, MainDlgProc);
    return 0;
}
