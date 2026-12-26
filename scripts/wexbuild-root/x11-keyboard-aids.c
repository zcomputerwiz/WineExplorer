/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

static LRESULT CALLBACK probe_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CHAR:
        printf("char %u\n", (unsigned)wp);
        return 0;
    case WM_SETTINGCHANGE:
        printf("change %#x\n", (unsigned)wp);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

static BOOL show_probe(void)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc = {0};
    HWND window;
    MSG msg;
    int ret;

    wc.hInstance = instance;
    wc.lpfnWndProc = probe_proc;
    wc.lpszClassName = L"KeyboardAidsProbe";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    if (!RegisterClassW(&wc)) return FALSE;
    window = CreateWindowW(wc.lpszClassName, L"Wine keyboard aids probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           330, 40, 320, 180, NULL, NULL, instance, NULL);
    if (!window) return FALSE;
    while ((ret = GetMessageW(&msg, NULL, 0, 0)) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return ret == 0;
}

int main(int argc, char **argv)
{
    STICKYKEYS sticky = {sizeof(sticky)};
    FILTERKEYS filter = {sizeof(filter)};
    TOGGLEKEYS toggle = {sizeof(toggle)};
    MOUSEKEYS mouse = {sizeof(mouse)};
    UINT flags;
    const char *op;
    BOOL ok = FALSE;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2 || argc > 3) return 2;
    op = argv[1];
    flags = argc == 3 && !strcmp(argv[2], "persist") ? SPIF_UPDATEINIFILE | SPIF_SENDCHANGE : 0;
    if (!strcmp(op, "listen")) ok = show_probe();
    else if (!strcmp(op, "close-desktop")) ok = PostMessageW(GetDesktopWindow(), WM_CLOSE, 0, 0);
    else if (!strcmp(op, "no"))
    {
        HWND dialog = FindWindowW(L"#32770", L"Accessibility Options");
        ok = dialog && PostMessageW(dialog, WM_COMMAND, IDNO, 0);
    }
    else if (!strcmp(op, "state"))
    {
        ok = SystemParametersInfoW(SPI_GETSTICKYKEYS, 0, &sticky, 0) &&
             SystemParametersInfoW(SPI_GETFILTERKEYS, 0, &filter, 0) &&
             SystemParametersInfoW(SPI_GETTOGGLEKEYS, 0, &toggle, 0) &&
             SystemParametersInfoW(SPI_GETMOUSEKEYS, 0, &mouse, 0);
        if (ok) printf("sticky=%u filter=%u toggle=%u mouse=%u\n",
                       !!(sticky.dwFlags & SKF_STICKYKEYSON), !!(filter.dwFlags & FKF_FILTERKEYSON),
                       !!(toggle.dwFlags & TKF_TOGGLEKEYSON), !!(mouse.dwFlags & MKF_MOUSEKEYSON));
    }
    else if (!strcmp(op, "sticky") || !strcmp(op, "hotkey") || !strcmp(op, "confirm"))
    {
        sticky.dwFlags = SKF_AVAILABLE | SKF_TRISTATE | SKF_TWOKEYSOFF;
        if (!strcmp(op, "sticky")) sticky.dwFlags |= SKF_STICKYKEYSON;
        else sticky.dwFlags |= SKF_HOTKEYACTIVE;
        if (!strcmp(op, "confirm")) sticky.dwFlags |= SKF_CONFIRMHOTKEY;
        ok = SystemParametersInfoW(SPI_SETSTICKYKEYS, 0, &sticky, flags);
    }
    else if (!strcmp(op, "bounce") || !strcmp(op, "slow"))
    {
        filter.dwFlags = FKF_AVAILABLE | FKF_FILTERKEYSON;
        if (!strcmp(op, "bounce")) filter.iBounceMSec = 500;
        else
        {
            filter.iWaitMSec = 350;
            filter.iDelayMSec = 900;
            filter.iRepeatMSec = 80;
        }
        ok = SystemParametersInfoW(SPI_SETFILTERKEYS, 0, &filter, flags);
    }
    else if (!strcmp(op, "mouse"))
    {
        mouse.dwFlags = MKF_AVAILABLE | MKF_MOUSEKEYSON;
        mouse.iMaxSpeed = 200;
        mouse.iTimeToMaxSpeed = 500;
        ok = SystemParametersInfoW(SPI_SETMOUSEKEYS, 0, &mouse, flags);
    }
    else if (!strcmp(op, "toggle"))
    {
        toggle.dwFlags = TKF_AVAILABLE | TKF_TOGGLEKEYSON;
        ok = SystemParametersInfoW(SPI_SETTOGGLEKEYS, 0, &toggle, flags);
    }
    else if (!strcmp(op, "off"))
    {
        sticky.dwFlags = SKF_AVAILABLE;
        filter.dwFlags = FKF_AVAILABLE;
        mouse.dwFlags = MKF_AVAILABLE;
        toggle.dwFlags = TKF_AVAILABLE;
        ok = SystemParametersInfoW(SPI_SETSTICKYKEYS, 0, &sticky, flags) &&
             SystemParametersInfoW(SPI_SETFILTERKEYS, 0, &filter, flags) &&
             SystemParametersInfoW(SPI_SETMOUSEKEYS, 0, &mouse, flags) &&
             SystemParametersInfoW(SPI_SETTOGGLEKEYS, 0, &toggle, flags);
    }
    if (!ok) fprintf(stderr, "%s failed (error %lu)\n", op, GetLastError());
    return ok ? 0 : 1;
}
