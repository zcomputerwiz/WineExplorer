/*
 * WineExplorer Desktop Environment - Performance Options Dialog (sysdm.cpl)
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
#include <shlobj.h>

#include "sysdm.h"

#define VISUAL_FX_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects"

enum fx_kind
{
    FX_ANIMATION,
    FX_MENU_ANIM,
    FX_TOOLTIP_ANIM,
    FX_DROP_SHADOW,
    FX_CURSOR_SHADOW,
    FX_DRAG_FULL,
    FX_COMBO_ANIM,
    FX_FONT_SMOOTH,
    FX_LISTBOX_SMOOTH,
    FX_WEBVIEW,
    FX_VISUAL_STYLES,
};

/* Only effects backed by a real SPI call, shell setting or visual-style switch are listed. */
static const struct
{
    const WCHAR *label;
    enum fx_kind kind;
    BOOL auto_default;
} g_visual_fx[] = {
    { L"Animate windows when minimizing and maximizing", FX_ANIMATION,      TRUE },
    { L"Fade or slide menus into view",                  FX_MENU_ANIM,      TRUE },
    { L"Fade or slide ToolTips into view",               FX_TOOLTIP_ANIM,   TRUE },
    { L"Show shadows under menus",                       FX_DROP_SHADOW,    TRUE },
    { L"Show shadows under mouse pointer",               FX_CURSOR_SHADOW,  TRUE },
    { L"Show window contents while dragging",            FX_DRAG_FULL,      TRUE },
    { L"Slide open combo boxes",                         FX_COMBO_ANIM,     TRUE },
    { L"Smooth edges of screen fonts",                   FX_FONT_SMOOTH,    TRUE },
    { L"Smooth-scroll list boxes",                       FX_LISTBOX_SMOOTH, TRUE },
    { L"Use common tasks in folders",                    FX_WEBVIEW,        TRUE },
    { L"Use visual styles on windows and buttons",       FX_VISUAL_STYLES,  TRUE },
};

static BOOL g_perf_updating;

static void set_listview_check_state(HWND hList, int index, BOOL check)
{
    LVITEMW lvi;
    memset(&lvi, 0, sizeof(lvi));
    lvi.state = INDEXTOSTATEIMAGEMASK(check ? 2 : 1);
    lvi.stateMask = LVIS_STATEIMAGEMASK;
    SendMessageW(hList, LVM_SETITEMSTATE, (WPARAM)index, (LPARAM)&lvi);
}

static BOOL get_listview_check_state(HWND hList, int index)
{
    UINT state = (UINT)SendMessageW(hList, LVM_GETITEMSTATE, (WPARAM)index, LVIS_STATEIMAGEMASK);
    return ((state >> 12) == 2);
}

static BOOL read_visual_styles_active(void)
{
    WCHAR active[8] = { 0 };
    DWORD size = sizeof(active);

    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                      L"ThemeActive", RRF_RT_REG_SZ, NULL, active, &size))
        return (active[0] == L'1');
    return FALSE;
}

static void apply_visual_styles_active(BOOL enable)
{
    typedef HRESULT (WINAPI *pfnOpenThemeFile)(LPCWSTR, LPCWSTR, LPCWSTR, HANDLE *, DWORD);
    typedef HRESULT (WINAPI *pfnCloseThemeFile)(HANDLE);
    typedef HRESULT (WINAPI *pfnApplyTheme)(HANDLE, char *, HWND);
    typedef BOOL (WINAPI *pfnIsThemeActive)(void);
    HMODULE hux = LoadLibraryW(L"uxtheme.dll");
    HKEY key;

    if (hux)
    {
        pfnOpenThemeFile pOpen = (pfnOpenThemeFile)GetProcAddress(hux, (LPCSTR)2);
        pfnCloseThemeFile pClose = (pfnCloseThemeFile)GetProcAddress(hux, (LPCSTR)3);
        pfnApplyTheme pApply = (pfnApplyTheme)GetProcAddress(hux, (LPCSTR)4);
        pfnIsThemeActive pIsActive = (pfnIsThemeActive)GetProcAddress(hux, "IsThemeActive");
        BOOL current = pIsActive ? pIsActive() : read_visual_styles_active();

        if (pApply && current != enable)
        {
            if (!enable)
                pApply(NULL, NULL, NULL);
            else if (pOpen && pClose)
            {
                WCHAR theme_path[MAX_PATH] = { 0 }, color[64] = { 0 }, size_name[64] = { 0 };
                DWORD bytes = sizeof(theme_path);
                HANDLE file = NULL;

                RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                             L"DllName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, theme_path, &bytes);
                bytes = sizeof(color);
                RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                             L"ColorName", RRF_RT_REG_SZ, NULL, color, &bytes);
                bytes = sizeof(size_name);
                RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                             L"SizeName", RRF_RT_REG_SZ, NULL, size_name, &bytes);
                if (theme_path[0] && SUCCEEDED(pOpen(theme_path, color, size_name, &file, 0)))
                {
                    pApply(file, NULL, NULL);
                    pClose(file);
                }
            }
        }
        FreeLibrary(hux);
    }

    if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                         0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &key, NULL))
    {
        const WCHAR *val = enable ? L"1" : L"0";
        RegSetValueExW(key, L"ThemeActive", 0, REG_SZ, (const BYTE *)val, 2 * sizeof(WCHAR));
        RegCloseKey(key);
    }
}

static BOOL read_fx_value(enum fx_kind kind)
{
    BOOL val = FALSE;
    ANIMATIONINFO ai;
    SHELLSTATE ss;

    switch (kind)
    {
    case FX_ANIMATION:
        ai.cbSize = sizeof(ai);
        ai.iMinAnimate = 0;
        SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0);
        return ai.iMinAnimate != 0;
    case FX_MENU_ANIM:
        SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &val, 0);
        return val;
    case FX_TOOLTIP_ANIM:
        SystemParametersInfoW(SPI_GETTOOLTIPANIMATION, 0, &val, 0);
        return val;
    case FX_DROP_SHADOW:
        SystemParametersInfoW(SPI_GETDROPSHADOW, 0, &val, 0);
        return val;
    case FX_CURSOR_SHADOW:
        SystemParametersInfoW(SPI_GETCURSORSHADOW, 0, &val, 0);
        return val;
    case FX_DRAG_FULL:
        SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS, 0, &val, 0);
        return val;
    case FX_COMBO_ANIM:
        SystemParametersInfoW(SPI_GETCOMBOBOXANIMATION, 0, &val, 0);
        return val;
    case FX_FONT_SMOOTH:
        SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &val, 0);
        return val;
    case FX_LISTBOX_SMOOTH:
        SystemParametersInfoW(SPI_GETLISTBOXSMOOTHSCROLLING, 0, &val, 0);
        return val;
    case FX_WEBVIEW:
        memset(&ss, 0, sizeof(ss));
        SHGetSetSettings(&ss, SSF_WEBVIEW, FALSE);
        return ss.fWebView != 0;
    case FX_VISUAL_STYLES:
        return read_visual_styles_active();
    }
    return FALSE;
}

static void apply_fx_value(enum fx_kind kind, BOOL val)
{
    DWORD flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    ANIMATIONINFO ai;
    SHELLSTATE ss;

    switch (kind)
    {
    case FX_ANIMATION:
        ai.cbSize = sizeof(ai);
        ai.iMinAnimate = val ? 1 : 0;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, flags);
        break;
    case FX_MENU_ANIM:
        SystemParametersInfoW(SPI_SETMENUANIMATION, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_TOOLTIP_ANIM:
        SystemParametersInfoW(SPI_SETTOOLTIPANIMATION, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_DROP_SHADOW:
        SystemParametersInfoW(SPI_SETDROPSHADOW, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_CURSOR_SHADOW:
        SystemParametersInfoW(SPI_SETCURSORSHADOW, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_DRAG_FULL:
        SystemParametersInfoW(SPI_SETDRAGFULLWINDOWS, val, NULL, flags);
        break;
    case FX_COMBO_ANIM:
        SystemParametersInfoW(SPI_SETCOMBOBOXANIMATION, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_FONT_SMOOTH:
        SystemParametersInfoW(SPI_SETFONTSMOOTHING, val, NULL, flags);
        break;
    case FX_LISTBOX_SMOOTH:
        SystemParametersInfoW(SPI_SETLISTBOXSMOOTHSCROLLING, 0, (void *)(ULONG_PTR)val, flags);
        break;
    case FX_WEBVIEW:
        memset(&ss, 0, sizeof(ss));
        ss.fWebView = val ? 1 : 0;
        SHGetSetSettings(&ss, SSF_WEBVIEW, TRUE);
        SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ShellState");
        break;
    case FX_VISUAL_STYLES:
        apply_visual_styles_active(val);
        break;
    }
}

static INT_PTR CALLBACK perf_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hList = GetDlgItem(hwnd, IDC_PERF_TREE);
        DWORD setting = 0, size = sizeof(setting);
        LVCOLUMNW col;
        LVITEMW item;
        int radio, i;

        g_perf_updating = TRUE;
        SendMessageW(hList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);

        memset(&col, 0, sizeof(col));
        col.mask = LVCF_WIDTH;
        col.cx = 320;
        SendMessageW(hList, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);

        for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
        {
            memset(&item, 0, sizeof(item));
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = (LPWSTR)g_visual_fx[i].label;
            SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&item);
            set_listview_check_state(hList, i, read_fx_value(g_visual_fx[i].kind));
        }

        RegGetValueW(HKEY_CURRENT_USER, VISUAL_FX_KEY, L"VisualFXSetting", RRF_RT_REG_DWORD, NULL, &setting, &size);
        radio = setting == 1 ? IDC_PERF_RADIO_BESTAPP :
                setting == 2 ? IDC_PERF_RADIO_BESTPERF :
                setting == 3 ? IDC_PERF_RADIO_CUSTOM : IDC_PERF_RADIO_AUTO;
        CheckRadioButton(hwnd, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, radio);
        g_perf_updating = FALSE;
        return TRUE;
    }

    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;
        if (!g_perf_updating && nm && nm->idFrom == IDC_PERF_TREE && nm->code == LVN_ITEMCHANGED)
        {
            NMLISTVIEW *lv = (NMLISTVIEW *)lparam;
            if ((lv->uChanged & LVIF_STATE) &&
                ((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK))
            {
                CheckRadioButton(hwnd, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, IDC_PERF_RADIO_CUSTOM);
            }
        }
        break;
    }

    case WM_COMMAND:
    {
        HWND hList = GetDlgItem(hwnd, IDC_PERF_TREE);
        int i;

        switch (LOWORD(wparam))
        {
        case IDC_PERF_RADIO_AUTO:
            g_perf_updating = TRUE;
            for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
                set_listview_check_state(hList, i, g_visual_fx[i].auto_default);
            g_perf_updating = FALSE;
            break;

        case IDC_PERF_RADIO_BESTAPP:
            g_perf_updating = TRUE;
            for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
                set_listview_check_state(hList, i, TRUE);
            g_perf_updating = FALSE;
            break;

        case IDC_PERF_RADIO_BESTPERF:
            g_perf_updating = TRUE;
            for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
                set_listview_check_state(hList, i, FALSE);
            g_perf_updating = FALSE;
            break;

        case IDC_PERF_RADIO_CUSTOM:
            break;

        case IDOK:
        {
            DWORD setting = 0;
            HKEY key;

            if (IsDlgButtonChecked(hwnd, IDC_PERF_RADIO_BESTAPP) == BST_CHECKED) setting = 1;
            else if (IsDlgButtonChecked(hwnd, IDC_PERF_RADIO_BESTPERF) == BST_CHECKED) setting = 2;
            else if (IsDlgButtonChecked(hwnd, IDC_PERF_RADIO_CUSTOM) == BST_CHECKED) setting = 3;

            if (!RegCreateKeyExW(HKEY_CURRENT_USER, VISUAL_FX_KEY, 0, NULL,
                                 REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &key, NULL))
            {
                RegSetValueExW(key, L"VisualFXSetting", 0, REG_DWORD, (const BYTE *)&setting, sizeof(setting));
                RegCloseKey(key);
            }

            for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
                apply_fx_value(g_visual_fx[i].kind, get_listview_check_state(hList, i));

            EndDialog(hwnd, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

void show_performance_dialog(HWND parent)
{
    DialogBoxW(g_hInstance, MAKEINTRESOURCEW(IDD_PERFORMANCE), parent, perf_dlg_proc);
}
