/*
 * open-window-colors-probe.c: the folder window that is open, for scripts/wexbuild-root/x11-open-window-colors.sh
 *
 *   colors         the system colors that the test changes: "NAME RRGGBB"
 *   set            changes them, as a color scheme does (SetSysColors tells every window)
 *   window         the window and the parts that keep colors: "NAME LEFT TOP WIDTH HEIGHT"; the list also "text-back RRGGBB", "back RRGGBB"
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>

static const struct { const char *name; int index; COLORREF color; } colors[] =
{
    { "face",         COLOR_BTNFACE,       RGB(0x00, 0x60, 0x20) },
    { "face-text",    COLOR_BTNTEXT,       RGB(0xff, 0x00, 0xff) },
    { "window",       COLOR_WINDOW,        RGB(0x00, 0x10, 0x50) },
    { "window-text",  COLOR_WINDOWTEXT,    RGB(0xff, 0xff, 0x00) },
    { "select",       COLOR_HIGHLIGHT,     RGB(0x50, 0x00, 0x10) },
    { "select-text",  COLOR_HIGHLIGHTTEXT, RGB(0x00, 0xff, 0xf0) },
};

static void print_color( const char *name, COLORREF color )
{
    if (color == CLR_NONE) printf( "%s none\n", name );
    else printf( "%s %02X%02X%02X\n", name, GetRValue(color), GetGValue(color), GetBValue(color) );
}

static BOOL CALLBACK show_part( HWND hwnd, LPARAM lparam )
{
    WCHAR name[64];
    RECT rect;

    if (!IsWindowVisible( hwnd ) || !GetClassNameW( hwnd, name, ARRAYSIZE(name) )) return TRUE;
    GetWindowRect( hwnd, &rect );
    printf( "%ls %ld %ld %ld %ld\n", name, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top );
    if (!wcscmp( name, WC_LISTVIEWW ))
    {
        print_color( "text-back", SendMessageW( hwnd, LVM_GETTEXTBKCOLOR, 0, 0 ) );
        print_color( "back", SendMessageW( hwnd, LVM_GETBKCOLOR, 0, 0 ) );
    }
    return TRUE;
}

static BOOL CALLBACK show_calendar( HWND hwnd, LPARAM lparam )
{
    WCHAR name[64];

    if (!lparam) return EnumChildWindows( hwnd, show_calendar, 1 ), TRUE;
    if (!GetClassNameW( hwnd, name, ARRAYSIZE(name) ) || wcscmp( name, MONTHCAL_CLASSW )) return TRUE;
    show_part( hwnd, 0 );
    if (IsWindowVisible( hwnd )) print_color( "month", SendMessageW( hwnd, MCM_GETCOLOR, MCSC_MONTHBK, 0 ) );
    return TRUE;
}

int main( int argc, char **argv )
{
    const char *step = argc > 1 ? argv[1] : "";
    unsigned int i;

    if (!strcmp( step, "colors" ))
    {
        for (i = 0; i < ARRAYSIZE(colors); i++) print_color( colors[i].name, GetSysColor( colors[i].index ) );
        return 0;
    }
    if (!strcmp( step, "set" ))
    {
        COLORREF values[ARRAYSIZE(colors)];
        int indices[ARRAYSIZE(colors)];

        for (i = 0; i < ARRAYSIZE(colors); i++) { indices[i] = colors[i].index; values[i] = colors[i].color; }
        return !SetSysColors( ARRAYSIZE(colors), indices, values );
    }
    if (!strcmp( step, "window" ))
    {
        HWND hwnd = FindWindowW( L"CabinetWClass", NULL );

        if (!hwnd) { printf( "none\n" ); return 1; }
        show_part( hwnd, 0 );
        EnumChildWindows( hwnd, show_part, 0 );
        return 0;
    }
    if (!strcmp( step, "calendar" )) return !EnumWindows( show_calendar, 0 );
    fprintf( stderr, "usage: open-window-colors-probe colors | set | window | calendar\n" );
    return 2;
}
