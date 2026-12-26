/*
 * system-properties-probe.c: the texts of System Properties > General against what the system says (B409)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * system-properties-probe.exe NAME [MILLISECONDS]   the page; it stays open that long, for a picture
 * system-properties-probe.exe --release              what WexReleaseGet says: "ERROR|TEXT"
 *
 * Opens "control.exe sysdm.cpl" (of the probe's own width), reads the lines of the page and closes it. Each line has to be
 * what the registry, RtlGetVersion and GlobalMemoryStatusEx say, and WineExplorer's own version what the environment
 * variable WANT_RELEASE says, or empty; every other text of the page is a known caption. A line has to fit into its place. Prints one line for each check with PASS or FAIL.
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* src/dlls/sysdm.cpl/resource.h */
enum { SYSTEM1 = 2001, SYSTEM2, SYSTEM3, OWNER, ORGANIZATION, PRODUCT_ID, PROCESSOR, MEMORY, LOGO, SYSTEM4, SPEED };

static const WCHAR current_version[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion";
static const WCHAR processor_key[] = L"Hardware\\Description\\System\\CentralProcessor\\0";
static const char *name;
static HWND page, dialog;
static int fails;

static void check( const char *what, const WCHAR *got, const WCHAR *want )
{
    BOOL ok = !wcscmp( got, want );

    if (!ok) fails++;
    printf( "%s %s %s: \"%ls\"", ok ? "PASS" : "FAIL", name, what, got );
    if (!ok) printf( ", not \"%ls\"", want );
    printf( "\n" );
}

static void registry( const WCHAR *key, const WCHAR *value, WCHAR *out, DWORD count )
{
    DWORD size = count * sizeof(WCHAR);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, out, &size )) out[0] = 0;
}

static void line( int id, const char *what, const WCHAR *want )
{
    WCHAR text[256] = L"";
    HWND label = GetDlgItem( page, id );
    DPI_AWARENESS_CONTEXT context;
    LOGFONTW lf = {0};
    RECT rect;
    SIZE size = {0};
    HFONT font;
    HDC hdc;

    if (!label) { printf( "FAIL %s %s: no such line\n", name, what ); fails++; return; }
    SendMessageW( label, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text );
    check( what, text, want );
    if (id == PROCESSOR) return;   /* two rows */
    /* the page's font, made here: a font of another process cannot be selected */
    context = SetThreadDpiAwarenessContext( GetWindowDpiAwarenessContext( label ) );
    GetClientRect( label, &rect );
    lf.lfHeight = -MulDiv( 8, GetDpiForWindow( label ), 72 );
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpyW( lf.lfFaceName, L"MS Shell Dlg" );
    font = CreateFontIndirectW( &lf );
    hdc = CreateCompatibleDC( 0 );
    SelectObject( hdc, font );
    GetTextExtentPoint32W( hdc, text, wcslen( text ), &size );
    DeleteDC( hdc );
    DeleteObject( font );
    SetThreadDpiAwarenessContext( context );
    if (id == SYSTEM3 || id == SYSTEM4) printf( "     %ld pixels wide in a place of %ld at %u DPI\n", size.cx, rect.right, GetDpiForWindow( label ) );
    if (size.cx > rect.right)
    {
        printf( "FAIL %s %s: %ld pixels wide in a place of %ld\n", name, what, size.cx, rect.right );
        fails++;
    }
}

static BOOL CALLBACK find_page( HWND hwnd, LPARAM lparam )
{
    if (GetDlgCtrlID( hwnd ) != SYSTEM1) return TRUE;
    page = GetParent( hwnd );
    return FALSE;
}

static BOOL CALLBACK other_text( HWND hwnd, LPARAM lparam )
{
    static const WCHAR *captions[] = { L"", L"System:", L"Registered to:", L"Computer:" };
    WCHAR text[256] = L"";
    unsigned int i;
    int id = GetDlgCtrlID( hwnd );

    if (GetParent( hwnd ) != page || (id >= SYSTEM1 && id <= SPEED)) return TRUE;
    SendMessageW( hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text );
    for (i = 0; i < ARRAYSIZE(captions); i++) if (!wcscmp( text, captions[i] )) return TRUE;
    printf( "FAIL %s fixed text on the page: \"%ls\"\n", name, text );
    fails++;
    return TRUE;
}

static int show_release(void)
{
    struct { char name[32], version[32], stage[32], build[16], package[96], text[160]; } info;   /* WEX_RELEASE, wexhost.h */
    HMODULE wexhost = LoadLibraryW( L"wexhost.dll" );
    DWORD (WINAPI *get)( void * ) = wexhost ? (void *)GetProcAddress( wexhost, "WexReleaseGet" ) : NULL;
    DWORD err;

    if (!get) { printf( "no WexReleaseGet\n" ); return 1; }
    err = get( &info );
    printf( "%lu|%s\n", err, info.text );
    return 0;
}

int main( int argc, char **argv )
{
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
    LONG (WINAPI *get_version)( RTL_OSVERSIONINFOEXW * ) = (void *)GetProcAddress( ntdll, "RtlGetVersion" );
    const char *(CDECL *wine_version)(void) = (void *)GetProcAddress( ntdll, "wine_get_version" );
    static const int system_lines[] = { SYSTEM1, SYSTEM2, SYSTEM3, SYSTEM4 };
    WCHAR command[] = L"control.exe sysdm.cpl", text[256], want[5][256] = {{0}};
    RTL_OSVERSIONINFOEXW info = { sizeof(info) };
    MEMORYSTATUSEX memory = { sizeof(memory) };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD size, mhz = 0;
    int i, count = 0;

    setvbuf( stdout, NULL, _IONBF, 0 );
    name = argc > 1 ? argv[1] : "page";
    if (!strcmp( name, "--release" )) return show_release();
    if (!CreateProcessW( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) { printf( "FAIL %s control.exe does not start\n", name ); return 1; }
    for (i = 0; i < 300 && !page; i++)
    {
        Sleep( 100 );
        if ((dialog = FindWindowW( L"#32770", L"System Properties" ))) EnumChildWindows( dialog, find_page, 0 );
    }
    if (!page) { printf( "FAIL %s the page does not open\n", name ); return 1; }
    Sleep( 1000 );

    registry( current_version, L"ProductName", text, ARRAYSIZE(text) );
    if (text[0]) wcscpy( want[count++], text );
    get_version( &info );
    swprintf( want[count++], 256, L"Version %lu.%lu (Build %lu)", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber );
    if (info.szCSDVersion[0]) wcscpy( want[count++], info.szCSDVersion );
    if (GetEnvironmentVariableW( L"WANT_RELEASE", text, ARRAYSIZE(text) )) wcscpy( want[count++], text );
    /* four lines: Wine's version gives way */
    if (wine_version) swprintf( want[count++], 256, L"Wine %hs", wine_version() );
    for (i = 0; i < 4; i++)
    {
        char what[16];
        sprintf( what, "system %d", i + 1 );
        line( system_lines[i], what, want[i] );
    }

    registry( current_version, L"RegisteredOwner", text, ARRAYSIZE(text) );
    if (!text[0]) { size = ARRAYSIZE(text); GetUserNameW( text, &size ); }
    line( OWNER, "owner", text );
    registry( current_version, L"RegisteredOrganization", text, ARRAYSIZE(text) );
    line( ORGANIZATION, "organization", text );
    registry( current_version, L"ProductId", text, ARRAYSIZE(text) );
    line( PRODUCT_ID, "product id", text );

    registry( processor_key, L"ProcessorNameString", text, ARRAYSIZE(text) );
    if (text[0]) line( PROCESSOR, "processor", text );
    size = sizeof(mhz);
    RegGetValueW( HKEY_LOCAL_MACHINE, processor_key, L"~MHz", RRF_RT_REG_DWORD, NULL, &mhz, &size );
    if (mhz >= 1000) swprintf( text, ARRAYSIZE(text), L"%.2f GHz", mhz / 1000.0 );
    else if (mhz) swprintf( text, ARRAYSIZE(text), L"%lu MHz", mhz );
    else text[0] = 0;
    line( SPEED, "speed", text );
    GlobalMemoryStatusEx( &memory );
    if (memory.ullTotalPhys >> 30) swprintf( text, ARRAYSIZE(text), L"%.2f GB of RAM", (double)memory.ullTotalPhys / (1 << 30) );
    else swprintf( text, ARRAYSIZE(text), L"%lu MB of RAM", (DWORD)(memory.ullTotalPhys >> 20) );
    line( MEMORY, "memory", text );
    EnumChildWindows( page, other_text, 0 );

    if (argc > 2) Sleep( atoi( argv[2] ) );   /* for a picture */
    PostMessageW( dialog, WM_COMMAND, IDCANCEL, 0 );
    for (i = 0; i < 100 && IsWindow( dialog ); i++) Sleep( 100 );
    printf( "DONE %s %d wrong\n", name, fails );
    return fails != 0;
}
