/*
 * control-categories-probe.c: works the Control Panel's category view from outside (scripts/wexbuild-root/x11-control-categories.sh)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Arguments, one after the other:
 *   show           title, address, status bar, left pane and page (none: the icons), as lines "WHAT: TEXT"
 *   open TEXT      the link of the page with this text, with the keyboard: Tab from the start of the page, Enter
 *   type           Tab, Enter and Backspace as the keyboard sends them, to the window that has the focus: the first link, and back;
 *                  prints the title in between
 *   up-key         the arrow up from the start of the page, then Enter: the last link
 *   click X Y      a click into the page
 *   pane TEXT      a click on the line of the left pane with this text
 *   back forward up refresh folderoptions backspace appback
 *   size W H       the window's size
 *   policy         tells the windows that a policy changed
 *   opened         the window that the step before opened: title, page of a property sheet; closes it, and a second one is an error
 *   choose ID      in the dialog that the step before opened: a click on the control ID (of a property sheet's page), then OK
 *   start-refresh  Refresh, without waiting for its end
 *   wait TITLE, dismiss TITLE   until that window is there; OK in it
 *                  (dismiss alone needs no folder window)
 *   close          closes the folder window: is it gone?
 *   focus          the class of the control that has the focus
 *   scrolls        does the page scroll?
 *   bits           is the window's program a 64-bit or a 32-bit one?
 */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND frame, known[200];
static int known_count;

static BOOL CALLBACK child_of_class(HWND hwnd, LPARAM lparam)
{
    void **p = (void **)lparam;
    WCHAR name[80];

    GetClassNameW(hwnd, name, 80);
    if (wcscmp(name, p[0])) return TRUE;
    p[1] = hwnd;
    return FALSE;
}

static HWND child(const WCHAR *class)
{
    void *p[2] = { (void *)class, NULL };
    EnumChildWindows(frame, child_of_class, (LPARAM)p);
    return p[1];
}

static BOOL is_known(HWND hwnd)
{
    int i;
    for (i = 0; i < known_count; i++) if (known[i] == hwnd) return TRUE;
    return FALSE;
}

/* windows a person would call windows */
static BOOL CALLBACK new_window(HWND hwnd, LPARAM lparam)
{
    WCHAR title[200], name[80];
    RECT rc;

    GetClassNameW(hwnd, name, 80);
    GetWindowRect(hwnd, &rc);
    if (!IsWindowVisible(hwnd) || is_known(hwnd) || rc.right - rc.left < 80) return TRUE;
    if (!GetWindowTextW(hwnd, title, 200) && wcscmp(name, L"#32770")) return TRUE;   /* a dialog may lack its title */
    if (!wcscmp(name, L"tooltips_class32") || !wcscmp(name, L"Shell_TrayWnd")) return TRUE;
    *(HWND *)lparam = hwnd;
    return FALSE;
}

static BOOL CALLBACK remember(HWND hwnd, LPARAM lparam)
{
    if (known_count < 200 && IsWindowVisible(hwnd)) known[known_count++] = hwnd;
    return TRUE;
}

static void print_lines(const char *what, HWND hwnd)
{
    static WCHAR text[20000];
    WCHAR *line, *end;

    SendMessageTimeoutW(hwnd, WM_GETTEXT, 20000, (LPARAM)text, SMTO_ABORTIFHUNG, 5000, NULL);
    for (line = text; *line; line = end + 1)
    {
        if (!(end = wcschr(line, '\n'))) end = line + wcslen(line) - 1;
        else *end = 0;
        printf("%s: %ls\n", what, line);
    }
}

static void settle(void)
{
    Sleep(300);
    SendMessageTimeoutW(frame, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 10000, NULL);
}

static void before(void)
{
    known_count = 0;
    EnumWindows(remember, 0);
}

static void show(void)
{
    WCHAR text[300] = {0};
    HWND page = child(L"ControlPanelCategories"), status = child(L"msctls_statusbar32"), edit = child(L"ComboBoxEx32"), view = child(L"SysListView32");
    RECT rc = {0};

    GetWindowTextW(frame, text, 300);
    printf("title: %ls\n", text);
    if (edit) edit = (HWND)SendMessageW(edit, CBEM_GETEDITCONTROL, 0, 0);
    text[0] = 0;
    if (edit) SendMessageW(edit, WM_GETTEXT, 300, (LPARAM)text);
    printf("address: %ls\n", text);
    text[0] = 0;
    if (status) SendMessageW(status, WM_GETTEXT, 300, (LPARAM)text);
    printf("status: %ls\n", text);
    if (view) GetWindowRect(view, &rc);
    printf("icons: %s\n", view && IsWindowVisible(view) && rc.right > rc.left && rc.bottom > rc.top ? "shown" : "hidden");
    if (page && IsWindowVisible(page)) print_lines("page", page);
    else printf("no page\n");
    print_lines("pane", child(L"BrowserTaskPane"));
}

static void key(HWND page, WPARAM vk, int count)
{
    while (count--) SendMessageW(page, WM_KEYDOWN, vk, 1);
}

static void click(HWND hwnd, int x, int y)
{
    PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
}

/* where the pane draws its lines at 96 DPI and without a visual style (browser_taskpane.c, layout): the group heads are told by
 * their names, and a long name takes two rows */
static BOOL click_pane(const WCHAR *wanted)
{
    static WCHAR text[20000];
    HWND pane = child(L"BrowserTaskPane");
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    HDC hdc = CreateCompatibleDC(NULL);
    WCHAR *line;
    int y = 12, index = 0;
    RECT rc, calc;

    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ncm.lfMessageFont.lfWeight = FW_NORMAL;
    SelectObject(hdc, CreateFontIndirectW(&ncm.lfMessageFont));
    GetClientRect(pane, &rc);
    SendMessageW(pane, WM_GETTEXT, 20000, (LPARAM)text);
    for (line = wcstok(text, L"\n"); line; line = wcstok(NULL, L"\n"))
    {
        if (!wcscmp(line, L"Control Panel") || !wcscmp(line, L"See Also"))
        {
            if (index) y += 4 + 12;
            y += 25 + 8;
            continue;
        }
        index++;
        if (!wcscmp(line, wanted)) { click(pane, 40, y + 8); return TRUE; }
        if (wcsstr(line, L" (not available)")) *wcsstr(line, L" (not available)") = 0;   /* not drawn */
        SetRect(&calc, 0, 0, rc.right - 24 - 16 - 12, 0);
        DrawTextW(hdc, line, -1, &calc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        y += max(calc.bottom, 16) + 2 + 4;
    }
    return FALSE;
}

/* Tab as often as there are links that are not gray up to TEXT; a click beside every link first, so that none has the focus */
static BOOL open_link(HWND page, const WCHAR *wanted)
{
    static WCHAR text[20000];
    WCHAR *line;
    int links = 0, first = 1;

    SendMessageW(page, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(1, 1));
    SendMessageW(page, WM_LBUTTONUP, 0, MAKELPARAM(1, 1));
    SendMessageW(page, WM_GETTEXT, 20000, (LPARAM)text);
    for (line = wcstok(text, L"\n"); line; line = wcstok(NULL, L"\n"))
    {
        BOOL plain = first || !wcscmp(line, L"Pick a task...") || !wcscmp(line, L"or pick a Control Panel icon");

        first = 0;
        if (plain || wcsstr(line, L"(not available)")) continue;
        links++;
        if (wcscmp(line, wanted)) continue;
        key(page, VK_TAB, links);
        PostMessageW(page, WM_KEYDOWN, VK_RETURN, 1);
        return TRUE;
    }
    return FALSE;
}

static void opened(void)
{
    WCHAR title[200], page[200] = {0}, name[80];
    HWND hwnd = NULL, again = NULL;
    int i;

    for (i = 0; i < 100 && !hwnd; i++) { Sleep(150); EnumWindows(new_window, (LPARAM)&hwnd); }
    if (!hwnd) { printf("opened: nothing\n"); return; }
    Sleep(400);
    GetWindowTextW(hwnd, title, 200);
    GetClassNameW(hwnd, name, 80);
    if (!wcscmp(name, L"#32770"))
    {
        HWND sheet = (HWND)SendMessageW(hwnd, PSM_GETCURRENTPAGEHWND, 0, 0);
        if (sheet) GetWindowTextW(sheet, page, 200);
    }
    printf("opened: %ls%s%ls\n", title, page[0] ? " > " : "", page);
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    for (i = 0; i < 40 && IsWindow(hwnd); i++) Sleep(100);
    if (IsWindow(hwnd)) printf("ERROR it does not close\n");
    for (i = 0; i < 12 && !again; i++) { Sleep(100); EnumWindows(new_window, (LPARAM)&again); }
    if (again && again != hwnd)
    {
        GetWindowTextW(again, title, 200);
        printf("ERROR a second window: %ls\n", title);
        PostMessageW(again, WM_CLOSE, 0, 0);
    }
}

static void choose(int id)
{
    HWND hwnd = NULL, page, control = NULL;
    int i;

    for (i = 0; i < 100 && !control; i++)
    {
        Sleep(150);
        hwnd = NULL;
        EnumWindows(new_window, (LPARAM)&hwnd);
        if (hwnd && (page = (HWND)SendMessageW(hwnd, PSM_GETCURRENTPAGEHWND, 0, 0))) control = GetDlgItem(page, id);
    }
    if (!control) { printf("ERROR no control %d\n", id); return; }
    SendMessageW(control, BM_CLICK, 0, 0);
    PostMessageW(GetDlgItem(hwnd, IDOK), BM_CLICK, 0, 0);
    for (i = 0; i < 50 && IsWindow(hwnd); i++) Sleep(100);
    if (IsWindow(hwnd)) printf("ERROR the dialog stays\n");
    Sleep(500);
}

static void dismiss(const WCHAR *title)
{
    HWND box = FindWindowW(NULL, title);

    if (!box) return;   /* a box ends when the program does */
    PostMessageW(box, WM_COMMAND, IDOK, 0);
    PostMessageW(box, WM_CLOSE, 0, 0);
}

static void print_focus(void)
{
    GUITHREADINFO gui = { sizeof(gui) };
    WCHAR name[80] = {0};

    GetGUIThreadInfo(GetWindowThreadProcessId(frame, NULL), &gui);
    if (gui.hwndFocus) GetClassNameW(gui.hwndFocus, name, 80);
    printf("focus: %ls\n", name);
}

int main(int argc, char **argv)
{
    /* the numbers of browser.h: BACK_BUTTON and IDM_VIEW_REFRESH */
    static const struct { const char *name; UINT id; } commands[] =
        { { "back", 100 }, { "forward", 101 }, { "up", 102 }, { "refresh", 219 }, { "folderoptions", 223 } };
    WCHAR wanted[200];
    int i, j;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetProcessDPIAware();
    /* the only step that needs no folder window */
    if (argc == 3 && !strcmp(argv[1], "dismiss"))
    {
        MultiByteToWideChar(CP_UTF8, 0, argv[2], -1, wanted, 200);
        dismiss(wanted);
        return 0;
    }
    for (i = 0; i < 200 && !(frame = FindWindowW(L"CabinetWClass", NULL)); i++) Sleep(150);
    if (!frame) { printf("ERROR no folder window\n"); return 1; }
    for (i = 0; i < 100 && !child(L"SysListView32"); i++) Sleep(100);
    settle();
    for (i = 1; i < argc; i++)
    {
        const char *a = argv[i];
        HWND page = child(L"ControlPanelCategories");

        if (strcmp(a, "opened") && strcmp(a, "choose") && strcmp(a, "show")) before();
        if (!strcmp(a, "show")) show();
        else if (!strcmp(a, "opened")) opened();
        else if (!strcmp(a, "start-refresh")) PostMessageW(frame, WM_COMMAND, 219, 0);
        else if (!strcmp(a, "focus")) print_focus();
        else if ((!strcmp(a, "wait") || !strcmp(a, "dismiss")) && i + 1 < argc)
        {
            MultiByteToWideChar(CP_UTF8, 0, argv[++i], -1, wanted, 200);
            if (*a == 'd') dismiss(wanted);
            else for (j = 0; j < 100 && !FindWindowW(NULL, wanted); j++) Sleep(150);
            if (*a == 'w' && j == 100) printf("ERROR no window \"%ls\"\n", wanted);
        }
        else if (!strcmp(a, "close"))
        {
            PostMessageW(frame, WM_CLOSE, 0, 0);
            for (j = 0; j < 50 && IsWindow(frame); j++) Sleep(100);
            printf("closed: %s\n", IsWindow(frame) ? "no" : "yes");
        }
        else if (!strcmp(a, "choose") && i + 1 < argc) choose(atoi(argv[++i]));
        else if (!strcmp(a, "open") && i + 1 < argc)
        {
            MultiByteToWideChar(CP_UTF8, 0, argv[++i], -1, wanted, 200);
            /* the window may still be on its way to the page */
            for (j = 0; j < 30 && !(IsWindowVisible(page) && open_link(page, wanted)); j++) Sleep(100);
            if (j == 30) printf("ERROR no link \"%ls\" on the page\n", wanted);
        }
        else if (!strcmp(a, "type"))
        {
            static const BYTE keys[] = { VK_TAB, VK_RETURN, VK_BACK };
            WCHAR title[200];

            SetForegroundWindow(frame);
            for (j = 0; j < 3; j++)
            {
                settle();
                if (j == 2) { GetWindowTextW(frame, title, 200); printf("typed: %ls\n", title); }
                keybd_event(keys[j], 0, 0, 0);
                keybd_event(keys[j], 0, KEYEVENTF_KEYUP, 0);
            }
        }
        else if (!strcmp(a, "up-key"))
        {
            SendMessageW(page, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(1, 1));
            key(page, VK_UP, 1);
            PostMessageW(page, WM_KEYDOWN, VK_RETURN, 1);
        }
        else if (!strcmp(a, "click") && i + 2 < argc) { click(page, atoi(argv[i + 1]), atoi(argv[i + 2])); i += 2; }
        else if (!strcmp(a, "pane") && i + 1 < argc)
        {
            MultiByteToWideChar(CP_UTF8, 0, argv[++i], -1, wanted, 200);
            for (j = 0; j < 30 && !click_pane(wanted); j++) Sleep(100);
            if (j == 30) printf("ERROR no line \"%ls\" in the pane\n", wanted);
        }
        else if (!strcmp(a, "backspace")) SendMessageTimeoutW(page, WM_KEYDOWN, VK_BACK, 1, SMTO_ABORTIFHUNG, 20000, NULL);
        else if (!strcmp(a, "appback")) SendMessageTimeoutW(frame, WM_APPCOMMAND, (WPARAM)frame, MAKELPARAM(0, APPCOMMAND_BROWSER_BACKWARD), SMTO_ABORTIFHUNG, 20000, NULL);
        else if (!strcmp(a, "size") && i + 2 < argc) { SetWindowPos(frame, 0, 0, 0, atoi(argv[i + 1]), atoi(argv[i + 2]), SWP_NOZORDER); i += 2; }
        else if (!strcmp(a, "policy")) SendMessageTimeoutW(frame, WM_SETTINGCHANGE, 0, (LPARAM)L"Policy", SMTO_ABORTIFHUNG, 5000, NULL);
        else if (!strcmp(a, "bits"))
        {
            DWORD id;
            BOOL wow64 = FALSE;
            HANDLE process;

            GetWindowThreadProcessId(frame, &id);
            if (!(process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)) || !IsWow64Process(process, &wow64)) printf("ERROR no process\n");
            printf("bits: %d\n", wow64 ? 32 : 64);
        }
        else if (!strcmp(a, "scrolls"))
        {
            /* GetScrollInfo does not see into another process; the bar's style comes and goes with it */
            printf("scrolls: %s\n", GetWindowLongW(page, GWL_STYLE) & WS_VSCROLL ? "yes" : "no");
        }
        else
        {
            for (j = 0; j < 5 && strcmp(a, commands[j].name); j++) ;
            if (j == 5) { printf("ERROR unknown step %s\n", a); return 2; }
            if (j == 4) PostMessageW(frame, WM_COMMAND, commands[j].id, 0);   /* a dialog: it returns when that closes */
            else SendMessageTimeoutW(frame, WM_COMMAND, commands[j].id, 0, SMTO_ABORTIFHUNG, 20000, NULL);
        }
        settle();
    }
    return 0;
}
