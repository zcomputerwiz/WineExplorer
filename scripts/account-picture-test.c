/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * account-picture-test: what wexres.dll makes of an account's picture (scripts/account-picture-check.sh).
 *   account-picture-test unix UNIXPATH    the picture at 48 x 48: "none" or the colours of its left, middle and right
 *   account-picture-test file PATH        the same for a file that the user browses for in User Accounts
 *   account-picture-test gdiplus PATH     the same file read by GDI+ alone, without any limit
 * and how long it took and the most memory the process had.
 */
#include <stdio.h>
#include <windows.h>
#include <psapi.h>

static void colours( HBITMAP bitmap )
{
    HDC dc = CreateCompatibleDC( NULL );
    BITMAP bm = { 0 };

    if (!bitmap) { printf( "picture=none\n" ); return; }
    GetObjectW( bitmap, sizeof(bm), &bm );
    SelectObject( dc, bitmap );
    printf( "picture=%ldx%ld %06lx %06lx %06lx\n", bm.bmWidth, bm.bmHeight, GetPixel( dc, 2, 24 ), GetPixel( dc, 24, 24 ),
            GetPixel( dc, 45, 24 ) );
    DeleteDC( dc );
}

int wmain( int argc, WCHAR **argv )
{
    PROCESS_MEMORY_COUNTERS counters = { sizeof(counters) };
    DWORD start = GetTickCount();

    if (argc == 3 && !lstrcmpW( argv[1], L"unix" ))
    {
        HMODULE wexres = LoadLibraryW( L"wexres.dll" );
        HBITMAP (__cdecl *load)( const char *, int ) = (void *)GetProcAddress( wexres, "wexres_unix_account_picture" );
        char path[MAX_PATH];

        if (!load) { printf( "no wexres_unix_account_picture\n" ); return 1; }
        WideCharToMultiByte( CP_UTF8, 0, argv[2], -1, path, sizeof(path), NULL, NULL );
        colours( load( path, 48 ) );
    }
    else if (argc == 3 && !lstrcmpW( argv[1], L"file" ))
    {
        HBITMAP (__cdecl *load)( const WCHAR *, int ) = (void *)GetProcAddress( LoadLibraryW( L"wexres.dll" ), "wexres_account_picture" );

        if (!load) { printf( "no wexres_account_picture\n" ); return 1; }
        colours( load( argv[2], 48 ) );
    }
    else if (argc == 3 && !lstrcmpW( argv[1], L"gdiplus" ))
    {
        struct { UINT32 version; void *callback; BOOL a, b; } input = { 1 };
        HMODULE gdiplus = LoadLibraryW( L"gdiplus.dll" );
        int (WINAPI *startup)( ULONG_PTR *, void *, void * ) = (void *)GetProcAddress( gdiplus, "GdiplusStartup" );
        int (WINAPI *from_file)( const WCHAR *, void ** ) = (void *)GetProcAddress( gdiplus, "GdipCreateBitmapFromFile" );
        ULONG_PTR token;
        void *image;

        startup( &token, &input, NULL );
        printf( "gdiplus=%d\n", from_file( argv[2], &image ) );
    }
    else return 2;
    GetProcessMemoryInfo( GetCurrentProcess(), &counters, sizeof(counters) );
    printf( "ms=%lu peak_mb=%lu\n", GetTickCount() - start, (unsigned long)(counters.PeakWorkingSetSize >> 20) );
    return 0;
}
