/*
 * A window that x11-two-monitors.sh drives: it reads one command a line from a file and answers in another.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static POINT click = { -99999, -99999 };
static BOOL over_both;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    if (msg == WM_LBUTTONDOWN)
    {
        click.x = (short)LOWORD( lp );
        click.y = (short)HIWORD( lp );
        ClientToScreen( hwnd, &click );
    }
    if (msg == WM_GETMINMAXINFO && over_both)
    {
        /* the frame outside, as DefWindowProc has it */
        MINMAXINFO *info = (MINMAXINFO *)lp;
        info->ptMaxSize.x += GetSystemMetrics( SM_CXVIRTUALSCREEN ) - GetSystemMetrics( SM_CXSCREEN );
        info->ptMaxTrackSize.x = max( info->ptMaxTrackSize.x, info->ptMaxSize.x );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void put_rect( FILE *f, const char *name, const RECT *r )
{
    fprintf( f, "%s %ld,%ld,%ld,%ld\n", name, r->left, r->top, r->right, r->bottom );
}

static BOOL CALLBACK put_monitor( HMONITOR monitor, HDC dc, RECT *rect, LPARAM lp )
{
    MONITORINFO info = { sizeof(info) };

    GetMonitorInfoW( monitor, &info );
    put_rect( (FILE *)lp, info.dwFlags & MONITORINFOF_PRIMARY ? "primary" : "monitor", &info.rcMonitor );
    put_rect( (FILE *)lp, info.dwFlags & MONITORINFOF_PRIMARY ? "primarywork" : "monitorwork", &info.rcWork );
    return TRUE;
}

static LONG change = -99;   /* what ChangeDisplaySettings returned */

static void report( HWND hwnd, const WCHAR *path )
{
    FILE *f = _wfopen( path, L"w" );
    HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), view = FindWindowW( L"SHELLDLL_DefView", NULL );
    DEVMODEW mode = { .dmSize = sizeof(mode) };
    DISPLAY_DEVICEW device = { sizeof(device) };
    RECT rect;
    int i;

    if (!f) return;
    GetWindowRect( hwnd, &rect );
    put_rect( f, "window", &rect );
    fprintf( f, "change %ld\n", change );
    fprintf( f, "zoomed %d\nclick %ld,%ld\nmonitors %d\n", !!IsZoomed( hwnd ), click.x, click.y, GetSystemMetrics( SM_CMONITORS ));
    fprintf( f, "virtual %d,%d,%d,%d\n", GetSystemMetrics( SM_XVIRTUALSCREEN ), GetSystemMetrics( SM_YVIRTUALSCREEN ),
             GetSystemMetrics( SM_CXVIRTUALSCREEN ), GetSystemMetrics( SM_CYVIRTUALSCREEN ));
    EnumDisplayMonitors( NULL, NULL, put_monitor, (LPARAM)f );
    if (GetWindowRect( tray, &rect )) put_rect( f, "tray", &rect );
    if (GetWindowRect( view, &rect )) put_rect( f, "view", &rect );
    for (i = 0; EnumDisplayDevicesW( NULL, i, &device, 0 ); i++)
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
            EnumDisplaySettingsW( device.DeviceName, ENUM_CURRENT_SETTINGS, &mode ))
            fprintf( f, "mode%d %lux%lu,%ld,%ld\n", i + 1, mode.dmPelsWidth, mode.dmPelsHeight,
                     mode.dmPosition.x, mode.dmPosition.y );
    fclose( f );
}

/* Display Properties, in its own process: the ids are those of desk.cpl's resource.h */
#define ID_DISPLAY_LABEL 2401
#define ID_RES_SLIDER    2402
#define ID_RES_TEXT      2403
#define ID_DISPLAY_COMBO 2406
#define ID_APPLY_NOW     0x3021

static HWND settings_page(void)
{
    HWND dialog = FindWindowW( L"#32770", L"Display Properties" ), page = NULL;

    while ((page = FindWindowExW( dialog, page, L"#32770", NULL )) && !GetDlgItem( page, ID_DISPLAY_COMBO )) ;
    return dialog ? page : NULL;
}

static void report_settings( const WCHAR *path )
{
    FILE *f = _wfopen( path, L"w" );
    HWND page = settings_page(), combo = GetDlgItem( page, ID_DISPLAY_COMBO ), slider = GetDlgItem( page, ID_RES_SLIDER );
    WCHAR text[300] = L"";
    RECT rect;
    int i;

    if (!f) return;
    if (page)
    {
        fprintf( f, "list %d\nlabel %d\ncount %d\nchosen %d\nmodes %d\n", IsWindowVisible( combo ),
                 IsWindowVisible( GetDlgItem( page, ID_DISPLAY_LABEL )), (int)SendMessageW( combo, CB_GETCOUNT, 0, 0 ),
                 (int)SendMessageW( combo, CB_GETCURSEL, 0, 0 ) + 1, (int)SendMessageW( slider, TBM_GETRANGEMAX, 0, 0 ) + 1 );
        for (i = 0; i < (int)SendMessageW( combo, CB_GETCOUNT, 0, 0 ); i++)
        {
            SendMessageW( combo, CB_GETLBTEXT, i, (LPARAM)text );
            fprintf( f, "name%d %ls\n", i + 1, text );
        }
        SendDlgItemMessageW( page, ID_RES_TEXT, WM_GETTEXT, ARRAYSIZE( text ), (LPARAM)text );
        fprintf( f, "resolution %ls\napply %d\n", text, IsWindowEnabled( GetDlgItem( GetParent( page ), ID_APPLY_NOW )));
        GetWindowRect( GetParent( page ), &rect );
        put_rect( f, "dialog", &rect );
        GetWindowRect( GetDlgItem( page, 2400 /* IDC_SET_MONITOR_IMG */ ), &rect );
        put_rect( f, "picture", &rect );
    }
    fprintf( f, "question %d\nend\n", FindWindowW( L"#32770", L"Monitor Settings" ) != NULL );
    fclose( f );
}

/* moves the slider to the mode with this text, as "1024 by 768" */
static void choose_resolution( const char *wanted )
{
    HWND page = settings_page(), slider = GetDlgItem( page, ID_RES_SLIDER );
    int i, max = SendMessageW( slider, TBM_GETRANGEMAX, 0, 0 );
    WCHAR text[300], want[100];

    swprintf( want, ARRAYSIZE( want ), L"%hs pixels", wanted );
    for (i = 0; i <= max; i++)
    {
        SendMessageW( slider, TBM_SETPOS, TRUE, i );
        SendMessageW( page, WM_HSCROLL, MAKEWPARAM( TB_ENDTRACK, 0 ), (LPARAM)slider );
        SendDlgItemMessageW( page, ID_RES_TEXT, WM_GETTEXT, ARRAYSIZE( text ), (LPARAM)text );
        if (!lstrcmpW( text, want )) break;
    }
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ), .lpszClassName = L"two_monitors",
                      .hbrBackground = CreateSolidBrush( RGB( 255, 0, 255 )), .hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW ) };
    WCHAR temp[MAX_PATH];
    HWND hwnd;
    MSG msg;

    if (argc != 3) return 2;
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( 0, cls.lpszClassName, L"Two monitors", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300,
                            NULL, NULL, cls.hInstance, NULL );
    for (;;)
    {
        DWORD end = GetTickCount() + 100;
        char line[100] = "";
        FILE *f;
        int x, y, w, h;

        while ((int)(end - GetTickCount()) > 0)
        {
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 20, QS_ALLINPUT );
            while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
            {
                if (msg.message == WM_QUIT) return 0;
                TranslateMessage( &msg );
                DispatchMessageW( &msg );
            }
        }
        if (!(f = _wfopen( argv[1], L"r" ))) continue;
        if (!fgets( line, sizeof(line), f )) line[0] = 0;
        fclose( f );
        DeleteFileW( argv[1] );
        if (sscanf( line, "move %d %d %d %d", &x, &y, &w, &h ) == 4) SetWindowPos( hwnd, HWND_TOP, x, y, w, h, 0 );
        else if (!strncmp( line, "max", 3 )) ShowWindow( hwnd, SW_MAXIMIZE );
        else if (!strncmp( line, "both", 4 ))   /* maximized over both monitors, side by side, the primary on the left */
        {
            over_both = TRUE;
            ShowWindow( hwnd, SW_MAXIMIZE );
            over_both = FALSE;
        }
        else if (!strncmp( line, "normal", 6 ))
        {
            if (GetWindowLongW( hwnd, GWL_STYLE ) & WS_POPUP) SetWindowLongW( hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE );
            ShowWindow( hwnd, SW_SHOWNORMAL );
        }
        else if (!strncmp( line, "full", 4 ))
        {
            MONITORINFO info = { sizeof(info) };
            GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info );
            SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
            SetWindowPos( hwnd, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                          info.rcMonitor.bottom - info.rcMonitor.top, SWP_FRAMECHANGED );
        }
        else if (sscanf( line, "mode %d %d", &x, &y ) == 2)
        {
            DEVMODEW mode = { .dmSize = sizeof(mode), .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT, .dmPelsWidth = x, .dmPelsHeight = y };
            change = ChangeDisplaySettingsW( &mode, 0 );
        }
        else if (!strncmp( line, "span", 4 ) || !strncmp( line, "primary", 7 ))
        {
            /* as programs do that know only the system metrics */
            BOOL span = line[0] == 's';
            SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
            SetWindowPos( hwnd, HWND_TOP, span ? GetSystemMetrics( SM_XVIRTUALSCREEN ) : 0, span ? GetSystemMetrics( SM_YVIRTUALSCREEN ) : 0,
                          GetSystemMetrics( span ? SM_CXVIRTUALSCREEN : SM_CXSCREEN ), GetSystemMetrics( span ? SM_CYVIRTUALSCREEN : SM_CYSCREEN ),
                          SWP_FRAMECHANGED );
        }
        else if (!strncmp( line, "report", 6 ))
        {
            swprintf( temp, MAX_PATH, L"%ls.tmp", argv[2] );
            report( hwnd, temp );
            MoveFileExW( temp, argv[2], MOVEFILE_REPLACE_EXISTING );
        }
        else if (!strncmp( line, "settings-report", 15 ))
        {
            swprintf( temp, MAX_PATH, L"%ls.tmp", argv[2] );
            report_settings( temp );
            MoveFileExW( temp, argv[2], MOVEFILE_REPLACE_EXISTING );
        }
        else if (sscanf( line, "settings-monitor %d", &x ) == 1)
        {
            HWND page = settings_page(), combo = GetDlgItem( page, ID_DISPLAY_COMBO );
            SendMessageW( combo, CB_SETCURSEL, x - 1, 0 );
            SendMessageW( page, WM_COMMAND, MAKEWPARAM( ID_DISPLAY_COMBO, CBN_SELCHANGE ), (LPARAM)combo );
        }
        else if (!strncmp( line, "settings-resolution ", 20 ))
        {
            line[strcspn( line, "\r\n" )] = 0;
            choose_resolution( line + 20 );
        }
        else if (!strncmp( line, "settings-apply", 14 ))
            PostMessageW( GetDlgItem( GetParent( settings_page() ), ID_APPLY_NOW ), BM_CLICK, 0, 0 );
        else if (!strncmp( line, "settings-close", 14 )) PostMessageW( GetParent( settings_page() ), WM_CLOSE, 0, 0 );
        else if (!strncmp( line, "answer-", 7 ))
            PostMessageW( FindWindowW( L"#32770", L"Monitor Settings" ), WM_COMMAND, line[7] == 'y' ? IDYES : IDNO, 0 );
        else if (!strncmp( line, "quit", 4 )) return 0;
    }
}
