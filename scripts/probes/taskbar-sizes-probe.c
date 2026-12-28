/*
 * taskbar-sizes-probe.c: the sizes of the taskbar and the Start menu of Windows XP, at 96, 120 and 144 DPI (docs/FLUENT_TASKBAR.md)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * taskbar-sizes-probe.exe OUT.txt
 *
 * It changes no settings. It opens four windows of its own and the Start menu (closed again), and writes numbers: the metrics, the
 * place of every window in the taskbar and in the Start menu, and the buttons of the toolbars in the taskbar. About ten seconds.
 *
 * Build (Debian's MinGW; runs on Windows XP):
 *   i686-w64-mingw32-gcc -O2 -mwindows -Wl,--major-os-version=5,--minor-os-version=1,--major-subsystem-version=5,--minor-subsystem-version=1
 *       -o taskbar-sizes-probe.exe taskbar-sizes-probe.c -lgdi32 -luser32
 */
#define _WIN32_WINNT 0x0501
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static FILE *out;

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

/* the buttons of a toolbar of another process: the rectangle comes through memory over there */
static void toolbar_buttons( HWND hwnd, int depth )
{
    DWORD pid;
    HANDLE process;
    int i, count = SendMessageW( hwnd, TB_BUTTONCOUNT, 0, 0 );
    DWORD size = SendMessageW( hwnd, TB_GETBUTTONSIZE, 0, 0 ), padding = SendMessageW( hwnd, TB_GETPADDING, 0, 0 );
    RECT rect, *remote;
    SIZE_T done;

    fprintf( out, "%*sbuttons %d, size %dx%d, padding %dx%d\n", depth * 2, "", count, LOWORD(size), HIWORD(size), LOWORD(padding), HIWORD(padding) );
    GetWindowThreadProcessId( hwnd, &pid );
    if (!(process = OpenProcess( PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, pid ))) return;
    if ((remote = VirtualAllocEx( process, NULL, sizeof(*remote), MEM_COMMIT, PAGE_READWRITE )))
    {
        for (i = 0; i < count && i < 40; i++)
            if (SendMessageW( hwnd, TB_GETITEMRECT, i, (LPARAM)remote ) && ReadProcessMemory( process, remote, &rect, sizeof(rect), &done ))
                fprintf( out, "%*s  %d: %ld,%ld %ldx%ld\n", depth * 2, "", i, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top );
        VirtualFreeEx( process, remote, 0, MEM_RELEASE );
    }
    CloseHandle( process );
}

static void tree( HWND hwnd, int depth )
{
    WCHAR name[80];
    RECT rect;
    HWND child;
    HFONT font;
    LOGFONTW lf;

    GetClassNameW( hwnd, name, 80 );
    GetWindowRect( hwnd, &rect );
    fprintf( out, "%*s%ls %ld,%ld %ldx%ld%s", depth * 2, "", name, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
             IsWindowVisible( hwnd ) ? "" : " hidden" );
    if ((font = (HFONT)SendMessageW( hwnd, WM_GETFONT, 0, 0 )) && GetObjectW( font, sizeof(lf), &lf ))
        fprintf( out, " font %ls %ld weight %ld", lf.lfFaceName, lf.lfHeight, lf.lfWeight );
    fprintf( out, "\n" );
    if (!lstrcmpW( name, L"ToolbarWindow32" )) toolbar_buttons( hwnd, depth + 1 );
    for (child = GetWindow( hwnd, GW_CHILD ); child; child = GetWindow( child, GW_HWNDNEXT )) tree( child, depth + 1 );
}

static BOOL CALLBACK top_level( HWND hwnd, LPARAM taskbar )
{
    DWORD pid, shell;

    GetWindowThreadProcessId( hwnd, &pid );
    GetWindowThreadProcessId( (HWND)taskbar, &shell );
    if (pid == shell && hwnd != (HWND)taskbar && IsWindowVisible( hwnd )) tree( hwnd, 0 );
    return TRUE;
}

int WINAPI WinMain( HINSTANCE instance, HINSTANCE previous, char *cmdline, int show )
{
    static const WCHAR *titles[] = { L"Alpha window", L"Beta window", L"Gamma window", L"Delta window with a title that is much too long for its button" };
    HWND taskbar = FindWindowW( L"Shell_TrayWnd", NULL );
    NONCLIENTMETRICSW ncm;
    WNDCLASSW wc = { 0 };
    RECT work;
    HDC hdc;
    int i;

    if (!(out = fopen( cmdline, "w" ))) return 1;
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0 );
    hdc = GetDC( 0 );
    fprintf( out, "dpi %d screen %dx%d work area %ld,%ld %ldx%ld\n", GetDeviceCaps( hdc, LOGPIXELSX ), GetSystemMetrics( SM_CXSCREEN ),
             GetSystemMetrics( SM_CYSCREEN ), work.left, work.top, work.right - work.left, work.bottom - work.top );
    ReleaseDC( 0, hdc );
    fprintf( out, "caption %d menu %d frame %d edge %d small icon %d icon %d caption font %ld menu font %ld\n", GetSystemMetrics( SM_CYCAPTION ),
             GetSystemMetrics( SM_CYMENU ), GetSystemMetrics( SM_CYFRAME ), GetSystemMetrics( SM_CYEDGE ), GetSystemMetrics( SM_CXSMICON ),
             GetSystemMetrics( SM_CXICON ), ncm.lfCaptionFont.lfHeight, ncm.lfMenuFont.lfHeight );
    if (!taskbar) { fprintf( out, "no taskbar\nDONE\n" ); fclose( out ); return 1; }

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW( NULL, (WCHAR *)IDI_APPLICATION );
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"TaskbarSizesProbe";
    RegisterClassW( &wc );
    for (i = 0; i < 4; i++)
        CreateWindowW( wc.lpszClassName, titles[i], WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300 + 30 * i, 60 + 30 * i, 300, 150, 0, 0, instance, NULL );
    pump( 3000 );
    fprintf( out, "taskbar\n" );
    tree( taskbar, 0 );

    /* the Start menu, by its key */
    keybd_event( VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY, 0 );
    keybd_event( VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0 );
    pump( 2500 );
    fprintf( out, "windows of the shell with the Start menu open\n" );
    EnumWindows( top_level, (LPARAM)taskbar );
    keybd_event( VK_ESCAPE, 0, 0, 0 );
    keybd_event( VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0 );
    pump( 500 );
    fprintf( out, "DONE\n" );
    fclose( out );
    return 0;
}
