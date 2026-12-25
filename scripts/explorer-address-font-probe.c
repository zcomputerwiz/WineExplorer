/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build with MinGW: gcc explorer-address-font-probe.c -o address.exe -luser32
 * Run in an isolated WineExplorer test prefix with no other folder windows.
 */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static DWORD WINAPI check_font(void *arg)
{
    HWND window = NULL, rebar = NULL, toolbar = NULL;
    LRESULT caption_font, toolbar_font;
    unsigned int i;

    (void)arg;
    for (i = 0; i < 100; ++i)
    {
        window = FindWindowW(L"CabinetWClass", NULL);
        if (window) rebar = FindWindowExW(window, NULL, REBARCLASSNAMEW, NULL);
        if (rebar) toolbar = FindWindowExW(rebar, NULL, TOOLBARCLASSNAMEW, NULL);
        if (toolbar && SendMessageW(toolbar, TB_BUTTONCOUNT, 0, 0)) break;
        toolbar = NULL;
        Sleep(50);
    }
    if (!toolbar)
    {
        printf("Explorer's folder toolbar was not found.\n");
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        return 1;
    }
    caption_font = SendMessageW(rebar, WM_GETFONT, 0, 0);
    toolbar_font = SendMessageW(toolbar, WM_GETFONT, 0, 0);
    printf("Rebar font: %p; toolbar font: %p\n", (void *)caption_font, (void *)toolbar_font);
    PostMessageW(window, WM_CLOSE, 0, 0);
    return !caption_font || caption_font != toolbar_font;
}

int main(void)
{
    BOOL (WINAPI *open_folder)(const WCHAR *, const WCHAR *, BOOL, int);
    HMODULE module = LoadLibraryW(L"wexbrowse.dll");
    HANDLE worker;
    DWORD result = 1;

    if (!module || !(open_folder = (void *)GetProcAddress(module, "WexBrowseOpen")))
    {
        printf("Could not load WexBrowseOpen: %lu\n", GetLastError());
        return 1;
    }
    if (!(worker = CreateThread(NULL, 0, check_font, NULL, 0, NULL))) return 1;
    if (open_folder(L"C:\\windows", NULL, FALSE, SW_SHOWNORMAL) &&
        WaitForSingleObject(worker, 6000) == WAIT_OBJECT_0)
        GetExitCodeThread(worker, &result);
    CloseHandle(worker);
    return result;
}
