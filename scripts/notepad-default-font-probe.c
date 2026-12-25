/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build with MinGW: gcc notepad-default-font-probe.c -o notepad-default-font-probe.exe -ladvapi32 -luser32
 * Run in a fresh test prefix. Notepad saves its settings when closed.
 */

#include <windows.h>
#include <stdio.h>

int main(void)
{
    WCHAR command[] = L"notepad.exe";
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    WCHAR face[LF_FACESIZE + 1] = {0};
    const WCHAR key[] = L"Software\\Microsoft\\Notepad";
    HWND window = NULL;
    DWORD point = 0, size;
    unsigned int i;
    BOOL closed;

    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
    {
        printf("CreateProcess: %lu\n", GetLastError());
        return 1;
    }
    for (i = 0; i < 100; ++i)
    {
        DWORD pid;
        window = FindWindowW(L"Notepad", NULL);
        if (window && GetWindowThreadProcessId(window, &pid) && pid == process.dwProcessId) break;
        window = NULL;
        Sleep(50);
    }
    if (window) PostMessageW(window, WM_CLOSE, 0, 0);
    closed = WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0;
    if (!closed) TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    size = sizeof(face);
    if (!window || !closed ||
        RegGetValueW(HKEY_CURRENT_USER, key, L"lfFaceName", RRF_RT_REG_SZ, NULL, face, &size))
    {
        printf("Notepad did not save its font.\n");
        return 1;
    }
    size = sizeof(point);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"iPointSize", RRF_RT_REG_DWORD, NULL, &point, &size))
        return 1;
    printf("Notepad saved: %ls, %lu tenths of a point\n", face, point);
    /* Notepad rounds through the pixel height when saving (13 px at 96 DPI). */
    return lstrcmpW(face, L"Lucida Console") || point < 96 || point > 104;
}
