/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The taskbar's parts for scripts/wexbuild-root/x11-fluent-taskbar.sh.
 *   fluent-bar-probe places          every window of the taskbar: class, left, top, right, bottom in pixels of the screen, its text
 *   fluent-bar-probe program NAME    a window NAME with a picture in one colour, until it is closed; NAME "icon" has an icon in the
 *                                    notification area too
 *   fluent-bar-probe unaware NAME    the same, as a program that does not know the scale of the screen
 *   fluent-bar-probe flash NAME      lets that window ask for attention, once
 *   fluent-bar-probe maximize NAME   maximizes it
 *   fluent-bar-probe busy NAME       lets it answer nothing for five seconds
 *   fluent-bar-probe bottom NAME     the lower edge of what the window shows inside its frame
 *   fluent-bar-probe area            the lower edge of the work area
 *   fluent-bar-probe window CLASS    waits for a visible window of that class, 3 seconds at most: its place
 *   fluent-bar-probe settings        tells the taskbar that its settings have changed
 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static BOOL CALLBACK print_window(HWND hwnd, LPARAM unused)
{
    WCHAR class_name[64], text[64] = L"";
    RECT rect;

    if (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &rect)) return TRUE;
    GetClassNameW(hwnd, class_name, ARRAYSIZE(class_name));
    GetWindowTextW(hwnd, text, ARRAYSIZE(text));
    printf("%ls %ld %ld %ld %ld %ls\n", class_name, rect.left, rect.top, rect.right, rect.bottom, text);
    return TRUE;
}

struct search { const WCHAR *name; HWND found; };

static BOOL CALLBACK find_visible(HWND hwnd, LPARAM arg)
{
    struct search *search = (struct search *)arg;
    WCHAR name[64];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, name, ARRAYSIZE(name)) && !_wcsicmp(name, search->name)) search->found = hwnd;
    return !search->found;
}

/* a picture in one colour, which no part of the bar has */
static HICON plain_icon(int size)
{
    HDC screen = GetDC(NULL), hdc = CreateCompatibleDC(screen);
    ICONINFO info = { TRUE, 0, 0, CreateBitmap(size, size, 1, 1, NULL), CreateCompatibleBitmap(screen, size, size) };
    RECT rect = { 0, 0, size, size };
    HBRUSH brush = CreateSolidBrush(RGB(0, 128, 0));
    HGDIOBJ old = SelectObject(hdc, info.hbmColor);
    HICON icon;

    FillRect(hdc, &rect, brush);
    SelectObject(hdc, info.hbmMask);
    PatBlt(hdc, 0, 0, size, size, BLACKNESS);
    SelectObject(hdc, old);
    icon = CreateIconIndirect(&info);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    DeleteObject(brush);
    DeleteDC(hdc);
    ReleaseDC(NULL, screen);
    return icon;
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_APP)
    {
        FLASHWINFO info = { sizeof(info), hwnd, FLASHW_ALL, 1, 0 };
        return FlashWindowEx(&info);
    }
    if (msg == WM_APP + 1) Sleep(5000);
    if (msg == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static int program(const WCHAR *name)
{
    WNDCLASSEXW wc = { sizeof(wc), 0, window_proc, 0, 0, GetModuleHandleW(NULL), plain_icon(GetSystemMetrics(SM_CXICON)),
                       LoadCursorW(NULL, (const WCHAR *)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"FluentBarProbe",
                       plain_icon(GetSystemMetrics(SM_CXSMICON)) };
    NOTIFYICONDATAW nid = { sizeof(nid) };
    HWND hwnd;
    MSG msg;

    RegisterClassExW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, name, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 100, 500, 300, NULL, NULL, wc.hInstance, NULL);
    SetForegroundWindow(hwnd);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON;
    nid.hIcon = wc.hIconSm;
    if (!wcscmp(name, L"icon")) Shell_NotifyIconW(NIM_ADD, &nid);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    Shell_NotifyIconW(NIM_DELETE, &nid);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    HWND hwnd;
    RECT rect;
    int i;

    if (argc > 2 && !wcscmp(argv[1], L"unaware")) return program(argv[2]);
    SetProcessDPIAware();
    if (argc > 1 && !wcscmp(argv[1], L"places"))
    {
        if (!(hwnd = FindWindowW(L"Shell_TrayWnd", NULL))) return 1;
        print_window(hwnd, 0);
        EnumChildWindows(hwnd, print_window, 0);
        return 0;
    }
    if (argc > 1 && !wcscmp(argv[1], L"settings"))      /* it cannot be posted */
        return !SendMessageTimeoutW(FindWindowW(L"Shell_TrayWnd", NULL), WM_SETTINGCHANGE, 0, (LPARAM)L"TraySettings", 0, 10000, NULL);
    if (argc > 2 && !wcscmp(argv[1], L"program")) return program(argv[2]);
    if (argc > 1 && !wcscmp(argv[1], L"area"))
    {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &rect, 0);
        printf("%ld\n", rect.bottom);
        return 0;
    }
    if (argc > 2 && !wcscmp(argv[1], L"bottom"))
    {
        hwnd = FindWindowW(L"FluentBarProbe", argv[2]);
        if (!GetClientRect(hwnd, &rect)) return 1;
        MapWindowPoints(hwnd, NULL, (POINT *)&rect, 2);
        printf("%ld\n", rect.bottom);
        return 0;
    }
    if (argc > 2 && !wcscmp(argv[1], L"flash")) return !PostMessageW(FindWindowW(L"FluentBarProbe", argv[2]), WM_APP, 0, 0);
    if (argc > 2 && !wcscmp(argv[1], L"busy")) return !PostMessageW(FindWindowW(L"FluentBarProbe", argv[2]), WM_APP + 1, 0, 0);
    if (argc > 2 && !wcscmp(argv[1], L"maximize")) return !PostMessageW(FindWindowW(L"FluentBarProbe", argv[2]), WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    if (argc > 2 && !wcscmp(argv[1], L"window"))
    {
        struct search search = { argv[2], NULL };

        for (i = 0; i < 12 && EnumWindows(find_visible, (LPARAM)&search); i++) Sleep(250);
        if (search.found) print_window(search.found, 0);
        return !search.found;
    }
    printf("usage: fluent-bar-probe places | program NAME | unaware NAME | flash NAME | maximize NAME | busy NAME | bottom NAME | area | window CLASS | settings\n");
    return 2;
}
