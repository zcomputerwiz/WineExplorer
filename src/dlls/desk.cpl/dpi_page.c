/*
 * Settings > Advanced > General: the DPI of the desktop.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* Each program reads LogPixels when it starts, so a value written while the user is logged on would give the programs started
 * from then on another size than the desktop and those already running. The choice waits in the value "NewLogPixels" of the
 * shell's own key, and "wineboot --init" puts it in force at the next logon, before the first program. */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource.h"
#include "desk_private.h"

#define MIN_DPI 96
#define MAX_DPI 480

/* own messages; WM_USER is DM_GETDEFID in a dialog, which Enter sends */
#define RULER_SET_DPI (WM_USER)
#define CUSTOM_SET_DPI (WM_APP + 1)
#define GENERAL_OPEN_CUSTOM (WM_APP + 2)

static const WCHAR desktop_key[] = L"Control Panel\\Desktop";
static const WCHAR shell_key[] = L"Software\\WineExplorer\\Shell";
static const WCHAR waiting_value[] = L"NewLogPixels";
static const WCHAR ruler_class[] = L"DeskCplDpiRuler";

static const struct { UINT dpi; const WCHAR *name; } sizes[] =
{
    { 96, L"Normal size" }, { 120, L"Large size" }, { 144, L"Larger size" },
};
static const UINT percents[] = { 100, 125, 150, 175, 200, 250, 300 };

static UINT chosen, saved;   /* of the page that is open, and what is stored */

static UINT clamp_dpi(UINT dpi)
{
    return min(max(dpi, MIN_DPI), MAX_DPI);
}

/* the DPI in force: the same places, in the same order, as win32u reads them */
static UINT present_dpi(void)
{
    DWORD dpi = 0, size = sizeof(dpi);

    if (RegGetValueW(HKEY_CURRENT_USER, desktop_key, L"LogPixels", RRF_RT_REG_DWORD, NULL, &dpi, &size)) dpi = 0;
    size = sizeof(dpi);
    if (!dpi && RegGetValueW(HKEY_CURRENT_CONFIG, L"Software\\Fonts", L"LogPixels", RRF_RT_REG_DWORD, NULL, &dpi, &size)) dpi = 0;
    return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

/* the DPI at the next logon; wineboot passes over a value outside of the limits */
static UINT next_dpi(void)
{
    DWORD dpi = 0, size = sizeof(dpi);

    if (!RegGetValueW(HKEY_CURRENT_USER, shell_key, waiting_value, RRF_RT_REG_DWORD, NULL, &dpi, &size) && dpi == clamp_dpi(dpi)) return dpi;
    return present_dpi();
}

static BOOL save_dpi(UINT dpi)
{
    LSTATUS err;

    if (dpi == present_dpi())   /* back to what is in force: nothing waits any more */
    {
        err = RegDeleteKeyValueW(HKEY_CURRENT_USER, shell_key, waiting_value);
        return !err || err == ERROR_FILE_NOT_FOUND;
    }
    return !RegSetKeyValueW(HKEY_CURRENT_USER, shell_key, waiting_value, REG_DWORD, &dpi, sizeof(dpi));
}

/* The ruler: an inch at the chosen DPI. Dragging a point of it stretches or shrinks the ruler with the pointer. */
struct ruler { UINT dpi, start_dpi; int start_x; };

static LRESULT CALLBACK ruler_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct ruler *ruler = (struct ruler *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_NCCREATE:
        if (!(ruler = calloc(1, sizeof(*ruler)))) return FALSE;
        ruler->dpi = MIN_DPI;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ruler);
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        free(ruler);
        break;
    case WM_SETFONT:
        SetPropW(hwnd, L"font", (HANDLE)wp);
        return 0;
    case WM_DESTROY:
        RemovePropW(hwnd, L"font");
        break;
    case RULER_SET_DPI:
        ruler->dpi = clamp_dpi(wp);
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_LBUTTONDOWN:
        ruler->start_x = max((short)LOWORD(lp), 1);
        ruler->start_dpi = ruler->dpi;
        SetCapture(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == hwnd)
        {
            UINT dpi = clamp_dpi(MulDiv(ruler->start_dpi, max((short)LOWORD(lp), 1), ruler->start_x));
            if (dpi != ruler->dpi) SendMessageW(GetParent(hwnd), CUSTOM_SET_DPI, dpi, 0);
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        HFONT font = GetPropW(hwnd, L"font"), old = font ? SelectObject(dc, font) : NULL;
        RECT rect;
        int i, x;

        GetClientRect(hwnd, &rect);
        FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        for (i = 0; (x = MulDiv(i, ruler->dpi, 8)) < rect.right; i++)
        {
            RECT mark = { x, 0, x + 1, rect.bottom / (i % 8 ? i % 4 ? 5 : 3 : 1) };

            FillRect(dc, &mark, GetSysColorBrush(COLOR_WINDOWTEXT));
            if (!(i % 8))
            {
                WCHAR text[12];
                swprintf(text, ARRAYSIZE(text), i ? L"%d" : L"0\"", i / 8);
                SetTextAlign(dc, TA_LEFT | TA_BOTTOM);
                TextOutW(dc, x + rect.bottom / 8 + 1, rect.bottom, text, lstrlenW(text));
            }
        }
        if (old) SelectObject(dc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

struct custom { UINT dpi; HFONT font; BOOL updating; };

static void show_custom(HWND hwnd, struct custom *custom, BOOL edit)
{
    LOGFONTW font = { .lfHeight = -MulDiv(10, custom->dpi, 72), .lfWeight = FW_NORMAL, .lfFaceName = L"Tahoma" };
    WCHAR text[80];

    custom->updating = TRUE;
    if (edit)
    {
        swprintf(text, ARRAYSIZE(text), L"%d%%", MulDiv(custom->dpi, 100, USER_DEFAULT_SCREEN_DPI));
        SetDlgItemTextW(hwnd, IDC_DPI_PERCENT, text);
    }
    if (custom->font) DeleteObject(custom->font);
    custom->font = CreateFontIndirectW(&font);
    SendDlgItemMessageW(hwnd, IDC_DPI_SAMPLE, WM_SETFONT, (WPARAM)custom->font, FALSE);
    swprintf(text, ARRAYSIZE(text), L"10 point Tahoma at %u pixels per inch", custom->dpi);
    SetDlgItemTextW(hwnd, IDC_DPI_SAMPLE, text);
    SendDlgItemMessageW(hwnd, IDC_DPI_RULER, RULER_SET_DPI, custom->dpi, 0);
    custom->updating = FALSE;
}

static INT_PTR CALLBACK custom_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct custom *custom = (struct custom *)GetWindowLongPtrW(hwnd, DWLP_USER);
    WCHAR text[20];
    UINT i;

    switch (msg)
    {
    case WM_INITDIALOG:
        custom = (struct custom *)lp;
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        for (i = 0; i < ARRAYSIZE(percents); i++)
        {
            swprintf(text, ARRAYSIZE(text), L"%u%%", percents[i]);
            SendDlgItemMessageW(hwnd, IDC_DPI_PERCENT, CB_ADDSTRING, 0, (LPARAM)text);
        }
        SendDlgItemMessageW(hwnd, IDC_DPI_PERCENT, CB_LIMITTEXT, 4, 0);
        show_custom(hwnd, custom, TRUE);
        return TRUE;
    case WM_DESTROY:
        if (custom->font) DeleteObject(custom->font);
        custom->font = NULL;
        return FALSE;
    case CUSTOM_SET_DPI:   /* from the ruler */
        custom->dpi = wp;
        show_custom(hwnd, custom, TRUE);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_DPI_PERCENT && !custom->updating &&
            (HIWORD(wp) == CBN_EDITCHANGE || HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == CBN_KILLFOCUS))
        {
            int sel = SendDlgItemMessageW(hwnd, IDC_DPI_PERCENT, CB_GETCURSEL, 0, 0), percent;

            if (HIWORD(wp) == CBN_SELCHANGE && sel >= 0) percent = percents[sel];
            else
            {
                GetDlgItemTextW(hwnd, IDC_DPI_PERCENT, text, ARRAYSIZE(text));
                percent = wcstol(text, NULL, 10);
                /* while it is typed: "12" on the way to "125" is no choice yet */
                if (HIWORD(wp) == CBN_EDITCHANGE && (percent < 100 || percent > MulDiv(MAX_DPI, 100, USER_DEFAULT_SCREEN_DPI))) return TRUE;
                /* what stands there already, rounded: the ruler's exact value stays */
                if (percent == MulDiv(custom->dpi, 100, USER_DEFAULT_SCREEN_DPI)) return TRUE;
            }
            custom->dpi = clamp_dpi(MulDiv(max(percent, 0), USER_DEFAULT_SCREEN_DPI, 100));
            show_custom(hwnd, custom, HIWORD(wp) == CBN_KILLFOCUS);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)
        {
            EndDialog(hwnd, LOWORD(wp));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void show_choice(HWND hwnd)
{
    HWND combo = GetDlgItem(hwnd, IDC_DPI_SIZE);
    const WCHAR *name = L"Custom size";
    WCHAR text[80];
    UINT i, sel = ARRAYSIZE(sizes);

    for (i = 0; i < ARRAYSIZE(sizes); i++) if (sizes[i].dpi == chosen) { sel = i; name = sizes[i].name; }
    SendMessageW(combo, CB_SETCURSEL, sel, 0);
    swprintf(text, ARRAYSIZE(text), L"%s (%u DPI, %d%%)", name, chosen, MulDiv(chosen, 100, USER_DEFAULT_SCREEN_DPI));
    SetDlgItemTextW(hwnd, IDC_DPI_TEXT, text);
    ShowWindow(GetDlgItem(hwnd, IDC_DPI_NOTE), chosen != present_dpi() ? SW_SHOW : SW_HIDE);
}

static INT_PTR CALLBACK general_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WCHAR text[80];
    UINT i;

    switch (msg)
    {
    case WM_INITDIALOG:
        chosen = saved = next_dpi();
        for (i = 0; i < ARRAYSIZE(sizes); i++)
        {
            swprintf(text, ARRAYSIZE(text), L"%s (%u DPI)", sizes[i].name, sizes[i].dpi);
            SendDlgItemMessageW(hwnd, IDC_DPI_SIZE, CB_ADDSTRING, 0, (LPARAM)text);
        }
        SendDlgItemMessageW(hwnd, IDC_DPI_SIZE, CB_ADDSTRING, 0, (LPARAM)L"Custom setting...");
        CheckDlgButton(hwnd, IDC_DPI_COMPAT_APPLY, BST_CHECKED);
        show_choice(hwnd);
        return TRUE;
    case WM_COMMAND:
        /* CBN_SELENDOK also comes when "Custom setting..." is chosen again */
        if (LOWORD(wp) == IDC_DPI_SIZE && HIWORD(wp) == CBN_SELENDOK)
        {
            UINT sel = SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0), dpi = chosen;

            if (sel < ARRAYSIZE(sizes)) dpi = sizes[sel].dpi;
            else PostMessageW(hwnd, GENERAL_OPEN_CUSTOM, 0, 0);   /* the list closes first */
            if (dpi != chosen)
            {
                chosen = dpi;
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            if (sel < ARRAYSIZE(sizes)) show_choice(hwnd);
            return TRUE;
        }
        break;
    case GENERAL_OPEN_CUSTOM:
    {
        struct custom custom = { chosen };

        if (DialogBoxParamW(GetModuleHandleW(L"desk.cpl"), MAKEINTRESOURCEW(IDD_DPI_CUSTOM), GetParent(hwnd), custom_proc,
                            (LPARAM)&custom) == IDOK && custom.dpi != chosen)
        {
            chosen = custom.dpi;
            SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
        }
        show_choice(hwnd);
        return TRUE;
    }
    case WM_NOTIFY:
        if (((NMHDR *)lp)->code == PSN_APPLY && chosen != saved)
        {
            if (!save_dpi(chosen))
            {
                MessageBoxW(hwnd, L"The DPI setting could not be saved.", L"Display Properties", MB_OK | MB_ICONEXCLAMATION);
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                return TRUE;
            }
            saved = chosen;
            if (chosen != present_dpi() &&
                MessageBoxW(hwnd, L"The new DPI setting takes effect the next time you log on.\n\nDo you want to log off now?",
                            L"Display Properties", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
                ExitWindowsEx(EWX_LOGOFF | EWX_FORCEIFHUNG, 0);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* "Advanced" on the Settings page; device is the name of the display adapter, or empty */
void display_advanced(HWND parent, const WCHAR *device)
{
    HINSTANCE instance = GetModuleHandleW(L"desk.cpl");
    WNDCLASSW cls = { .lpfnWndProc = ruler_proc, .hInstance = instance, .lpszClassName = ruler_class };
    PROPSHEETPAGEW page = { sizeof(page) };
    PROPSHEETHEADERW sheet = { sizeof(sheet) };
    WCHAR title[200];

    cls.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_SIZEWE);
    RegisterClassW(&cls);
    page.hInstance = instance;
    page.pszTemplate = MAKEINTRESOURCEW(IDD_DPI_GENERAL);
    page.pfnDlgProc = general_proc;
    swprintf(title, ARRAYSIZE(title), L"%.150s Properties", device && device[0] ? device : L"Display");
    sheet.dwFlags = PSH_PROPSHEETPAGE | PSH_NOCONTEXTHELP;
    sheet.hwndParent = parent;
    sheet.hInstance = instance;
    sheet.pszCaption = title;
    sheet.nPages = 1;
    sheet.ppsp = &page;
    PropertySheetW(&sheet);
    UnregisterClassW(ruler_class, instance);   /* it would outlive the module, with a procedure that is gone */
}
