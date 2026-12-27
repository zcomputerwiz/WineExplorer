/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* mouse-options-probe: for x11-mouse-options.sh (OS-136), what Mouse Properties > Pointer Options sets.
 *   set vanish|sonar 0|1    the setting, as the page saves it
 *   get                     both
 *   edit                    a window at 100,100 with a multiline edit control of 400 x 200 and a button below it, for 120 seconds; prints
 *                           the module whose edit control it is. With common controls 6 when it is built with their manifest. */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>

static int do_edit(void)
{
    WNDCLASSW class = { 0 };
    WCHAR module[MAX_PATH] = L"";
    HWND hwnd, edit;
    HMODULE owner;
    MSG msg;

    InitCommonControls();
    class.lpfnWndProc = DefWindowProcW;
    class.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    class.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    class.lpszClassName = L"mouse-options-probe";
    RegisterClassW( &class );
    hwnd = CreateWindowW( class.lpszClassName, L"mouse-options-probe", WS_POPUP | WS_VISIBLE, 100, 100, 400, 300, NULL, NULL, NULL, NULL );
    edit = CreateWindowW( L"Edit", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 0, 400, 200, hwnd, NULL, NULL, NULL );
    CreateWindowW( L"Button", L"button", WS_CHILD | WS_VISIBLE, 0, 200, 400, 100, hwnd, NULL, NULL, NULL );
    SetForegroundWindow( hwnd );
    SetFocus( edit );
    if (GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (const WCHAR *)GetClassLongPtrW( edit, GCLP_WNDPROC ), &owner ))
        GetModuleFileNameW( owner, module, MAX_PATH );
    printf( "%s\n", wcsstr( module, L"6.0" ) ? "common controls 6" : "user32" );
    fflush( stdout );
    SetTimer( hwnd, 1, 120000, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 ) && msg.message != WM_TIMER)
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    BOOL vanish = -1, sonar = -1;

    if (argc > 1 && !wcscmp( argv[1], L"edit" )) return do_edit();
    if (argc > 3 && !wcscmp( argv[1], L"set" ))
        return !SystemParametersInfoW( wcscmp( argv[2], L"sonar" ) ? SPI_SETMOUSEVANISH : SPI_SETMOUSESONAR, 0,
                                       (void *)(ULONG_PTR)_wtoi( argv[3] ), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE );
    SystemParametersInfoW( SPI_GETMOUSEVANISH, 0, &vanish, 0 );
    SystemParametersInfoW( SPI_GETMOUSESONAR, 0, &sonar, 0 );
    printf( "vanish=%d sonar=%d\n", vanish, sonar );
    return 0;
}
