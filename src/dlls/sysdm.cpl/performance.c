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

#include <stdio.h>

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>

#include "sysdm.h"

#define VISUAL_FX_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects"
#define THEME_MANAGER_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager"
#define LAST_STYLE_KEY L"Software\\WineExplorer\\Shell\\LastVisualStyle"

enum fx_kind
{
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

/* Only effects backed by a real SPI call, shell setting or visual-style switch are listed.  "Animate windows when
 * minimizing and maximizing" is not: Wine ignores SPI_SETANIMATION and always answers that it is off. */
static const struct
{
    UINT label;
    enum fx_kind kind;
} g_visual_fx[] = {
    { IDS_FX_MENU_ANIM,      FX_MENU_ANIM },
    { IDS_FX_TOOLTIP_ANIM,   FX_TOOLTIP_ANIM },
    { IDS_FX_DROP_SHADOW,    FX_DROP_SHADOW },
    { IDS_FX_CURSOR_SHADOW,  FX_CURSOR_SHADOW },
    { IDS_FX_DRAG_FULL,      FX_DRAG_FULL },
    { IDS_FX_COMBO_ANIM,     FX_COMBO_ANIM },
    { IDS_FX_FONT_SMOOTH,    FX_FONT_SMOOTH },
    { IDS_FX_LISTBOX_SMOOTH, FX_LISTBOX_SMOOTH },
    { IDS_FX_WEBVIEW,        FX_WEBVIEW },
    { IDS_FX_VISUAL_STYLES,  FX_VISUAL_STYLES },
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

    if (!RegGetValueW(HKEY_CURRENT_USER, THEME_MANAGER_KEY, L"ThemeActive", RRF_RT_REG_SZ, NULL, active, &size))
        return (active[0] == L'1');
    return FALSE;
}

typedef struct
{
    WCHAR path[MAX_PATH], color[64], size[64];
} VISUAL_STYLE;

static BOOL read_style(const WCHAR *key, VISUAL_STYLE *style)
{
    DWORD bytes = sizeof(style->path);

    if (RegGetValueW(HKEY_CURRENT_USER, key, L"DllName", RRF_RT_REG_SZ, NULL, style->path, &bytes) ||
        !style->path[0] || GetFileAttributesW(style->path) == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    bytes = sizeof(style->color);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"ColorName", RRF_RT_REG_SZ, NULL, style->color, &bytes)) style->color[0] = 0;
    bytes = sizeof(style->size);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"SizeName", RRF_RT_REG_SZ, NULL, style->size, &bytes)) style->size[0] = 0;
    return TRUE;
}

/* uxtheme forgets the style when it goes to Windows Classic: keep it for the way back */
static void keep_style(void)
{
    VISUAL_STYLE style;
    HKEY key;

    if (!read_style(THEME_MANAGER_KEY, &style)) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, LAST_STYLE_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)) return;
    RegSetValueExW(key, L"DllName", 0, REG_SZ, (const BYTE *)style.path, (lstrlenW(style.path) + 1) * sizeof(WCHAR));
    RegSetValueExW(key, L"ColorName", 0, REG_SZ, (const BYTE *)style.color, (lstrlenW(style.color) + 1) * sizeof(WCHAR));
    RegSetValueExW(key, L"SizeName", 0, REG_SZ, (const BYTE *)style.size, (lstrlenW(style.size) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
}

/* the style to switch on: the one in use before, else an installed one with its default colors and size */
static BOOL find_style(VISUAL_STYLE *style)
{
    WCHAR themes[MAX_PATH], pattern[MAX_PATH];
    WIN32_FIND_DATAW dir, file;
    HANDLE find, find_file;
    BOOL found = FALSE;

    if (read_style(THEME_MANAGER_KEY, style) || read_style(LAST_STYLE_KEY, style)) return TRUE;

    style->color[0] = style->size[0] = 0;
    GetWindowsDirectoryW(themes, ARRAY_SIZE(themes));
    if (lstrlenW(themes) > 100) return FALSE;
    lstrcatW(themes, L"\\Resources\\Themes");
    swprintf(style->path, ARRAY_SIZE(style->path), L"%s\\Luna\\Luna.msstyles", themes);
    if (GetFileAttributesW(style->path) != INVALID_FILE_ATTRIBUTES) return TRUE;
    swprintf(pattern, ARRAY_SIZE(pattern), L"%s\\*", themes);
    find = FindFirstFileW(pattern, &dir);
    if (find == INVALID_HANDLE_VALUE) return FALSE;
    do
    {
        if (!(dir.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || dir.cFileName[0] == '.' || lstrlenW(dir.cFileName) > 60) continue;
        swprintf(pattern, ARRAY_SIZE(pattern), L"%s\\%s\\*.msstyles", themes, dir.cFileName);
        find_file = FindFirstFileW(pattern, &file);
        if (find_file == INVALID_HANDLE_VALUE) continue;
        FindClose(find_file);
        if (lstrlenW(file.cFileName) > 60) continue;
        swprintf(style->path, ARRAY_SIZE(style->path), L"%s\\%s\\%s", themes, dir.cFileName, file.cFileName);
        found = TRUE;
    } while (!found && FindNextFileW(find, &dir));
    FindClose(find);
    return found;
}

/* uxtheme writes the registry (ThemeManager) itself.  FALSE when there is no style to switch on. */
static BOOL apply_visual_styles_active(BOOL enable)
{
    typedef HRESULT (WINAPI *pfnOpenThemeFile)(LPCWSTR, LPCWSTR, LPCWSTR, HANDLE *, DWORD);
    typedef HRESULT (WINAPI *pfnCloseThemeFile)(HANDLE);
    typedef HRESULT (WINAPI *pfnApplyTheme)(HANDLE, char *, HWND);
    HMODULE hux = LoadLibraryW(L"uxtheme.dll");
    pfnOpenThemeFile pOpen;
    pfnCloseThemeFile pClose;
    pfnApplyTheme pApply;
    VISUAL_STYLE style;
    HANDLE file = NULL;
    BOOL ret = FALSE;

    if (!hux) return FALSE;
    pOpen = (pfnOpenThemeFile)GetProcAddress(hux, (LPCSTR)2);
    pClose = (pfnCloseThemeFile)GetProcAddress(hux, (LPCSTR)3);
    pApply = (pfnApplyTheme)GetProcAddress(hux, (LPCSTR)4);
    if (pOpen && pClose && pApply)
    {
        if (!enable)
        {
            keep_style();
            ret = SUCCEEDED(pApply(NULL, NULL, NULL));
        }
        else if (find_style(&style) &&
                 SUCCEEDED(pOpen(style.path, style.color[0] ? style.color : NULL, style.size[0] ? style.size : NULL, &file, 0)))
        {
            ret = SUCCEEDED(pApply(file, NULL, NULL));
            pClose(file);
        }
    }
    FreeLibrary(hux);
    return ret;
}

static BOOL read_fx_value(enum fx_kind kind)
{
    BOOL val = FALSE;
    SHELLSTATE ss;

    switch (kind)
    {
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

/* The caller announces the change of the SPI settings, once for all of them: every SPIF_SENDCHANGE goes to all windows
 * and waits up to two seconds for one that does not answer. */
static BOOL apply_fx_value(enum fx_kind kind, BOOL val)
{
    const DWORD flags = SPIF_UPDATEINIFILE;
    SHELLSTATE ss;

    switch (kind)
    {
    case FX_MENU_ANIM:
        return SystemParametersInfoW(SPI_SETMENUANIMATION, 0, (void *)(ULONG_PTR)val, flags);
    case FX_TOOLTIP_ANIM:
        return SystemParametersInfoW(SPI_SETTOOLTIPANIMATION, 0, (void *)(ULONG_PTR)val, flags);
    case FX_DROP_SHADOW:
        return SystemParametersInfoW(SPI_SETDROPSHADOW, 0, (void *)(ULONG_PTR)val, flags);
    case FX_CURSOR_SHADOW:
        return SystemParametersInfoW(SPI_SETCURSORSHADOW, 0, (void *)(ULONG_PTR)val, flags);
    case FX_DRAG_FULL:
        return SystemParametersInfoW(SPI_SETDRAGFULLWINDOWS, val, NULL, flags);
    case FX_COMBO_ANIM:
        return SystemParametersInfoW(SPI_SETCOMBOBOXANIMATION, 0, (void *)(ULONG_PTR)val, flags);
    case FX_FONT_SMOOTH:
        /* on its own: the other programs read it again when they get this very number */
        return SystemParametersInfoW(SPI_SETFONTSMOOTHING, val, NULL, flags | SPIF_SENDCHANGE);
    case FX_LISTBOX_SMOOTH:
        return SystemParametersInfoW(SPI_SETLISTBOXSMOOTHSCROLLING, 0, (void *)(ULONG_PTR)val, flags);
    case FX_WEBVIEW:
        /* shell32 tells the folder windows */
        memset(&ss, 0, sizeof(ss));
        ss.fWebView = val ? 1 : 0;
        SHGetSetSettings(&ss, SSF_WEBVIEW, TRUE);
        return TRUE;
    case FX_VISUAL_STYLES:
        return apply_visual_styles_active(val);
    }
    return FALSE;
}

/* TRUE for all, except that a visual style is not asked for when there is none to switch on */
static BOOL auto_fx_value(enum fx_kind kind)
{
    VISUAL_STYLE style;

    return kind != FX_VISUAL_STYLES || read_visual_styles_active() || find_style(&style);
}

static INT_PTR CALLBACK perf_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hList = GetDlgItem(hwnd, IDC_PERF_TREE);
        DWORD setting = 0, size = sizeof(setting);
        WCHAR label[128];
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
            LoadStringW(g_hInstance, g_visual_fx[i].label, label, ARRAY_SIZE(label));
            item.pszText = label;
            SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&item);
            set_listview_check_state(hList, i, read_fx_value(g_visual_fx[i].kind));
        }

        if (RegGetValueW(HKEY_CURRENT_USER, VISUAL_FX_KEY, L"VisualFXSetting", RRF_RT_REG_DWORD, NULL, &setting, &size)) setting = 0;
        radio = setting == 1 ? IDC_PERF_RADIO_BESTAPP :
                setting == 2 ? IDC_PERF_RADIO_BESTPERF :
                setting == 3 ? IDC_PERF_RADIO_CUSTOM : IDC_PERF_RADIO_AUTO;
        CheckRadioButton(hwnd, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, radio);
        g_perf_updating = FALSE;
        /* an unchecked radio button that gets the focus reports a click, and the list would change */
        SetFocus(GetDlgItem(hwnd, radio));
        return FALSE;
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
                set_listview_check_state(hList, i, auto_fx_value(g_visual_fx[i].kind));
            g_perf_updating = FALSE;
            break;

        case IDC_PERF_RADIO_BESTAPP:
            g_perf_updating = TRUE;
            for (i = 0; i < (int)ARRAY_SIZE(g_visual_fx); i++)
                set_listview_check_state(hList, i, auto_fx_value(g_visual_fx[i].kind));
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
            BOOL announce = FALSE, no_style = FALSE;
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
            {
                enum fx_kind kind = g_visual_fx[i].kind;
                BOOL val = get_listview_check_state(hList, i);

                if (val == read_fx_value(kind)) continue;
                if (!apply_fx_value(kind, val)) no_style |= kind == FX_VISUAL_STYLES;
                else if (kind != FX_FONT_SMOOTH && kind != FX_WEBVIEW && kind != FX_VISUAL_STYLES) announce = TRUE;
            }
            if (announce)
                SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETUIEFFECTS, (LPARAM)L"", SMTO_ABORTIFHUNG, 2000, NULL);
            if (no_style)
            {
                WCHAR text[160], caption[64];

                GetWindowTextW(hwnd, caption, ARRAY_SIZE(caption));
                LoadStringW(g_hInstance, IDS_FX_NO_STYLE, text, ARRAY_SIZE(text));
                MessageBoxW(hwnd, text, caption, MB_OK | MB_ICONEXCLAMATION);
            }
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
