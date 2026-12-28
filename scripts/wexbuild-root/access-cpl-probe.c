/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <windows.h>
#include <cpl.h>
#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>

#define IDC_APPLY_BUTTON 12321 /* Wine comctl32's property sheet button. */

static BOOL show(const WCHAR *path)
{
    HMODULE module = LoadLibraryW(path);
    APPLET_PROC applet;
    CPLINFO info = {0};
    WCHAR name[64];
    BOOL ok = FALSE;

    if (!module) return FALSE;
    applet = (APPLET_PROC)GetProcAddress(module, "CPlApplet");
    if (applet && applet(NULL, CPL_INIT, 0, 0))
    {
        if (applet(NULL, CPL_GETCOUNT, 0, 0) == 1)
        {
            applet(NULL, CPL_INQUIRE, 0, (LPARAM)&info);
            ok = LoadIconW(module, MAKEINTRESOURCEW(info.idIcon)) &&
                 LoadStringW(module, info.idName, name, ARRAYSIZE(name)) &&
                 !wcscmp(name, L"Accessibility Options") &&
                 applet(NULL, CPL_STARTWPARMSW, 0, (LPARAM)L"1");
        }
        applet(NULL, CPL_EXIT, 0, 0);
    }
    FreeLibrary(module);
    return ok;
}

static BOOL select_page(HWND sheet, const WCHAR *which)
{
    static const WCHAR *const names[] = {L"Keyboard", L"Sound", L"Display", L"Mouse", L"General"};
    UINT index = wcstoul(which, NULL, 10);
    HWND tab = PropSheet_GetTabControl(sheet);
    HWND page;
    WCHAR text[64];

    if (index >= ARRAYSIZE(names) || TabCtrl_GetItemCount(tab) != ARRAYSIZE(names) ||
        !PropSheet_SetCurSel(sheet, NULL, index) || TabCtrl_GetCurSel(tab) != index)
        return FALSE;
    page = PropSheet_GetCurrentPageHwnd(sheet);
    if (!GetWindowTextW(page, text, ARRAYSIZE(text)) || wcscmp(text, names[index])) return FALSE;
    return TRUE;
}

static BOOL dpi_is(int expected)
{
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);

    ReleaseDC(NULL, dc);
    printf("%u-bit process, %d DPI\n", (unsigned)sizeof(void *) * 8, dpi);
    return dpi == expected;
}

static BOOL keyboard_is(BOOL enabled)
{
    STICKYKEYS sticky = {sizeof(sticky)};
    FILTERKEYS filter = {sizeof(filter)};
    TOGGLEKEYS toggle = {sizeof(toggle)};
    MOUSEKEYS mouse = {sizeof(mouse)};

    return SystemParametersInfoW(SPI_GETSTICKYKEYS, 0, &sticky, 0) &&
           SystemParametersInfoW(SPI_GETFILTERKEYS, 0, &filter, 0) &&
           SystemParametersInfoW(SPI_GETTOGGLEKEYS, 0, &toggle, 0) &&
           SystemParametersInfoW(SPI_GETMOUSEKEYS, 0, &mouse, 0) &&
           !!(sticky.dwFlags & SKF_STICKYKEYSON) == enabled &&
           !!(filter.dwFlags & FKF_FILTERKEYSON) == enabled &&
           !!(toggle.dwFlags & TKF_TOGGLEKEYSON) == enabled &&
           !!(mouse.dwFlags & MKF_MOUSEKEYSON) == enabled;
}

int wmain(int argc, WCHAR **argv)
{
    HWND sheet, page, control;
    BOOL ok = FALSE;

    if (argc != 3) return 2;
    SetProcessDPIAware();
    sheet = FindWindowW(L"#32770", L"Accessibility Options");
    if (!wcscmp(argv[1], L"show")) ok = show(argv[2]);
    else if (!wcscmp(argv[1], L"dpi")) ok = dpi_is(wcstol(argv[2], NULL, 10));
    else if (!wcscmp(argv[1], L"state")) ok = keyboard_is(!wcscmp(argv[2], L"on"));
    else if (!wcscmp(argv[1], L"visual-settings"))
    {
        HIGHCONTRASTW contrast = {sizeof(contrast)};
        BOOL show_sounds;

        ok = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
             (contrast.dwFlags & HCF_HIGHCONTRASTON) &&
             SystemParametersInfoW(SPI_GETSHOWSOUNDS, 0, &show_sounds, 0) && show_sounds;
    }
    else if (sheet && !wcscmp(argv[1], L"page")) ok = select_page(sheet, argv[2]);
    else if (sheet && !wcscmp(argv[1], L"apply"))
        ok = IsWindowEnabled(GetDlgItem(sheet, IDC_APPLY_BUTTON)) &&
             PostMessageW(sheet, PSM_PRESSBUTTON, PSBTN_APPLYNOW, 0);
    else if (sheet && !wcscmp(argv[1], L"applied"))
    {
        control = GetDlgItem(sheet, IDC_APPLY_BUTTON);
        ok = control && !IsWindowEnabled(control) && IsWindowEnabled(sheet);
    }
    else if (!wcscmp(argv[1], L"close"))
    {
        control = FindWindowW(L"#32770", argv[2]);
        ok = control && PostMessageW(control, WM_COMMAND, IDCANCEL, 0);
    }
    else if (sheet)
    {
        int id = wcstol(argv[2], NULL, 10);
        page = PropSheet_GetCurrentPageHwnd(sheet);
        control = GetDlgItem(page, id);
        if (!wcscmp(argv[1], L"click"))
            ok = control && IsWindowEnabled(control) && PostMessageW(control, BM_CLICK, 0, 0);
        else if (!wcscmp(argv[1], L"disabled"))
            ok = control && !IsWindowEnabled(control);
    }
    if (!ok) fwprintf(stderr, L"%ls %ls failed (%lu)\n", argv[1], argv[2], GetLastError());
    return ok ? 0 : 1;
}
