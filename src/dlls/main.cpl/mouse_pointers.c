/*
 * WineExplorer Desktop Environment - Mouse Properties: Pointers Page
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

#include "main_private.h"
#include <commdlg.h>

#define MAX_SCHEMES 64
#define SCHEME_SLOTS 17
#define CURSORS_KEY L"Control Panel\\Cursors"
#define USER_SCHEMES_KEY L"Control Panel\\Cursors\\Schemes"
#define SYS_SCHEMES_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cursors\\Schemes"

typedef struct _CURSOR_ENTRY
{
    UINT id_name;
    const WCHAR *reg_name;
    LPCWSTR ocr_id;
    WCHAR file_path[MAX_PATH];
    HICON hicon;
    BOOL is_custom;
} CURSOR_ENTRY;

typedef struct _SCHEME_ENTRY
{
    WCHAR name[128];
    BOOL is_system;
    WCHAR paths[SCHEME_SLOTS][MAX_PATH];
} SCHEME_ENTRY;

static CURSOR_ENTRY g_cursors[] = {
    { IDS_CURSOR_NORMAL,      L"Arrow",       (LPCWSTR)MAKEINTRESOURCEW(OCR_NORMAL),      L"", NULL, FALSE },
    { IDS_CURSOR_HELP,        L"Help",        (LPCWSTR)MAKEINTRESOURCEW(OCR_HELP),        L"", NULL, FALSE },
    { IDS_CURSOR_APPSTARTING, L"AppStarting", (LPCWSTR)MAKEINTRESOURCEW(OCR_APPSTARTING), L"", NULL, FALSE },
    { IDS_CURSOR_WAIT,        L"Wait",        (LPCWSTR)MAKEINTRESOURCEW(OCR_WAIT),        L"", NULL, FALSE },
    { IDS_CURSOR_CROSS,       L"Crosshair",   (LPCWSTR)MAKEINTRESOURCEW(OCR_CROSS),       L"", NULL, FALSE },
    { IDS_CURSOR_IBEAM,       L"IBeam",       (LPCWSTR)MAKEINTRESOURCEW(OCR_IBEAM),       L"", NULL, FALSE },
    { IDS_CURSOR_NWPEN,       L"NWPen",       NULL,                                       L"", NULL, FALSE },
    { IDS_CURSOR_NO,          L"No",          (LPCWSTR)MAKEINTRESOURCEW(OCR_NO),          L"", NULL, FALSE },
    { IDS_CURSOR_SIZENS,      L"SizeNS",      (LPCWSTR)MAKEINTRESOURCEW(OCR_SIZENS),      L"", NULL, FALSE },
    { IDS_CURSOR_SIZEWE,      L"SizeWE",      (LPCWSTR)MAKEINTRESOURCEW(OCR_SIZEWE),      L"", NULL, FALSE },
    { IDS_CURSOR_SIZENWSE,    L"SizeNWSE",    (LPCWSTR)MAKEINTRESOURCEW(OCR_SIZENWSE),    L"", NULL, FALSE },
    { IDS_CURSOR_SIZENESW,    L"SizeNESW",    (LPCWSTR)MAKEINTRESOURCEW(OCR_SIZENESW),    L"", NULL, FALSE },
    { IDS_CURSOR_SIZEALL,     L"SizeAll",     (LPCWSTR)MAKEINTRESOURCEW(OCR_SIZEALL),     L"", NULL, FALSE },
    { IDS_CURSOR_UPARROW,     L"UpArrow",     (LPCWSTR)MAKEINTRESOURCEW(OCR_UP),          L"", NULL, FALSE },
    { IDS_CURSOR_HAND,        L"Hand",        (LPCWSTR)MAKEINTRESOURCEW(OCR_HAND),        L"", NULL, FALSE },
};

static SCHEME_ENTRY g_schemes[MAX_SCHEMES];
static int g_scheme_count;
static WCHAR g_scheme_name[128];
static DWORD g_scheme_source;
static BOOL g_cursor_shadow = TRUE;
static BOOL g_pointers_dirty;

static HICON load_shared_cursor(const CURSOR_ENTRY *entry)
{
    LPCWSTR id = entry->ocr_id ? entry->ocr_id : (LPCWSTR)MAKEINTRESOURCEW(OCR_NORMAL);
    /* from user32 itself: with a NULL instance it is the cursor of the scheme in use, not the built-in one */
    HANDLE cursor = LoadImageW(GetModuleHandleW(L"user32.dll"), id, IMAGE_CURSOR, 32, 32, LR_SHARED | LR_DEFAULTSIZE);

    if (!cursor) cursor = LoadImageW(NULL, id, IMAGE_CURSOR, 32, 32, LR_SHARED | LR_DEFAULTSIZE);
    return cursor;
}

static void set_entry_cursor(CURSOR_ENTRY *entry, const WCHAR *path)
{
    WCHAR expanded[MAX_PATH];
    HICON hnew = NULL;
    DWORD len;

    if (entry->is_custom && entry->hicon)
        DestroyIcon(entry->hicon);
    entry->is_custom = FALSE;

    if (path && path[0])
    {
        lstrcpynW(entry->file_path, path, ARRAY_SIZE(entry->file_path));
        len = ExpandEnvironmentStringsW(path, expanded, ARRAY_SIZE(expanded));
        if (len && len <= ARRAY_SIZE(expanded))
            hnew = (HICON)LoadImageW(NULL, expanded, IMAGE_CURSOR, 32, 32, LR_LOADFROMFILE);
    }
    else
        entry->file_path[0] = 0;

    if (hnew)
    {
        entry->hicon = hnew;
        entry->is_custom = TRUE;
    }
    else
        entry->hicon = load_shared_cursor(entry);
}

static void free_cursor_icons(void)
{
    int i;
    for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
    {
        if (g_cursors[i].is_custom && g_cursors[i].hicon)
            DestroyIcon(g_cursors[i].hicon);
        g_cursors[i].hicon = NULL;
        g_cursors[i].is_custom = FALSE;
    }
}

static void parse_scheme_paths(const WCHAR *value, SCHEME_ENTRY *entry)
{
    const WCHAR *p = value;
    int slot;

    /* the entry held another scheme before the list was read again */
    for (slot = 0; slot < SCHEME_SLOTS; slot++) entry->paths[slot][0] = 0;
    for (slot = 0; slot < SCHEME_SLOTS; slot++)
    {
        const WCHAR *comma;
        size_t len;

        if (!p || !*p) break;
        comma = wcschr(p, L',');
        len = comma ? (size_t)(comma - p) : wcslen(p);
        if (len >= MAX_PATH) len = MAX_PATH - 1;
        memcpy(entry->paths[slot], p, len * sizeof(WCHAR));
        entry->paths[slot][len] = 0;
        p = comma ? comma + 1 : NULL;
    }
}

static void format_scheme_paths(WCHAR *buf, size_t buf_len)
{
    int i;

    buf[0] = 0;
    for (i = 0; i < SCHEME_SLOTS; i++)
    {
        if (i > 0) lstrcatW(buf, L",");
        if (i < (int)ARRAY_SIZE(g_cursors))
        {
            size_t cur = wcslen(buf);
            size_t add = wcslen(g_cursors[i].file_path);
            if (cur + add + (SCHEME_SLOTS - i) < buf_len)
                lstrcatW(buf, g_cursors[i].file_path);
        }
    }
}

static void enumerate_schemes_key(HKEY root, const WCHAR *subkey, BOOL is_system)
{
    HKEY key;
    DWORD idx;

    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &key))
        return;
    for (idx = 0; g_scheme_count < MAX_SCHEMES; idx++)
    {
        WCHAR name[128], value[SCHEME_SLOTS * MAX_PATH + 1];
        DWORD name_len = ARRAY_SIZE(name), val_len = SCHEME_SLOTS * MAX_PATH * sizeof(WCHAR), type = 0;
        LONG res = RegEnumValueW(key, idx, name, &name_len, NULL, &type, (BYTE *)value, &val_len);

        if (res != ERROR_SUCCESS && res != ERROR_MORE_DATA) break;
        if (res != ERROR_SUCCESS || !name[0] || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        value[val_len / sizeof(WCHAR)] = 0;   /* a value may be stored without its end */
        lstrcpynW(g_schemes[g_scheme_count].name, name, ARRAY_SIZE(g_schemes[g_scheme_count].name));
        g_schemes[g_scheme_count].is_system = is_system;
        parse_scheme_paths(value, &g_schemes[g_scheme_count]);
        g_scheme_count++;
    }
    RegCloseKey(key);
}

static void reload_schemes(HWND hwnd, const WCHAR *select_name)
{
    HWND hCombo = GetDlgItem(hwnd, ID_SCHEMECOMBO);
    WCHAR none_str[128];
    int i, sel = 0;

    g_scheme_count = 0;
    memset(&g_schemes[0], 0, sizeof(g_schemes[0]));
    g_schemes[0].is_system = TRUE;
    g_scheme_count = 1;

    enumerate_schemes_key(HKEY_LOCAL_MACHINE, SYS_SCHEMES_KEY, TRUE);
    enumerate_schemes_key(HKEY_CURRENT_USER, USER_SCHEMES_KEY, FALSE);

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    LoadStringW(g_hinst, IDS_NONE, none_str, ARRAY_SIZE(none_str));
    SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)none_str);
    for (i = 1; i < g_scheme_count; i++)
    {
        SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)g_schemes[i].name);
        if (select_name && select_name[0] && !wcsicmp(g_schemes[i].name, select_name))
            sel = i;
    }
    SendMessageW(hCombo, CB_SETCURSEL, sel, 0);
    EnableWindow(GetDlgItem(hwnd, ID_REMOVESCHEME), sel > 0 && !g_schemes[sel].is_system);
}

static void load_current_cursors(void)
{
    DWORD size;
    int i;

    /* a value of another type fails, but its bytes may be in the buffer */
    size = sizeof(g_scheme_name);
    if (RegGetValueW(HKEY_CURRENT_USER, CURSORS_KEY, NULL, RRF_RT_REG_SZ, NULL, g_scheme_name, &size)) g_scheme_name[0] = 0;
    size = sizeof(g_scheme_source);
    if (RegGetValueW(HKEY_CURRENT_USER, CURSORS_KEY, L"Scheme Source", RRF_RT_REG_DWORD, NULL, &g_scheme_source, &size))
        g_scheme_source = 0;

    for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
    {
        WCHAR path[MAX_PATH];
        size = sizeof(path);
        if (RegGetValueW(HKEY_CURRENT_USER, CURSORS_KEY, g_cursors[i].reg_name,
                         RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, path, &size)) path[0] = 0;
        set_entry_cursor(&g_cursors[i], path);
    }
}

static void save_current_cursors(void)
{
    HKEY key;
    int i;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, CURSORS_KEY, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, NULL, &key, NULL))
        return;
    RegSetValueExW(key, L"", 0, REG_SZ, (const BYTE *)g_scheme_name, (lstrlenW(g_scheme_name) + 1) * sizeof(WCHAR));
    RegSetValueExW(key, L"Scheme Source", 0, REG_DWORD, (const BYTE *)&g_scheme_source, sizeof(g_scheme_source));
    for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
    {
        RegSetValueExW(key, g_cursors[i].reg_name, 0, REG_EXPAND_SZ,
                       (const BYTE *)g_cursors[i].file_path,
                       (lstrlenW(g_cursors[i].file_path) + 1) * sizeof(WCHAR));
    }
    RegCloseKey(key);
}

static void scheme_message(HWND hwnd, UINT id)
{
    WCHAR text[128], caption[64];

    GetWindowTextW(hwnd, caption, ARRAY_SIZE(caption));
    LoadStringW(g_hinst, id, text, ARRAY_SIZE(text));
    MessageBoxW(hwnd, text, caption, MB_OK | MB_ICONEXCLAMATION);
}

static void pointers_changed(HWND hwnd)
{
    g_pointers_dirty = TRUE;
    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
}

static BOOL save_scheme(const WCHAR *name)
{
    WCHAR *buf = calloc(SCHEME_SLOTS * MAX_PATH, sizeof(WCHAR));
    BOOL ret = FALSE;
    HKEY key;

    if (!buf) return FALSE;
    format_scheme_paths(buf, SCHEME_SLOTS * MAX_PATH);
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, USER_SCHEMES_KEY, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &key, NULL))
    {
        ret = !RegSetValueExW(key, name, 0, REG_EXPAND_SZ, (const BYTE *)buf, (lstrlenW(buf) + 1) * sizeof(WCHAR));
        RegCloseKey(key);
    }
    free(buf);
    return ret;
}

static INT_PTR CALLBACK save_scheme_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WCHAR *out = (WCHAR *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        out = (WCHAR *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        if (out[0])
            SetDlgItemTextW(hwnd, ID_SCHEMEFILENAME, out);
        SendDlgItemMessageW(hwnd, ID_SCHEMEFILENAME, EM_SETLIMITTEXT, 127, 0);
        SendDlgItemMessageW(hwnd, ID_SCHEMEFILENAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(hwnd, ID_SCHEMEFILENAME));
        return FALSE;

    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            WCHAR raw[128], *start, *end;
            GetDlgItemTextW(hwnd, ID_SCHEMEFILENAME, raw, ARRAY_SIZE(raw));
            start = raw;
            while (*start == L' ' || *start == L'\t') start++;
            end = start + wcslen(start);
            while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) *--end = 0;
            if (!start[0])
            {
                scheme_message(hwnd, IDS_SCHEME_NAME_EMPTY);
                SetFocus(GetDlgItem(hwnd, ID_SCHEMEFILENAME));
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

INT_PTR CALLBACK pointer_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hList = GetDlgItem(hwnd, ID_CURSORLIST);
        WCHAR str[128];
        int i;

        g_pointers_dirty = FALSE;
        load_current_cursors();

        SystemParametersInfoW(SPI_GETCURSORSHADOW, 0, &g_cursor_shadow, 0);
        CheckDlgButton(hwnd, ID_CURSORSHADOW, g_cursor_shadow ? BST_CHECKED : BST_UNCHECKED);

        reload_schemes(hwnd, g_scheme_name);

        /* Cursor items */
        SendMessageW(hList, LB_RESETCONTENT, 0, 0);
        for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
        {
            LoadStringW(g_hinst, g_cursors[i].id_name, str, ARRAY_SIZE(str));
            SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)str);
        }
        SendMessageW(hList, LB_SETCURSEL, 0, 0);

        SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[0].hicon, 0);

        return TRUE;
    }

    case WM_MEASUREITEM:
    {
        MEASUREITEMSTRUCT *mis = (MEASUREITEMSTRUCT *)lparam;
        if (mis->CtlID == ID_CURSORLIST)
        {
            mis->itemHeight = 36;
            return TRUE;
        }
        break;
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lparam;
        if (dis->CtlID == ID_CURSORLIST && dis->itemID != (UINT)-1)
        {
            HBRUSH bg_brush;
            COLORREF old_text;
            WCHAR text[128];
            RECT rc_text;

            if (dis->itemState & ODS_SELECTED)
            {
                bg_brush = GetSysColorBrush(COLOR_HIGHLIGHT);
                old_text = SetTextColor(dis->hDC, GetSysColor(COLOR_HIGHLIGHTTEXT));
            }
            else
            {
                bg_brush = GetSysColorBrush(COLOR_WINDOW);
                old_text = SetTextColor(dis->hDC, GetSysColor(COLOR_WINDOWTEXT));
            }

            FillRect(dis->hDC, &dis->rcItem, bg_brush);
            SetBkMode(dis->hDC, TRANSPARENT);

            /* Draw icon */
            if (dis->itemID < ARRAY_SIZE(g_cursors) && g_cursors[dis->itemID].hicon)
            {
                DrawIconEx(dis->hDC, dis->rcItem.left + 4, dis->rcItem.top + 2,
                           g_cursors[dis->itemID].hicon, 32, 32, 0, NULL, DI_NORMAL);
            }

            /* Draw role name */
            LoadStringW(g_hinst, g_cursors[dis->itemID].id_name, text, ARRAY_SIZE(text));
            rc_text = dis->rcItem;
            rc_text.left += 42;
            DrawTextW(dis->hDC, text, -1, &rc_text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

            SetTextColor(dis->hDC, old_text);
            if (dis->itemState & ODS_FOCUS)
                DrawFocusRect(dis->hDC, &dis->rcItem);

            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case ID_CURSORLIST:
            if (HIWORD(wparam) == LBN_SELCHANGE)
            {
                int sel = (int)SendDlgItemMessageW(hwnd, ID_CURSORLIST, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < ARRAY_SIZE(g_cursors))
                {
                    SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[sel].hicon, 0);
                }
            }
            break;

        case ID_CURSORSHADOW:
            g_cursor_shadow = (IsDlgButtonChecked(hwnd, ID_CURSORSHADOW) == BST_CHECKED);
            pointers_changed(hwnd);
            break;

        case ID_DEFAULT:
        {
            int sel = (int)SendDlgItemMessageW(hwnd, ID_CURSORLIST, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < ARRAY_SIZE(g_cursors))
            {
                set_entry_cursor(&g_cursors[sel], L"");
                SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[sel].hicon, 0);
                InvalidateRect(GetDlgItem(hwnd, ID_CURSORLIST), NULL, TRUE);
                pointers_changed(hwnd);
            }
            break;
        }

        case ID_BROWSE:
        {
            OPENFILENAMEW ofn;
            WCHAR file[MAX_PATH] = { 0 };
            int sel = (int)SendDlgItemMessageW(hwnd, ID_CURSORLIST, LB_GETCURSEL, 0, 0);

            memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Cursors (*.cur;*.ani)\0*.cur;*.ani\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

            if (GetOpenFileNameW(&ofn) && sel >= 0 && sel < ARRAY_SIZE(g_cursors))
            {
                set_entry_cursor(&g_cursors[sel], file);
                SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[sel].hicon, 0);
                InvalidateRect(GetDlgItem(hwnd, ID_CURSORLIST), NULL, TRUE);
                pointers_changed(hwnd);
            }
            break;
        }

        case ID_SAVESCHEME:
        {
            WCHAR name[128];

            lstrcpynW(name, g_scheme_name, ARRAY_SIZE(name));
            if (DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(DLG_MOUSE_POINTER_SCHEMESAVE),
                                hwnd, save_scheme_dlg_proc, (LPARAM)name) == IDOK)
            {
                if (!save_scheme(name))
                {
                    scheme_message(hwnd, IDS_SCHEME_SAVE_FAIL);
                    break;
                }
                lstrcpynW(g_scheme_name, name, ARRAY_SIZE(g_scheme_name));
                g_scheme_source = 1;
                reload_schemes(hwnd, g_scheme_name);
                pointers_changed(hwnd);
            }
            break;
        }

        case ID_REMOVESCHEME:
        {
            int sel = (int)SendDlgItemMessageW(hwnd, ID_SCHEMECOMBO, CB_GETCURSEL, 0, 0);
            if (sel > 0 && sel < g_scheme_count && !g_schemes[sel].is_system)
            {
                HKEY key;
                int i;

                if (!RegOpenKeyExW(HKEY_CURRENT_USER, USER_SCHEMES_KEY, 0, KEY_SET_VALUE, &key))
                {
                    RegDeleteValueW(key, g_schemes[sel].name);
                    RegCloseKey(key);
                }
                g_scheme_name[0] = 0;
                g_scheme_source = 0;
                for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
                    set_entry_cursor(&g_cursors[i], L"");
                reload_schemes(hwnd, L"");
                InvalidateRect(GetDlgItem(hwnd, ID_CURSORLIST), NULL, TRUE);
                sel = (int)SendDlgItemMessageW(hwnd, ID_CURSORLIST, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < ARRAY_SIZE(g_cursors))
                    SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[sel].hicon, 0);
                SetFocus(GetDlgItem(hwnd, ID_SCHEMECOMBO));   /* Delete had it and is gray now */
                pointers_changed(hwnd);
            }
            break;
        }

        case ID_SCHEMECOMBO:
            if (HIWORD(wparam) == CBN_SELCHANGE)
            {
                int sel = (int)SendDlgItemMessageW(hwnd, ID_SCHEMECOMBO, CB_GETCURSEL, 0, 0);
                int cur_item, i;

                if (sel >= 0 && sel < g_scheme_count)
                {
                    lstrcpynW(g_scheme_name, g_schemes[sel].name, ARRAY_SIZE(g_scheme_name));
                    g_scheme_source = sel == 0 ? 0 : (g_schemes[sel].is_system ? 2 : 1);
                    for (i = 0; i < ARRAY_SIZE(g_cursors); i++)
                        set_entry_cursor(&g_cursors[i], g_schemes[sel].paths[i]);
                    EnableWindow(GetDlgItem(hwnd, ID_REMOVESCHEME), sel > 0 && !g_schemes[sel].is_system);
                    InvalidateRect(GetDlgItem(hwnd, ID_CURSORLIST), NULL, TRUE);
                    cur_item = (int)SendDlgItemMessageW(hwnd, ID_CURSORLIST, LB_GETCURSEL, 0, 0);
                    if (cur_item >= 0 && cur_item < ARRAY_SIZE(g_cursors))
                        SendDlgItemMessageW(hwnd, ID_PREVIEW, STM_SETICON, (WPARAM)g_cursors[cur_item].hicon, 0);
                    pointers_changed(hwnd);
                }
            }
            break;
        }
        break;

    case WM_NOTIFY:
    {
        NMHDR *nmhdr = (NMHDR *)lparam;
        if (nmhdr->code == PSN_APPLY && g_pointers_dirty)
        {
            g_pointers_dirty = FALSE;
            save_current_cursors();
            /* announced to the other windows once, with the cursors */
            SystemParametersInfoW(SPI_SETCURSORSHADOW, 0, (void *)(ULONG_PTR)g_cursor_shadow, SPIF_UPDATEINIFILE);
            SystemParametersInfoW(SPI_SETCURSORS, 0, 0, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
            return TRUE;
        }
        break;
    }

    case WM_DESTROY:
        free_cursor_icons();
        break;
    }

    return FALSE;
}
