/*
 * WineExplorer - what high contrast changes, and what programs hear of it
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Writes the state: SPI_GETHIGHCONTRAST, the values in the registry, the visual style and the system's colours. With "on" or "off" it
 * switches high contrast with SPI_SETHIGHCONTRAST, and lists the messages that a window of its own gets in the time after it. SCHEME is
 * the name given with it; "session" after it leaves out SPIF_UPDATEINIFILE,
 * "silent" SPIF_SENDCHANGE too. It does not put anything back: run it with "off" after it. The frame of a captioned window without a sizing
 * frame depends on the program's subsystem version (6 and later: as wide as a sizing frame).
 * Usage: high-contrast-probe.exe LOG [on|off [SCHEME [session|silent]]]
 *        high-contrast-probe.exe LOG wait    until the taskbar is there and has its part of the work area; exit code 1 after a minute without
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o high-contrast-probe.exe high-contrast-probe.c -luxtheme -ldwmapi -lgdi32 -luser32 -ladvapi32
 *        -Wl,--major-subsystem-version,6,--minor-subsystem-version,0
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <stdio.h>

static FILE *out;
static DWORD start;

static void show_value( const WCHAR *path, const WCHAR *name )
{
    BYTE data[1024] = { 0 };
    DWORD size = sizeof(data) - 2, type = 0;
    LONG error = RegGetValueW( HKEY_CURRENT_USER, path, name, RRF_RT_ANY | RRF_NOEXPAND, &type, data, &size );

    if (error) fprintf( out, "  %ls\\%ls: error %ld\n", path, name, error );
    else if (type == REG_DWORD) fprintf( out, "  %ls\\%ls: dword %lx\n", path, name, *(DWORD *)data );
    else fprintf( out, "  %ls\\%ls: type %lu '%ls'\n", path, name, type, (WCHAR *)data );
}

static void state( const char *when )
{
    static const char *const names[] = { "scrollbar", "background", "activecaption", "inactivecaption", "menu", "window", "windowframe", "menutext",
        "windowtext", "captiontext", "activeborder", "inactiveborder", "appworkspace", "highlight", "highlighttext", "btnface", "btnshadow", "graytext",
        "btntext", "inactivecaptiontext", "btnhighlight", "3ddkshadow", "3dlight", "infotext", "infobk", "25", "hotlight", "gradientactive",
        "gradientinactive", "menuhilight", "menubar" };
    HIGHCONTRASTW hc = { sizeof(hc) };
    HIGHCONTRASTA hca = { sizeof(hca) };
    WCHAR file[MAX_PATH] = L"", colour[64] = L"", size[64] = L"";
    BOOL composed = -1, ret;
    HRESULT hr;
    int i;

    fprintf( out, "== %s\n", when );
    ret = SystemParametersInfoW( SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0 );
    fprintf( out, "  get: %d flags %lx scheme '%ls'\n", ret, hc.dwFlags, hc.lpszDefaultScheme ? hc.lpszDefaultScheme : L"(null)" );
    ret = SystemParametersInfoA( SPI_GETHIGHCONTRAST, sizeof(hca), &hca, 0 );
    fprintf( out, "  get A: %d flags %lx scheme '%s'\n", ret, hca.dwFlags, hca.lpszDefaultScheme ? hca.lpszDefaultScheme : "(null)" );
    hc.cbSize = 4; ret = SystemParametersInfoW( SPI_GETHIGHCONTRAST, 0, &hc, 0 ); fprintf( out, "  get with cbSize 4: %d\n", ret );
    show_value( L"Control Panel\\Accessibility\\HighContrast", L"Flags" );
    show_value( L"Control Panel\\Accessibility\\HighContrast", L"High Contrast Scheme" );
    show_value( L"Control Panel\\Accessibility\\HighContrast", L"Previous High Contrast Scheme MUI Value" );
    show_value( L"Control Panel\\Accessibility\\HighContrast", L"LastUpdatedThemeId" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes", L"CurrentTheme" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes", L"LastHighContrastTheme" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\HighContrast", L"Pre-High Contrast Scheme" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager", L"DllName" );
    show_value( L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager", L"ColorName" );
    hr = GetCurrentThemeName( file, MAX_PATH, colour, 64, size, 64 );
    fprintf( out, "  theme active %d, %08lx '%ls' '%ls' '%ls'\n", IsThemeActive(), hr, file, colour, size );
    DwmIsCompositionEnabled( &composed );
    fprintf( out, "  composition %d\n ", composed );
    for (i = 0; i < (int)ARRAYSIZE(names); i++)
    {
        COLORREF c = GetSysColor( i );
        fprintf( out, " %s %02x%02x%02x", names[i], GetRValue(c), GetGValue(c), GetBValue(c) );
    }
    fprintf( out, "\n  border %d padded %d caption %d frame %d %d menu %d\n", GetSystemMetrics( SM_CXBORDER ), GetSystemMetrics( SM_CXPADDEDBORDER ),
             GetSystemMetrics( SM_CYCAPTION ), GetSystemMetrics( SM_CXSIZEFRAME ), GetSystemMetrics( SM_CXFIXEDFRAME ), GetSystemMetrics( SM_CYMENU ) );
    for (i = 0; i < 2; i++)
    {
        HWND hwnd = CreateWindowW( L"Static", L"", i ? WS_CAPTION | WS_SYSMENU : WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, 0, 0, 0, 0 );
        POINT client = { 0, 0 };
        RECT rect = { 0 };

        ClientToScreen( hwnd, &client );
        GetWindowRect( hwnd, &rect );
        fprintf( out, "  %s: client area at %ld,%ld\n", i ? "dialog" : "window", client.x - rect.left, client.y - rect.top );
        DestroyWindow( hwnd );
    }
    fflush( out );
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    HIGHCONTRASTW hc = { sizeof(hc) };

    if (msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE || msg == WM_THEMECHANGED || (msg >= 0x31a && msg <= 0x32f))
    {
        SystemParametersInfoW( SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0 );
        fprintf( out, "  %5lu ms: msg %04x wp %Ix", GetTickCount() - start, msg, wp );
        if (msg == WM_SETTINGCHANGE && lp) fprintf( out, " '%ls'", (WCHAR *)lp );
        fprintf( out, " (high contrast %lx, window %06lx)\n", hc.dwFlags & 1, GetSysColor( COLOR_WINDOW ) );
        fflush( out );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { 0, proc };

    if (argc < 2 || !(out = _wfopen( argv[1], L"w" ))) return 1;
    if (argc > 2 && !wcscmp( argv[2], L"wait" ))
    {
        for (start = GetTickCount(); GetTickCount() - start < 60000; Sleep( 200 ))
        {
            HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
            RECT work;

            SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
            if (!tray || !IsWindowVisible( tray ) || work.bottom >= GetSystemMetrics( SM_CYSCREEN )) continue;
            fprintf( out, "the taskbar is there after %lu ms\n", GetTickCount() - start );
            return fclose( out );
        }
        return 1;
    }
    state( "before" );
    if (argc > 2)
    {
        HIGHCONTRASTW hc = { sizeof(hc) };
        BOOL ret;
        MSG msg;

        cls.lpszClassName = L"HighContrastProbe";
        RegisterClassW( &cls );
        CreateWindowW( cls.lpszClassName, L"High contrast", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, 0, 0, 0, NULL );
        SystemParametersInfoW( SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0 );
        if (!wcscmp( argv[2], L"on" )) hc.dwFlags |= HCF_HIGHCONTRASTON;
        else hc.dwFlags &= ~HCF_HIGHCONTRASTON;
        if (argc > 3) hc.lpszDefaultScheme = argv[3];
        start = GetTickCount();
        SetLastError( 0xdeadbeef );
        ret = SystemParametersInfoW( SPI_SETHIGHCONTRAST, sizeof(hc), &hc, argc <= 4 ? SPIF_UPDATEINIFILE | SPIF_SENDCHANGE :
                                     wcscmp( argv[4], L"silent" ) ? SPIF_SENDCHANGE : 0 );
        fprintf( out, "== set %ls: %d error %lu after %lu ms\n", argv[2], ret, GetLastError(), GetTickCount() - start );
        while (GetTickCount() - start < 20000)
        {
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 200, QS_ALLINPUT );
            while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        }
        state( "after" );
    }
    fclose( out );
    return 0;
}
