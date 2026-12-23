/*
 * visual-audit-probe: the same test windows on Windows 10, Windows 11 and WineExplorer, as pictures and numbers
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

/* Usage: visual-audit-probe.exe [options] SCENE-PREFIX...   ("all": every scene; "list": print the names)
 *   -out DIR     where the pictures (NAME-w.bmp over white, NAME-b.bmp over black) and probe.log go (default .)
 *   -ext         do not read the screen: write DIR\NAME.req and wait until somebody took the picture and deleted it
 *                (a composited X11 or Wayland session, where a program cannot read the composed screen)
 *   -host        for a computer somebody works on: nothing is shown before the user has been idle for 60 s, a scene is
 *                dropped at once when the user comes back, a picture is only taken when no window of another program is
 *                over the backdrop (checked before and after), no input is injected, nothing is activated (the active
 *                look comes from WM_NCACTIVATE), nothing leaves the backdrop
 *   -input       scenes that move the mouse and press buttons are allowed (lab machines only)
 *   -pos X Y, -size W H   the backdrop (default 60 60, 760 520)
 *   -win W H     the size of the f-... windows, with their invisible borders (default 400 240)
 *   -settle MS   wait before a picture (default 700)
 * Every window belongs to an opaque, topmost backdrop of this program, and every picture is cropped to that backdrop.
 * Windows gives a program marked for a version before 6.0 other frames (-Wl,--major-subsystem-version=5,--minor-subsystem-version=2):
 * x-metrics logs the program's own version. The program changes no setting. Two pictures over white and black give each pixel's colour and opacity.
 * Build: x86_64-w64-mingw32-windres visual-audit-probe.rc -O coff -o r.o
 *        x86_64-w64-mingw32-gcc -municode -O2 -o visual-audit-probe.exe visual-audit-probe.c r.o -lgdi32 -luser32
 *        -lcomctl32 -luxtheme -ldwmapi -lole32 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdarg.h>

static HINSTANCE inst;
static HWND backdrop, win, extra;
static int frame_w = 400, frame_h = 240;
static COLORREF back_color = RGB(255, 255, 255);
static COLORREF client_color = RGB(255, 255, 255);
static const WCHAR *out_dir = L".";
static BOOL opt_ext, opt_host, opt_input, opt_aborted;
static int bx = 60, by = 60, bw = 760, bh = 520, settle = 700;
static FILE *logfile;
static BOOL zero_nc;               /* WM_NCCALCSIZE leaves no frame */
static LARGE_INTEGER freq;
static WCHAR press_name[80];

static DWORD WINAPI press_thread(void *);
static void CALLBACK end_menu_timer(HWND, UINT, UINT_PTR, DWORD);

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

static DWORD idle_ms(void)
{
    LASTINPUTINFO info = { sizeof(info) };
    GetLastInputInfo(&info);
    return GetTickCount() - info.dwTime;
}

static void pump(int ms)
{
    double end = now_ms() + ms;
    MSG msg;
    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (opt_host && idle_ms() < 1000) opt_aborted = TRUE;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    } while (now_ms() < end && !(opt_host && opt_aborted));
}

/* A window of another program over the backdrop: the picture would show it */
static BOOL foreign_over_backdrop(void)
{
    RECT b, r, x;
    HWND h;
    GetWindowRect(backdrop, &b);
    for (h = GetTopWindow(NULL); h && h != backdrop; h = GetWindow(h, GW_HWNDNEXT))
    {
        DWORD pid, cloaked = 0;
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) continue;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) continue;
        if (GetWindowRect(h, &r) && IntersectRect(&x, &b, &r)) return TRUE;
    }
    return h != backdrop;
}

static BOOL save_bmp(const WCHAR *name, const void *bits, int w, int h)
{
    BITMAPFILEHEADER fh = { 0x4d42 };
    BITMAPINFOHEADER ih = { sizeof(ih), w, -h, 1, 32, BI_RGB };
    WCHAR path[MAX_PATH];
    HANDLE f;
    DWORD n;
    swprintf(path, MAX_PATH, L"%ls\\%ls.bmp", out_dir, name);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + w * h * 4;
    WriteFile(f, &fh, sizeof(fh), &n, NULL);
    WriteFile(f, &ih, sizeof(ih), &n, NULL);
    WriteFile(f, bits, w * h * 4, &n, NULL);
    CloseHandle(f);
    return TRUE;
}

static BOOL shot(const WCHAR *name)
{
    if (opt_ext)
    {
        WCHAR path[MAX_PATH];
        HANDLE f;
        int i;
        swprintf(path, MAX_PATH, L"%ls\\%ls.req", out_dir, name);
        f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        CloseHandle(f);
        for (i = 0; i < 300 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; i++) pump(50);
        return i < 300;
    }
    else
    {
        BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB }};
        HDC screen, mem;
        HBITMAP bmp;
        void *bits;
        BOOL ok = FALSE;
        if (opt_host && (opt_aborted || foreign_over_backdrop())) { log_line("  %ls: no picture (foreign window or user back)", name); return FALSE; }
        screen = GetDC(NULL);
        mem = CreateCompatibleDC(screen);
        bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, bw, bh, screen, bx, by, SRCCOPY);
        GdiFlush();
        if (!opt_host || !(opt_aborted || foreign_over_backdrop())) ok = save_bmp(name, bits, bw, bh);
        else log_line("  %ls: picture dropped (foreign window or user back)", name);
        ReleaseDC(NULL, screen);
        DeleteDC(mem);
        DeleteObject(bmp);
        return ok;
    }
}

static LRESULT CALLBACK backdrop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND)
    {
        HBRUSH br = CreateSolidBrush(back_color);
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, br);
        DeleteObject(br);
        return 1;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK test_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT res;
    if (zero_nc && DwmDefWindowProc(hwnd, msg, wp, lp, &res)) return res;
    switch (msg)
    {
    case WM_NCCALCSIZE:
        if (zero_nc && wp) return 0;
        break;
    case WM_ERASEBKGND:
    {
        HBRUSH br = CreateSolidBrush(client_color);
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, br);
        DeleteObject(br);
        return 1;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void set_back(COLORREF c)
{
    back_color = c;
    RedrawWindow(backdrop, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
}

static HWND make_window(DWORD style, DWORD ex, int x, int y, int w, int h, BOOL owned)
{
    HWND hwnd = CreateWindowExW(ex | WS_EX_TOPMOST, L"WexVisualProbe", L"Visual probe", style, bx + x, by + y, w, h,
                                owned ? backdrop : NULL, NULL, inst, NULL);
    return hwnd;
}

static void show_window(HWND hwnd, BOOL active)
{
    if (opt_host || !active) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    else
    {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
    }
    if (opt_host) SendMessageW(hwnd, WM_NCACTIVATE, active, 0);
    else if (!active && GetForegroundWindow() == hwnd) SetForegroundWindow(backdrop);
    UpdateWindow(hwnd);
}

static void log_window(const WCHAR *name, HWND hwnd)
{
    RECT wr, cr, eb = { 0 }, cb = { 0 };
    POINT pt = { 0, 0 };
    HRESULT h1, h2;
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    ClientToScreen(hwnd, &pt);
    OffsetRect(&cr, pt.x, pt.y);
    h1 = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &eb, sizeof(eb));
    h2 = DwmGetWindowAttribute(hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &cb, sizeof(cb));
    OffsetRect(&wr, -bx, -by); OffsetRect(&cr, -bx, -by); OffsetRect(&eb, -bx, -by);
    log_line("WIN %ls win=%ld,%ld,%ld,%ld client=%ld,%ld,%ld,%ld efb=%08lx:%ld,%ld,%ld,%ld btn=%08lx:%ld,%ld,%ld,%ld fg=%d dpi=%u",
             name, wr.left, wr.top, wr.right, wr.bottom, cr.left, cr.top, cr.right, cr.bottom,
             (unsigned long)h1, eb.left, eb.top, eb.right, eb.bottom, (unsigned long)h2, cb.left, cb.top, cb.right, cb.bottom,
             GetForegroundWindow() == hwnd, GetDpiForWindow(hwnd));
}

/* both pictures of what stands on the backdrop now */
static void pair(const WCHAR *name)
{
    WCHAR n[128];
    pump(settle);
    log_window(name, win);
    swprintf(n, 128, L"%ls-w", name);
    shot(n);
    set_back(RGB(0, 0, 0));
    pump(settle / 2);
    swprintf(n, 128, L"%ls-b", name);
    shot(n);
    set_back(RGB(255, 255, 255));
}

static void done_window(void)
{
    if (extra) DestroyWindow(extra);
    if (win) DestroyWindow(win);
    extra = win = NULL;
    zero_nc = FALSE;
    client_color = RGB(255, 255, 255);
    pump(300);
}

/* ---- frames ---- */

struct frame_scene
{
    const WCHAR *name;
    DWORD style, ex;
    int kind;      /* 1 custom frame, 2 close disabled, 3 menu bar, 4 maximized */
};

#define OV WS_OVERLAPPEDWINDOW

static const struct frame_scene frames[] =
{
    { L"f-overlapped", OV, 0 },
    { L"f-dialog", WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, WS_EX_DLGMODALFRAME },
    { L"f-nosysmenu", WS_POPUP | WS_CAPTION, 0 },
    { L"f-tool", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, WS_EX_TOOLWINDOW },
    { L"f-fixed", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0 },
    { L"f-popupwindow", WS_POPUPWINDOW, 0 },
    { L"f-popup", WS_POPUP, 0 },
    { L"f-popupthick", WS_POPUP | WS_THICKFRAME, 0 },
    { L"f-custom", OV, 0, 1 },
    { L"f-nomax", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX, 0 },
    { L"f-nomin", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX, 0 },
    { L"f-noclose", OV, 0, 2 },
    { L"f-help", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, WS_EX_CONTEXTHELP },
    { L"f-menu", OV, 0, 3 },
    { L"f-scroll", OV | WS_VSCROLL | WS_HSCROLL, 0 },
    { L"f-clientedge", OV, WS_EX_CLIENTEDGE },
    { L"f-rtl", OV, WS_EX_LAYOUTRTL },
};

static BOOL wanted(const WCHAR *name, int argc, WCHAR **argv);
static BOOL host_wait(void);

static HMENU test_menu(BOOL bar)
{
    HMENU menu = CreatePopupMenu(), sub = CreatePopupMenu(), top;
    AppendMenuW(sub, MF_STRING, 20, L"Sub item");
    AppendMenuW(menu, MF_STRING, 1, L"&Normal item\tCtrl+N");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 2, L"&Disabled item");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | MF_CHECKED, 3, L"&Checked item");
    AppendMenuW(menu, MF_STRING, 4, L"&Radio item");
    CheckMenuRadioItem(menu, 4, 4, 4, MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, L"&Submenu");
    AppendMenuW(menu, MF_STRING, 5, L"&Last item");
    if (!bar) return menu;
    top = CreateMenu();
    AppendMenuW(top, MF_POPUP, (UINT_PTR)menu, L"&File");
    AppendMenuW(top, MF_STRING, 30, L"&Edit");
    AppendMenuW(top, MF_STRING | MF_GRAYED, 31, L"&View");
    return top;
}

/* metrics and rectangles without a visible window: they depend on the subsystem version of this program (below 6.0 or not) */
static void run_metrics(int argc, WCHAR **argv)
{
    static const struct { const char *name; DWORD style, ex; } s[] =
        {{ "overlapped", OV, 0 }, { "fixed", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0 }, { "dialog", WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, WS_EX_DLGMODALFRAME },
         { "tool", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, WS_EX_TOOLWINDOW }, { "popupthick", WS_POPUP | WS_THICKFRAME, 0 }, { "popupwindow", WS_POPUPWINDOW, 0 }};
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((char *)GetModuleHandleW(NULL) + ((IMAGE_DOS_HEADER *)GetModuleHandleW(NULL))->e_lfanew);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    int i, max;

    if (!wanted(L"x-metrics", argc, argv)) return;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    log_line("METRICS subsystem %u.%02u frame %d,%d padded %d dlgframe %d,%d border %d,%d caption %d smcaption %d min %d,%d size %d,%d maximized %d,%d full %d,%d; ncm border %d padded %d caption %d",
             nt->OptionalHeader.MajorSubsystemVersion, nt->OptionalHeader.MinorSubsystemVersion, GetSystemMetrics(SM_CXFRAME), GetSystemMetrics(SM_CYFRAME),
             GetSystemMetrics(SM_CXPADDEDBORDER), GetSystemMetrics(SM_CXDLGFRAME), GetSystemMetrics(SM_CYDLGFRAME), GetSystemMetrics(SM_CXBORDER), GetSystemMetrics(SM_CYBORDER),
             GetSystemMetrics(SM_CYCAPTION), GetSystemMetrics(SM_CYSMCAPTION), GetSystemMetrics(SM_CXMIN), GetSystemMetrics(SM_CYMIN), GetSystemMetrics(SM_CXSIZE), GetSystemMetrics(SM_CYSIZE),
             GetSystemMetrics(SM_CXMAXIMIZED), GetSystemMetrics(SM_CYMAXIMIZED), GetSystemMetrics(SM_CXFULLSCREEN), GetSystemMetrics(SM_CYFULLSCREEN), ncm.iBorderWidth, ncm.iPaddedBorderWidth, ncm.iCaptionHeight);
    for (i = 0; i < ARRAYSIZE(s); i++)
        for (max = 0; max < 2; max++)
        {
            RECT w, c, a = { 0, 0, 0, 0 };
            HWND hwnd;

            if (max && !(s[i].style & WS_THICKFRAME) && i) continue;
            hwnd = CreateWindowExW(s[i].ex | WS_EX_NOACTIVATE, L"WexVisualProbe", L"metrics", s[i].style | (max ? WS_MAXIMIZE : 0), 180, 130, 400, 200, NULL, NULL, inst, NULL);
            GetWindowRect(hwnd, &w); GetClientRect(hwnd, &c); MapWindowPoints(hwnd, NULL, (POINT *)&c, 2);
            AdjustWindowRectEx(&a, s[i].style, FALSE, s[i].ex);
            log_line("HIDDEN %s%s win=%ld,%ld,%ld,%ld client=%ld,%ld,%ld,%ld frame l%ld t%ld r%ld b%ld adjust %ld,%ld,%ld,%ld", s[i].name, max ? " maximized" : "", w.left, w.top, w.right, w.bottom,
                     c.left, c.top, c.right, c.bottom, c.left - w.left, c.top - w.top, w.right - c.right, w.bottom - c.bottom, a.left, a.top, a.right, a.bottom);
            DestroyWindow(hwnd);
        }
}

static void run_frames(int argc, WCHAR **argv)
{
    int i, active;
    for (i = 0; i < ARRAYSIZE(frames); i++)
        for (active = 1; active >= 0; active--)
        {
            const struct frame_scene *f = &frames[i];
            WCHAR name[128];
            swprintf(name, 128, L"%ls%ls", f->name, active ? L"" : L"-inactive");
            if (!wanted(name, argc, argv) || !host_wait()) continue;
            zero_nc = f->kind == 1;
            win = make_window(f->style, f->ex, 180, 130, frame_w, frame_h, TRUE);
            if (f->kind == 1)
            {
                MARGINS m = { 0, 0, 1, 0 };
                DwmExtendFrameIntoClientArea(win, &m);
                SetWindowPos(win, 0, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (f->kind == 2) EnableMenuItem(GetSystemMenu(win, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
            if (f->kind == 3) SetMenu(win, test_menu(TRUE));
            if (f->style & WS_VSCROLL)
            {
                SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 25, 30 };
                SetScrollInfo(win, SB_VERT, &si, TRUE);
                SetScrollInfo(win, SB_HORZ, &si, TRUE);
            }
            show_window(win, active);
            pair(name);
            done_window();
        }
}

/* a maximized window covers the screen: lab machines only, the picture is the whole screen */
static void run_max(int argc, WCHAR **argv)
{
    int ox = bx, oy = by, ow = bw, oh = bh, active;
    if (opt_host) return;
    for (active = 1; active >= 0; active--)
    {
        WCHAR name[64];
        swprintf(name, 64, L"x-max%ls", active ? L"" : L"-inactive");
        if (!wanted(name, argc, argv)) continue;
        win = make_window(OV, 0, 180, 130, 400, 240, FALSE);
        ShowWindow(win, SW_SHOWMAXIMIZED);
        SetForegroundWindow(win);
        if (!active)
        {
            extra = make_window(OV, WS_EX_TOOLWINDOW, 180, 300, 300, 200, FALSE);
            ShowWindow(extra, SW_SHOW);
            SetForegroundWindow(extra);
        }
        bx = by = 0; bw = GetSystemMetrics(SM_CXSCREEN); bh = GetSystemMetrics(SM_CYSCREEN);
        pump(settle);
        log_window(name, win);
        shot(name);
        bx = ox; by = oy; bw = ow; bh = oh;
        done_window();
    }
}

/* ---- DWM attributes ---- */

struct accent { int state, flags; DWORD color; int anim; };
struct wca { DWORD attr; void *data; ULONG size; };

static void set_accent(HWND hwnd, int state, DWORD abgr, int flags)
{
    BOOL (WINAPI *set)(HWND, struct wca *) = (void *)GetProcAddress(GetModuleHandleW(L"user32"), "SetWindowCompositionAttribute");
    struct accent a = { state, flags, abgr, 0 };
    struct wca d = { 19, &a, sizeof(a) };
    log_line("  accent state %d: %d", state, set ? set(hwnd, &d) : -1);
}

static void set_attr(HWND hwnd, DWORD attr, DWORD value)
{
    DWORD back = 0xdeadbeef;
    HRESULT h1 = DwmSetWindowAttribute(hwnd, attr, &value, sizeof(value));
    HRESULT h2 = DwmGetWindowAttribute(hwnd, attr, &back, sizeof(back));
    log_line("  attr %lu = %08lx: set %08lx, get %08lx %08lx", attr, value, (unsigned long)h1, (unsigned long)h2, back);
}

enum { K_ATTR = 0, K_GLASS = 1, K_TOP40 = 2, K_BLUR = 4, K_ACCENT = 8, K_LAYERED = 16, K_BLACK = 32, K_POPUP = 64, K_BLURRGN = 128 };

static const struct attr_scene
{
    const WCHAR *name;
    DWORD attr[3], value[3];
    int kind;
} attrs[] =
{
    { L"a-dark", { 20 }, { 1 } },
    { L"a-capcolor", { 35 }, { 0x00c06020 } },
    { L"a-capblack", { 35 }, { 0 } },                   /* a dark title without dark mode, */
    { L"a-darkcapwhite", { 20, 35 }, { 1, 0x00ffffff } },   /* and dark mode with a light one */
    { L"a-textcolor", { 36 }, { 0x000000ff } },
    { L"a-bordercolor", { 34 }, { 0x0000c000 } },
    { L"a-bordernone", { 34 }, { 0xfffffffe } },
    { L"a-square", { 33 }, { 1 } },
    { L"a-round", { 33 }, { 2 } },
    { L"a-roundsmall", { 33 }, { 3 } },
    { L"a-round-popup", { 33 }, { 2 }, K_POPUP },
    { L"a-roundsmall-popup", { 33 }, { 3 }, K_POPUP },
    { L"a-mica-caption", { 38 }, { 2 } },
    { L"a-acrylic-caption", { 38 }, { 3 } },
    { L"a-tabbed-caption", { 38 }, { 4 } },
    { L"a-mica", { 38 }, { 2 }, K_GLASS | K_BLACK },
    { L"a-acrylic", { 38 }, { 3 }, K_GLASS | K_BLACK },
    { L"a-tabbed", { 38 }, { 4 }, K_GLASS | K_BLACK },
    { L"a-mica-dark", { 38, 20 }, { 2, 1 }, K_GLASS | K_BLACK },
    { L"a-acrylic-dark", { 38, 20 }, { 3, 1 }, K_GLASS | K_BLACK },
    { L"a-tabbed-dark", { 38, 20 }, { 4, 1 }, K_GLASS | K_BLACK },
    { L"a-glass", { 0 }, { 0 }, K_GLASS | K_BLACK },
    { L"a-glass-dark", { 20 }, { 1 }, K_GLASS | K_BLACK },
    { L"a-top40", { 0 }, { 0 }, K_TOP40 | K_BLACK },
    { L"a-blurbehind", { 0 }, { 0 }, K_BLUR | K_BLACK },
    { L"a-blurbehind-popup", { 0 }, { 0 }, K_BLUR | K_BLACK | K_POPUP },
    { L"a-accent-blur", { 0 }, { 3 }, K_ACCENT | K_BLACK },
    { L"a-accent-acrylic", { 0 }, { 4 }, K_ACCENT | K_BLACK },
    { L"a-accent-acrylic-popup", { 0 }, { 4 }, K_ACCENT | K_BLACK | K_POPUP },
    { L"a-ncdisabled", { 2 }, { 1 } },
    { L"a-layered128", { 0 }, { 0 }, K_LAYERED },
    { L"a-cloak", { 13 }, { 1 } },
    { L"a-mica1029", { 1029 }, { 1 }, K_GLASS | K_BLACK },
};

static void run_attrs(int argc, WCHAR **argv)
{
    int i, j, active;
    for (i = 0; i < ARRAYSIZE(attrs); i++)
        for (active = 1; active >= 0; active--)
        {
            const struct attr_scene *a = &attrs[i];
            WCHAR name[128];
            swprintf(name, 128, L"%ls%ls", a->name, active ? L"" : L"-inactive");
            if (!wanted(name, argc, argv) || !host_wait()) continue;
            log_line("SCENE %ls", name);
            if (a->kind & K_BLACK) client_color = 0;
            win = make_window(a->kind & K_POPUP ? WS_POPUP : OV, a->kind & K_LAYERED ? WS_EX_LAYERED : 0, 180, 130, 400, 240, TRUE);
            if (a->kind & K_LAYERED) SetLayeredWindowAttributes(win, 0, 128, LWA_ALPHA);
            for (j = 0; j < 3; j++) if (a->attr[j]) set_attr(win, a->attr[j], a->value[j]);
            if (a->kind & (K_GLASS | K_TOP40))
            {
                MARGINS all = { -1, -1, -1, -1 }, top = { 0, 0, 40, 0 };
                log_line("  extend: %08lx", (unsigned long)DwmExtendFrameIntoClientArea(win, a->kind & K_GLASS ? &all : &top));
            }
            if (a->kind & K_BLUR)
            {
                DWM_BLURBEHIND bb = { DWM_BB_ENABLE, TRUE };
                log_line("  blur behind: %08lx", (unsigned long)DwmEnableBlurBehindWindow(win, &bb));
            }
            if (a->kind & K_ACCENT) set_accent(win, a->value[0], 0x80804020, 2);
            show_window(win, active);
            pair(name);
            done_window();
        }
}

/* What blurs and what does not: stripes 16 px wide under a half black client */
static void run_stripes(int argc, WCHAR **argv)
{
    static const struct { const WCHAR *name; int type, accent, blur; } s[] =
        {{ L"s-none", 1, 0, 0 }, { L"s-mica", 2, 0, 0 }, { L"s-acrylic", 3, 0, 0 }, { L"s-tabbed", 4, 0, 0 },
         { L"s-accent3", 0, 3, 0 }, { L"s-accent4", 0, 4, 0 }, { L"s-blur", 0, 0, 1 }};
    int i, x;
    for (i = 0; i < ARRAYSIZE(s); i++)
    {
        MARGINS all = { -1, -1, -1, -1 };
        HDC hdc;
        if (!wanted(s[i].name, argc, argv) || !host_wait()) continue;
        log_line("SCENE %ls", s[i].name);
        client_color = 0;
        win = make_window(OV, 0, 180, 130, 400, 240, TRUE);
        if (s[i].type) { set_attr(win, 38, s[i].type); DwmExtendFrameIntoClientArea(win, &all); }
        if (s[i].accent) set_accent(win, s[i].accent, s[i].accent == 4 ? 0x40f0f0f0 : 0, 2);
        if (s[i].blur) { DWM_BLURBEHIND bb = { DWM_BB_ENABLE, TRUE }; DwmEnableBlurBehindWindow(win, &bb); }
        show_window(win, TRUE);
        pump(settle);
        hdc = GetDC(backdrop);
        for (x = 0; x < bw; x += 64)
        {
            RECT r = { x, 0, x + 32, bh };
            FillRect(hdc, &r, GetStockObject(BLACK_BRUSH));
        }
        ReleaseDC(backdrop, hdc);
        pump(settle);
        log_window(s[i].name, win);
        shot(s[i].name);
        set_back(RGB(255, 255, 255));
        done_window();
    }
}

/* ---- live thumbnails ---- */

static void run_thumbs(int argc, WCHAR **argv)
{
    static const WCHAR *const names[] = { L"t-live", L"t-half", L"t-clientonly", L"t-minimized" };
    int i;
    for (i = 0; i < ARRAYSIZE(names); i++)
    {
        DWM_THUMBNAIL_PROPERTIES p = { DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY,
                                       { 20, 20, 220, 140 }, { 0 }, 255, TRUE, FALSE };
        HTHUMBNAIL thumb = 0;
        SIZE size = { 0 };
        HRESULT h1, h2;
        if (!wanted(names[i], argc, argv) || !host_wait()) continue;
        if (i == 3 && opt_host) continue;
        client_color = RGB(255, 0, 255);
        extra = make_window(OV, 0, 20, 20, 300, 180, i != 3);
        show_window(extra, FALSE);
        pump(300);
        client_color = RGB(0, 160, 160);
        win = make_window(OV, 0, 330, 230, 400, 240, TRUE);
        show_window(win, TRUE);
        h1 = DwmRegisterThumbnail(win, extra, &thumb);
        if (i == 1) p.opacity = 128;
        if (i == 2) p.fSourceClientAreaOnly = TRUE;
        if (i == 3) { ShowWindow(extra, SW_MINIMIZE); pump(500); }
        DwmQueryThumbnailSourceSize(thumb, &size);
        h2 = DwmUpdateThumbnailProperties(thumb, &p);
        log_line("SCENE %ls register %08lx update %08lx source %ldx%ld", names[i], (unsigned long)h1, (unsigned long)h2, size.cx, size.cy);
        client_color = RGB(255, 0, 255);
        pump(settle);
        log_window(names[i], win);
        shot(names[i]);
        DwmUnregisterThumbnail(thumb);
        done_window();
    }
}

/* ---- caption buttons under the mouse (lab machines) ---- */

static void run_hover(int argc, WCHAR **argv)
{
    static const WCHAR *const btn[] = { L"min", L"max", L"close" };
    static const LRESULT hits[] = { HTMINBUTTON, HTMAXBUTTON, HTCLOSE };
    int i, dark;
    if (!opt_input) return;
    for (dark = 0; dark < 2; dark++)
        for (i = 0; i < 3; i++)
        {
            WCHAR name[64], n[80];
            RECT r;
            int x, y = 0, first = -1, last = -1;
            HANDLE thread;
            swprintf(name, 64, L"h-%ls%ls", btn[i], dark ? L"-dark" : L"");
            if (!wanted(name, argc, argv)) continue;
            win = make_window(OV, 0, 180, 130, 400, 240, TRUE);
            if (dark) set_attr(win, 20, 1);
            show_window(win, TRUE);
            pump(settle);
            GetWindowRect(win, &r);
            y = r.top + 12;
            for (x = r.left; x < r.right; x++)
                if (SendMessageW(win, WM_NCHITTEST, 0, MAKELPARAM(x, y)) == hits[i]) { if (first < 0) first = x; last = x; }
            log_line("SCENE %ls hit %d..%d", name, first - bx, last - bx);
            if (first >= 0)
            {
                SetCursorPos((first + last) / 2 - 3, y);
                pump(100);
                SetCursorPos((first + last) / 2, y);
                pump(settle);
                log_window(name, win);
                swprintf(n, 80, L"%ls-hot", name);
                shot(n);
                mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
                /* the press starts a modal loop that runs no timers: another thread takes the picture and lets go */
                swprintf(press_name, 80, L"%ls-pressed", name);
                thread = CreateThread(NULL, 0, press_thread, NULL, 0, NULL);
                pump(1500);
                WaitForSingleObject(thread, 20000);
                CloseHandle(thread);
            }
            SetCursorPos(bx + 5, by + 5);
            done_window();
        }
}

static DWORD WINAPI press_thread(void *arg)
{
    Sleep(500);
    shot(press_name);
    SetCursorPos(bx + 5, by + 5);          /* released outside: no command */
    Sleep(50);
    mouse_event(MOUSEEVENTF_MOVE, 1, 1, 0, 0);
    Sleep(50);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    return 0;
}

/* ---- controls ---- */

static HWND ctl(const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(!wcscmp(cls, WC_EDITW) || !wcscmp(cls, WC_LISTBOXW) || !wcscmp(cls, WC_LISTVIEWW) ||
                             !wcscmp(cls, WC_TREEVIEWW) ? WS_EX_CLIENTEDGE : 0,
                             cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win, (HMENU)(INT_PTR)id, inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)SendMessageW(win, WM_APP, 0, 0), 0);
    return c;
}

static HFONT ui_font;
static BOOL dark_controls;

static LRESULT CALLBACK gallery_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_APP: return (LRESULT)ui_font;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (dark_controls)
        {
            static HBRUSH br;
            if (!br) br = CreateSolidBrush(RGB(32, 32, 32));
            SetTextColor((HDC)wp, RGB(255, 255, 255));
            SetBkColor((HDC)wp, RGB(32, 32, 32));
            return (LRESULT)br;
        }
        break;
    case WM_ERASEBKGND:
    {
        HBRUSH br = dark_controls ? CreateSolidBrush(RGB(32, 32, 32)) : CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, br);
        DeleteObject(br);
        return 1;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL CALLBACK dark_child(HWND c, LPARAM lp)
{
    WCHAR cls[64];
    GetClassNameW(c, cls, 64);
    SetWindowTheme(c, !wcsicmp(cls, WC_COMBOBOXW) || !wcsicmp(cls, WC_EDITW) ? L"DarkMode_CFD" : L"DarkMode_Explorer", NULL);
    return TRUE;
}

static BOOL CALLBACK log_child(HWND c, LPARAM lp)
{
    WCHAR cls[64], text[64];
    RECT r;
    GetClassNameW(c, cls, 64);
    GetWindowTextW(c, text, 64);
    GetWindowRect(c, &r);
    OffsetRect(&r, -bx, -by);
    log_line("  CTL %d %ls \"%ls\" %ld,%ld,%ld,%ld", GetDlgCtrlID(c), cls, text, r.left, r.top, r.right, r.bottom);
    return TRUE;
}

static void run_controls(int argc, WCHAR **argv)
{
    static const WCHAR *const names[] = { L"c-controls", L"c-controls-dark", L"c-lists", L"c-lists-dark" };
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    int n;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ui_font = CreateFontIndirectW(&ncm.lfMessageFont);
    for (n = 0; n < 4; n++)
    {
        HWND c;
        int i;
        if (!wanted(names[n], argc, argv) || !host_wait()) continue;
        dark_controls = n & 1;
        win = CreateWindowExW(WS_EX_TOPMOST, L"WexVisualGallery", L"Controls", OV, bx + 20, by + 10, 700, 490, backdrop, NULL, inst, NULL);
        if (dark_controls) set_attr(win, 20, 1);
        if (n < 2)
        {
            ctl(WC_BUTTONW, L"Button", 0, 10, 10, 90, 25, 1);
            ctl(WC_BUTTONW, L"Default", BS_DEFPUSHBUTTON, 110, 10, 90, 25, 2);
            ctl(WC_BUTTONW, L"Disabled", WS_DISABLED, 210, 10, 90, 25, 3);
            c = ctl(WC_BUTTONW, L"Pressed", 0, 310, 10, 90, 25, 4); SendMessageW(c, BM_SETSTATE, TRUE, 0);
            ctl(WC_BUTTONW, L"Command link", BS_COMMANDLINK, 420, 10, 230, 45, 5);
            for (i = 0; i < 3; i++)
            {
                c = ctl(WC_BUTTONW, L"Check box", BS_AUTO3STATE, 10 + i * 110, 50, 100, 20, 10 + i); SendMessageW(c, BM_SETCHECK, i, 0);
                c = ctl(WC_BUTTONW, L"Disabled", BS_AUTO3STATE | WS_DISABLED, 10 + i * 110, 72, 100, 20, 15 + i); SendMessageW(c, BM_SETCHECK, i, 0);
            }
            for (i = 0; i < 2; i++)
            {
                c = ctl(WC_BUTTONW, L"Radio", BS_RADIOBUTTON, 10 + i * 110, 98, 100, 20, 20 + i); SendMessageW(c, BM_SETCHECK, i, 0);
                c = ctl(WC_BUTTONW, L"Disabled", BS_RADIOBUTTON | WS_DISABLED, 10 + i * 110, 120, 100, 20, 22 + i); SendMessageW(c, BM_SETCHECK, i, 0);
            }
            ctl(WC_BUTTONW, L"Group box", BS_GROUPBOX, 420, 65, 230, 75, 25);
            ctl(WC_EDITW, L"Edit text", 0, 10, 150, 150, 23, 30);
            ctl(WC_EDITW, L"Disabled", WS_DISABLED, 170, 150, 110, 23, 31);
            ctl(WC_EDITW, L"Read only", ES_READONLY, 290, 150, 110, 23, 32);
            c = ctl(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST, 10, 185, 150, 200, 33); SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Drop-down list"); SendMessageW(c, CB_SETCURSEL, 0, 0);
            c = ctl(WC_COMBOBOXW, L"Drop-down", CBS_DROPDOWN, 170, 185, 110, 200, 34); SetWindowTextW(c, L"Drop-down");
            c = ctl(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_DISABLED, 290, 185, 110, 200, 35);
            c = ctl(PROGRESS_CLASSW, L"", 0, 10, 220, 270, 17, 40); SendMessageW(c, PBM_SETPOS, 60, 0);
            c = ctl(PROGRESS_CLASSW, L"", 0, 10, 243, 270, 17, 41); SendMessageW(c, PBM_SETPOS, 60, 0); SendMessageW(c, PBM_SETSTATE, PBST_ERROR, 0);
            c = ctl(PROGRESS_CLASSW, L"", 0, 10, 266, 270, 17, 42); SendMessageW(c, PBM_SETPOS, 60, 0); SendMessageW(c, PBM_SETSTATE, PBST_PAUSED, 0);
            c = ctl(TRACKBAR_CLASSW, L"", TBS_AUTOTICKS, 290, 215, 200, 35, 43); SendMessageW(c, TBM_SETRANGE, 0, MAKELONG(0, 10)); SendMessageW(c, TBM_SETPOS, TRUE, 4);
            c = ctl(TRACKBAR_CLASSW, L"", TBS_AUTOTICKS | WS_DISABLED, 290, 252, 200, 35, 44); SendMessageW(c, TBM_SETPOS, TRUE, 40);
            c = ctl(WC_SCROLLBARW, L"", SBS_HORZ, 10, 295, 270, 17, 45);
            { SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 25, 30 }; SetScrollInfo(c, SB_CTL, &si, TRUE); }
            c = ctl(WC_SCROLLBARW, L"", SBS_VERT, 505, 150, 17, 160, 46);
            { SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 25, 30 }; SetScrollInfo(c, SB_CTL, &si, TRUE); }
            c = ctl(UPDOWN_CLASSW, L"", 0, 410, 150, 17, 23, 47);
            ctl(WC_SCROLLBARW, L"", SBS_HORZ | WS_DISABLED, 290, 295, 200, 17, 48);
            c = ctl(WC_TABCONTROLW, L"", 0, 10, 325, 330, 80, 50);
            for (i = 0; i < 3; i++) { TCITEMW ti = { TCIF_TEXT }; ti.pszText = i == 0 ? L"Selected" : i == 1 ? L"Second" : L"Third"; SendMessageW(c, TCM_INSERTITEMW, i, (LPARAM)&ti); }
            ctl(WC_LINK, L"A <a href=\"x\">link</a> in text", 0, 355, 330, 150, 20, 51);
            c = ctl(DATETIMEPICK_CLASSW, L"", 0, 355, 360, 150, 23, 52);
            { SYSTEMTIME st = { 2026, 12, 2, 22 }; SendMessageW(c, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st); }
            c = ctl(HOTKEY_CLASSW, L"", 0, 520, 360, 130, 23, 53);
            c = ctl(STATUSCLASSNAMEW, L"Status bar", SBARS_SIZEGRIP, 0, 0, 0, 0, 54);
            { int parts[2] = { 200, -1 }; SendMessageW(c, SB_SETPARTS, 2, (LPARAM)parts); SendMessageW(c, SB_SETTEXTW, 0, (LPARAM)L"Status bar"); SendMessageW(c, SB_SETTEXTW, 1, (LPARAM)L"Part 2"); }
            c = ctl(TOOLBARCLASSNAMEW, L"", CCS_NORESIZE | CCS_NOPARENTALIGN | CCS_NODIVIDER | TBSTYLE_FLAT | TBSTYLE_LIST, 535, 150, 120, 26, 55);
            SendMessageW(c, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
            {
                TBBUTTON b[3] = {{ I_IMAGENONE, 1, TBSTATE_ENABLED, BTNS_AUTOSIZE | BTNS_SHOWTEXT, {0}, 0, (INT_PTR)L"Tool" },
                                 { I_IMAGENONE, 2, TBSTATE_ENABLED | TBSTATE_CHECKED, BTNS_CHECK | BTNS_AUTOSIZE | BTNS_SHOWTEXT, {0}, 0, (INT_PTR)L"On" },
                                 { I_IMAGENONE, 3, 0, BTNS_AUTOSIZE | BTNS_SHOWTEXT, {0}, 0, (INT_PTR)L"Off" }};
                SendMessageW(c, TB_ADDBUTTONSW, 3, (LPARAM)b);
            }
        }
        else
        {
            HWND lv = ctl(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS, 10, 10, 320, 190, 60);
            HWND tv = ctl(WC_TREEVIEWW, L"", TVS_HASBUTTONS | TVS_LINESATROOT | TVS_HASLINES | TVS_SHOWSELALWAYS, 340, 10, 150, 190, 61);
            HWND tv2 = ctl(WC_TREEVIEWW, L"", TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS, 500, 10, 170, 190, 62);
            HWND lb = ctl(WC_LISTBOXW, L"", WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 10, 210, 150, 90, 63);
            HWND lv2 = ctl(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS, 170, 210, 320, 150, 64);
            HWND ml = ctl(WC_EDITW, L"Multi line\r\ntext\r\nwith\r\nbars\r\nand\r\nmore", ES_MULTILINE | WS_VSCROLL | WS_HSCROLL, 500, 210, 170, 90, 65);
            HWND trees[2] = { tv, tv2 }, lists[2] = { lv, lv2 };
            (void)ml;
            if (!dark_controls) { SetWindowTheme(tv2, L"Explorer", NULL); SetWindowTheme(lv2, L"Explorer", NULL); }
            SendMessageW(lv2, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
            for (i = 0; i < 2; i++)
            {
                int j;
                HTREEITEM root, child;
                TVINSERTSTRUCTW is = { NULL, TVI_LAST };
                for (j = 0; j < 3; j++)
                {
                    LVCOLUMNW col = { LVCF_TEXT | LVCF_WIDTH };
                    col.cx = 95; col.pszText = j == 0 ? L"Name" : j == 1 ? L"Size" : L"Type";
                    SendMessageW(lists[i], LVM_INSERTCOLUMNW, j, (LPARAM)&col);
                }
                for (j = 0; j < 12; j++)
                {
                    LVITEMW it = { LVIF_TEXT, j };
                    it.pszText = L"Item";
                    SendMessageW(lists[i], LVM_INSERTITEMW, 0, (LPARAM)&it);
                }
                { LVITEMW it = { 0 }; it.stateMask = LVIS_SELECTED | LVIS_FOCUSED; it.state = LVIS_SELECTED | LVIS_FOCUSED; SendMessageW(lists[i], LVM_SETITEMSTATE, 2, (LPARAM)&it); }
                is.item.mask = TVIF_TEXT; is.item.pszText = L"Root";
                root = (HTREEITEM)SendMessageW(trees[i], TVM_INSERTITEMW, 0, (LPARAM)&is);
                is.hParent = root; is.item.pszText = L"Child";
                child = (HTREEITEM)SendMessageW(trees[i], TVM_INSERTITEMW, 0, (LPARAM)&is);
                SendMessageW(trees[i], TVM_INSERTITEMW, 0, (LPARAM)&is);
                is.hParent = child; is.item.pszText = L"Leaf";
                SendMessageW(trees[i], TVM_INSERTITEMW, 0, (LPARAM)&is);
                SendMessageW(trees[i], TVM_EXPAND, TVE_EXPAND, (LPARAM)root);
                SendMessageW(trees[i], TVM_SELECTITEM, TVGN_CARET, (LPARAM)child);
            }
            for (i = 0; i < 12; i++) SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)L"List item");
            SendMessageW(lb, LB_SETCURSEL, 1, 0);
        }
        if (dark_controls) EnumChildWindows(win, dark_child, 0);
        show_window(win, TRUE);
        pump(settle * 2);
        log_line("SCENE %ls", names[n]);
        EnumChildWindows(win, log_child, 0);
        log_window(names[n], win);
        shot(names[n]);
        dark_controls = FALSE;
        done_window();
    }
}

/* ---- popups: menu, tooltip, combo box list ---- */

static const WCHAR *popup_shot_name;
static HWND popup_find;

static BOOL CALLBACK find_popup(HWND h, LPARAM lp)
{
    WCHAR cls[64];
    GetClassNameW(h, cls, 64);
    if (IsWindowVisible(h) && (!wcscmp(cls, L"#32768") || !wcscmp(cls, L"ComboLBox") || !wcscmp(cls, TOOLTIPS_CLASSW))) { popup_find = h; return FALSE; }
    return TRUE;
}

static void CALLBACK menu_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    HWND keep = win;
    WCHAR name[64];
    KillTimer(hwnd, id);
    popup_find = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_popup, 0);
    if (popup_find) { win = popup_find; log_window(popup_shot_name, win); }
    swprintf(name, 64, L"%ls-w", popup_shot_name);
    shot(name);
    set_back(RGB(0, 0, 0));
    pump(300);
    swprintf(name, 64, L"%ls-b", popup_shot_name);
    shot(name);
    set_back(RGB(255, 255, 255));
    win = keep;
    EndMenu();
}

static void run_popups(int argc, WCHAR **argv)
{
    if (wanted(L"m-menu", argc, argv) && host_wait())
    {
        HMENU menu = test_menu(FALSE);
        win = make_window(OV, 0, 10, 10, 160, 100, TRUE);
        show_window(win, TRUE);
        pump(300);
        popup_shot_name = L"m-menu";
        HiliteMenuItem(win, menu, 0, MF_BYPOSITION | MF_HILITE);
        SetTimer(win, 78, 900, menu_timer);
        TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, bx + 250, by + 150, 0, win, NULL);
        log_line("  menu item height %d, font check: SM_CYMENU %d SM_CYMENUSIZE %d", 0, GetSystemMetrics(SM_CYMENU), GetSystemMetrics(SM_CYMENUSIZE));
        DestroyMenu(menu);
        done_window();
    }
    if (wanted(L"m-tooltip", argc, argv) && host_wait())
    {
        TTTOOLINFOW ti = { sizeof(ti) };
        HWND owner = make_window(OV, 0, 10, 10, 160, 100, TRUE);
        win = owner;
        show_window(win, TRUE);
        extra = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, win, NULL, inst, NULL);
        ti.uFlags = TTF_TRACK | TTF_ABSOLUTE; ti.hwnd = win; ti.lpszText = (WCHAR *)L"Tooltip text over the backdrop";
        SendMessageW(extra, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        SendMessageW(extra, TTM_TRACKPOSITION, 0, MAKELPARAM(bx + 300, by + 200));
        SendMessageW(extra, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);
        win = extra;
        pair(L"m-tooltip");
        win = owner;
        done_window();
    }
    if (wanted(L"m-combo", argc, argv) && host_wait())
    {
        HWND c;
        int i;
        win = make_window(OV, 0, 180, 60, 300, 120, TRUE);
        c = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 20, 20, 200, 200, win, (HMENU)5, inst, NULL);
        for (i = 0; i < 6; i++) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Combo item");
        SendMessageW(c, CB_SETCURSEL, 1, 0);
        show_window(win, TRUE);
        pump(300);
        SendMessageW(c, CB_SHOWDROPDOWN, TRUE, 0);
        pair(L"m-combo");
        done_window();
    }
}

/* ---- motion: frames read at every composed frame ---- */

#define MAX_FRAMES 90

struct film
{
    int x, y, w, h, count;
    double t0, t[MAX_FRAMES];
    DWORD *bits;
    volatile LONG stop, ready;
};

static DWORD WINAPI film_thread(void *arg)
{
    struct film *f = arg;
    BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), f->w, -f->h, 1, 32, BI_RGB }};
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    void *bits;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(mem, bmp);
    while (f->count < MAX_FRAMES && !f->stop)
    {
        BitBlt(mem, 0, 0, f->w, f->h, screen, f->x, f->y, SRCCOPY);
        GdiFlush();
        f->t[f->count] = now_ms();
        memcpy(f->bits + (size_t)f->count * f->w * f->h, bits, (size_t)f->w * f->h * 4);
        f->count++;
        InterlockedExchange(&f->ready, 1);
        DwmFlush();
    }
    ReleaseDC(NULL, screen);
    DeleteDC(mem);
    DeleteObject(bmp);
    return 0;
}

/* per frame: the box of what differs from the first (before) frame, and the pixel at the middle of that box */
static void film_log(const WCHAR *name, struct film *f)
{
    int i, x, y;
    WCHAR n[96];
    for (i = 0; i < f->count; i++)
    {
        DWORD *p = f->bits + (size_t)i * f->w * f->h, *q = f->bits;
        int l = f->w, t = f->h, r = -1, b = -1, ml = f->w, mt = f->h, mr = -1, mb = -1;
        double sum = 0;
        int cnt = 0;
        for (y = 0; y < f->h; y++)
            for (x = 0; x < f->w; x++, p++, q++)
            {
                int dr = abs((int)(*p >> 16 & 255) - (int)(*q >> 16 & 255)), dg = abs((int)(*p >> 8 & 255) - (int)(*q >> 8 & 255));
                int red = *p >> 16 & 255, green = *p >> 8 & 255, blue = *p & 255;
                if (dr + dg > 12) { if (x < l) l = x; if (x > r) r = x; if (y < t) t = y; if (y > b) b = y; }
                /* the magenta client, faded over white or gray: green clearly under red and blue */
                if (red - green > 12 && blue - green > 12 && abs(red - blue) < 24)
                {
                    if (x < ml) ml = x;
                    if (x > mr) mr = x;
                    if (y < mt) mt = y;
                    if (y > mb) mb = y;
                    sum += (min(red, blue) - green) / 255.0;
                    cnt++;
                }
            }
        log_line("  FRAME %ls %d t=%.1f changed=%d,%d,%d,%d client=%d,%d,%d,%d alpha=%.3f", name, i, f->t[i] - f->t0, l, t, r + 1, b + 1,
                 ml, mt, mr + 1, mb + 1, cnt ? sum / cnt : 0);
    }
    /* a sheet of the frames, each at a third of its size, nearest pixel */
    {
        int cols = 8, tw = f->w / 3, th = f->h / 3, rows = (f->count + cols - 1) / cols;
        DWORD *sheet = calloc((size_t)cols * tw * rows * th, 4);
        for (i = 0; sheet && i < f->count; i++)
            for (y = 0; y < th; y++)
                for (x = 0; x < tw; x++)
                    sheet[(size_t)(i / cols * th + y) * cols * tw + i % cols * tw + x] =
                        f->bits[(size_t)i * f->w * f->h + (size_t)(y * 3 + 1) * f->w + x * 3 + 1];
        swprintf(n, 96, L"%ls-sheet", name);
        if (sheet) save_bmp(n, sheet, cols * tw, rows * th);
        free(sheet);
    }
}

static void run_motion(int argc, WCHAR **argv)
{
    static const struct { const WCHAR *name; int first, second; } steps[] =
    {
        { L"v-open", -1, SW_SHOWNOACTIVATE }, { L"v-close", SW_SHOWNOACTIVATE, -2 }, { L"v-hide", SW_SHOWNOACTIVATE, SW_HIDE },
        { L"v-minimize", SW_SHOWNOACTIVATE, SW_MINIMIZE }, { L"v-restore", SW_SHOWMINNOACTIVE, SW_RESTORE },
        { L"v-maximize", SW_SHOWNOACTIVATE, SW_MAXIMIZE }, { L"v-unmaximize", SW_SHOWMAXIMIZED, SW_RESTORE },
        { L"v-open-popup", -1, SW_SHOWNOACTIVATE }, { L"v-open-dialog", -1, SW_SHOWNOACTIVATE }, { L"v-close-dialog", SW_SHOWNOACTIVATE, -2 },
        { L"v-open-tool", -1, SW_SHOWNOACTIVATE }, { L"v-menu", 0, 0 }, { L"v-tooltip", 0, 0 }, { L"v-combo", 0, 0 },
    };
    ANIMATIONINFO ai = { sizeof(ai) };
    static const struct { const char *name; UINT spi; } spis[] =
        {{ "MENUANIMATION", SPI_GETMENUANIMATION }, { "MENUFADE", SPI_GETMENUFADE }, { "COMBOBOXANIMATION", SPI_GETCOMBOBOXANIMATION },
         { "TOOLTIPANIMATION", SPI_GETTOOLTIPANIMATION }, { "TOOLTIPFADE", SPI_GETTOOLTIPFADE }, { "SELECTIONFADE", SPI_GETSELECTIONFADE },
         { "CLIENTAREAANIMATION", SPI_GETCLIENTAREAANIMATION }, { "DROPSHADOW", SPI_GETDROPSHADOW }, { "UIEFFECTS", SPI_GETUIEFFECTS },
         { "LISTBOXSMOOTHSCROLLING", SPI_GETLISTBOXSMOOTHSCROLLING }, { "DRAGFULLWINDOWS", SPI_GETDRAGFULLWINDOWS },
         { "CURSORSHADOW", SPI_GETCURSORSHADOW }, { "HOTTRACKING", SPI_GETHOTTRACKING }, { "FONTSMOOTHING", SPI_GETFONTSMOOTHING }};
    int i;
    if (wanted(L"v-settings", argc, argv))
    {
        SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0);
        log_line("SETTINGS minanimate=%d", ai.iMinAnimate);
        for (i = 0; i < ARRAYSIZE(spis); i++) { BOOL v = -1; SystemParametersInfoW(spis[i].spi, 0, &v, 0); log_line("SETTINGS %s=%d", spis[i].name, v); }
    }
    for (i = 0; i < ARRAYSIZE(steps); i++)
    {
        struct film f = { bx, by, bw, bh };
        BOOL whole = !opt_host && (wcsstr(steps[i].name, L"minim") || wcsstr(steps[i].name, L"restore") || wcsstr(steps[i].name, L"maxim"));
        DWORD style = wcsstr(steps[i].name, L"popup") ? WS_POPUP : wcsstr(steps[i].name, L"dialog") ? WS_POPUP | WS_CAPTION | WS_SYSMENU : OV;
        HANDLE thread;
        HWND c = NULL;
        HMENU menu = NULL;
        if (!wanted(steps[i].name, argc, argv) || opt_ext) continue;
        if (opt_host && wcsstr(steps[i].name, L"maxim")) continue;     /* would leave the backdrop */
        if (!host_wait()) continue;
        if (whole) { f.x = f.y = 0; f.w = GetSystemMetrics(SM_CXSCREEN); f.h = GetSystemMetrics(SM_CYSCREEN); }
        client_color = RGB(255, 0, 255);
        win = make_window(style, wcsstr(steps[i].name, L"tool") && steps[i].first ? WS_EX_TOOLWINDOW : 0, 180, 130, 400, 240,
                          !wcsstr(steps[i].name, L"minim") && !wcsstr(steps[i].name, L"restore") && !whole);
        if (steps[i].first == SW_SHOWMAXIMIZED) { ShowWindow(win, SW_SHOWNOACTIVATE); pump(500); ShowWindow(win, SW_MAXIMIZE); }
        else if (steps[i].first == SW_SHOWMINNOACTIVE) { ShowWindow(win, SW_SHOWNOACTIVATE); pump(500); ShowWindow(win, SW_SHOWMINNOACTIVE); }
        else if (steps[i].first >= 0) ShowWindow(win, steps[i].first ? steps[i].first : SW_SHOWNOACTIVATE);
        if (!wcscmp(steps[i].name, L"v-combo"))
        {
            int j;
            c = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 20, 20, 200, 200, win, (HMENU)5, inst, NULL);
            for (j = 0; j < 6; j++) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Combo item");
        }
        pump(900);
        f.bits = VirtualAlloc(NULL, (size_t)MAX_FRAMES * f.w * f.h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!f.bits) { log_line("no memory for %ls", steps[i].name); done_window(); continue; }
        memset(f.bits, 1, (size_t)MAX_FRAMES * f.w * f.h * 4);
        thread = CreateThread(NULL, 0, film_thread, &f, 0, NULL);
        while (f.count < 4) pump(5);
        f.t0 = now_ms();
        if (!wcscmp(steps[i].name, L"v-menu"))
        {
            menu = test_menu(FALSE);
            popup_shot_name = NULL;
            SetTimer(win, 79, 900, end_menu_timer);
            TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, bx + 420, by + 230, 0, win, NULL);
        }
        else if (!wcscmp(steps[i].name, L"v-tooltip"))
        {
            TTTOOLINFOW ti = { sizeof(ti) };
            extra = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, win, NULL, inst, NULL);
            ti.uFlags = TTF_TRACK | TTF_ABSOLUTE; ti.hwnd = win; ti.lpszText = (WCHAR *)L"Tooltip text over the backdrop";
            SendMessageW(extra, TTM_ADDTOOLW, 0, (LPARAM)&ti);
            SendMessageW(extra, TTM_TRACKPOSITION, 0, MAKELPARAM(bx + 300, by + 400));
            SendMessageW(extra, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);
        }
        else if (c) SendMessageW(c, CB_SHOWDROPDOWN, TRUE, 0);
        else if (steps[i].second == -2) { DestroyWindow(win); win = NULL; }
        /* on somebody's computer nothing may be activated, neither this window nor the one after a minimized one */
        else ShowWindow(win, !opt_host ? steps[i].second : steps[i].second == SW_MINIMIZE ? SW_SHOWMINNOACTIVE :
                        steps[i].second == SW_RESTORE ? SW_SHOWNOACTIVATE : steps[i].second);
        if (win) UpdateWindow(win);
        log_line("SCENE %ls call returned after %.1f ms", steps[i].name, now_ms() - f.t0);
        pump(900);
        InterlockedExchange(&f.stop, 1);
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
        if (opt_host && (opt_aborted || foreign_over_backdrop())) log_line("  %ls: film dropped (foreign window or user back)", steps[i].name);
        else film_log(steps[i].name, &f);
        VirtualFree(f.bits, 0, MEM_RELEASE);
        if (menu) DestroyMenu(menu);
        done_window();
    }
}

static void CALLBACK end_menu_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    KillTimer(hwnd, id);
    EndMenu();
}

/* ---- theme parts: sizes, colours and a sheet ---- */

static const struct { const WCHAR *cls; int first, last, states; int w, h; } parts[] =
{
    { L"BUTTON", 1, 4, 8, 60, 25 }, { L"EDIT", 1, 1, 8, 60, 23 }, { L"EDIT", 6, 6, 4, 60, 23 }, { L"COMBOBOX", 1, 1, 4, 24, 24 },
    { L"COMBOBOX", 4, 6, 4, 60, 24 }, { L"SCROLLBAR", 1, 1, 12, 17, 17 }, { L"SCROLLBAR", 2, 3, 5, 40, 17 }, { L"SCROLLBAR", 4, 6, 4, 40, 17 },
    { L"PROGRESS", 1, 1, 1, 80, 17 }, { L"PROGRESS", 5, 5, 4, 60, 17 }, { L"TRACKBAR", 1, 4, 5, 20, 21 }, { L"TAB", 1, 4, 5, 60, 24 },
    { L"TAB", 9, 10, 1, 60, 30 }, { L"HEADER", 1, 1, 6, 60, 24 }, { L"HEADER", 4, 4, 2, 14, 10 }, { L"LISTVIEW", 1, 1, 6, 60, 20 },
    { L"Explorer::LISTVIEW", 1, 1, 6, 60, 20 }, { L"TREEVIEW", 2, 2, 2, 16, 16 }, { L"Explorer::TREEVIEW", 1, 2, 6, 60, 20 },
    { L"MENU", 7, 8, 6, 60, 22 }, { L"MENU", 9, 16, 4, 60, 22 }, { L"TOOLTIP", 1, 1, 2, 60, 20 }, { L"SPIN", 1, 4, 4, 17, 12 },
    { L"STATUS", 1, 3, 1, 60, 22 }, { L"TOOLBAR", 1, 1, 6, 40, 24 }, { L"REBAR", 3, 4, 1, 60, 24 }, { L"WINDOW", 1, 1, 3, 80, 31 },
    { L"WINDOW", 15, 21, 4, 45, 29 }, { L"DarkMode_Explorer::BUTTON", 1, 4, 6, 60, 25 }, { L"DarkMode_Explorer::SCROLLBAR", 1, 3, 5, 17, 17 },
    { L"DarkMode_CFD::EDIT", 6, 6, 4, 60, 23 }, { L"DarkMode_CFD::COMBOBOX", 5, 6, 4, 60, 24 }, { L"DarkMode_Explorer::TREEVIEW", 1, 2, 6, 60, 20 },
    { L"DarkMode_ItemsView::HEADER", 1, 1, 6, 60, 24 }, { L"DarkMode::MENU", 7, 14, 4, 60, 22 }, { L"ImmersiveStart::MENU", 9, 14, 4, 60, 22 },
};

static void run_parts(int argc, WCHAR **argv)
{
    static const UINT dpis[] = { 96, 120, 144, 192 };
    HTHEME (WINAPI *open_theme)(HWND, const WCHAR *, UINT) = (void *)GetProcAddress(GetModuleHandleW(L"uxtheme"), "OpenThemeDataForDpi");
    int d, i, p, s;
    for (d = 0; d < 4; d++)
    {
        WCHAR name[32], theme_name[MAX_PATH] = L"", color[64] = L"", size[64] = L"";
        int W = 900, H = 2600, x = 0, y = 4, rowh = 0;
        BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB }};
        DWORD *bits;
        HDC mem;
        HBITMAP bmp;
        RECT all = { 0, 0, W, H };
        swprintf(name, 32, L"p-parts-%u", dpis[d]);
        if (!wanted(name, argc, argv)) continue;
        GetCurrentThemeName(theme_name, MAX_PATH, color, 64, size, 64);
        log_line("SCENE %ls active=%d composited=%d theme=%ls colour=%ls size=%ls", name, IsThemeActive(), IsCompositionActive(),
                 wcsrchr(theme_name, '\\') ? wcsrchr(theme_name, '\\') + 1 : L"(none)", color, size);
        mem = CreateCompatibleDC(NULL);
        bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        SelectObject(mem, bmp);
        FillRect(mem, &all, GetSysColorBrush(COLOR_WINDOW));
        for (i = 0; i < ARRAYSIZE(parts); i++)
        {
            HTHEME theme = open_theme ? open_theme(NULL, parts[i].cls, dpis[d]) : NULL;
            log_line(" CLASS %ls %s", parts[i].cls, theme ? "open" : "missing");
            if (!theme) continue;
            for (p = parts[i].first; p <= parts[i].last; p++)
            {
                int cw = MulDiv(parts[i].w, dpis[d], 96), ch = MulDiv(parts[i].h, dpis[d], 96);
                SIZE sz = { 0 };
                MARGINS cm = { 0 }, sm = { 0 };
                COLORREF tc = 0;
                DWORD dur = 0;
                BOOL defined = IsThemePartDefined(theme, p, 0) || IsThemePartDefined(theme, p, 1);
                GetThemePartSize(theme, mem, p, 1, NULL, TS_TRUE, &sz);
                GetThemeMargins(theme, mem, p, 1, TMT_CONTENTMARGINS, NULL, &cm);
                GetThemeMargins(theme, mem, p, 1, TMT_SIZINGMARGINS, NULL, &sm);
                GetThemeColor(theme, p, 1, TMT_TEXTCOLOR, &tc);
                GetThemeTransitionDuration(theme, p, 1, 2, TMT_TRANSITIONDURATIONS, &dur);
                if (x) { x = 0; y += rowh + 4; }
                rowh = ch;
                if (y + ch >= H) break;
                log_line("  PART %ls %d defined=%d size=%ldx%ld content=%d,%d,%d,%d sizing=%d,%d,%d,%d text=%06lx duration=%lu y=%d", parts[i].cls, p,
                         defined, sz.cx, sz.cy, cm.cxLeftWidth, cm.cxRightWidth, cm.cyTopHeight, cm.cyBottomHeight, sm.cxLeftWidth,
                         sm.cxRightWidth, sm.cyTopHeight, sm.cyBottomHeight, tc, dur, y);
                for (s = 1; s <= parts[i].states && x + cw < W; s++)
                {
                    RECT r = { x, y, x + cw, y + ch };
                    COLORREF fill, border;
                    HRESULT hr = DrawThemeBackground(theme, mem, p, s, &r, NULL);
                    GdiFlush();
                    fill = bits[(size_t)(y + ch / 2) * W + x + cw / 4] & 0xffffff;
                    border = bits[(size_t)(y + ch / 2) * W + x] & 0xffffff;
                    tc = 0;
                    GetThemeColor(theme, p, s, TMT_TEXTCOLOR, &tc);
                    log_line("   STATE %ls %d %d hr=%08lx fill=%06lx edge=%06lx corner=%06lx top=%06lx text(bgr)=%06lx", parts[i].cls, p, s,
                             (unsigned long)hr, fill, border, bits[(size_t)y * W + x] & 0xffffff, bits[(size_t)y * W + x + cw / 2] & 0xffffff, tc);
                    x += cw + 4;
                }
            }
            CloseThemeData(theme);
        }
        save_bmp(name, bits, W, min(H, y + rowh + 8));
        DeleteDC(mem);
        DeleteObject(bmp);
    }
    if (wanted(L"p-metrics", argc, argv))
    {
        static const struct { const char *n; int i; } sm[] =
            {{ "CXSIZEFRAME", 32 }, { "CXPADDEDBORDER", 92 }, { "CXFIXEDFRAME", 7 }, { "CYCAPTION", 4 }, { "CYSMCAPTION", 51 }, { "CXSIZE", 30 },
             { "CYSIZE", 31 }, { "CXSMSIZE", 52 }, { "CYMENU", 15 }, { "CXVSCROLL", 2 }, { "CYHSCROLL", 3 }, { "CXSMICON", 49 }, { "CXICON", 11 },
             { "CXEDGE", 45 }, { "CXMENUCHECK", 71 }, { "CYVTHUMB", 9 }, { "CXMINTRACK", 34 }, { "CYMINTRACK", 35 }};
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        for (d = 0; d < 4; d++)
        {
            char line[1024];
            int n = 0;
            for (i = 0; i < ARRAYSIZE(sm); i++) n += sprintf(line + n, " %s=%d", sm[i].n, GetSystemMetricsForDpi(sm[i].i, dpis[d]));
            SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpis[d]);
            log_line("METRICS dpi=%u%s caption=%ls,%ld,%ld small=%ls,%ld menu=%ls,%ld message=%ls,%ld", dpis[d], line, ncm.lfCaptionFont.lfFaceName,
                     ncm.lfCaptionFont.lfHeight, ncm.lfCaptionFont.lfWeight, ncm.lfSmCaptionFont.lfFaceName, ncm.lfSmCaptionFont.lfHeight,
                     ncm.lfMenuFont.lfFaceName, ncm.lfMenuFont.lfHeight, ncm.lfMessageFont.lfFaceName, ncm.lfMessageFont.lfHeight);
        }
        for (i = 0; i <= 30; i++) log_line("SYSCOLOR %d %06lx", i, GetSysColor(i));
        {
            DWORD c = 0; BOOL o = 0, en = 0;
            HRESULT hr = DwmGetColorizationColor(&c, &o);
            DwmIsCompositionEnabled(&en);
            log_line("DWM composition=%d colorization=%08lx:%08lx opaque=%d", en, (unsigned long)hr, c, o);
        }
    }
}

/* ---- */

static BOOL listing;

static BOOL wanted(const WCHAR *name, int argc, WCHAR **argv)
{
    int i;
    if (listing) { wprintf(L"%ls\n", name); return FALSE; }
    for (i = 0; i < argc; i++)
        if (!wcscmp(argv[i], L"all") || !wcsncmp(name, argv[i], wcslen(argv[i]))) return TRUE;
    return FALSE;
}

/* Host rules: wait until the user has been away for a minute, and rest after 40 s of windows on their screen */
static BOOL host_wait(void)
{
    static double shown;
    double start = now_ms();
    if (!opt_host) return TRUE;
    if (!shown) shown = start;
    if (start - shown > 40000 || opt_aborted || idle_ms() < 60000)
    {
        ShowWindow(backdrop, SW_HIDE);
        if (start - shown > 40000) Sleep(15000);
        while (idle_ms() < 60000)
        {
            if (now_ms() - start > 3 * 3600 * 1000.0) return FALSE;
            Sleep(2000);
        }
        opt_aborted = FALSE;
        shown = now_ms();
    }
    if (!IsWindowVisible(backdrop))
    {
        SetWindowPos(backdrop, HWND_TOPMOST, bx, by, bw, bh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        UpdateWindow(backdrop);
        pump(200);
    }
    return TRUE;
}

int wmain(int argc, WCHAR **argv)
{
    WNDCLASSW wc = { 0 };
    INITCOMMONCONTROLSEX icc = { sizeof(icc), 0xffff };
    WCHAR path[MAX_PATH];
    int i = 1;

    inst = GetModuleHandleW(NULL);
    QueryPerformanceFrequency(&freq);
    for (; i < argc && argv[i][0] == '-'; i++)
    {
        if (!wcscmp(argv[i], L"-out") && i + 1 < argc) out_dir = argv[++i];
        else if (!wcscmp(argv[i], L"-ext")) opt_ext = TRUE;
        else if (!wcscmp(argv[i], L"-host")) opt_host = TRUE;
        else if (!wcscmp(argv[i], L"-input")) opt_input = TRUE;
        else if (!wcscmp(argv[i], L"-settle") && i + 1 < argc) settle = _wtoi(argv[++i]);
        else if (!wcscmp(argv[i], L"-pos") && i + 2 < argc) { bx = _wtoi(argv[i + 1]); by = _wtoi(argv[i + 2]); i += 2; }
        else if (!wcscmp(argv[i], L"-win") && i + 2 < argc) { frame_w = _wtoi(argv[i + 1]); frame_h = _wtoi(argv[i + 2]); i += 2; }
        else if (!wcscmp(argv[i], L"-size") && i + 2 < argc) { bw = _wtoi(argv[i + 1]); bh = _wtoi(argv[i + 2]); i += 2; }
        else { fwprintf(stderr, L"unknown option %ls\n", argv[i]); return 2; }
    }
    if (i < argc && !wcscmp(argv[i], L"list")) listing = TRUE;
    if (opt_host) opt_input = FALSE;
    swprintf(path, MAX_PATH, L"%ls\\probe.log", out_dir);
    if (listing || !(logfile = _wfopen(path, L"a"))) logfile = stdout;
    InitCommonControlsEx(&icc);

    wc.hInstance = inst;
    wc.lpfnWndProc = backdrop_proc;
    wc.lpszClassName = L"WexVisualBackdrop";
    wc.hCursor = LoadCursorW(NULL, (WCHAR *)IDC_ARROW);
    RegisterClassW(&wc);
    wc.lpfnWndProc = test_proc;
    wc.lpszClassName = L"WexVisualProbe";
    wc.hIcon = LoadIconW(NULL, (WCHAR *)IDI_APPLICATION);
    RegisterClassW(&wc);
    wc.lpfnWndProc = gallery_proc;
    wc.lpszClassName = L"WexVisualGallery";
    RegisterClassW(&wc);

    if (!listing)
    {
        OSVERSIONINFOEXW ver = { sizeof(ver) };
        LONG (WINAPI *get)(OSVERSIONINFOEXW *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion");
        BOOL wine = !!GetProcAddress(GetModuleHandleW(L"ntdll"), "wine_get_version");
        if (get) get(&ver);
        log_line("RUN build=%lu wine=%d screen=%dx%d dpi=%u backdrop=%d,%d,%d,%d", ver.dwBuildNumber, wine, GetSystemMetrics(SM_CXSCREEN),
                 GetSystemMetrics(SM_CYSCREEN), GetDpiForSystem(), bx, by, bw, bh);
        backdrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | (opt_host ? WS_EX_NOACTIVATE : 0), L"WexVisualBackdrop", L"backdrop", WS_POPUP, bx, by, bw, bh, NULL, NULL, inst, NULL);
        if (!opt_host) { ShowWindow(backdrop, SW_SHOWNOACTIVATE); UpdateWindow(backdrop); pump(300); }
    }
    if (!listing) run_metrics(argc - i, argv + i);
    run_frames(argc - i, argv + i);
    run_max(argc - i, argv + i);
    run_attrs(argc - i, argv + i);
    run_stripes(argc - i, argv + i);
    run_thumbs(argc - i, argv + i);
    run_hover(argc - i, argv + i);
    run_controls(argc - i, argv + i);
    run_popups(argc - i, argv + i);
    run_motion(argc - i, argv + i);
    run_parts(argc - i, argv + i);
    if (backdrop) DestroyWindow(backdrop);
    if (!listing) log_line("END");
    return 0;
}
