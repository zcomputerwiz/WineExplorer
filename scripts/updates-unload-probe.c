/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Regression probe for worker threads outliving wuaucpl.cpl / sysdm.cpl.
 * Opens the Automatic Updates property sheet page 20 times, closes it immediately
 * while WexUpdateStatus is still blocked (3s delayed stand-in), calls FreeLibrary,
 * and waits for delayed threads to return.
 *
 * Usage: updates-unload-probe.exe wuaucpl.cpl|sysdm.cpl [COUNT]
 */

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <cpl.h>

typedef LONG (CALLBACK *CPLAPPLET_FN)(HWND, UINT, LPARAM, LPARAM);

static volatile LONG g_close_now = 0;

static DWORD WINAPI closer_thread(void *arg)
{
    const WCHAR *caption = (const WCHAR *)arg;
    for (int i = 0; i < 60 && !g_close_now; i++)
    {
        HWND hwnd = FindWindowW(NULL, caption);
        if (hwnd)
        {
            Sleep(120);
            PostMessageW(hwnd, WM_COMMAND, IDCANCEL, 0);
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        Sleep(50);
    }
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    const WCHAR *dll_name = (argc >= 2) ? argv[1] : L"wuaucpl.cpl";
    int rounds = (argc >= 3) ? _wtoi(argv[2]) : 20;
    const WCHAR *caption = (wcsstr(dll_name, L"sysdm")) ? L"System Properties" : L"Automatic Updates";
    const WCHAR *params = (wcsstr(dll_name, L"sysdm")) ? L"4" : L"";

    printf("unload-probe: dll=%ls rounds=%d\n", dll_name, rounds);
    fflush(stdout);
    for (int i = 0; i < rounds; i++)
    {
        HMODULE mod = LoadLibraryW(dll_name);
        CPLAPPLET_FN fn;
        HANDLE th;
        if (!mod)
        {
            printf("FAIL: LoadLibraryW failed err=%lu\n", (unsigned long)GetLastError());
            return 2;
        }
        fn = (CPLAPPLET_FN)GetProcAddress(mod, "CPlApplet");
        if (!fn)
        {
            printf("FAIL: missing CPlApplet\n");
            FreeLibrary(mod);
            return 3;
        }
        fn(NULL, CPL_INIT, 0, 0);
        g_close_now = 0;
        th = CreateThread(NULL, 0, closer_thread, (void *)caption, 0, NULL);
        if (*params)
            fn(NULL, CPL_STARTWPARMSW, 0, (LPARAM)params);
        else
            fn(NULL, CPL_DBLCLK, 0, 0);
        g_close_now = 1;
        if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
        fn(NULL, CPL_EXIT, 0, 0);
        FreeLibrary(mod);
        printf("round %d/%d closed and freed\n", i + 1, rounds);
        fflush(stdout);
        Sleep(100);
    }
    /* Wait long enough for 3-second delayed worker threads to return */
    Sleep(3500);
    printf("PASS unload-probe\n");
    return 0;
}
