/*
 * What arrives in the text field of a dialog
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * altgr-probe.exe SECONDS LOG [late]: a window with a text field, whose messages go through IsDialogMessage as a dialog's do.
 * Each change of the text is a line "TEXT" with its characters in hexadecimal; the last one is "RESULT" with the same.
 * late: the program uses a DC of the screen only ("LOADED"), and makes its window when the file LOG.go is there.
 * Build: x86_64-w64-mingw32-gcc -mwindows -o altgr-probe.exe altgr-probe.c
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static FILE *out;
static HWND edit;

static void show( const char *what )
{
    WCHAR text[64];
    int i, len = GetWindowTextW( edit, text, ARRAYSIZE(text) );
    fprintf( out, "%s", what );
    for (i = 0; i < len; i++) fprintf( out, " %04x", text[i] );
    fprintf( out, "\n" );
    fflush( out );
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_COMMAND && HIWORD(wp) == EN_CHANGE && (HWND)lp == edit) show( "TEXT" );
    if (msg == WM_SETFOCUS) SetFocus( edit );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    WNDCLASSW cls = { .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ), .lpszClassName = L"altgr probe",
                      .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1) };
    char go[MAX_PATH];
    DWORD end;
    HWND hwnd;
    MSG msg;

    if (argc < 3 || !(out = fopen( argv[2], "w" ))) return 2;
    if (argc > 3)
    {
        HDC hdc = GetDC( 0 );
        GetPixel( hdc, 0, 0 );
        ReleaseDC( 0, hdc );
        fprintf( out, "LOADED\n" );
        fflush( out );
        snprintf( go, sizeof(go), "%s.go", argv[2] );
        while (GetFileAttributesA( go ) == INVALID_FILE_ATTRIBUTES) Sleep( 100 );
    }
    end = GetTickCount() + atoi( argv[1] ) * 1000;
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( WS_EX_CONTROLPARENT, cls.lpszClassName, L"altgr probe", WS_OVERLAPPEDWINDOW, 100, 100, 400, 200,
                            0, 0, cls.hInstance, NULL );
    edit = CreateWindowW( L"edit", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER, 20, 20, 300, 30, hwnd, 0, cls.hInstance, NULL );
    ShowWindow( hwnd, SW_SHOW );
    SetForegroundWindow( hwnd );
    SetFocus( edit );
    show( "READY" );
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (IsDialogMessageW( hwnd, &msg )) continue;
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 100, QS_ALLINPUT );
    }
    show( "RESULT" );
    return 0;
}
