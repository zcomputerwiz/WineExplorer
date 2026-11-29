/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): user32 IsWindowInDestroy (undocumented, exported; the Windows App SDK imports it through
 * api-ms-win-rtcore-ntuser-private-l1-1-0 and Notepad's menus call it). Prints its result for a live window, NULL, the desktop
 * window, inside WM_DESTROY and WM_NCDESTROY, and after DestroyWindow.
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o iswindowindestroy-probe.exe iswindowindestroy-probe.c
 */
#include <windows.h>
#include <stdio.h>

static BOOL (WINAPI *pIsWindowInDestroy)(HWND);

static LRESULT WINAPI proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_DESTROY) printf("in WM_DESTROY: %d\n", pIsWindowInDestroy(hwnd));
    if (msg == WM_NCDESTROY) printf("in WM_NCDESTROY: %d\n", pIsWindowInDestroy(hwnd));
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

int main(void)
{
    WNDCLASSA cls = {0};
    HWND hwnd;
    BOOL ret;

    setvbuf(stdout, NULL, _IONBF, 0);
    pIsWindowInDestroy = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), "IsWindowInDestroy");
    printf("IsWindowInDestroy %p\n", pIsWindowInDestroy);
    if (!pIsWindowInDestroy) return 1;

    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "in_destroy_probe";
    RegisterClassA(&cls);
    hwnd = CreateWindowExA(0, "in_destroy_probe", "probe", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ret = pIsWindowInDestroy(hwnd);
    printf("live window: %d\n", ret);
    SetLastError(0xdeadbeef);
    ret = pIsWindowInDestroy(NULL);
    printf("NULL: %d error %lu\n", ret, GetLastError());
    ret = pIsWindowInDestroy(GetDesktopWindow());
    printf("desktop: %d\n", ret);
    DestroyWindow(hwnd);
    SetLastError(0xdeadbeef);
    ret = pIsWindowInDestroy(hwnd);
    printf("destroyed: %d error %lu\n", ret, GetLastError());
    return 0;
}
