/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * test-blank-call [undo]: wexhost's WexPasswordProtectBlank with the password of the first input line, for test-pam.sh
 *
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main( int argc, char **argv )
{
    DWORD (WINAPI *protect_blank)( HWND, const char *, BOOL );
    char password[256] = "";
    HMODULE module = LoadLibraryA( "wexhost.dll" );

    (void)argv;
    if (!module || !(protect_blank = (void *)GetProcAddress( module, "WexPasswordProtectBlank" ))) { printf( "no call\n" ); return 1; }
    if (!fgets( password, sizeof(password), stdin )) return 2;
    password[strcspn( password, "\r\n" )] = 0;
    printf( "err=%lu\n", protect_blank( NULL, password, argc > 1 ) );
    SecureZeroMemory( password, sizeof(password) );
    return 0;
}
