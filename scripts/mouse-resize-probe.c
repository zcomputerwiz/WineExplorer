/*
 * mouse-resize-probe: a window that says where it is, for tests that drag its edges with the mouse
 *
 * Copyright 2026 WineExplorer contributors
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

/* mouse-resize-probe SECONDS [limit | narrower | plain | slow | late | behind | heavy | refuse | snap | hop | aware | bare] [unaware]:
 * a window of 400x300 at 400,250 with a blue client area. Prints a line
 * "window L T R B client L T R B" whenever its place or size has changed, and "enter" and "exit" for WM_ENTERSIZEMOVE and
 * WM_EXITSIZEMOVE, "active 1" and "active 0" for WM_ACTIVATE, "key" for WM_CHAR.
 * limit: WM_GETMINMAXINFO allows 300x200 to 500x400.
 * narrower: 50 ms after a resize it takes 10 pixels off its width and keeps its place, as a program with a size of its own does.
 * slow: it takes 40 ms after each new size, so that it is a step behind the mouse; late: from its second resize on it takes 40 ms
 * before each, so that its picture has the size of a step before. behind: both, from the first one on.
 * heavy: it takes 40 ms for each new place.
 * After its first three seconds, refuse: it stays where it is; snap: its left edge goes to the next multiple of 50; hop: a
 * second after it has come to a new place it moves by 90,70, and back again after half a second. aware: the program knows
 * the DPI of each monitor and answers WM_DPICHANGED (a line "dpi N") with the place it is given.
 * unaware: the program knows nothing of the DPI, so Wine enlarges it when the DPI is more than 96; what is printed is in
 * pixels of the screen all the same.
 * bare: a window without a frame, dragged by its upper edge; nothing changes its size when a monitor gets another scale.
 * Build: x86_64-w64-mingw32-gcc -municode -o mouse-resize-probe.exe mouse-resize-probe.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static BOOL limit, narrower, slow, late, behind, heavy, refuse, snap, hop, bare;
static unsigned int resizes;
static DWORD start, dpi = 96;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    switch (msg)
    {
    case WM_GETMINMAXINFO:
        if (limit)
        {
            MINMAXINFO *info = (MINMAXINFO *)lparam;
            info->ptMinTrackSize.x = 300;
            info->ptMinTrackSize.y = 200;
            info->ptMaxTrackSize.x = 500;
            info->ptMaxTrackSize.y = 400;
        }
        return 0;
    case WM_WINDOWPOSCHANGING:
    {
        WINDOWPOS *pos = (WINDOWPOS *)lparam;
        if (behind || (late && resizes > 1)) Sleep( 40 );
        if (pos->flags & SWP_NOMOVE) break;
        if (heavy) Sleep( 40 );
        if (GetTickCount() - start < 3000) break;
        if (refuse) pos->flags |= SWP_NOMOVE;
        if (snap) pos->x = (pos->x + 25) / 50 * 50;
        break;
    }
    case WM_NCHITTEST:
    {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        if (!bare) break;
        ScreenToClient( hwnd, &pt );
        return pt.y < 30 ? HTCAPTION : HTCLIENT;
    }
    case WM_DPICHANGED:
    {
        const RECT *r = (const RECT *)lparam;
        printf( "dpi %u\n", LOWORD(wparam) );
        SetWindowPos( hwnd, 0, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE );
        return 0;
    }
    case WM_SIZE: if (slow || behind) Sleep( 40 ); break;
    case WM_ENTERSIZEMOVE: printf( "enter\n" ); resizes++; break;
    case WM_EXITSIZEMOVE: printf( "exit\n" ); if (narrower) SetTimer( hwnd, 1, 50, NULL ); break;
    case WM_TIMER:
    {
        RECT rect;
        KillTimer( hwnd, 1 );
        GetWindowRect( hwnd, &rect );
        SetWindowPos( hwnd, 0, 0, 0, rect.right - rect.left - 10, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
        return 0;
    }
    case WM_ACTIVATE: printf( "active %d\n", LOWORD(wparam) != WA_INACTIVE ); break;
    case WM_CHAR: printf( "key\n" ); break;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .style = CS_HREDRAW | CS_VREDRAW, .lpfnWndProc = proc, .lpszClassName = L"mouse-resize-probe" };
    RECT last = {0}, last_client = {0};
    DWORD end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 60) * 1000;
    DWORD moved = 0;
    POINT rest = { 400, 250 };
    HWND hwnd;
    MSG msg;

    setvbuf( stdout, NULL, _IONBF, 0 );
    limit = argc > 2 && !wcscmp( argv[2], L"limit" );
    narrower = argc > 2 && !wcscmp( argv[2], L"narrower" );
    slow = argc > 2 && !wcscmp( argv[2], L"slow" );
    late = argc > 2 && !wcscmp( argv[2], L"late" );
    behind = argc > 2 && !wcscmp( argv[2], L"behind" );
    heavy = argc > 2 && !wcscmp( argv[2], L"heavy" );
    refuse = argc > 2 && !wcscmp( argv[2], L"refuse" );
    snap = argc > 2 && !wcscmp( argv[2], L"snap" );
    hop = argc > 2 && !wcscmp( argv[2], L"hop" );
    bare = argc > 2 && !wcscmp( argv[2], L"bare" );
    if (argc > 2 && !wcscmp( argv[2], L"aware" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    else if (argc > 3 && !wcscmp( argv[3], L"unaware" ))
    {
        DPI_AWARENESS_CONTEXT context = SetThreadDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );
        dpi = GetDpiForSystem();
        SetThreadDpiAwarenessContext( context );
    }
    else if (argc > 2 && !limit) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );   /* so Wine does not enlarge it */
    start = GetTickCount();
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    wc.hbrBackground = CreateSolidBrush( RGB( 0, 0, 255 ));
    RegisterClassW( &wc );
    hwnd = CreateWindowW( wc.lpszClassName, L"Resize", (bare ? WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX : WS_OVERLAPPEDWINDOW) | WS_VISIBLE, 400, 250, 400, 300, 0, 0, wc.hInstance, 0 );
    SetForegroundWindow( hwnd );
    while ((int)(end - GetTickCount()) > 0 && IsWindow( hwnd ))
    {
        RECT rect, client;

        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        GetWindowRect( hwnd, &rect );
        GetClientRect( hwnd, &client );
        MapWindowPoints( hwnd, 0, (POINT *)&client, 2 );
        if (!EqualRect( &rect, &last ) || !EqualRect( &client, &last_client ))
        {
#define PX( n ) MulDiv( n, dpi, 96 )
            printf( "window %d %d %d %d client %d %d %d %d\n", PX( rect.left ), PX( rect.top ), PX( rect.right ), PX( rect.bottom ),
                    PX( client.left ), PX( client.top ), PX( client.right ), PX( client.bottom ));
            last = rect;
            last_client = client;
            moved = GetTickCount();
        }
        if (hop && (rect.left != rest.x || rect.top != rest.y) && GetTickCount() - moved > 1000)
        {
            rest.x = rect.left;
            rest.y = rect.top;
            printf( "hop\n" );
            SetWindowPos( hwnd, 0, rect.left + 90, rect.top + 70, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
            for (moved = GetTickCount(); GetTickCount() - moved < 500; Sleep( 10 ))
                while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
            SetWindowPos( hwnd, 0, rect.left, rect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
            printf( "back\n" );
        }
        Sleep( 10 );
    }
    return 0;
}
