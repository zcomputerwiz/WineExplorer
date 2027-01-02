/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The packaged program of test-staged.sh: writes the package it runs as to C:\staged\app-PID.txt and stays while C:\staged\hold
 * is there (two minutes at most).
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <appmodel.h>
#include <stdio.h>

int WINAPI WinMain( HINSTANCE inst, HINSTANCE prev, char *cmd, int show )
{
    WCHAR name[128] = L"none", path[64];
    UINT32 len = ARRAYSIZE(name);
    FILE *file;
    int i;

    if (GetCurrentPackageFullName( &len, name )) wcscpy( name, L"none" );
    swprintf( path, ARRAYSIZE(path), L"C:\\staged\\app-%lu.txt", GetCurrentProcessId() );
    if ((file = _wfopen( path, L"w" )))
    {
        fprintf( file, "%ls\n", name );
        fclose( file );
    }
    for (i = 0; i < 480 && GetFileAttributesW( L"C:\\staged\\hold" ) != INVALID_FILE_ATTRIBUTES; i++) Sleep( 250 );
    return 0;
}
