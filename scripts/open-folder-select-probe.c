/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build with MinGW: gcc open-folder-select-probe.c -o open-folder-select-probe.exe -lshell32 -lole32 -luser32
 * In a fresh Wine prefix, run this as the first program. Compare with a later
 * session and with Windows on a logged-in desktop. Opens a folder window.
 */

#include <windows.h>
#include <shlobj.h>
#include <stdio.h>

int main(void)
{
    WCHAR path[MAX_PATH];
    PIDLIST_ABSOLUTE item = NULL;
    UINT length;
    HRESULT hr, retry;

    hr = CoInitialize(NULL);
    if (FAILED(hr))
    {
        printf("CoInitialize: %#lx\n", (unsigned long)hr);
        return 1;
    }
    length = GetWindowsDirectoryW(path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path))
    {
        CoUninitialize();
        return 1;
    }
    hr = SHParseDisplayName(path, NULL, &item, 0, NULL);
    if (SUCCEEDED(hr))
    {
        hr = SHOpenFolderAndSelectItems(item, 0, NULL, 0);
        printf("First SHOpenFolderAndSelectItems: %#lx\n", (unsigned long)hr);
        if (FAILED(hr))
        {
            printf("Desktop HWND: %p\n", GetDesktopWindow());
            retry = SHOpenFolderAndSelectItems(item, 0, NULL, 0);
            printf("After GetDesktopWindow: %#lx\n", (unsigned long)retry);
        }
        CoTaskMemFree(item);
    }
    else
        printf("SHParseDisplayName: %#lx\n", (unsigned long)hr);
    CoUninitialize();
    return FAILED(hr);
}
