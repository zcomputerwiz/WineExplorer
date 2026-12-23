/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* printers-probe.c: what a program sees and does with printers, for printers-check.sh.
 *   list                    each printer: name|port|driver|default (0 or 1)|jobs
 *   print NAME TITLE        one page through GDI
 *   jobs NAME               each job: id|title|user|status
 *   job NAME ID COMMAND     SetJob: pause, resume, cancel
 *   printer NAME COMMAND    SetPrinter: pause, resume, purge; prints the error
 *   default [NAME]          sets or prints the default printer
 *   pages NAME TITLE COUNT  a long document; each page has its title and number
 *   add NAME URI            as the Add Printer wizard does
 */
#include <windows.h>
#include <winspool.h>
#include <stdio.h>
#include <stdlib.h>

static void put( const WCHAR *text )
{
    char out[1024];

    if (!text) text = L"";
    if (!WideCharToMultiByte( CP_UTF8, 0, text, -1, out, sizeof(out), NULL, NULL )) out[0] = 0;
    fputs( out, stdout );
}

static int list_printers( void )
{
    WCHAR def[256] = L"";
    DWORD size = 256, needed = 0, count = 0, i;
    PRINTER_INFO_2W *info;

    GetDefaultPrinterW( def, &size );
    EnumPrintersW( PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 2, NULL, 0, &needed, &count );
    if (!needed) return 0;
    if (!(info = malloc( needed ))) return 1;
    if (!EnumPrintersW( PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 2, (BYTE *)info, needed, &needed, &count ))
    {
        printf( "error %lu\n", GetLastError() );
        return 1;
    }
    for (i = 0; i < count; i++)
    {
        put( info[i].pPrinterName ); putchar( '|' );
        put( info[i].pPortName ); putchar( '|' );
        put( info[i].pDriverName );
        printf( "|%d|%lu\n", !lstrcmpiW( def, info[i].pPrinterName ), info[i].cJobs );
    }
    free( info );
    return 0;
}

static int print_pages( const WCHAR *name, const WCHAR *title, int count )
{
    DOCINFOW doc = { sizeof(doc), title };
    HDC dc = CreateDCW( L"WINSPOOL", name, NULL, NULL );
    WCHAR line[300];
    int job, page, row;

    if (!dc) { printf( "no DC, error %lu\n", GetLastError() ); return 1; }
    job = StartDocW( dc, &doc );
    if (job <= 0) { printf( "StartDoc %d, error %lu\n", job, GetLastError() ); DeleteDC( dc ); return 1; }
    for (page = 1; page <= count; page++)
    {
        if (StartPage( dc ) <= 0) printf( "StartPage error %lu\n", GetLastError() );
        for (row = 0; row < (count > 1 ? 40 : 1); row++)
        {
            wsprintfW( line, L"%.200s page %d", title, page );
            TextOutW( dc, 200, 200 + row * 100, line, lstrlenW( line ) );
        }
        Rectangle( dc, 200, 4300, 1200, 4500 );
        if (EndPage( dc ) <= 0) { printf( "EndPage error %lu\n", GetLastError() ); break; }
    }
    if (EndDoc( dc ) <= 0) { printf( "EndDoc error %lu\n", GetLastError() ); DeleteDC( dc ); return 1; }
    DeleteDC( dc );
    printf( "printed\n" );
    return 0;
}

static int list_jobs( HANDLE printer )
{
    DWORD needed = 0, count = 0, i;
    JOB_INFO_1W *info;

    EnumJobsW( printer, 0, 100, 1, NULL, 0, &needed, &count );
    if (!needed) return 0;
    if (!(info = malloc( needed ))) return 1;
    if (!EnumJobsW( printer, 0, 100, 1, (BYTE *)info, needed, &needed, &count ))
    {
        printf( "error %lu\n", GetLastError() );
        return 1;
    }
    for (i = 0; i < count; i++)
    {
        printf( "%lu|", info[i].JobId );
        put( info[i].pDocument ); putchar( '|' );
        put( info[i].pUserName );
        printf( "|%#lx\n", info[i].Status );
    }
    free( info );
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    HANDLE printer;
    int ret = 2;

    if (argc == 2 && !lstrcmpW( argv[1], L"list" )) return list_printers();
    if (argc == 4 && !lstrcmpW( argv[1], L"print" )) return print_pages( argv[2], argv[3], 1 );
    if (argc == 5 && !lstrcmpW( argv[1], L"pages" )) return print_pages( argv[2], argv[3], _wtoi( argv[4] ) );
    if (argc == 4 && !lstrcmpW( argv[1], L"add" ))
    {
        LONG (CDECL *add)( const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *, int, int *, WCHAR *, unsigned int ) =
            (void *)GetProcAddress( LoadLibraryW( L"winspool.drv" ), "__wine_cups_add_printer" );
        WCHAR message[256] = L"";
        int ipp = 0;
        LONG status = add ? add( argv[2], argv[3], NULL, NULL, L"everywhere", 0, &ipp, message, ARRAYSIZE(message) ) : -1;

        printf( "status %#lx ipp %#x ", status, ipp );
        put( message ); putchar( '\n' );
        return status != 0;
    }
    if (argc >= 2 && !lstrcmpW( argv[1], L"default" ))
    {
        WCHAR name[256] = L"";
        DWORD size = 256;

        if (argc > 2 && !SetDefaultPrinterW( argv[2] )) { printf( "error %lu\n", GetLastError() ); return 1; }
        if (!GetDefaultPrinterW( name, &size )) { printf( "none, error %lu\n", GetLastError() ); return 1; }
        put( name ); putchar( '\n' );
        return 0;
    }
    if (argc < 3) return 2;
    if (!OpenPrinterW( argv[2], &printer, NULL )) { printf( "OpenPrinter error %lu\n", GetLastError() ); return 1; }
    if (!lstrcmpW( argv[1], L"jobs" )) ret = list_jobs( printer );
    else if (argc == 5 && !lstrcmpW( argv[1], L"job" ))
    {
        DWORD command = !lstrcmpW( argv[4], L"pause" ) ? JOB_CONTROL_PAUSE :
                        !lstrcmpW( argv[4], L"resume" ) ? JOB_CONTROL_RESUME : JOB_CONTROL_DELETE;

        ret = !SetJobW( printer, _wtoi( argv[3] ), 0, NULL, command );
        printf( ret ? "error %lu\n" : "done\n", GetLastError() );
    }
    else if (argc == 4 && !lstrcmpW( argv[1], L"printer" ))
    {
        DWORD command = !lstrcmpW( argv[3], L"pause" ) ? PRINTER_CONTROL_PAUSE :
                        !lstrcmpW( argv[3], L"resume" ) ? PRINTER_CONTROL_RESUME : PRINTER_CONTROL_PURGE;

        ret = !SetPrinterW( printer, 0, NULL, command );
        printf( ret ? "error %lu\n" : "done\n", GetLastError() );
    }
    ClosePrinter( printer );
    return ret;
}
