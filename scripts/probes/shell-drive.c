/*
 * shell-drive: keys, mouse, pictures and frame sequences from a script, to look at a desktop shell on a lab machine
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* LAB MACHINES ONLY: it injects input and reads the whole screen.
 * Usage: shell-drive.exe DIR SCRIPT   (pictures, films and drive.log go to DIR). One command a line:
 *   key K[+K...]     press and release together (win, ctrl, alt, shift, tab, esc, enter, space, up, down, left, right,
 *                    home, end, del, f1..f12, a..z, 0..9)
 *   down K / up K    one key
 *   move X Y         the pointer, negative numbers count from the right or bottom edge
 *   glide X Y MS     the pointer in steps over MS milliseconds
 *   click / rclick / ldown / lup
 *   sleep MS
 *   shot NAME        the whole screen as NAME.bmp
 *   film NAME MS X Y W H COMMAND...   frames of a rectangle for MS milliseconds, COMMAND runs 100 ms after the start;
 *                    NAME.film is: int32 w, h, count; count doubles (ms, 0 at COMMAND); count pictures of BGRA
 *   run COMMANDLINE  start a program
 *   text WORDS       type unicode text
 *   windows          log the visible top-level windows
 *   taskwin N        open N test windows of this program, of different colours
 *   progress N STATE VALUE, flash N, close N, cloak N   for test window N
 *   ext 1            from now on SHOT writes NAME.req and FILM NAME.freq and wait until somebody took the picture
 * Build: see visual-audit-probe.c; -ldwmapi -lole32 -lshell32 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdarg.h>

static const WCHAR *dir;
static FILE *logfile;
static LARGE_INTEGER freq;
static HWND tests[16];
static BOOL ext;
static ITaskbarList3 *taskbar;

static void run_line(WCHAR *line);

static void log_line(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vfprintf(logfile, fmt, args);
    va_end(args);
    fputc('\n', logfile);
    fflush(logfile);
}

static double now_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / freq.QuadPart;
}

static void pump(int ms)
{
    double end = now_ms() + ms;
    MSG msg;
    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 5, QS_ALLINPUT);
    } while (now_ms() < end);
}

static WORD key_code(const WCHAR *k)
{
    static const struct { const WCHAR *name; WORD vk; } keys[] =
        {{ L"win", VK_LWIN }, { L"ctrl", VK_LCONTROL }, { L"alt", VK_LMENU }, { L"shift", VK_LSHIFT }, { L"tab", VK_TAB }, { L"esc", VK_ESCAPE },
         { L"enter", VK_RETURN }, { L"space", VK_SPACE }, { L"up", VK_UP }, { L"down", VK_DOWN }, { L"left", VK_LEFT }, { L"right", VK_RIGHT },
         { L"home", VK_HOME }, { L"end", VK_END }, { L"del", VK_DELETE }, { L"comma", VK_OEM_COMMA }};
    int i;
    for (i = 0; i < ARRAYSIZE(keys); i++) if (!_wcsicmp(k, keys[i].name)) return keys[i].vk;
    if ((k[0] == 'f' || k[0] == 'F') && k[1]) return VK_F1 + _wtoi(k + 1) - 1;
    return towupper(k[0]);
}

static void key(WORD vk, BOOL up)
{
    INPUT in = { INPUT_KEYBOARD };
    in.ki.wVk = vk;
    in.ki.wScan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    if (vk == VK_LWIN || (vk >= VK_END && vk <= VK_DOWN) || vk == VK_HOME || vk == VK_DELETE) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &in, sizeof(in));
}

static void chord(WCHAR *text)
{
    WORD held[8];
    int n = 0;
    WCHAR *k;
    for (k = wcstok(text, L"+"); k && n < 8; k = wcstok(NULL, L"+")) { held[n] = key_code(k); key(held[n++], FALSE); Sleep(30); }
    while (n) { key(held[--n], TRUE); Sleep(20); }
}

static void place(int x, int y)
{
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    INPUT in = { INPUT_MOUSE };
    if (x < 0) x += sw;
    if (y < 0) y += sh;
    in.mi.dx = (x * 65536 + 32768) / sw;
    in.mi.dy = (y * 65536 + 32768) / sh;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    SendInput(1, &in, sizeof(in));
}

static BOOL write_file(const WCHAR *name, const WCHAR *suffix, const void *head, DWORD hsize, const void *data, size_t size)
{
    WCHAR path[MAX_PATH];
    HANDLE f;
    DWORD n;
    swprintf(path, MAX_PATH, L"%ls\\%ls%ls", dir, name, suffix);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    if (hsize) WriteFile(f, head, hsize, &n, NULL);
    while (size)
    {
        DWORD part = size > 0x4000000 ? 0x4000000 : (DWORD)size;
        if (!WriteFile(f, data, part, &n, NULL)) break;
        data = (const char *)data + part;
        size -= part;
    }
    CloseHandle(f);
    return TRUE;
}

static void shot(const WCHAR *name)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    if (ext)
    {
        WCHAR path[MAX_PATH];
        int i;
        write_file(name, L".req", NULL, 0, NULL, 0);
        swprintf(path, MAX_PATH, L"%ls\\%ls.req", dir, name);
        for (i = 0; i < 400 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; i++) pump(50);
    }
    else
    {
        BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB }};
        HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
        void *bits;
        HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        struct { WORD pad; BITMAPFILEHEADER fh; BITMAPINFOHEADER ih; } __attribute__((packed)) head;
        SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, w, h, screen, 0, 0, SRCCOPY);
        GdiFlush();
        memset(&head, 0, sizeof(head));
        head.fh.bfType = 0x4d42;
        head.fh.bfOffBits = sizeof(head.fh) + sizeof(head.ih);
        head.fh.bfSize = head.fh.bfOffBits + w * h * 4;
        head.ih = bi.bmiHeader;
        write_file(name, L".bmp", &head.fh, head.fh.bfOffBits, bits, (size_t)w * h * 4);
        ReleaseDC(NULL, screen);
        DeleteDC(mem);
        DeleteObject(bmp);
    }
    log_line("SHOT %ls", name);
}

struct film { int x, y, w, h, max, count; double *t; char *bits; volatile LONG stop; };

static DWORD WINAPI film_thread(void *arg)
{
    struct film *f = arg;
    BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), f->w, -f->h, 1, 32, BI_RGB }};
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    void *bits;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    size_t size = (size_t)f->w * f->h * 4;
    SelectObject(mem, bmp);
    while (f->count < f->max && !f->stop)
    {
        BitBlt(mem, 0, 0, f->w, f->h, screen, f->x, f->y, SRCCOPY);
        GdiFlush();
        f->t[f->count] = now_ms();
        memcpy(f->bits + size * f->count, bits, size);
        f->count++;
        DwmFlush();
    }
    ReleaseDC(NULL, screen);
    DeleteDC(mem);
    DeleteObject(bmp);
    return 0;
}

static void film(WCHAR *args)
{
    WCHAR name[64], cmd[512] = L"";
    struct film f = { 0 };
    int ms, n = 0, i;
    double t0;
    HANDLE thread;
    struct { int w, h, count; } head;
    char *all;
    size_t size;
    if (swscanf(args, L"%63ls %d %d %d %d %d%n", name, &ms, &f.x, &f.y, &f.w, &f.h, &n) < 6) return;
    while (args[n] == ' ') n++;
    wcscpy(cmd, args + n);
    if (f.x < 0) f.x += GetSystemMetrics(SM_CXSCREEN);
    if (f.y < 0) f.y += GetSystemMetrics(SM_CYSCREEN);
    if (!f.w) f.w = GetSystemMetrics(SM_CXSCREEN);
    if (!f.h) f.h = GetSystemMetrics(SM_CYSCREEN);
    if (ext)      /* another program (xfilm) reads the composed screen; the log gives the time of the command */
    {
        char req[128];
        FILETIME ft;
        ULARGE_INTEGER u;
        WCHAR path[MAX_PATH];
        sprintf(req, "%d %d %d %d %d", ms + 400, f.x, f.y, f.w, f.h);
        write_file(name, L".freq", NULL, 0, req, strlen(req));
        pump(400);
        GetSystemTimeAsFileTime(&ft);
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        log_line("T0 %ls %.1f", name, u.QuadPart / 10000.0 - 11644473600000.0);
        if (cmd[0]) run_line(cmd);
        pump(ms);
        swprintf(path, MAX_PATH, L"%ls\\%ls.freq", dir, name);
        for (i = 0; i < 200 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; i++) pump(50);
        return;
    }
    f.max = ms / 12 + 20;
    size = (size_t)f.w * f.h * 4;
    f.t = calloc(f.max, sizeof(double));
    f.bits = VirtualAlloc(NULL, size * f.max, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!f.bits) { log_line("FILM %ls: no memory", name); return; }
    memset(f.bits, 1, size * f.max);
    thread = CreateThread(NULL, 0, film_thread, &f, 0, NULL);
    pump(100);
    t0 = now_ms();
    if (cmd[0]) run_line(cmd);
    pump(ms);
    f.stop = 1;
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    for (i = 0; i < f.count; i++) f.t[i] -= t0;
    head.w = f.w; head.h = f.h; head.count = f.count;
    all = malloc(sizeof(head) + f.count * sizeof(double));
    memcpy(all, &head, sizeof(head));
    memcpy(all + sizeof(head), f.t, f.count * sizeof(double));
    write_file(name, L".film", all, sizeof(head) + f.count * sizeof(double), f.bits, size * f.count);
    log_line("FILM %ls %dx%d %d frames from %.0f to %.0f ms", name, f.w, f.h, f.count, f.t[0], f.t[f.count - 1]);
    free(all);
    free(f.t);
    VirtualFree(f.bits, 0, MEM_RELEASE);
}

static LRESULT CALLBACK test_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND)
    {
        static const COLORREF colors[] = { RGB(210, 60, 60), RGB(60, 160, 60), RGB(60, 90, 210), RGB(210, 180, 40), RGB(150, 60, 170), RGB(40, 170, 180) };
        HBRUSH br = CreateSolidBrush(colors[GetWindowLongPtrW(hwnd, GWLP_USERDATA) % 6]);
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, br);
        DeleteObject(br);
        return 1;
    }
    if (msg == WM_CLOSE) { DestroyWindow(hwnd); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* The windows have a thread of their own: dragging one runs a modal loop, and the script must go on meanwhile */
static DWORD WINAPI window_thread(void *arg)
{
    int i, n = (int)(INT_PTR)arg;
    MSG msg;
    for (i = 0; i < n && i < 16; i++)
    {
        WCHAR title[32];
        HWND hwnd;
        swprintf(title, 32, L"Test window %d", i + 1);
        hwnd = CreateWindowExW(0, L"WexShellDrive", title, WS_OVERLAPPEDWINDOW, 120 + i * 60, 80 + i * 50, 480, 320, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, i);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        tests[i] = hwnd;
    }
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

static void test_windows(int n)
{
    CloseHandle(CreateThread(NULL, 0, window_thread, (void *)(INT_PTR)n, 0, NULL));
    while (!tests[min(n, 16) - 1]) pump(20);
    pump(300);
}

static BOOL CALLBACK list_window(HWND h, LPARAM lp)
{
    WCHAR cls[80], text[80];
    RECT r, e = { 0 };
    DWORD cloaked = 0, dark = 0;
    if (!IsWindowVisible(h)) return TRUE;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, 4);
    if (cloaked) return TRUE;
    DwmGetWindowAttribute(h, 20, &dark, 4);
    DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &e, sizeof(e));
    GetClassNameW(h, cls, 80);
    GetWindowTextW(h, text, 80);
    GetWindowRect(h, &r);
    log_line("  WINDOW %ls \"%ls\" %ld,%ld,%ld,%ld visible %ld,%ld,%ld,%ld style %08lx ex %08lx", cls, text, r.left, r.top, r.right, r.bottom,
             e.left, e.top, e.right, e.bottom, GetWindowLongW(h, GWL_STYLE), GetWindowLongW(h, GWL_EXSTYLE));
    return TRUE;
}

static void run_line(WCHAR *line)
{
    WCHAR verb[32], *arg;
    int n = 0, a = 0, b = 0, c = 0;
    if (swscanf(line, L"%31ls%n", verb, &n) < 1 || verb[0] == '#') return;
    arg = line + n;
    while (*arg == ' ') arg++;
    if (!wcscmp(verb, L"key")) chord(arg);
    else if (!wcscmp(verb, L"down")) key(key_code(arg), FALSE);
    else if (!wcscmp(verb, L"up")) key(key_code(arg), TRUE);
    else if (!wcscmp(verb, L"move")) { swscanf(arg, L"%d %d", &a, &b); place(a, b); }
    else if (!wcscmp(verb, L"glide"))
    {
        POINT p;
        int i;
        swscanf(arg, L"%d %d %d", &a, &b, &c);
        if (a < 0) a += GetSystemMetrics(SM_CXSCREEN);
        if (b < 0) b += GetSystemMetrics(SM_CYSCREEN);
        GetCursorPos(&p);
        for (i = 1; i <= c / 15; i++) { place(p.x + (a - p.x) * i / (c / 15), p.y + (b - p.y) * i / (c / 15)); pump(15); }
    }
    else if (!wcscmp(verb, L"click")) { mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); Sleep(40); mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0); }
    else if (!wcscmp(verb, L"rclick")) { mouse_event(MOUSEEVENTF_RIGHTDOWN, 0, 0, 0, 0); Sleep(40); mouse_event(MOUSEEVENTF_RIGHTUP, 0, 0, 0, 0); }
    else if (!wcscmp(verb, L"ldown")) mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    else if (!wcscmp(verb, L"lup")) mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    else if (!wcscmp(verb, L"sleep")) pump(_wtoi(arg));
    else if (!wcscmp(verb, L"shot")) shot(arg);
    else if (!wcscmp(verb, L"film")) film(arg);
    else if (!wcscmp(verb, L"windows")) { log_line("WINDOWS"); EnumWindows(list_window, 0); }
    else if (!wcscmp(verb, L"taskwin")) test_windows(_wtoi(arg));
    else if (!wcscmp(verb, L"ext")) ext = _wtoi(arg);
    else if (!wcscmp(verb, L"run"))
    {
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        if (CreateProcessW(NULL, arg, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
        else log_line("run failed: %lu", GetLastError());
    }
    else if (!wcscmp(verb, L"text"))
    {
        for (; *arg; arg++)
        {
            INPUT in[2] = {{ INPUT_KEYBOARD }, { INPUT_KEYBOARD }};
            in[0].ki.wScan = in[1].ki.wScan = *arg;
            in[0].ki.dwFlags = KEYEVENTF_UNICODE;
            in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
            Sleep(30);
        }
    }
    else if (!wcscmp(verb, L"flash")) { FLASHWINFO fi = { sizeof(fi), tests[_wtoi(arg)], FLASHW_TRAY | FLASHW_TIMERNOFG, 5, 0 }; FlashWindowEx(&fi); }
    else if (!wcscmp(verb, L"close")) SendMessageW(tests[_wtoi(arg)], WM_CLOSE, 0, 0);
    else if (!wcscmp(verb, L"front")) SetForegroundWindow(tests[_wtoi(arg)]);
    else if (!wcscmp(verb, L"minimize")) ShowWindow(tests[_wtoi(arg)], SW_MINIMIZE);
    else if (!wcscmp(verb, L"restore")) ShowWindow(tests[_wtoi(arg)], SW_RESTORE);
    else if (!wcscmp(verb, L"maximize")) ShowWindow(tests[_wtoi(arg)], SW_MAXIMIZE);
    else if (!wcscmp(verb, L"progress"))
    {
        if (!taskbar) CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&taskbar);
        swscanf(arg, L"%d %d %d", &a, &b, &c);
        if (taskbar) { ITaskbarList3_SetProgressState(taskbar, tests[a], b); ITaskbarList3_SetProgressValue(taskbar, tests[a], c, 100); }
        log_line("progress: %p", taskbar);
    }
    else if (!wcscmp(verb, L"badge"))
    {
        if (!taskbar) CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&taskbar);
        if (taskbar) log_line("badge %08lx", (long)ITaskbarList3_SetOverlayIcon(taskbar, tests[_wtoi(arg)], LoadIconW(NULL, (WCHAR *)IDI_ERROR), L"badge"));
    }
    else log_line("unknown command %ls", verb);
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR path[MAX_PATH], line[1024];
    WNDCLASSW wc = { 0 };
    FILE *script;
    if (argc < 3) return 2;
    dir = argv[1];
    QueryPerformanceFrequency(&freq);
    swprintf(path, MAX_PATH, L"%ls\\drive.log", dir);
    if (!(logfile = _wfopen(path, L"a"))) return 3;
    if (!(script = _wfopen(argv[2], L"r"))) { log_line("no script"); return 4; }
    CoInitialize(NULL);
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = test_proc;
    wc.lpszClassName = L"WexShellDrive";
    wc.hCursor = LoadCursorW(NULL, (WCHAR *)IDC_ARROW);
    wc.hIcon = LoadIconW(NULL, (WCHAR *)IDI_APPLICATION);
    RegisterClassW(&wc);
    log_line("DRIVE %ls screen %dx%d dpi %u", argv[2], GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), GetDpiForSystem());
    while (fgetws(line, 1024, script))
    {
        line[wcscspn(line, L"\r\n")] = 0;
        run_line(line);
    }
    log_line("END");
    return 0;
}
