/*
 * metrics-change-probe.c: the sizes and fonts of windows in a program that runs while they change (BINT-96)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * metrics-change-probe.exe watch OUT.txt SECONDS   a window with a menu and a child with scroll bars. Writes its numbers each
 *                                                  time they change, until the time is over or the file OUT.txt.end is there
 * metrics-change-probe.exe watch OUT.txt SECONDS mixed   the same in a program that knows the scale, with one more window with a
 *                                                  menu, made in the context that does not; its numbers come last
 * metrics-change-probe.exe once OUT.txt            the numbers of a program that starts now
 * metrics-change-probe.exe set CAPTION SCROLL FONT FLAGS [BORDER]   SPI_SETNONCLIENTMETRICS with these sizes and this height of the
 *                                                  fonts; FLAGS as for SystemParametersInfo (3: saved and announced);
 *                                                  BORDER: the width of the sizing border, too
 * metrics-change-probe.exe touch                   WM_SETTINGCHANGE to all windows, as if the environment were another one
 * A line has what the system says (caption, small caption, menu, scroll bar, fonts of caption, menu and message) and what the
 * windows have: the place and size of the client area in the window, and that of the child in the child. After the second bar,
 * for other kinds of windows, the place and size of the window and the size of its client area: a child with scroll bars, a
 * child with a title bar, a maximized window, one of fixed size, a tool window, a popup without a title bar but with a scroll
 * bar, a hidden window, a minimized one (its normal place), one that keeps WM_SETTINGCHANGE and WM_THEMECHANGED from
 * DefWindowProc, one that makes its frame client area, one with its scroll bar on the left, and one written from right to left
 * (these two with the scroll bar's width in the client area's).
 * After the third bar the normal place of the maximized one, and a window that got its title bar by SetWindowLong alone, with the
 * number of WM_NCCALCSIZE it has seen.
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>

static HWND main_window, child, others[12], restyled, unaware;
static const char *names[] = { "scrolled", "mdi", "maximized", "fixed", "tool", "popup", "hidden", "minimized", "silent", "ownframe",
                               "leftscroll", "mirrored" };
static int restyled_calcs;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if ((msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED) && hwnd == others[8]) return 0;
    if (msg == WM_NCCALCSIZE && restyled && hwnd == restyled) restyled_calcs++;
    if (msg == WM_NCCALCSIZE && wp && GetPropA( hwnd, "ownframe" )) return 0;
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static HWND create( DWORD ex, DWORD style, int x, int y, HWND parent )
{
    return CreateWindowExW( ex, L"metrics-other", L"other", style, x, y, 300, 200, parent, 0, 0, NULL );
}

static void create_others(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"metrics-other";
    wc.hCursor = LoadCursorW( 0, (LPCWSTR)IDC_ARROW );
    RegisterClassW( &wc );
    others[0] = child;
    others[1] = create( 0, WS_CHILD | WS_VISIBLE | WS_CAPTION | WS_THICKFRAME, 50, 120, main_window );
    others[2] = create( 0, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MAXIMIZE, 20, 20, 0 );
    others[3] = create( 0, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, 520, 100, 0 );
    others[4] = create( WS_EX_TOOLWINDOW, WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_VISIBLE, 520, 320, 0 );
    others[5] = create( 0, WS_POPUP | WS_BORDER | WS_VSCROLL | WS_VISIBLE, 100, 420, 0 );
    others[6] = create( 0, WS_OVERLAPPEDWINDOW, 420, 420, 0 );
    others[7] = create( 0, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MINIMIZE, 60, 60, 0 );
    others[8] = create( 0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 0 );
    others[9] = create( 0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 240, 240, 0 );
    others[10] = create( WS_EX_LEFTSCROLLBAR, WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_VISIBLE, 280, 280, 0 );
    others[11] = create( WS_EX_LAYOUTRTL, WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_VISIBLE, 320, 320, 0 );
    restyled = create( 0, WS_POPUP | WS_VISIBLE, 700, 420, 0 );
    SetWindowLongW( restyled, GWL_STYLE, GetWindowLongW( restyled, GWL_STYLE ) | WS_CAPTION );
    SetPropA( others[9], "ownframe", (HANDLE)1 );
    SetWindowPos( others[9], 0, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
}

static void numbers( char *text )
{
    NONCLIENTMETRICSW m = { sizeof(m) };
    RECT rect, client, crect, cclient, item = { 0 };
    unsigned int i;
    LOGFONTW icon = { 0 };
    WINDOWPLACEMENT max = { sizeof(max) };

    SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0 );
    SystemParametersInfoW( SPI_GETICONTITLELOGFONT, sizeof(icon), &icon, 0 );
    GetWindowRect( main_window, &rect );
    GetClientRect( main_window, &client );
    MapWindowPoints( main_window, 0, (POINT *)&client, 2 );
    GetWindowRect( child, &crect );
    GetClientRect( child, &cclient );
    GetMenuItemRect( main_window, GetMenu( main_window ), 0, &item );
    sprintf( text, "caption %d %d small %d menu %d %d scroll %d %d border %d fonts %ls %ld %ls %ld %ls %ld icon %ls %ld | window %ldx%ld client at %ld,%ld %ldx%ld child %ldx%ld item %ldx%ld",
             m.iCaptionHeight, GetSystemMetrics( SM_CYCAPTION ), m.iSmCaptionHeight, m.iMenuHeight, GetSystemMetrics( SM_CYMENU ),
             m.iScrollWidth, GetSystemMetrics( SM_CXVSCROLL ), GetSystemMetrics( SM_CXFRAME ),
             m.lfCaptionFont.lfFaceName, m.lfCaptionFont.lfHeight, m.lfMenuFont.lfFaceName, m.lfMenuFont.lfHeight,
             m.lfMessageFont.lfFaceName, m.lfMessageFont.lfHeight, icon.lfFaceName, icon.lfHeight,
             rect.right - rect.left, rect.bottom - rect.top, client.left - rect.left, client.top - rect.top,
             client.right - client.left, client.bottom - client.top,
             (crect.right - crect.left) - cclient.right, (crect.bottom - crect.top) - cclient.bottom,
             item.right - item.left, item.bottom - item.top );
    strcat( text, " |" );
    for (i = 0; i < ARRAYSIZE( others ); i++)
    {
        WINDOWPLACEMENT place = { sizeof(place) };

        GetWindowRect( others[i], &rect );
        GetClientRect( others[i], &client );
        if (GetWindowPlacement( others[i], &place ) && i == 7) rect = place.rcNormalPosition;
        if (i >= 10) client.right += GetSystemMetrics( SM_CXVSCROLL );
        if (i < 2) MapWindowPoints( 0, main_window, (POINT *)&rect, 2 );
        sprintf( text + strlen( text ), " %s %ld,%ld %ldx%ld (%ldx%ld)", names[i], rect.left, rect.top, rect.right - rect.left,
                 rect.bottom - rect.top, client.right, client.bottom );
    }
    GetWindowPlacement( others[2], &max );
    GetWindowRect( restyled, &rect );
    GetClientRect( restyled, &client );
    sprintf( text + strlen( text ), " | normal %ld,%ld %ldx%ld restyled %ldx%ld (%ldx%ld) %d", max.rcNormalPosition.left, max.rcNormalPosition.top,
             max.rcNormalPosition.right - max.rcNormalPosition.left, max.rcNormalPosition.bottom - max.rcNormalPosition.top,
             rect.right - rect.left, rect.bottom - rect.top, client.right, client.bottom, restyled_calcs );
    if (!unaware) return;
    GetWindowRect( unaware, &rect );
    GetClientRect( unaware, &client );
    GetMenuItemRect( unaware, GetMenu( unaware ), 0, &item );
    sprintf( text + strlen( text ), " unaware %ld,%ld %ldx%ld (%ldx%ld) item %ldx%ld", rect.left, rect.top, rect.right - rect.left,
             rect.bottom - rect.top, client.right, client.bottom, item.right - item.left, item.bottom - item.top );
}

int main( int argc, char **argv )
{
    char last[2048] = "", now[2048], end[MAX_PATH];
    HMENU menu = CreateMenu();
    DWORD start = GetTickCount();
    BOOL watch;
    FILE *out;
    MSG msg;

    if (argc == 2 && !strcmp( argv[1], "touch" ))
        return !SendMessageTimeoutW( HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 2000, NULL );
    if (argc >= 6 && !strcmp( argv[1], "set" ))
    {
        NONCLIENTMETRICSW m = { sizeof(m) };
        SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0 );
        m.iCaptionHeight = m.iCaptionWidth = m.iSmCaptionHeight = m.iSmCaptionWidth = m.iMenuHeight = m.iMenuWidth = atoi( argv[2] );
        m.iScrollWidth = m.iScrollHeight = atoi( argv[3] );
        m.lfCaptionFont.lfHeight = m.lfMenuFont.lfHeight = m.lfMessageFont.lfHeight = -atoi( argv[4] );
        if (argc > 6) m.iBorderWidth = atoi( argv[6] );
        return !SystemParametersInfoW( SPI_SETNONCLIENTMETRICS, sizeof(m), &m, atoi( argv[5] ));
    }
    if (argc < 3 || !(out = fopen( argv[2], "w" ))) return 2;
    watch = !strcmp( argv[1], "watch" );
    if (argc > 4 && !strcmp( argv[4], "mixed" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );
    else argc = 4;
    snprintf( end, sizeof(end), "%s.end", argv[2] );
    AppendMenuA( menu, MF_STRING, 1, "A longer word" );
    main_window = CreateWindowA( "static", "metrics", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300, 0, menu, 0, NULL );
    child = CreateWindowA( "edit", "text", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE, 10, 10, 200, 100, main_window, 0, 0, NULL );
    create_others();
    if (argc > 4)
    {
        DPI_AWARENESS_CONTEXT context = SetThreadDpiAwarenessContext( DPI_AWARENESS_CONTEXT_UNAWARE );
        HMENU other = CreateMenu();

        AppendMenuA( other, MF_STRING, 1, "A longer word" );
        unaware = CreateWindowA( "static", "unaware", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 400, 60, 300, 200, 0, other, 0, NULL );
        SetThreadDpiAwarenessContext( context );
    }
    do
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        numbers( now );
        if (strcmp( now, last )) { fprintf( out, "%s\n", now ); fflush( out ); strcpy( last, now ); }
        Sleep( 50 );
    } while (watch && GetTickCount() - start < 1000 * atoi( argv[3] ) && GetFileAttributesA( end ) == INVALID_FILE_ATTRIBUTES);
    fclose( out );
    return 0;
}
