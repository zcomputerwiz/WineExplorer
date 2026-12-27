/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* compat-layer-probe: for x11-compat-layers.sh (OS-136), the choices on a program's Compatibility page.
 *   page FILE [CHOICE...]   opens the properties of FILE, clicks these choices (256, 640, themes, admin) on the page and then OK;
 *                           prints the state of each before that: "off", "on", with "gray" when it cannot be clicked
 *   themes                  what a program can ask uxtheme: is a theme active, is this program themed, has a button a theme
 *   start FILE [ARGUMENT]   CreateProcess, and waits for the end: prints its exit code, or the error
 *   shell FILE              the same with ShellExecuteEx
 *   frame                   what dwmapi made of a window with a caption, and of one that extends its frame; they stay for 6 seconds
 *   screen [SECONDS]        the size of the screen for a program at its start, and at the end */
#include <windows.h>
#include <shlobj.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <stdio.h>
#include <wchar.h>
#include "../src/dlls/acppage/resource.h"

static const struct { const WCHAR *name; int id; } choices[] =
{
    { L"256", IDC_CHKRUNIN256COLORS },
    { L"640", IDC_CHKRUNIN640480RES },
    { L"themes", IDC_CHKDISABLEVISUALTHEMES },
    { L"admin", IDC_CHKRUNASADMIN },
};

static BOOL CALLBACK find_sheet( HWND hwnd, LPARAM lparam )
{
    DWORD pid;

    GetWindowThreadProcessId( hwnd, &pid );
    if (pid != GetCurrentProcessId() || !FindWindowExW( hwnd, NULL, WC_TABCONTROLW, NULL )) return TRUE;
    *(HWND *)lparam = hwnd;
    return FALSE;
}

static HWND find_page( HWND sheet )
{
    HWND page = NULL;

    while ((page = FindWindowExW( sheet, page, NULL, NULL )))
        if (GetDlgItem( page, IDC_CHKDISABLEVISUALTHEMES ) && GetDlgItem( page, IDC_CHKRUNASADMIN )) return page;
    return NULL;
}

static int do_page( int argc, WCHAR **argv )
{
    HWND sheet = NULL, page = NULL;
    int i, j;

    SHObjectProperties( NULL, SHOP_FILEPATH, argv[0], NULL );
    for (i = 0; i < 200 && !sheet; i++)
    {
        Sleep( 100 );
        EnumWindows( find_sheet, (LPARAM)&sheet );
    }
    if (!sheet) return printf( "no properties\n" ), 1;
    for (i = 0; i < 10 && !(page = find_page( sheet )); i++)
    {
        SendMessageW( sheet, PSM_SETCURSEL, i, 0 );
        Sleep( 200 );
    }
    if (!page) return printf( "no page\n" ), 1;
    for (i = 0; i < ARRAYSIZE(choices); i++)
    {
        HWND box = GetDlgItem( page, choices[i].id );
        printf( "%ls=%s%s ", choices[i].name, SendMessageW( box, BM_GETCHECK, 0, 0 ) == BST_CHECKED ? "on" : "off",
                IsWindowEnabled( box ) ? "" : ",gray" );
    }
    printf( "\n" );
    for (j = 1; j < argc; j++)
        for (i = 0; i < ARRAYSIZE(choices); i++)
            if (!wcscmp( argv[j], choices[i].name ) && IsWindowEnabled( GetDlgItem( page, choices[i].id )))
                SendMessageW( GetDlgItem( page, choices[i].id ), BM_CLICK, 0, 0 );
    Sleep( 200 );
    SendMessageW( sheet, PSM_PRESSBUTTON, PSBTN_OK, 0 );
    for (i = 0; i < 50 && IsWindow( sheet ); i++) Sleep( 100 );
    return 0;
}

static int do_themes(void)
{
    HWND hwnd = CreateWindowW( L"Static", L"compat-layer-probe", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, NULL, NULL );
    HTHEME theme = OpenThemeData( hwnd, L"Button" );

    printf( "active=%d app=%d button=%d\n", IsThemeActive() != 0, IsAppThemed() != 0, theme != NULL );
    return 0;
}

static int do_start( const WCHAR *file, const WCHAR *argument )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR cmd[1024];
    DWORD code = 0;

    swprintf( cmd, ARRAYSIZE(cmd), L"\"%ls\" %ls", file, argument );
    if (!CreateProcessW( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
        return printf( "error %lu\n", GetLastError() ), 1;
    WaitForSingleObject( pi.hProcess, INFINITE );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "exit code %lu\n", code );
    return 0;
}

static int do_shell( const WCHAR *file )
{
    SHELLEXECUTEINFOW info = { sizeof(info), SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI };
    DWORD code = 0;

    info.lpFile = file;
    info.lpParameters = L"exit";
    if (!ShellExecuteExW( &info )) return printf( "error %lu\n", GetLastError() ), 1;
    WaitForSingleObject( info.hProcess, INFINITE );
    GetExitCodeProcess( info.hProcess, &code );
    printf( "exit code %lu\n", code );
    return 0;
}

static int do_frame(void)
{
    static const MARGINS margins = { 0, 0, 40, 0 };
    HWND hwnd[2];
    DWORD end = GetTickCount() + 2000;
    MSG msg;
    int i;

    for (i = 0; i < 2; i++)
    {
        hwnd[i] = CreateWindowExW( WS_EX_TOPMOST, L"Static", i ? L"extended" : L"plain", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                   200 + 420 * i, 200, 380, 200, NULL, NULL, NULL, NULL );
        if (i) DwmExtendFrameIntoClientArea( hwnd[i], &margins );
    }
    for (i = 0; i < 2; i++, end += 4000)
    {
        while ((int)(end - GetTickCount()) > 0)
        {
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
            Sleep( 50 );
        }
        if (!i) printf( "plain %d,%d extended %d,%d\n", (int)(INT_PTR)GetPropW( hwnd[0], L"__wine_dwm_frame" ),
                        GetPropW( hwnd[0], L"__wine_dwm_alpha" ) != NULL, (int)(INT_PTR)GetPropW( hwnd[1], L"__wine_dwm_frame" ),
                        GetPropW( hwnd[1], L"__wine_dwm_alpha" ) != NULL );
        fflush( stdout );
    }
    return 0;
}

static int do_screen( int seconds )
{
    MSG msg;
    DWORD end = GetTickCount() + seconds * 1000;

    printf( "%dx%d", GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ));
    fflush( stdout );
    CreateWindowW( L"Static", L"compat-layer-screen", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, NULL, NULL );
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 50 );
    }
    printf( " %dx%d\n", GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ));
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    if (argc > 2 && !wcscmp( argv[1], L"page" )) return do_page( argc - 2, argv + 2 );
    if (argc > 1 && !wcscmp( argv[1], L"themes" )) return do_themes();
    if (argc > 2 && !wcscmp( argv[1], L"start" )) return do_start( argv[2], argc > 3 ? argv[3] : L"" );
    if (argc > 2 && !wcscmp( argv[1], L"shell" )) return do_shell( argv[2] );
    if (argc > 1 && !wcscmp( argv[1], L"frame" )) return do_frame();
    if (argc > 1 && !wcscmp( argv[1], L"screen" )) return do_screen( argc > 2 ? _wtoi( argv[2] ) : 0 );
    if (argc > 1 && !wcscmp( argv[1], L"exit" )) return 7;
    return 2;
}
