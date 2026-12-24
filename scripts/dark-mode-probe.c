/*
 * WineExplorer - which windows get the dark parts of a visual style
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * For every mode of SetPreferredAppMode (uxtheme ordinal 135), with and without AllowDarkModeForWindow (133), opens the theme of hidden
 * windows with some names given to SetWindowTheme and says which part was found: the text colour of a push button, the middle pixel of
 * the track of a scroll bar, of a popup menu's background, of a header item and of a selected tree item. It shows no window.
 * With "dark" or "light" as the second argument it first sets AppsUseLightTheme of the current user and puts the old value back at the end.
 * Usage: dark-mode-probe.exe LOG [dark|light]
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o dark-mode-probe.exe dark-mode-probe.c -luxtheme -lgdi32 -luser32 -ladvapi32
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <stdio.h>

static const WCHAR personalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

static FILE *out;
static BOOLEAN (WINAPI *should_apps_use_dark)(void);
static BOOLEAN (WINAPI *allow_for_window)( HWND, BOOLEAN );
static int (WINAPI *set_app_mode)( int );
static void (WINAPI *flush_menus)(void);
static BOOLEAN (WINAPI *is_allowed)( HWND );
static BOOLEAN (WINAPI *should_system_use_dark)(void);
static void (WINAPI *refresh_policy)(void);
static BOOLEAN (WINAPI *is_allowed_for_app)(void);

static void pixel( HWND hwnd, const WCHAR *class, int part, int state, const char *name )
{
    HTHEME theme = OpenThemeData( hwnd, class );
    HDC screen, dc;
    HBITMAP bitmap;
    RECT rect = { 0, 0, 40, 20 };
    COLORREF text = 0;
    HRESULT hr;

    if (!theme) { fprintf( out, " %s none", name ); return; }
    screen = GetDC( NULL );
    dc = CreateCompatibleDC( screen );
    bitmap = CreateCompatibleBitmap( screen, 40, 20 );
    SelectObject( dc, bitmap );
    FillRect( dc, &rect, GetStockObject( WHITE_BRUSH ));
    DrawThemeBackground( theme, dc, part, state, &rect, NULL );
    hr = GetThemeColor( theme, part, state, TMT_TEXTCOLOR, &text );
    fprintf( out, " %s %06lx", name, (unsigned long)GetPixel( dc, 10, 10 ));
    if (!hr) fprintf( out, "/%06lx", (unsigned long)text );
    DeleteDC( dc );
    DeleteObject( bitmap );
    ReleaseDC( NULL, screen );
    CloseThemeData( theme );
}

static void look( const char *what, HWND hwnd )
{
    fprintf( out, "   %-22s", what );
    pixel( hwnd, L"Button", 1, 1, "button" );
    pixel( hwnd, L"ScrollBar", 7, 1, "track" );
    pixel( hwnd, L"Menu", 9, 0, "menu" );
    pixel( hwnd, L"Menu", 14, 2, "item" );
    pixel( hwnd, L"Header", 1, 1, "header" );
    pixel( hwnd, L"TreeView", 1, 3, "tree" );
    pixel( hwnd, L"ListView", 1, 3, "list" );
    pixel( hwnd, L"Edit", 6, 1, "edit" );
    pixel( hwnd, L"Combobox", 5, 1, "combo" );
    pixel( hwnd, L"Tooltip", 1, 1, "tip" );
    fprintf( out, "\n" );
    fflush( out );
}

int wmain( int argc, WCHAR **argv )
{
    static const WCHAR *names[] = { NULL, L"Explorer", L"CFD", L"ItemsView", L"DarkMode_Explorer", L"DarkMode_CFD", L"DarkMode_ItemsView", L"DarkMode" };
    HMODULE uxtheme = LoadLibraryW( L"uxtheme.dll" );
    DWORD old = 1, size = sizeof(old), value;
    BOOL had = FALSE;
    int mode, allow, i;
    HKEY key = NULL;

    if (argc < 2 || !(out = _wfopen( argv[1], L"w" ))) return 1;
    should_apps_use_dark = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(132) );
    allow_for_window = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(133) );
    set_app_mode = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(135) );
    flush_menus = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(136) );
    is_allowed = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(137) );
    should_system_use_dark = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(138) );
    refresh_policy = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(104) );
    is_allowed_for_app = (void *)GetProcAddress( uxtheme, MAKEINTRESOURCEA(139) );
    if (!allow_for_window || !set_app_mode || !flush_menus || !is_allowed || !refresh_policy) return 1;

    if (argc > 2)
    {
        if (RegCreateKeyExW( HKEY_CURRENT_USER, personalize, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL )) return 1;
        had = !RegQueryValueExW( key, L"AppsUseLightTheme", NULL, NULL, (BYTE *)&old, &size );
        value = wcscmp( argv[2], L"dark" ) != 0;
        RegSetValueExW( key, L"AppsUseLightTheme", 0, REG_DWORD, (const BYTE *)&value, sizeof(value) );
    }
    refresh_policy();
    fprintf( out, "apps dark %d, system dark %d\n", should_apps_use_dark(), should_system_use_dark ? should_system_use_dark() : -1 );
    look( "no window", NULL );

    for (mode = 0; mode < 5; mode++)
    {
        int before = set_app_mode( mode );

        flush_menus();
        refresh_policy();
        fprintf( out, "mode %d: was %d, app allowed %d, apps dark %d\n", mode, before, is_allowed_for_app ? is_allowed_for_app() : -1, should_apps_use_dark() );
        look( "no window", NULL );
        for (allow = 0; allow < 2; allow++)
        {
            for (i = 0; i < (int)ARRAYSIZE(names); i++)
            {
                HWND hwnd = CreateWindowW( L"static", L"dark", WS_POPUP, 0, 0, 100, 100, 0, 0, 0, NULL );
                char what[64];
                int first = is_allowed( hwnd ), result = -1;

                if (allow) result = allow_for_window( hwnd, TRUE );
                if (names[i]) SetWindowTheme( hwnd, names[i], NULL );
                snprintf( what, sizeof(what), "%d>%d>%d %ls", first, result, is_allowed( hwnd ), names[i] ? names[i] : L"-" );
                look( what, hwnd );
                DestroyWindow( hwnd );
            }
        }
    }

    if (key)
    {
        if (had) RegSetValueExW( key, L"AppsUseLightTheme", 0, REG_DWORD, (const BYTE *)&old, sizeof(old) );
        else RegDeleteValueW( key, L"AppsUseLightTheme" );
        RegCloseKey( key );
    }
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}
