/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* logon-layout-test.c: drives msgina.dll's classic logon dialog for logon-layout-check.sh (B344).
 *   STATE_FILE   opens logon_show_dialog and writes the IDC_LOGON_LANG indicator's state every 150 ms
 *                ("NONE" when hidden or missing, otherwise its window text such as "EN" or "RU").
 *                Press Escape in the dialog to close it and exit.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "wexlogon.h"

#define IDC_LOGON_LANG 1506

static const char *state_path;
static volatile LONG done;

static DWORD CALLBACK dummy_logon( void *context, HWND dialog, const WCHAR *user, const WCHAR *password )
{
    return ERROR_LOGON_FAILURE;
}

static void write_state( const char *text )
{
    char tmp[MAX_PATH];
    FILE *f;

    snprintf( tmp, sizeof(tmp), "%s.tmp", state_path );
    if (!(f = fopen( tmp, "wb" ))) return;
    fputs( text, f );
    fclose( f );
    MoveFileExA( tmp, state_path, MOVEFILE_REPLACE_EXISTING );
}

static DWORD WINAPI watch_thread( void *arg )
{
    char last[64] = "";

    while (!InterlockedCompareExchange( &done, 0, 0 ))
    {
        HWND dlg = FindWindowW( L"#32770", L"Log On to Windows" );
        if (dlg)
        {
            HWND ind = GetDlgItem( dlg, IDC_LOGON_LANG );
            char buf[64] = "NONE";

            if (ind && IsWindowVisible( ind ))
            {
                WCHAR wbuf[32] = {0};
                GetWindowTextW( ind, wbuf, ARRAYSIZE(wbuf) );
                if (!WideCharToMultiByte( CP_UTF8, 0, wbuf, -1, buf, sizeof(buf), NULL, NULL ) || !buf[0])
                    lstrcpynA( buf, "EMPTY", sizeof(buf) );
            }
            if (strcmp( last, buf ))
            {
                lstrcpynA( last, buf, sizeof(last) );
                write_state( buf );
            }
        }
        Sleep( 150 );
    }
    return 0;
}

int main( int argc, char **argv )
{
    HMODULE msgina;
    WEX_LOGON_SHOW_DIALOG show;
    WEX_LOGON_DIALOG params = { sizeof(params) };
    HANDLE thread;

    if (argc != 2)
    {
        fprintf( stderr, "usage: logon-layout-test STATE_FILE\n" );
        return 2;
    }
    state_path = argv[1];
    msgina = LoadLibraryW( L"msgina.dll" );
    show = msgina ? (WEX_LOGON_SHOW_DIALOG)GetProcAddress( msgina, "logon_show_dialog" ) : NULL;
    if (!show)
    {
        write_state( "NO_MSGINA" );
        if (msgina) FreeLibrary( msgina );
        return 1;
    }
    lstrcpyW( params.user, L"wineuser" );
    params.logon = dummy_logon;
    thread = CreateThread( NULL, 0, watch_thread, NULL, 0, NULL );
    show( NULL, &params );
    InterlockedExchange( &done, 1 );
    if (thread)
    {
        WaitForSingleObject( thread, 5000 );
        CloseHandle( thread );
    }
    FreeLibrary( msgina );
    return 0;
}
