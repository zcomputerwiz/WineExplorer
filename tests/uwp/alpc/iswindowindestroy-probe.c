/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): user32 IsWindowInDestroy (undocumented, exported; the Windows App SDK imports it through
 * api-ms-win-rtcore-ntuser-private-l1-1-0 and Notepad's menus call it). Prints its result for a live window, NULL, the desktop
 * window and a destroyed window, then, for a visible owner window "O" with a child "C" and an owned popup "P", every message the
 * three receive while DestroyWindow(O) runs (and the CBT HCBT_DESTROYWND hook), each with IsWindowInDestroy of O, C and P at
 * that moment. A second pass destroys only the popup P (as a menu flyout closes) and prints the same.
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o iswindowindestroy-probe.exe iswindowindestroy-probe.c
 */
#include <windows.h>
#include <stdio.h>

static BOOL (WINAPI *pIsWindowInDestroy)(HWND);
static HWND owner, child, popup;
static BOOL logging;

static const char *msg_name(UINT msg)
{
    static char buf[16];
    switch (msg)
    {
    case WM_DESTROY: return "WM_DESTROY";
    case WM_NCDESTROY: return "WM_NCDESTROY";
    case WM_SHOWWINDOW: return "WM_SHOWWINDOW";
    case WM_WINDOWPOSCHANGING: return "WM_WINDOWPOSCHANGING";
    case WM_WINDOWPOSCHANGED: return "WM_WINDOWPOSCHANGED";
    case WM_ACTIVATE: return "WM_ACTIVATE";
    case WM_NCACTIVATE: return "WM_NCACTIVATE";
    case WM_ACTIVATEAPP: return "WM_ACTIVATEAPP";
    case WM_KILLFOCUS: return "WM_KILLFOCUS";
    case WM_SETFOCUS: return "WM_SETFOCUS";
    case WM_PARENTNOTIFY: return "WM_PARENTNOTIFY";
    case WM_SIZE: return "WM_SIZE";
    case WM_MOVE: return "WM_MOVE";
    case WM_NCPAINT: return "WM_NCPAINT";
    case WM_ERASEBKGND: return "WM_ERASEBKGND";
    case WM_GETICON: return "WM_GETICON";
    case WM_IME_SETCONTEXT: return "WM_IME_SETCONTEXT";
    case WM_IME_NOTIFY: return "WM_IME_NOTIFY";
    case WM_CAPTURECHANGED: return "WM_CAPTURECHANGED";
    }
    sprintf(buf, "msg %#x", msg);
    return buf;
}

static const char *who(HWND hwnd)
{
    if (hwnd == owner) return "O";
    if (hwnd == child) return "C";
    if (hwnd == popup) return "P";
    return "?";
}

static void state(const char *what, HWND hwnd)
{
    printf("  %-24s to %s: O %d C %d P %d\n", what, who(hwnd),
           pIsWindowInDestroy(owner) ? 1 : 0, pIsWindowInDestroy(child) ? 1 : 0, pIsWindowInDestroy(popup) ? 1 : 0);
}

static LRESULT WINAPI proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (logging && msg != WM_GETICON && msg != WM_NCPAINT && msg != WM_ERASEBKGND) state(msg_name(msg), hwnd);
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

static LRESULT CALLBACK cbt(int code, WPARAM wparam, LPARAM lparam)
{
    if (logging && code == HCBT_DESTROYWND) state("HCBT_DESTROYWND", (HWND)wparam);
    return CallNextHookEx(NULL, code, wparam, lparam);
}

static void create(void)
{
    owner = CreateWindowExA(0, "in_destroy_probe", "O", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 200, 200, NULL, NULL, NULL, NULL);
    child = CreateWindowExA(0, "in_destroy_probe", "C", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, owner, NULL, NULL, NULL);
    popup = CreateWindowExA(0, "in_destroy_probe", "P", WS_POPUP | WS_VISIBLE, 120, 120, 50, 50, owner, NULL, NULL, NULL);
    SetForegroundWindow(popup);
    SetFocus(popup);
}

int main(void)
{
    WNDCLASSA cls = {0};
    HHOOK hook;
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
    printf("live window: %d\n", pIsWindowInDestroy(hwnd));
    SetLastError(0xdeadbeef);
    ret = pIsWindowInDestroy(NULL);
    printf("NULL: %d error %lu\n", ret, GetLastError());
    printf("desktop: %d\n", pIsWindowInDestroy(GetDesktopWindow()));
    DestroyWindow(hwnd);
    SetLastError(0xdeadbeef);
    ret = pIsWindowInDestroy(hwnd);
    printf("destroyed: %d error %lu\n", ret, GetLastError());

    hook = SetWindowsHookExA(WH_CBT, cbt, NULL, GetCurrentThreadId());

    printf("DestroyWindow(owner O) with child C and owned popup P:\n");
    create();
    logging = TRUE;
    DestroyWindow(owner);
    logging = FALSE;

    printf("DestroyWindow(popup P) only:\n");
    create();
    logging = TRUE;
    DestroyWindow(popup);
    logging = FALSE;
    state("after", owner);
    DestroyWindow(owner);

    UnhookWindowsHookEx(hook);
    return 0;
}
