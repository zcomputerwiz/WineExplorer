/*
 * WineExplorer - pictures of controls with the dark look
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * A dark window with controls that got their look with SetWindowTheme, as dark programs do it, "DarkMode_Explorer" and "DarkMode_CFD".
 * Writes a picture with the focus in the tree to OUT-tree.bmp, one with the focus in the list to OUT-list.bmp and the places of the controls to
 * OUT.txt, to be compared with Windows. The pictures of a run on Windows stay out of the repository.
 * Usage: dark-controls-probe.exe OUT
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o dark-controls-probe.exe dark-controls-probe.c -luxtheme -lcomctl32 -lgdi32 -luser32
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <stdio.h>

#define BACK RGB( 32, 32, 32 )
#define TEXT_COLOR RGB( 255, 255, 255 )

static FILE *out;
static WCHAR prefix[MAX_PATH];
static HBRUSH back;
static HFONT font;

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

/* version 6 of the common controls, without a manifest in the program */
static BOOL use_version_6(void)
{
    static const char manifest[] =
        "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\"><dependency><dependentAssembly>"
        "<assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" "
        "processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/></dependentAssembly></dependency></assembly>";
    ACTCTXW context = { sizeof(context) };
    WCHAR path[MAX_PATH];
    ULONG_PTR cookie;
    DWORD written;
    HANDLE file, handle;

    _snwprintf( path, MAX_PATH, L"%ls.manifest", prefix );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    WriteFile( file, manifest, sizeof(manifest) - 1, &written, NULL );
    CloseHandle( file );
    context.lpSource = path;
    handle = CreateActCtxW( &context );
    DeleteFileW( path );
    return handle != INVALID_HANDLE_VALUE && ActivateActCtx( handle, &cookie );
}

static LRESULT CALLBACK window_proc( HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam )
{
    switch (message)
    {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor( (HDC)wparam, TEXT_COLOR );
        SetBkColor( (HDC)wparam, BACK );
        return (LRESULT)back;
    }
    return DefWindowProcW( hwnd, message, wparam, lparam );
}

static HWND control( HWND parent, const char *name, const WCHAR *class, const WCHAR *text, DWORD style, const WCHAR *theme, int x, int y, int w, int h )
{
    HWND hwnd = CreateWindowExW( 0, class, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, NULL, NULL, NULL );
    HRESULT hr;

    SendMessageW( hwnd, WM_SETFONT, (WPARAM)font, FALSE );
    hr = SetWindowTheme( hwnd, theme, NULL );
    fprintf( out, "%s: %d,%d %dx%d %08lx\n", name, x, y, w, h, (unsigned long)hr );
    return hwnd;
}

static void run( int ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while (GetTickCount() < end)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE previous, WCHAR *command, int show )
{
    static const WCHAR explorer[] = L"DarkMode_Explorer", cfd[] = L"DarkMode_CFD";
    static const WCHAR *words[] = { L"first", L"second", L"third" };
    INITCOMMONCONTROLSEX init = { sizeof(init), ICC_WIN95_CLASSES };
    NONCLIENTMETRICSW metrics = { sizeof(metrics) };
    LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH };
    TVINSERTSTRUCTW node = { 0 };
    HWND window, tree, list, hwnd;
    LVITEMW item = { LVIF_TEXT };
    WNDCLASSW class = { 0 };
    WCHAR path[MAX_PATH], text[600] = L"";
    HTREEITEM root;
    RECT rect;
    int i;

    lstrcpynW( prefix, __argc > 1 ? __wargv[1] : L"dark", MAX_PATH - 20 );
    _snwprintf( path, MAX_PATH, L"%ls.txt", prefix );
    if (!(out = _wfopen( path, L"w" ))) return 2;
    if (!use_version_6()) { fprintf( out, "no version 6\n" ); return 2; }
    LoadLibraryW( L"comctl32.dll" );
    InitCommonControlsEx( &init );
    SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0 );
    font = CreateFontIndirectW( &metrics.lfMessageFont );
    back = CreateSolidBrush( BACK );

    class.lpfnWndProc = window_proc;
    class.hInstance = instance;
    class.hbrBackground = back;
    class.hCursor = LoadCursorW( NULL, (LPCWSTR)IDC_ARROW );
    class.lpszClassName = L"DarkControls";
    RegisterClassW( &class );
    window = CreateWindowExW( WS_EX_TOPMOST, class.lpszClassName, L"Dark", WS_POPUP, 40, 40, 640, 400, NULL, NULL, instance, NULL );

    control( window, "button", L"Button", L"Button", BS_PUSHBUTTON, explorer, 10, 10, 90, 26 );
    control( window, "default", L"Button", L"Default", BS_DEFPUSHBUTTON, explorer, 110, 10, 90, 26 );
    control( window, "disabled", L"Button", L"Disabled", BS_PUSHBUTTON | WS_DISABLED, explorer, 210, 10, 90, 26 );
    control( window, "check", L"Button", L"Off", BS_AUTOCHECKBOX, explorer, 10, 46, 90, 20 );
    hwnd = control( window, "checked", L"Button", L"On", BS_AUTOCHECKBOX, explorer, 110, 46, 90, 20 );
    SendMessageW( hwnd, BM_SETCHECK, BST_CHECKED, 0 );
    hwnd = control( window, "check disabled", L"Button", L"Disabled", BS_AUTOCHECKBOX | WS_DISABLED, explorer, 210, 46, 90, 20 );
    SendMessageW( hwnd, BM_SETCHECK, BST_CHECKED, 0 );
    control( window, "radio", L"Button", L"Off", BS_RADIOBUTTON, explorer, 10, 72, 90, 20 );
    hwnd = control( window, "radio on", L"Button", L"On", BS_RADIOBUTTON, explorer, 110, 72, 90, 20 );
    SendMessageW( hwnd, BM_SETCHECK, BST_CHECKED, 0 );
    hwnd = control( window, "combo list", L"ComboBox", NULL, CBS_DROPDOWNLIST, cfd, 10, 102, 140, 200 );
    for (i = 0; i < 3; i++) SendMessageW( hwnd, CB_ADDSTRING, 0, (LPARAM)words[i] );
    SendMessageW( hwnd, CB_SETCURSEL, 1, 0 );
    hwnd = control( window, "combo edit", L"ComboBox", L"text", CBS_DROPDOWN, cfd, 160, 102, 140, 200 );
    SetWindowTextW( hwnd, L"text" );
    control( window, "edit", L"Edit", L"one line", WS_BORDER | ES_AUTOHSCROLL, cfd, 10, 136, 140, 23 );
    hwnd = CreateWindowExW( WS_EX_CLIENTEDGE, L"Edit", L"client edge", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 160, 136, 140, 23, window, NULL, NULL, NULL );
    SendMessageW( hwnd, WM_SETFONT, (WPARAM)font, FALSE );
    SetWindowTheme( hwnd, cfd, NULL );
    fprintf( out, "edit edge: 160,136 140x23\n" );
    for (i = 0; i < 20; i++) swprintf( text + wcslen( text ), 30, L"line %d of the text\r\n", i );
    control( window, "text", L"Edit", text, ES_MULTILINE | WS_VSCROLL | WS_HSCROLL, explorer, 10, 170, 290, 100 );
    hwnd = control( window, "scroll bar", L"ScrollBar", NULL, SBS_HORZ, explorer, 10, 280, 290, 17 );
    SetScrollRange( hwnd, SB_CTL, 0, 10, FALSE );
    SetScrollPos( hwnd, SB_CTL, 4, TRUE );
    hwnd = control( window, "scroll disabled", L"ScrollBar", NULL, SBS_HORZ, explorer, 10, 304, 290, 17 );
    EnableScrollBar( hwnd, SB_CTL, ESB_DISABLE_BOTH );

    tree = control( window, "tree", WC_TREEVIEWW, NULL, TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS, explorer, 320, 10, 300, 150 );
    SendMessageW( tree, TVM_SETBKCOLOR, 0, BACK );
    SendMessageW( tree, TVM_SETTEXTCOLOR, 0, TEXT_COLOR );
    node.item.mask = TVIF_TEXT | TVIF_CHILDREN;
    node.item.cChildren = 1;
    node.item.pszText = (WCHAR *)L"open";
    root = (HTREEITEM)SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
    node.item.pszText = (WCHAR *)L"closed";
    SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
    node.hParent = root;
    node.item.cChildren = 0;
    for (i = 0; i < 12; i++)
    {
        node.item.pszText = (WCHAR *)words[i % 3];
        SendMessageW( tree, TVM_INSERTITEMW, 0, (LPARAM)&node );
    }
    SendMessageW( tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)root );
    SendMessageW( tree, TVM_SELECTITEM, TVGN_CARET, SendMessageW( tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)root ));

    list = control( window, "list", WC_LISTVIEWW, NULL, LVS_REPORT | LVS_SHOWSELALWAYS, explorer, 320, 170, 300, 150 );
    SendMessageW( list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT );
    SendMessageW( list, LVM_SETBKCOLOR, 0, BACK );
    SendMessageW( list, LVM_SETTEXTBKCOLOR, 0, BACK );
    SendMessageW( list, LVM_SETTEXTCOLOR, 0, TEXT_COLOR );
    for (i = 0; i < 2; i++)
    {
        column.cx = 180;
        column.pszText = (WCHAR *)words[i];
        SendMessageW( list, LVM_INSERTCOLUMNW, i, (LPARAM)&column );
    }
    for (i = 0; i < 12; i++)
    {
        item.iItem = i;
        item.iSubItem = 0;
        item.pszText = (WCHAR *)words[i % 3];
        SendMessageW( list, LVM_INSERTITEMW, 0, (LPARAM)&item );
        item.iSubItem = 1;
        item.pszText = (WCHAR *)L"other";
        SendMessageW( list, LVM_SETITEMTEXTW, i, (LPARAM)&item );
    }
    item.stateMask = item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW( list, LVM_SETITEMSTATE, 1, (LPARAM)&item );

    SetCursorPos( 800, 700 );
    ShowWindow( window, SW_SHOW );
    SetForegroundWindow( window );
    GetWindowRect( window, &rect );
    SetFocus( tree );
    run( 1500 );
    picture( L"tree", &rect );
    SetFocus( list );
    run( 800 );
    picture( L"list", &rect );
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}
