/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <wchar.h>

enum { BROWSER_DETAILS = 218, BROWSER_REFRESH = 219 }; /* wexbrowse/browser.h */

static struct window
{
    HWND hwnd;
    WCHAR name[64], title[128];
    DWORD pid;
} windows[256];
static unsigned int count;
static DWORD shell_pid;
static HWND folder, drives, desktop, canary;
static HANDLE canary_ready;

static BOOL CALLBACK find_target(HWND hwnd, LPARAM arg)
{
    WCHAR name[64], title[128];
    GetClassNameW(hwnd, name, ARRAYSIZE(name));
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    if (wcscmp(name, L"CabinetWClass") || wcscmp(title, L"FreezeTarget")) return TRUE;
    *(HWND *)arg = hwnd;
    return FALSE;
}

static BOOL wait_target(void)
{
    HWND target = NULL;
    unsigned int i;

    for (i = 0; i < 80; ++i)
    {
        EnumWindows(find_target, (LPARAM)&target);
        if (target) return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static BOOL CALLBACK confirm_fixture_delete(HWND hwnd, LPARAM arg)
{
    WCHAR name[64], title[128];
    DWORD pid;

    GetClassNameW(hwnd, name, ARRAYSIZE(name));
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    if (!IsWindowVisible(hwnd) || wcscmp(name, L"#32770") ||
        wcscmp(title, L"Confirm Folder Delete") || !GetDlgItem(hwnd, IDYES) || !GetDlgItem(hwnd, IDNO))
        return TRUE;
    /* Wine paints the prompt itself, rather than exposing it as control text.
     * The only folder delete issued in this disposable desktop is the fixture. */
    GetWindowThreadProcessId(hwnd, &pid);
    printf("Delete confirmation from %s (pid %lu)\n", pid == shell_pid ? "shell" : "another process", pid);
    *(BOOL *)arg = PostMessageW(hwnd, WM_COMMAND, IDYES, 0);
    return FALSE;
}

static BOOL wait_delete_confirmation(void)
{
    BOOL confirmed = FALSE;
    unsigned int i;

    for (i = 0; i < 80; ++i)
    {
        EnumWindows(confirm_fixture_delete, (LPARAM)&confirmed);
        if (confirmed) return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static void add(HWND hwnd)
{
    unsigned int i;
    for (i = 0; i < count; ++i) if (windows[i].hwnd == hwnd) return;
    if (!hwnd || count == ARRAYSIZE(windows)) return;
    windows[count].hwnd = hwnd;
    GetClassNameW(hwnd, windows[count].name, ARRAYSIZE(windows[count].name));
    GetWindowTextW(hwnd, windows[count].title, ARRAYSIZE(windows[count].title));
    GetWindowThreadProcessId(hwnd, &windows[count].pid);
    ++count;
}

static BOOL CALLBACK collect(HWND hwnd, LPARAM unused)
{
    WCHAR name[64], title[128];
    DWORD pid;
    (void)unused;
    GetWindowThreadProcessId(hwnd, &pid);
    GetClassNameW(hwnd, name, ARRAYSIZE(name));
    if (!wcscmp(name, L"CabinetWClass"))
    {
        GetWindowTextW(hwnd, title, ARRAYSIZE(title));
        if (wcsstr(title, L"FreezeFolder")) folder = hwnd;
        if (wcsstr(title, L"My Computer")) drives = hwnd;
        add(hwnd);
    }
    else if (pid == shell_pid)
    {
        if (!wcscmp(name, L"SHELLDLL_DefView")) desktop = hwnd;
        add(hwnd);
    }
    return TRUE;
}

static BOOL CALLBACK find_desktop_view(HWND hwnd, LPARAM unused)
{
    WCHAR name[64];
    DWORD pid;
    (void)unused;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != shell_pid) return TRUE;
    GetClassNameW(hwnd, name, ARRAYSIZE(name));
    if (wcscmp(name, L"SHELLDLL_DefView")) return TRUE;
    desktop = hwnd;
    return FALSE;
}

static DWORD WINAPI run_canary(void *unused)
{
    MSG msg;
    (void)unused;
    canary = CreateWindowW(L"STATIC", L"Probe canary", WS_OVERLAPPED, 0, 0, 10, 10,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(canary_ready);
    if (!canary) return 1;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

static void sample(const char *phase)
{
    unsigned int i;
    for (i = 0; i < count; ++i)
    {
        DWORD_PTR reply;
        DWORD error;
        ULONGLONG start = GetTickCount64();
        LRESULT ok;
        SetLastError(0);
        ok = SendMessageTimeoutW(windows[i].hwnd, WM_NULL, 0, 0, SMTO_BLOCK, 500, &reply);
        error = GetLastError();
        printf("%s %p %lu %ls [%ls] %s %llu ms error=%lu\n", phase,
               windows[i].hwnd, windows[i].pid, windows[i].name, windows[i].title,
               ok ? "reply" : "no-reply", GetTickCount64() - start, error);
        fflush(stdout);
    }
}

/* icon: the file the shortcut's picture is in, "folder" for a target that is a folder and known as one, or NULL */
static int make_link(const WCHAR *path, const WCHAR *target, const WCHAR *icon)
{
    IShellLinkW *link;
    IPersistFile *file;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return 1;
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link);
    if (SUCCEEDED(hr))
    {
        ITEMIDLIST *pidl;

        if (icon && !wcscmp(icon, L"folder"))
        {
            hr = SHParseDisplayName(target, NULL, &pidl, 0, NULL);
            if (SUCCEEDED(hr))
            {
                hr = IShellLinkW_SetIDList(link, pidl);
                CoTaskMemFree(pidl);
            }
        }
        else if (SUCCEEDED(hr = IShellLinkW_SetPath(link, target)) && icon) hr = IShellLinkW_SetIconLocation(link, icon, 0);
        if (SUCCEEDED(hr) && SUCCEEDED(hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
        {
            hr = IPersistFile_Save(file, path, TRUE);
            IPersistFile_Release(file);
        }
        IShellLinkW_Release(link);
    }
    CoUninitialize();
    if (FAILED(hr)) fprintf(stderr, "Cannot create shortcut: %#lx\n", hr);
    return FAILED(hr);
}

static BOOL wait_file(const WCHAR *path)
{
    unsigned int i;
    for (i = 0; i < 300; ++i)
    {
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static int make_menu_link(const WCHAR *kind, const WCHAR *target)
{
    WCHAR dir[MAX_PATH], link[MAX_PATH], blocked[MAX_PATH];
    int csidl = !wcscmp(kind, L"programs") ? CSIDL_PROGRAMS : CSIDL_RECENT;
    unsigned int i;

    if (FAILED(SHGetFolderPathW(NULL, csidl | CSIDL_FLAG_CREATE, NULL, 0, dir))) return 2;
    if (!wcscmp(kind, L"recent-quota"))
    {
        for (i = 0; i < 8; ++i)
        {
            if (swprintf(link, ARRAYSIZE(link), L"%ls\\FreezeRecent%u.lnk", dir, i) < 0 ||
                swprintf(blocked, ARRAYSIZE(blocked), L"%ls\\Recent%u", target, i) < 0 ||
                make_link(link, blocked, NULL)) return 2;
        }
        return 0;
    }
    if (swprintf(link, ARRAYSIZE(link), L"%ls\\FreezeMenu.lnk", dir) < 0) return 2;
    return make_link(link, target, NULL);
}

static HWND open_start_panel(HWND tray)
{
    HWND start = FindWindowExW(tray, NULL, L"Start", NULL), panel;
    unsigned int i;

    if (!start || !PostMessageW(start, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10)) ||
        !PostMessageW(start, WM_LBUTTONUP, 0, MAKELPARAM(10, 10))) return NULL;
    for (i = 0; i < 50; i++)
    {
        panel = FindWindowW(L"WineStartMenuWnd", NULL);
        if (panel && IsWindowVisible(panel)) return panel;
        Sleep(100);
    }
    return NULL;
}

static HWND find_shell_popup(void)
{
    HWND popup = NULL;

    while ((popup = FindWindowExW(NULL, popup, L"#32768", NULL)))
    {
        DWORD pid;
        GetWindowThreadProcessId(popup, &pid);
        if (pid == shell_pid && IsWindowVisible(popup)) break;
    }
    return popup;
}

struct find_dialog
{
    const WCHAR *title;
    DWORD pid;
    HWND hwnd;
};

static BOOL CALLBACK find_dialog(HWND hwnd, LPARAM arg)
{
    struct find_dialog *dialog = (void *)arg;
    WCHAR cls[16], title[64];
    DWORD pid;

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != dialog->pid || !IsWindowVisible(hwnd)) return TRUE;
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    if (wcscmp(cls, L"#32770") || wcscmp(title, dialog->title)) return TRUE;
    dialog->hwnd = hwnd;
    return FALSE;
}

static HWND wait_dialog(const WCHAR *title, DWORD pid)
{
    struct find_dialog dialog = {title, pid, NULL};
    unsigned int i;

    for (i = 0; i < 80 && !dialog.hwnd; i++)
    {
        EnumWindows(find_dialog, (LPARAM)&dialog);
        if (!dialog.hwnd) Sleep(50);
    }
    return dialog.hwnd;
}

static int check_delete_helper(const WCHAR *path)
{
    WCHAR app[MAX_PATH], command[2 * MAX_PATH];
    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION process;
    DWORD len, status = 0;
    HWND warning;
    BOOL ok;

    len = GetSystemDirectoryW(app, ARRAYSIZE(app));
    if (!len || len + ARRAYSIZE(L"\\explorer.exe") > ARRAYSIZE(app)) return 2;
    lstrcpyW(app + len, L"\\explorer.exe");
    if (swprintf(command, ARRAYSIZE(command), L"explorer.exe /wex-desktop-delete \"%ls\"", path) < 0) return 2;
    startup.cb = sizeof(startup);
    if (!CreateProcessW(app, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) return 2;
    CloseHandle(process.hThread);
    warning = wait_dialog(L"File name", process.dwProcessId);
    ok = warning && PostMessageW(warning, WM_COMMAND, IDOK, 0) &&
         WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0 &&
         GetExitCodeProcess(process.hProcess, &status) && status == 1;
    CloseHandle(process.hProcess);
    puts(ok ? "PASS helper displayed File name and rejected the deletion" : "FAIL helper did not reject with File name");
    return !ok;
}

static int check_modal_close(HWND tray, BOOL deleting)
{
    HWND modal = NULL;
    RECT rc;
    unsigned int i;

    if (deleting)
    {
        if (!GetClientRect(desktop, &rc)) return 2;
        /* Marquee from empty space across both fixture folders. */
        if (!PostMessageW(desktop, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rc.right - 2, rc.bottom - 50)) ||
            !PostMessageW(desktop, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 0)) ||
            !PostMessageW(desktop, WM_LBUTTONUP, 0, MAKELPARAM(0, 0)) ||
            !PostMessageW(desktop, WM_KEYDOWN, VK_DELETE, 0)) return 2;
        modal = wait_dialog(L"Confirm Folder Delete", shell_pid);
    }
    else
    {
        /* The first item occupies the upper-left cell of this fresh desktop. */
        if (!PostMessageW(desktop, WM_RBUTTONUP, 0, MAKELPARAM(40, 20))) return 2;
        for (i = 0; i < 80 && !(modal = find_shell_popup()); i++) Sleep(50);
    }
    if (!modal)
    {
        puts("FAIL no shell modal window before WM_CLOSE");
        return 2;
    }
    if (!SendMessageTimeoutW(desktop, WM_CLOSE, 0, 0, SMTO_BLOCK, 2000, NULL) || IsWindow(desktop))
    {
        puts("FAIL WM_CLOSE did not destroy the desktop view");
        return 2;
    }
    /* Let a surviving modal loop unwind; do not confirm a second operation. */
    if (IsWindow(modal)) PostMessageW(modal, deleting ? WM_COMMAND : WM_KEYDOWN, deleting ? IDYES : VK_ESCAPE, 0);
    Sleep(500);
    if ((deleting && wait_dialog(L"Confirm Folder Delete", shell_pid)) ||
        !SendMessageTimeoutW(tray, WM_NULL, 0, 0, SMTO_BLOCK, 500, NULL))
    {
        puts("FAIL a second delete prompt appeared or the tray stopped responding");
        return 2;
    }
    puts("DONE");
    return 0;
}

static int make_art_programs(unsigned int count)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH], target[MAX_PATH];
    unsigned int i;

    /* FREEZE_ART_TARGET: another program, for example one that is not there */
    if (!GetEnvironmentVariableW(L"FREEZE_ART_TARGET", target, ARRAYSIZE(target))) lstrcpyW(target, L"C:\\windows\\notepad.exe");
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, NULL, 0, dir))) return 2;
    for (i = 0; i < count; i++)
        if (swprintf(path, ARRAYSIZE(path), L"%ls\\ReviewArt%03u.lnk", dir, i) < 0 ||
            make_link(path, target, NULL)) return 2;
    return 0;
}

static int check_fresh_menu(HWND panel, LPARAM point, BOOL programs, BOOL art, const WCHAR *trigger)
{
    WCHAR path[MAX_PATH];
    const WCHAR *end = wcsrchr(trigger, L'\\');
    HWND popup = NULL;
    unsigned int i;

    if (art) { /* Already installed before logon. */ }
    else if (programs)
    {
        WCHAR dir[MAX_PATH];
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, NULL, 0, dir)) ||
            swprintf(path, ARRAYSIZE(path), L"%ls\\ReviewNewProgram.lnk", dir) < 0 ||
            make_link(path, L"C:\\windows\\notepad.exe", NULL)) return 2;
    }
    else
    {
        HANDLE file;
        if (!end || swprintf(path, ARRAYSIZE(path), L"%.*ls\\ReviewNewDocument.txt",
                             (int)(end - trigger), trigger) < 0) return 2;
        file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, 0, NULL);
        if (file == INVALID_HANDLE_VALUE) return 2;
        CloseHandle(file);
        SHAddToRecentDocs(SHARD_PATHW, path);
    }
    if (!PostMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, point)) return 2;
    for (i = 0; i < 50; i++)
    {
        if ((popup = find_shell_popup())) break;
        Sleep(100);
    }
    if (!popup)
    {
        puts("FAIL Start popup did not open");
        return 2;
    }
    Sleep(art ? 1200 : 200); /* allow paints and late icon updates */
    if (art)
    {
        /* close both, programs-late opens them again */
        for (i = 0; i < 50 && ((popup = find_shell_popup()) || IsWindowVisible(panel)); i++)
        {
            PostMessageW(popup ? popup : panel, WM_KEYDOWN, VK_ESCAPE, 0);
            Sleep(100);
        }
        if (i == 50)
        {
            puts("FAIL Start did not close");
            return 2;
        }
    }
    puts("DONE");
    return 0;
}

static int show_task_app(const WCHAR *trigger)
{
    WNDCLASSW cls = {0};
    HWND hwnd;
    MSG msg;

    cls.lpfnWndProc = DefWindowProcW;
    cls.lpszClassName = L"FreezeTaskClass";
    cls.hInstance = GetModuleHandleW(NULL);
    if (_setmode(_fileno(stdout), _O_BINARY) < 0 || !RegisterClassW(&cls)) return 2;
    puts("APP_READY");
    fflush(stdout);
    if (!wait_file(trigger)) return 2;
    hwnd = CreateWindowW(cls.lpszClassName, L"FreezeTask", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         500, 300, 240, 160, NULL, NULL, cls.hInstance, NULL);
    if (!hwnd) return 2;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

static int set_test_wallpaper(const WCHAR *path)
{
    BITMAPFILEHEADER file = {0};
    BITMAPINFOHEADER info = {0};
    DWORD written, pixels[16];
    HANDLE bmp;
    BOOL ok;
    unsigned int i;

    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + sizeof(pixels);
    info.biSize = sizeof(info);
    info.biWidth = info.biHeight = 4;
    info.biPlanes = 1;
    info.biBitCount = 32;
    for (i = 0; i < ARRAYSIZE(pixels); ++i) pixels[i] = 0x00ee2299;
    bmp = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (bmp == INVALID_HANDLE_VALUE) return 2;
    ok = WriteFile(bmp, &file, sizeof(file), &written, NULL) && written == sizeof(file) &&
         WriteFile(bmp, &info, sizeof(info), &written, NULL) && written == sizeof(info) &&
         WriteFile(bmp, pixels, sizeof(pixels), &written, NULL) && written == sizeof(pixels);
    CloseHandle(bmp);
    if (!ok) return 2;
    /* This is the disposable fixture's own Wine prefix. */
    return !SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void *)path, SPIF_UPDATEINIFILE);
}

static BOOL test_wallpaper_visible(void)
{
    HDC dc = GetDC(NULL);
    COLORREF pixel = GetPixel(dc, GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) / 2);
    ReleaseDC(NULL, dc);
    return pixel == RGB(0xee, 0x22, 0x99);
}

int wmain(int argc, WCHAR **argv)
{
    HANDLE thread;
    HWND tray, panel, toolbar = NULL;
    BOOL close_test, visual, menu, toolbar_test, task_test, wallpaper_test;
    BOOL open_test, delete_test, fresh_menu, programs_menu, art_menu;
    BOOL recent_quota;
    LPARAM menu_point = 0;
    unsigned int i;
    const WCHAR *label;

    if ((argc == 4 || argc == 5) && !wcscmp(argv[1], L"link")) return make_link(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
    if (argc == 4 && !wcscmp(argv[1], L"menu-link")) return make_menu_link(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"art-links")) return make_art_programs(150);
    if (argc == 2 && !wcscmp(argv[1], L"theme-links")) return make_art_programs(8);
    if (argc == 3 && !wcscmp(argv[1], L"apply-theme"))
    {
        HMODULE module = LoadLibraryW(L"themeui.dll");
        BOOL (__cdecl *apply)(const WCHAR *) = module ? (void *)GetProcAddress(module, "theme_apply_file") : NULL;
        return !apply || !apply(argv[2]);
    }
    if (argc == 3 && !wcscmp(argv[1], L"task-app")) return show_task_app(argv[2]);
    if (argc == 3 && !wcscmp(argv[1], L"set-wallpaper")) return set_test_wallpaper(argv[2]);
    if (argc == 3 && !wcscmp(argv[1], L"delete-helper")) return check_delete_helper(argv[2]);
    if (argc == 3 && !wcscmp(argv[1], L"open"))
    {
        HANDLE file = CreateFileW(argv[2], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (file == INVALID_HANDLE_VALUE)
        {
            fprintf(stderr, "CreateFileW failed: %lu\n", GetLastError());
            return 2;
        }
        CloseHandle(file);
        return 0;
    }
    if (argc != 4) return 2;
    if (_setmode(_fileno(stdout), _O_BINARY) < 0) return 2;
    close_test = !wcscmp(argv[1], L"close");
    visual = !wcscmp(argv[1], L"visual");
    art_menu = !wcscmp(argv[1], L"programs-art");
    fresh_menu = art_menu || !wcscmp(argv[1], L"programs-fresh") || !wcscmp(argv[1], L"recent-fresh");
    programs_menu = art_menu || !wcscmp(argv[1], L"programs") || !wcscmp(argv[1], L"programs-fresh");
    recent_quota = !wcscmp(argv[1], L"recent-quota");
    menu = programs_menu || fresh_menu || recent_quota || !wcscmp(argv[1], L"recent");
    toolbar_test = !wcscmp(argv[1], L"toolbar");
    task_test = !wcscmp(argv[1], L"task");
    wallpaper_test = !wcscmp(argv[1], L"wallpaper");
    open_test = !wcscmp(argv[1], L"shortcut-action") || !wcscmp(argv[1], L"shortcut-local");
    delete_test = !wcscmp(argv[1], L"delete-action") || !wcscmp(argv[1], L"delete-local");
    canary_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, run_canary, NULL, 0, NULL);
    if (!thread || WaitForSingleObject(canary_ready, 5000) || !canary) return 2;
    CloseHandle(thread);
    CloseHandle(canary_ready);

    for (i = 0; i < 120; ++i)
    {
        if ((tray = FindWindowW(L"Shell_TrayWnd", NULL)))
        {
            GetWindowThreadProcessId(tray, &shell_pid);
            count = 0;
            desktop = NULL;
            EnumWindows(collect, 0);
            if (!desktop) EnumChildWindows(GetShellWindow(), find_desktop_view, 0);
            if (desktop && (close_test || visual || menu || toolbar_test || task_test || wallpaper_test ||
                            open_test || delete_test ||
                            !wcscmp(argv[1], L"close-menu") || !wcscmp(argv[1], L"close-delete") ||
                            (folder && drives))) break;
        }
        Sleep(250);
    }
    if (i == 120)
    {
        fprintf(stderr, "Missing fixture: tray %p desktop %p folder %p drives %p\n", tray, desktop, folder, drives);
        return 2;
    }
    if (!wcscmp(argv[1], L"close-menu") || !wcscmp(argv[1], L"close-delete"))
    {
        puts("READY");
        fflush(stdout);
        if (!wait_file(argv[2])) return 2;
        return check_modal_close(tray, !wcscmp(argv[1], L"close-delete"));
    }
    if (!wcscmp(argv[1], L"healthy"))
    {
        puts("READY");
        fflush(stdout);
        if (!wait_file(argv[2]) || !open_start_panel(tray)) return 2;
        puts("START_VISIBLE");
        fflush(stdout);
        if (!wait_file(argv[3])) return 2;
        puts("DONE");
        return 0;
    }
    add(tray);
    add(desktop);
    add(canary);
    if (wallpaper_test && !test_wallpaper_visible())
    {
        puts("Missing fixture: custom wallpaper isn't visible");
        return 2;
    }
    if (toolbar_test || task_test)
    {
        toolbar = FindWindowExW(tray, NULL, task_test ? L"MSTaskListWClass" : L"WineTaskbarToolbar", NULL);
        if (!toolbar)
        {
            puts("Missing requested taskbar band");
            return 2;
        }
        add(toolbar);
    }
    if (menu)
    {
        RECT rc = {0};
        if (!(panel = open_start_panel(tray)) || !GetClientRect(panel, &rc) ||
            rc.right != 380 || rc.bottom != 440)
        {
            fprintf(stderr, "Missing default Start panel: %p size %ld x %ld\n", panel, rc.right, rc.bottom);
            return 2;
        }
        add(panel);
        menu_point = programs_menu ? MAKELPARAM(80, 383) : MAKELPARAM(270, 104);
        if (fresh_menu || recent_quota) Sleep(500); /* let the unused Start-open prefetch finish */
    }
    if (visual)
    {
        ULONGLONG start;
        puts("READY");
        fflush(stdout);
        if (!wait_file(argv[2])) return 2;
        start = GetTickCount64();
        if (!SendMessageTimeoutW(desktop, WM_KEYDOWN, VK_F5, 0, SMTO_BLOCK, 3000, NULL)) return 2;
        printf("refresh: F5 returned in %llu ms\n", GetTickCount64() - start);
        puts("DONE");
        return 0;
    }
    if (!wcscmp(argv[1], L"shortcut") || open_test || delete_test)
    {
        for (label = delete_test ? L"FreezeDelete" : L"FreezeShortcut"; *label; ++label)
            if (!SendMessageTimeoutW(desktop, WM_CHAR, *label, 0, SMTO_BLOCK, 500, NULL)) return 2;
    }
    sample("healthy");
    puts("READY");
    fflush(stdout);
    if (!wait_file(argv[2])) return 2;
    if (fresh_menu) return check_fresh_menu(panel, menu_point, programs_menu, art_menu, argv[2]);
    if (!wcscmp(argv[1], L"desktop") || close_test || wallpaper_test) PostMessageW(desktop, WM_KEYDOWN, VK_F5, 0);
    else if (!wcscmp(argv[1], L"shortcut") || open_test) PostMessageW(desktop, WM_KEYDOWN, VK_RETURN, 0);
    else if (delete_test) PostMessageW(desktop, WM_KEYDOWN, VK_DELETE, 0);
    else if (!wcscmp(argv[1], L"drive")) PostMessageW(drives, WM_COMMAND, BROWSER_DETAILS, 0);
    else if (!wcscmp(argv[1], L"folder")) PostMessageW(folder, WM_COMMAND, BROWSER_REFRESH, 0);
    else if (menu) PostMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, menu_point);
    else if (toolbar_test) PostMessageW(tray, WM_THEMECHANGED, 0, 0);
    else if (!task_test && wcscmp(argv[1], L"server")) return 2;
    if (!wait_file(argv[3])) return 2;
    if (close_test)
    {
        DWORD tid = GetWindowThreadProcessId(tray, NULL);
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, shell_pid);
        ULONGLONG start = GetTickCount64();
        if (!process || !SendMessageTimeoutW(desktop, WM_CLOSE, 0, 0, SMTO_BLOCK, 1000, NULL) ||
            IsWindow(desktop))
        {
            puts("FAIL desktop view did not close while gate held");
            return 2;
        }
        printf("view closed in %llu ms\n", GetTickCount64() - start);
        fflush(stdout);
        if (!SendMessageTimeoutW(tray, WM_NULL, 0, 0, SMTO_BLOCK, 500, NULL))
        {
            puts("FAIL tray stopped answering when the view closed");
            return 2;
        }
        start = GetTickCount64();
        if (!PostThreadMessageW(tid, WM_QUIT, 0, 0) || WaitForSingleObject(process, 5000) != WAIT_OBJECT_0)
        {
            puts("FAIL shell did not exit while gate held");
            return 2;
        }
        CloseHandle(process);
        printf("shell exited in %llu ms\n", GetTickCount64() - start);
        puts("DONE");
        return 0;
    }
    sample("armed");
    if (wallpaper_test) printf("armed test wallpaper %s\n", test_wallpaper_visible() ? "still visible" : "not visible");
    if (menu)
    {
        HWND popup = find_shell_popup();
        printf("armed Start popup %s\n", popup ? "visible" : "not visible");
        if (recent_quota)
        {
            if (!popup || !PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0)) return 2;
            for (i = 0; i < 50 && find_shell_popup(); ++i) Sleep(20);
            if (i == 50 || !SendMessageTimeoutW(desktop, WM_KEYDOWN, VK_F5, 0, SMTO_BLOCK, 1000, NULL))
            {
                puts("FAIL could not dismiss Recent and refresh Desktop");
                return 2;
            }
        }
    }
    if (open_test || delete_test)
    {
        const WCHAR *end = wcsrchr(argv[2], L'\\');
        WCHAR released[MAX_PATH];
        if (!end || swprintf(released, ARRAYSIZE(released), L"%.*ls\\released",
                             (int)(end - argv[2]), argv[2]) < 0) return 2;
        puts("SAMPLED");
        fflush(stdout);
        if (!wait_file(released)) return 2;
        if (open_test)
        {
            if (!wait_target()) { puts("FAIL shortcut did not open its target"); return 2; }
            puts("Shortcut target opened");
        }
        else if (!wait_delete_confirmation())
        {
            puts("FAIL no confirmation for the selected test folder");
            return 2;
        }
    }
    puts("DONE");
    return 0;
}
