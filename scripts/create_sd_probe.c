/*
 * B41 probe: create a directory and a file with a descriptor, as Office's setup does for its licensing folder
 * (SYSTEM and NetworkService full control, inherited). On the machine root, in the system group, WineExplorer gives
 * the new objects the group bits of those ACEs (server/file.c, create_file); the suite checks the Unix modes.
 *
 * Usage: create_sd_probe DIR    creates DIR and DIR\file.txt; prints dir=OK|error N, file=OK|error N
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 */

#include <windows.h>
#include <sddl.h>
#include <stdio.h>

int main( int argc, char **argv )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    char file[MAX_PATH];
    HANDLE h;

    if (argc < 2) { printf( "usage: create_sd_probe DIR\n" ); return 2; }
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:(A;OICI;FA;;;SY)(A;OICI;FA;;;NS)",
                                                                SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
    {
        printf( "sddl=error %lu\n", GetLastError() );
        return 1;
    }
    if (CreateDirectoryA( argv[1], &sa )) printf( "dir=OK\n" );
    else printf( "dir=error %lu\n", GetLastError() );
    snprintf( file, sizeof(file), "%s\\file.txt", argv[1] );
    h = CreateFileA( file, GENERIC_WRITE, 0, &sa, CREATE_NEW, 0, NULL );
    if (h != INVALID_HANDLE_VALUE)
    {
        printf( "file=OK\n" );
        CloseHandle( h );
    }
    else printf( "file=error %lu\n", GetLastError() );
    LocalFree( sa.lpSecurityDescriptor );
    return 0;
}
