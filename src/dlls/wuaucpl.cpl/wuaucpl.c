/*
 * WineExplorer Desktop Environment - Automatic Updates Control Panel Applet (wuaucpl.cpl)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <windows.h>
#include <commctrl.h>
#include <cpl.h>
#include <ole2.h>

#define WEXUPDATE_PAGE_IMPL
#include "resource.h"

static HINSTANCE g_hInstance = NULL;

static INT_PTR CALLBACK autoupdate_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    return wex_au_page_proc(hwnd, msg, wparam, lparam, g_hInstance, ICO_MAIN, ICO_OK, ICO_WARN, ICO_OFF);
}

static void show_automatic_updates(HWND hwndParent)
{
    INITCOMMONCONTROLSEX init = {
        .dwSize = sizeof(INITCOMMONCONTROLSEX),
        .dwICC = ICC_TAB_CLASSES | ICC_STANDARD_CLASSES
    };
    PROPSHEETPAGEW page;
    PROPSHEETHEADERW psh;
    ACTCTXW context_desc = {
        .cbSize = sizeof(ACTCTXW),
        .hModule = g_hInstance,
        .lpResourceName = MAKEINTRESOURCEW(124),
        .dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID,
    };
    ULONG_PTR cookie = 0;
    HANDLE context;
    BOOL activated;

    OleInitialize(NULL);
    context = CreateActCtxW(&context_desc);
    activated = (context != INVALID_HANDLE_VALUE) && ActivateActCtx(context, &cookie);

    InitCommonControlsEx(&init);

    memset(&page, 0, sizeof(page));
    page.dwSize = sizeof(page);
    page.dwFlags = PSP_DEFAULT;
    page.hInstance = g_hInstance;
    page.pszTemplate = MAKEINTRESOURCEW(IDD_AUTOUPDATE);
    page.pfnDlgProc = autoupdate_dlg_proc;

    memset(&psh, 0, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hInstance;
    psh.pszIcon = MAKEINTRESOURCEW(ICO_MAIN);
    psh.pszCaption = MAKEINTRESOURCEW(IDS_CPL_TITLE);
    psh.nPages = 1;
    psh.nStartPage = 0;
    psh.ppsp = &page;

    PropertySheetW(&psh);

    if (activated) DeactivateActCtx(0, cookie);
    if (context != INVALID_HANDLE_VALUE) ReleaseActCtx(context);
    OleUninitialize();
}

LONG CALLBACK CPlApplet(HWND hwnd, UINT uMsg, LPARAM lParam1, LPARAM lParam2)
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
        info->idIcon = ICO_MAIN;
        info->idName = IDS_CPL_NAME;
        info->idInfo = IDS_CPL_INFO;
        info->lData = 0;
        return TRUE;
    }

    case CPL_NEWINQUIRE:
    {
        NEWCPLINFOW *info = (NEWCPLINFOW *)lParam2;
        info->dwSize = sizeof(NEWCPLINFOW);
        info->dwFlags = 0;
        info->dwHelpContext = 0;
        info->lData = 0;
        info->hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(ICO_MAIN));
        info->szHelpFile[0] = 0;
        LoadStringW(g_hInstance, IDS_CPL_NAME, info->szName, ARRAY_SIZE(info->szName));
        LoadStringW(g_hInstance, IDS_CPL_INFO, info->szInfo, ARRAY_SIZE(info->szInfo));
        return 0;
    }

    case CPL_DBLCLK:
    case CPL_STARTWPARMSW:
        show_automatic_updates(hwnd);
        return TRUE;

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
        DisableThreadLibraryCalls(hinstDLL);
        g_hInstance = hinstDLL;
    }
    return TRUE;
}
