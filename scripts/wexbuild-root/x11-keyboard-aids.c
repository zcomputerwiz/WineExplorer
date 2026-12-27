/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

static void log_mod_state(const char *tag, WPARAM wp)
{
    printf("%s %#x shift=%d ctrl=%d alt=%d win=%d\n", tag, (unsigned)wp,
           !!(GetAsyncKeyState(VK_LSHIFT) & 0x8000),
           !!(GetAsyncKeyState(VK_LCONTROL) & 0x8000),
           !!(GetAsyncKeyState(VK_LMENU) & 0x8000),
           !!(GetAsyncKeyState(VK_LWIN) & 0x8000));
}

static LRESULT CALLBACK probe_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_KEYDOWN:
        log_mod_state("down", wp);
        break;
    case WM_KEYUP:
        log_mod_state("up", wp);
        break;
    case WM_SYSKEYDOWN:
        log_mod_state("sysdown", wp);
        break;
    case WM_SYSKEYUP:
        log_mod_state("sysup", wp);
        break;
    case WM_LBUTTONDOWN:
        printf("lbuttondown mk=%#x ctrl=%d\n", (unsigned)wp,
               !!(GetKeyState(VK_CONTROL) & 0x8000));
        break;
    case WM_LBUTTONUP:
        printf("lbuttonup mk=%#x\n", (unsigned)wp);
        break;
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

static LRESULT CALLBACK hang_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_USER + 10)
    {
        puts("hanging");
        Sleep(10000);
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

static char trigger_path[MAX_PATH];

static LRESULT CALLBACK trigger_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER && wp == 1 && trigger_path[0] &&
        GetFileAttributesA(trigger_path) != INVALID_FILE_ATTRIBUTES)
    {
        STICKYKEYS sticky = {sizeof(sticky)};
        char done_path[MAX_PATH + 8];
        HANDLE hf;
        sticky.dwFlags = SKF_AVAILABLE | SKF_TRISTATE | SKF_TWOKEYSOFF | SKF_STICKYKEYSON;
        KillTimer(window, 1);
        DeleteFileA(trigger_path);
        if (SystemParametersInfoW(SPI_SETSTICKYKEYS, 0, &sticky, 0))
            puts("refreshed");
        else
            printf("refresh-failed %lu\n", GetLastError());
        snprintf(done_path, sizeof(done_path), "%s.done", trigger_path);
        hf = CreateFileA(done_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

static BOOL show_window(const WCHAR *class_name, const WCHAR *title, WNDPROC proc, int x, int y, BOOL hang)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc = {0};
    HWND window;
    MSG msg;
    int ret;

    wc.hInstance = instance;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = class_name;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    if (!RegisterClassW(&wc)) return FALSE;
    window = CreateWindowW(wc.lpszClassName, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           x, y, 320, 180, NULL, NULL, instance, NULL);
    if (!window) return FALSE;
    if (hang) PostMessageW(window, WM_USER + 10, 0, 0);
    while ((ret = GetMessageW(&msg, NULL, 0, 0)) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return ret == 0;
}

static BOOL show_second_desktop(void)
{
    HANDLE hDesktop = CreateDesktopW(L"SecondAidsDesktop", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!hDesktop) return FALSE;
    if (!SetThreadDesktop(hDesktop))
    {
        CloseDesktop(hDesktop);
        return FALSE;
    }
    return show_window(L"KeyboardAidsProbe2", L"Wine keyboard aids second", probe_proc, 100, 100, FALSE);
}

static BOOL close_dialog_button(int button)
{
    HWND dialog = FindWindowW(L"#32770", L"Accessibility Options");
    return dialog && PostMessageW(dialog, WM_COMMAND, button, 0);
}

static BOOL dialog_text(void)
{
    HWND dialog = FindWindowW(L"#32770", L"Accessibility Options");
    HWND child;
    WCHAR buf[256];
    if (!dialog) return FALSE;
    for (child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
    {
        WCHAR cls[64];
        GetClassNameW(child, cls, ARRAYSIZE(cls));
        if (!lstrcmpiW(cls, L"Static") && GetWindowTextW(child, buf, ARRAYSIZE(buf)) > 0)
        {
            printf("%ls\n", buf);
        }
    }
    return TRUE;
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
    if (!strcmp(op, "listen"))
        ok = show_window(L"KeyboardAidsProbe", L"Wine keyboard aids probe", probe_proc, 330, 40, FALSE);
    else if (!strcmp(op, "listen-alt"))
        ok = show_window(L"KeyboardAidsProbeAlt", L"Wine keyboard aids alt", probe_proc, 360, 260, FALSE);
    else if (!strcmp(op, "listen-second"))
        ok = show_second_desktop();
    else if (!strcmp(op, "hang"))
        ok = show_window(L"KeyboardAidsHang", L"Wine keyboard aids hang", hang_proc, 40, 260, TRUE);
    else if (!strcmp(op, "trigger-refresh") && argc == 3)
    {
        WNDCLASSW wc = {0};
        HWND window;
        MSG msg;
        int ret;
        lstrcpynA(trigger_path, argv[2], sizeof(trigger_path));
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpfnWndProc = trigger_proc;
        wc.lpszClassName = L"KeyboardAidsTrigger";
        if (RegisterClassW(&wc) &&
            (window = CreateWindowW(wc.lpszClassName, L"Wine keyboard aids trigger",
                                    WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 200, 120,
                                    NULL, NULL, wc.hInstance, NULL)))
        {
            char ready_path[MAX_PATH + 8];
            HANDLE hf;
            SetTimer(window, 1, 50, NULL);
            snprintf(ready_path, sizeof(ready_path), "%s.ready", trigger_path);
            hf = CreateFileA(ready_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
            puts("waiting");
            while ((ret = GetMessageW(&msg, NULL, 0, 0)) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            ok = ret == 0;
        }
    }
    else if (!strcmp(op, "close-desktop"))
        ok = PostMessageW(GetDesktopWindow(), WM_CLOSE, 0, 0);
    else if (!strcmp(op, "no"))
        ok = close_dialog_button(IDNO);
    else if (!strcmp(op, "yes"))
        ok = close_dialog_button(IDYES);
    else if (!strcmp(op, "dialog-text"))
        ok = dialog_text();
    else if (!strcmp(op, "menu-open"))
    {
        HWND menu = FindWindowW(L"#32768", NULL);
        ok = menu && IsWindowVisible(menu);
    }
    else if (!strcmp(op, "mods"))
    {
        printf("shift=%d ctrl=%d alt=%d win=%d\n",
               !!((GetAsyncKeyState(VK_LSHIFT) | GetAsyncKeyState(VK_RSHIFT)) & 0x8000),
               !!((GetAsyncKeyState(VK_LCONTROL) | GetAsyncKeyState(VK_RCONTROL)) & 0x8000),
               !!((GetAsyncKeyState(VK_LMENU) | GetAsyncKeyState(VK_RMENU)) & 0x8000),
               !!((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000));
        ok = TRUE;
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
    else if (!strcmp(op, "filter-confirm"))
    {
        filter.dwFlags = FKF_AVAILABLE | FKF_HOTKEYACTIVE | FKF_CONFIRMHOTKEY | FKF_HOTKEYSOUND;
        filter.iWaitMSec = 1000;
        filter.iDelayMSec = 1000;
        filter.iRepeatMSec = 500;
        ok = SystemParametersInfoW(SPI_SETFILTERKEYS, 0, &filter, flags);
    }
    else if (!strcmp(op, "both-confirm"))
    {
        sticky.dwFlags = SKF_AVAILABLE | SKF_TRISTATE | SKF_TWOKEYSOFF | SKF_HOTKEYACTIVE | SKF_CONFIRMHOTKEY;
        filter.dwFlags = FKF_AVAILABLE | FKF_HOTKEYACTIVE | FKF_CONFIRMHOTKEY | FKF_HOTKEYSOUND;
        filter.iWaitMSec = 1000;
        filter.iDelayMSec = 1000;
        filter.iRepeatMSec = 500;
        ok = SystemParametersInfoW(SPI_SETSTICKYKEYS, 0, &sticky, flags) &&
             SystemParametersInfoW(SPI_SETFILTERKEYS, 0, &filter, flags);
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
