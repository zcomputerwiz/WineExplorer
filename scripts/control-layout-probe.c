/*
 * WineExplorer - the layout of menus, tooltips, and of list and tree views with the Explorer theme
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Writes the rectangles to OUT.txt and pictures of the screen to OUT-*.bmp, to be compared with Windows. The pictures of a run on Windows
 * stay out of the repository.
 * Usage: control-layout-probe.exe OUT; LAYOUT_DARK=1 in the environment: as a program in dark mode, for its menus
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o control-layout-probe.exe control-layout-probe.c -luxtheme -lcomctl32 -lgdi32 -luser32
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <stdio.h>

static FILE *out;
static WCHAR prefix[MAX_PATH];
static HWND main_window;
static HMENU popup, bar;

static void pump( int ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        Sleep( 10 );
    } while ((int)(end - GetTickCount()) > 0);
}

static void say_rect( const char *what, const RECT *r )
{
    fprintf( out, "%s: %ld,%ld %ldx%ld\n", what, r->left, r->top, r->right - r->left, r->bottom - r->top );
    fflush( out );
}

static void picture( const WCHAR *name, const RECT *r )
{
    int w = r->right - r->left, h = r->bottom - r->top;
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), w, h, 1, 32 }};
    BITMAPFILEHEADER head = { 0x4d42, sizeof(head) + sizeof(BITMAPINFOHEADER) + w * h * 4, 0, 0, sizeof(head) + sizeof(BITMAPINFOHEADER) };
    HDC screen = GetDC( NULL ), mem = CreateCompatibleDC( screen );
    WCHAR path[MAX_PATH];
    DWORD written;
    HBITMAP bitmap;
    HANDLE file;
    void *bits;

    bitmap = CreateDIBSection( mem, &info, DIB_RGB_COLORS, &bits, NULL, 0 );
    SelectObject( mem, bitmap );
    BitBlt( mem, 0, 0, w, h, screen, r->left, r->top, SRCCOPY | CAPTUREBLT );
    GdiFlush();
    _snwprintf( path, MAX_PATH, L"%ls-%ls.bmp", prefix, name );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    WriteFile( file, &head, sizeof(head), &written, NULL );
    WriteFile( file, &info.bmiHeader, sizeof(info.bmiHeader), &written, NULL );
    WriteFile( file, bits, w * h * 4, &written, NULL );
    CloseHandle( file );
    DeleteDC( mem );
    DeleteObject( bitmap );
    ReleaseDC( NULL, screen );
}

static void key( WORD vk )
{
    keybd_event( vk, 0, 0, 0 );
    keybd_event( vk, 0, KEYEVENTF_KEYUP, 0 );
    Sleep( 300 );
}

/* looks at the menus while the main thread is in their message loop */
static DWORD WINAPI menu_watcher( void *arg )
{
    HWND menu;
    RECT rect;
    char text[64];
    int i;

    Sleep( 900 );
    if (!(menu = FindWindowW( L"#32768", NULL ))) fprintf( out, "no menu window\n" );
    else
    {
        GetWindowRect( menu, &rect );
        say_rect( "popup menu", &rect );
        fprintf( out, "popup menu: style %08lx ex %08lx\n", GetWindowLongW( menu, GWL_STYLE ), GetWindowLongW( menu, GWL_EXSTYLE ));
        for (i = 0; i < GetMenuItemCount( popup ); i++)
        {
            RECT item;
            GetMenuItemRect( NULL, popup, i, &item );
            OffsetRect( &item, -rect.left, -rect.top );
            snprintf( text, sizeof(text), "  item %d", i );
            say_rect( text, &item );
        }
        InflateRect( &rect, 12, 12 );
        picture( L"menu", &rect );
        key( VK_DOWN );
        picture( L"menu-first", &rect );
        key( VK_DOWN );
        picture( L"menu-checked", &rect );
        key( VK_DOWN );
        key( VK_DOWN );
        picture( L"menu-disabled", &rect );
        key( VK_UP );
        key( VK_UP );
        key( VK_UP );
        key( VK_UP );       /* the last one, with the arrow */
        picture( L"menu-last", &rect );
        key( VK_RIGHT );
        Sleep( 400 );
        rect.right += 200;
        picture( L"menu-sub", &rect );
    }
    key( VK_ESCAPE );
    key( VK_ESCAPE );
    key( VK_ESCAPE );
    return 0;
}

static void menus(void)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    HMENU sub = CreatePopupMenu();
    HANDLE thread;
    char text[64];
    RECT rect, item;
    int i;

    popup = CreatePopupMenu();
    AppendMenuW( sub, MF_STRING, 20, L"Inside" );
    AppendMenuW( popup, MF_STRING, 1, L"&Open\tCtrl+O" );
    AppendMenuW( popup, MF_STRING | MF_CHECKED, 2, L"Checked" );
    AppendMenuW( popup, MF_STRING, 3, L"Radio" );
    CheckMenuRadioItem( popup, 3, 3, 3, MF_BYCOMMAND );
    AppendMenuW( popup, MF_STRING | MF_GRAYED, 4, L"Disabled" );
    AppendMenuW( popup, MF_STRING | MF_GRAYED | MF_CHECKED, 5, L"Disabled and checked" );
    AppendMenuW( popup, MF_SEPARATOR, 0, NULL );
    AppendMenuW( popup, MF_POPUP, (UINT_PTR)sub, L"More" );
    SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0 );
    fprintf( out, "menu metrics %d,%d, SM_CYMENU %d, SM_CXMENUCHECK %d,%d, font %ls %ld\n", ncm.iMenuWidth, ncm.iMenuHeight,
             GetSystemMetrics( SM_CYMENU ), GetSystemMetrics( SM_CXMENUCHECK ), GetSystemMetrics( SM_CYMENUCHECK ),
             ncm.lfMenuFont.lfFaceName, ncm.lfMenuFont.lfHeight );
    GetWindowRect( main_window, &rect );
    for (i = 0; i < GetMenuItemCount( bar ); i++)
    {
        GetMenuItemRect( main_window, bar, i, &item );
        OffsetRect( &item, -rect.left, -rect.top );
        snprintf( text, sizeof(text), "bar item %d", i );
        say_rect( text, &item );
    }
    rect.bottom = rect.top + 80;
    picture( L"bar", &rect );
    GetMenuItemRect( main_window, bar, 0, &item );
    SetCursorPos( (item.left + item.right) / 2, (item.top + item.bottom) / 2 );
    pump( 500 );
    picture( L"bar-hot", &rect );
    SetCursorPos( 5, 5 );
    pump( 300 );
    thread = CreateThread( NULL, 0, menu_watcher, NULL, 0, NULL );
    TrackPopupMenu( popup, TPM_RETURNCMD, 120, 160, 0, main_window, NULL );
    while (MsgWaitForMultipleObjects( 1, &thread, FALSE, 8000, QS_ALLINPUT ) == WAIT_OBJECT_0 + 1) pump( 50 );
}

static void tooltip( const WCHAR *name, DWORD style, WCHAR *text, const WCHAR *title, const WCHAR *theme )
{
    HWND tip = CreateWindowExW( WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP | style, 0, 0, 0, 0, main_window, NULL, NULL, NULL );
    TOOLINFOW info = { sizeof(info), TTF_TRACK | TTF_ABSOLUTE, main_window, 1 };
    RECT rect, calc = { 0 }, margin;
    HFONT font;
    HDC dc;

    if (theme) SetWindowTheme( tip, theme, NULL );
    info.lpszText = text;
    if (!SendMessageW( tip, TTM_ADDTOOLW, 0, (LPARAM)&info )) fprintf( out, "no tool\n" );
    SendMessageW( tip, TTM_SETMAXTIPWIDTH, 0, 300 );
    if (title) SendMessageW( tip, TTM_SETTITLEW, TTI_INFO, (LPARAM)title );
    SendMessageW( tip, TTM_TRACKPOSITION, 0, MAKELPARAM( 200, 200 ));
    SendMessageW( tip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&info );
    pump( 900 );
    GetWindowRect( tip, &rect );
    fprintf( out, "tooltip %ls: ", name );
    say_rect( "window", &rect );
    font = (HFONT)SendMessageW( tip, WM_GETFONT, 0, 0 );
    dc = GetDC( tip );
    SelectObject( dc, font );
    DrawTextW( dc, text, -1, &calc, DT_CALCRECT | DT_NOPREFIX );
    ReleaseDC( tip, dc );
    SendMessageW( tip, TTM_GETMARGIN, 0, (LPARAM)&margin );
    fprintf( out, "  text %ldx%ld, margin %ld,%ld,%ld,%ld, style %08lx ex %08lx, colours %06lx on %06lx\n", calc.right, calc.bottom, margin.left,
             margin.top, margin.right, margin.bottom, GetWindowLongW( tip, GWL_STYLE ), GetWindowLongW( tip, GWL_EXSTYLE ),
             (long)SendMessageW( tip, TTM_GETTIPTEXTCOLOR, 0, 0 ), (long)SendMessageW( tip, TTM_GETTIPBKCOLOR, 0, 0 ));
    InflateRect( &rect, 12, 12 );
    picture( name, &rect );
    DestroyWindow( tip );
    pump( 200 );
}

static void hover( HWND hwnd, int x, int y )
{
    POINT pt = { x, y };
    ClientToScreen( hwnd, &pt );
    SetCursorPos( pt.x + 1, pt.y );
    pump( 100 );
    SetCursorPos( pt.x, pt.y );
    pump( 500 );
}

static void tree_text_rect( HWND tree, HTREEITEM item, RECT *rect )
{
    memcpy( rect, &item, sizeof(item) );
    SendMessageW( tree, TVM_GETITEMRECT, TRUE, (LPARAM)rect );
}

/* four items: selected with the focus, plain, selected, plain */
static void lists( const WCHAR *theme, const WCHAR *what )
{
    static const WCHAR *names[] = { L"First item", L"Second", L"Third item", L"Fourth" };
    HWND list = CreateWindowExW( 0, WC_LISTVIEWW, NULL, WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS, 10, 10, 260, 110, main_window, NULL, NULL, NULL );
    HWND tree = CreateWindowExW( 0, WC_TREEVIEWW, NULL, WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, 280, 10, 200, 110, main_window, NULL, NULL, NULL );
    LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH, 0, 120 };
    TVINSERTSTRUCTW node = { TVI_ROOT, TVI_LAST };
    HTREEITEM root = 0, second = 0;
    WCHAR name[64];
    RECT rect, r;
    int i;

    if (theme)
    {
        SetWindowTheme( list, theme, NULL );
        SetWindowTheme( tree, theme, NULL );
    }
    column.pszText = (WCHAR *)L"Name";
    SendMessageW( list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column );
    column.pszText = (WCHAR *)L"Size";
    SendMessageW( list, LVM_INSERTCOLUMNW, 1, (LPARAM)&column );
    SendMessageW( list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER );
    for (i = 0; i < 4; i++)
    {
        LVITEMW item = { LVIF_TEXT, i };
        item.pszText = (WCHAR *)names[i];
        SendMessageW( list, LVM_INSERTITEMW, 0, (LPARAM)&item );
        item.iSubItem = 1;
        item.pszText = (WCHAR *)L"12 KB";
        SendMessageW( list, LVM_SETITEMW, 0, (LPARAM)&item );
        node.item.mask = TVIF_TEXT;
        node.item.pszText = (WCHAR *)names[i];
        node.hParent = i == 1 ? root : TVI_ROOT;
        if (i == 1) second = (HTREEITEM)SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
        else if (!i) root = (HTREEITEM)SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
        else SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
    }
    SendMessageW( tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)root );
    SendMessageW( tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)root );
    {
        LVITEMW item = { 0 };
        item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        item.state = LVIS_SELECTED;
        SendMessageW( list, LVM_SETITEMSTATE, 2, (LPARAM)&item );
        item.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW( list, LVM_SETITEMSTATE, 0, (LPARAM)&item );
    }
    fprintf( out, "%ls: ", what );
    r.left = LVIR_BOUNDS;
    SendMessageW( list, LVM_GETITEMRECT, 0, (LPARAM)&r );
    say_rect( "list item", &r );
    r.left = LVIR_LABEL;
    SendMessageW( list, LVM_GETITEMRECT, 0, (LPARAM)&r );
    say_rect( "  its label", &r );
    tree_text_rect( tree, root, &r );
    say_rect( "  tree item's text", &r );
    fprintf( out, "  tree item height %d, indent %d\n", (int)SendMessageW( tree, TVM_GETITEMHEIGHT, 0, 0 ), (int)SendMessageW( tree, TVM_GETINDENT, 0, 0 ));
    GetClientRect( main_window, &rect );
    rect.bottom = 130;
    MapWindowPoints( main_window, NULL, (POINT *)&rect, 2 );
#define SHOT( n ) _snwprintf( name, 64, L"%ls-%ls", what, L##n ), picture( name, &rect )
    SetFocus( list );
    SetCursorPos( 5, 5 );
    pump( 400 );
    SHOT( "list-focus" );
    r.left = LVIR_BOUNDS;
    SendMessageW( list, LVM_GETITEMRECT, 1, (LPARAM)&r );
    hover( list, 30, (r.top + r.bottom) / 2 );
    SHOT( "list-hot" );
    r.left = LVIR_BOUNDS;
    SendMessageW( list, LVM_GETITEMRECT, 2, (LPARAM)&r );
    hover( list, 200, (r.top + r.bottom) / 2 );
    SHOT( "list-hot-selected" );
    SetFocus( tree );
    SetCursorPos( 5, 5 );
    pump( 400 );
    SHOT( "tree-focus" );
    tree_text_rect( tree, second, &r );
    hover( tree, r.left + 10, (r.top + r.bottom) / 2 );
    SHOT( "tree-hot" );
    tree_text_rect( tree, root, &r );
    hover( tree, r.left + 10, (r.top + r.bottom) / 2 );
    SHOT( "tree-hot-selected" );
#undef SHOT
    DestroyWindow( list );
    DestroyWindow( tree );
    pump( 100 );
}

static void activate_v6(void)
{
    static const char manifest[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\"><dependency>"
        "<dependentAssembly><assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" "
        "version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>"
        "</dependentAssembly></dependency></assembly>";
    WCHAR path[MAX_PATH];
    ACTCTXW ctx = { sizeof(ctx) };
    ULONG_PTR cookie;
    DWORD written;
    HANDLE file;

    GetTempPathW( MAX_PATH, path );
    lstrcatW( path, L"control-layout.manifest" );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    WriteFile( file, manifest, sizeof(manifest) - 1, &written, NULL );
    CloseHandle( file );
    ctx.lpSource = path;
    if ((file = CreateActCtxW( &ctx )) != INVALID_HANDLE_VALUE) ActivateActCtx( file, &cookie );
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    WNDCLASSW cls = { 0, DefWindowProcW, 0, 0, instance };
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_WIN95_CLASSES };
    WCHAR path[MAX_PATH];

    lstrcpynW( prefix, cmdline, MAX_PATH - 40 );
    _snwprintf( path, MAX_PATH, L"%ls.txt", prefix );
    if (GetEnvironmentVariableW( L"LAYOUT_DARK", NULL, 0 ))   /* a program in dark mode: SetPreferredAppMode(ForceDark) */
    {
        int (WINAPI *set_app_mode)( int ) = (void *)GetProcAddress( LoadLibraryW( L"uxtheme.dll" ), MAKEINTRESOURCEA(135) );
        if (set_app_mode) set_app_mode( 2 );
    }
    if (!prefix[0] || !(out = _wfopen( path, L"w" ))) return 1;
    activate_v6();
    SetProcessDPIAware();
    InitCommonControlsEx( &icc );
    cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    cls.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    cls.lpszClassName = L"ControlLayoutProbe";
    RegisterClassW( &cls );
    bar = CreateMenu();
    AppendMenuW( bar, MF_STRING, 101, L"&File" );
    AppendMenuW( bar, MF_STRING, 102, L"Edit" );
    AppendMenuW( bar, MF_STRING | MF_GRAYED, 103, L"Disabled" );
    main_window = CreateWindowExW( WS_EX_TOPMOST, cls.lpszClassName, L"Layout", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 540, 260, NULL, bar, instance, NULL );
    SetForegroundWindow( main_window );
    pump( 1000 );
    fprintf( out, "%u DPI, theme %d, foreground %d\n", GetDpiForSystem(), IsThemeActive(), GetForegroundWindow() == main_window );
    menus();
    tooltip( L"tip", 0, (WCHAR *)L"A tooltip", NULL, NULL );
    tooltip( L"tip-lines", 0, (WCHAR *)L"A tooltip\r\nwith two lines", NULL, NULL );
    tooltip( L"tip-title", 0, (WCHAR *)L"A tooltip", L"Title", NULL );
    tooltip( L"tip-balloon", TTS_BALLOON, (WCHAR *)L"A balloon", L"Title", NULL );
    lists( NULL, L"plain" );
    lists( L"Explorer", L"explorer" );
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}
