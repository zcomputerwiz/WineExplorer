/*
 * Prints a few bytes to a port of the spooler without a printer (BXSRV-40). Used by section c7_print of scripts/test_sysrun_server.sh.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version. It is distributed WITHOUT ANY WARRANTY; see the GNU General Public License for more details.
 *
 *   print PORT...   for each port: one line "PORT=ERROR", 0 when the bytes were written
 */
#include <windows.h>
#include <winspool.h>
#include <stdio.h>

static DWORD print( const WCHAR *port )
{
    DOC_INFO_1W doc = { (WCHAR *)L"wexprint", NULL, NULL };
    WCHAR name[1024];
    HANDLE printer;
    DWORD done, error = 0;

    swprintf( name, 1024, L"%ls, Port", port );
    SetLastError( 0 );
    if (!OpenPrinterW( name, &printer, NULL )) return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    SetLastError( 0 );
    if (!StartDocPrinterW( printer, 1, (BYTE *)&doc )) error = GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    else
    {
        if (!WritePrinter( printer, (void *)"printed", 7, &done )) error = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
        EndDocPrinter( printer );
    }
    ClosePrinter( printer );
    return error;
}

int wmain( int argc, WCHAR **argv )
{
    int i;

    for (i = 1; i < argc; i++) printf( "%ls=%lu\n", argv[i], print( argv[i] ) );
    return 0;
}
