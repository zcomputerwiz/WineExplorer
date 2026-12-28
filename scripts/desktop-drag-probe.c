/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

/* Test tool for x11-desktop-drag.sh.
 *   source X Y EFFECTS FILE...   a window of 100 x 60 at X,Y; pressed, it drags the files as a program without the shell does: with an
 *                                object of its own that has CF_HDROP and nothing else, and the effects 1 copy, 2 move, 4 link. Prints
 *                                "dropped RESULT EFFECT MILLISECONDS" for each drag
 *   dialogs                      the titles and texts of the dialogs that are open, one line each
 *   press ID                     presses that button in each of them
 *   alive                        do the desktop and the taskbar answer within a second?
 *   start                        is the Start menu open?
 *   close                        closes the folder window
 *   item NAME                    the middle of that item's picture in the folder window, on the screen (a probe of the shell's own size) */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>

static WCHAR **files;
static int file_count;
static DWORD effects;

static HRESULT WINAPI data_QueryInterface( IDataObject *iface, REFIID iid, void **out )
{
    *out = IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IDataObject ) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI data_AddRef( IDataObject *iface ) { return 2; }
static ULONG WINAPI data_Release( IDataObject *iface ) { return 1; }
static HRESULT WINAPI data_QueryGetData( IDataObject *iface, FORMATETC *format )
{
    return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
}
static HRESULT WINAPI data_GetData( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium )
{
    size_t size = sizeof(DROPFILES) + sizeof(WCHAR);
    DROPFILES *drop;
    WCHAR *p;
    int i;

    if (data_QueryGetData( iface, format )) return DV_E_FORMATETC;
    for (i = 0; i < file_count; i++) size += (wcslen( files[i] ) + 1) * sizeof(WCHAR);
    medium->tymed = TYMED_HGLOBAL;
    medium->pUnkForRelease = NULL;
    medium->hGlobal = GlobalAlloc( GMEM_MOVEABLE | GMEM_ZEROINIT, size );
    drop = GlobalLock( medium->hGlobal );
    drop->pFiles = sizeof(*drop);
    drop->fWide = TRUE;
    p = (WCHAR *)(drop + 1);
    for (i = 0; i < file_count; i++) { wcscpy( p, files[i] ); p += wcslen( p ) + 1; }
    GlobalUnlock( medium->hGlobal );
    return S_OK;
}
static HRESULT WINAPI data_GetDataHere( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium ) { return E_NOTIMPL; }
static HRESULT WINAPI data_GetCanonicalFormatEtc( IDataObject *iface, FORMATETC *in, FORMATETC *out ) { return E_NOTIMPL; }
static HRESULT WINAPI data_SetData( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium, BOOL release ) { return E_NOTIMPL; }
static HRESULT WINAPI data_EnumFormatEtc( IDataObject *iface, DWORD direction, IEnumFORMATETC **out ) { return E_NOTIMPL; }
static HRESULT WINAPI data_DAdvise( IDataObject *iface, FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *id ) { return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT WINAPI data_DUnadvise( IDataObject *iface, DWORD id ) { return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT WINAPI data_EnumDAdvise( IDataObject *iface, IEnumSTATDATA **out ) { return OLE_E_ADVISENOTSUPPORTED; }
static IDataObjectVtbl data_vtbl =
{
    data_QueryInterface, data_AddRef, data_Release, data_GetData, data_GetDataHere, data_QueryGetData, data_GetCanonicalFormatEtc,
    data_SetData, data_EnumFormatEtc, data_DAdvise, data_DUnadvise, data_EnumDAdvise
};
static IDataObject data = { &data_vtbl };

static HRESULT WINAPI source_QueryInterface( IDropSource *iface, REFIID iid, void **out )
{
    *out = IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IDropSource ) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI source_AddRef( IDropSource *iface ) { return 2; }
static ULONG WINAPI source_Release( IDropSource *iface ) { return 1; }
static HRESULT WINAPI source_QueryContinueDrag( IDropSource *iface, BOOL escape, DWORD keys )
{
    return escape ? DRAGDROP_S_CANCEL : keys & (MK_LBUTTON | MK_RBUTTON) ? S_OK : DRAGDROP_S_DROP;
}
static HRESULT WINAPI source_GiveFeedback( IDropSource *iface, DWORD effect ) { return DRAGDROP_S_USEDEFAULTCURSORS; }
static IDropSourceVtbl source_vtbl = { source_QueryInterface, source_AddRef, source_Release, source_QueryContinueDrag, source_GiveFeedback };
static IDropSource source = { &source_vtbl };

static LRESULT CALLBACK source_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN)
    {
        DWORD effect = 0, start = GetTickCount();
        HRESULT hr = DoDragDrop( &data, &source, effects, &effect );
        printf( "dropped %#lx %lu %lu\n", (unsigned long)hr, (unsigned long)effect, (unsigned long)(GetTickCount() - start) );
        fflush( stdout );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static int run_source( int x, int y )
{
    WNDCLASSW wc = { 0 };
    MSG msg;

    OleInitialize( NULL );
    wc.lpfnWndProc = source_proc;
    wc.lpszClassName = L"drag source";
    wc.hbrBackground = (HBRUSH)(COLOR_HIGHLIGHT + 1);
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    CreateWindowExW( WS_EX_TOPMOST, wc.lpszClassName, L"drag source", WS_POPUP | WS_VISIBLE, x, y, 100, 60, 0, 0, 0, 0 );
    while (GetMessageW( &msg, 0, 0, 0 )) DispatchMessageW( &msg );
    return 0;
}

static void print( const WCHAR *text )
{
    char buffer[2048], *p;

    WideCharToMultiByte( CP_UTF8, 0, text, -1, buffer, sizeof(buffer), NULL, NULL );
    for (p = buffer; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    printf( "%s", buffer );
}

static BOOL CALLBACK print_child( HWND hwnd, LPARAM lp )
{
    WCHAR text[1024];

    if (!IsWindowVisible( hwnd )) return TRUE;
    text[0] = 0;
    SendMessageTimeoutW( hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text, SMTO_ABORTIFHUNG, 1000, NULL );
    if (text[0]) { printf( " [%ld] ", (long)GetDlgCtrlID( hwnd ) ); print( text ); }
    return TRUE;
}

static BOOL CALLBACK each_dialog( HWND hwnd, LPARAM id )
{
    WCHAR name[64], text[256];

    GetClassNameW( hwnd, name, ARRAYSIZE(name) );
    if (wcscmp( name, L"#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    if (id) { PostMessageW( hwnd, WM_COMMAND, id, (LPARAM)GetDlgItem( hwnd, id ) ); return TRUE; }
    GetWindowTextW( hwnd, text, ARRAYSIZE(text) );
    printf( "dialog " );
    print( text );
    EnumChildWindows( hwnd, print_child, 0 );
    printf( "\n" );
    return TRUE;
}

static int answers( const WCHAR *name )
{
    DWORD_PTR result;
    HWND hwnd = FindWindowW( name, NULL );
    BOOL ok = hwnd && SendMessageTimeoutW( hwnd, WM_NULL, 0, 0, SMTO_BLOCK, 1000, &result );

    print( name );
    printf( " %s\n", ok ? "answers" : "does not answer" );
    return !ok;
}

static BOOL CALLBACK find_list( HWND hwnd, LPARAM result )
{
    WCHAR name[64];

    GetClassNameW( hwnd, name, ARRAYSIZE(name) );
    if (wcscmp( name, L"SysListView32" ) || !IsWindowVisible( hwnd )) return TRUE;
    *(HWND *)result = hwnd;
    return FALSE;
}

static BOOL CALLBACK find_folder_window( HWND hwnd, LPARAM result )
{
    if (FindWindowExW( hwnd, NULL, L"ReBarWindow32", NULL ) && IsWindowVisible( hwnd )) EnumChildWindows( hwnd, find_list, result );
    return !*(HWND *)result;
}

static BOOL CALLBACK close_folder_window( HWND hwnd, LPARAM lp )
{
    if (FindWindowExW( hwnd, NULL, L"ReBarWindow32", NULL ) && FindWindowExW( hwnd, NULL, L"msctls_statusbar32", NULL ))
        PostMessageW( hwnd, WM_CLOSE, 0, 0 );
    return TRUE;
}

static int print_item( const WCHAR *name )
{
    struct { LVFINDINFOW find; WCHAR text[MAX_PATH]; RECT rect; } local = { { 0 } }, *remote;
    HWND list = NULL;
    HANDLE process;
    DWORD pid;
    int index;

    EnumWindows( find_folder_window, (LPARAM)&list );
    if (!list) return 1;
    GetWindowThreadProcessId( list, &pid );
    process = OpenProcess( PROCESS_ALL_ACCESS, FALSE, pid );
    remote = VirtualAllocEx( process, NULL, sizeof(*remote), MEM_COMMIT, PAGE_READWRITE );
    local.find.flags = LVFI_STRING;
    local.find.psz = remote->text;
    wcscpy( local.text, name );
    local.rect.left = LVIR_ICON;
    WriteProcessMemory( process, remote, &local, sizeof(local), NULL );
    index = SendMessageW( list, LVM_FINDITEMW, -1, (LPARAM)&remote->find );
    if (index >= 0 && SendMessageW( list, LVM_GETITEMRECT, index, (LPARAM)&remote->rect ))
    {
        ReadProcessMemory( process, remote, &local, sizeof(local), NULL );
        MapWindowPoints( list, NULL, (POINT *)&local.rect, 2 );
        printf( "%ld %ld\n", (local.rect.left + local.rect.right) / 2, (local.rect.top + local.rect.bottom) / 2 );
    }
    VirtualFreeEx( process, remote, 0, MEM_RELEASE );
    return index < 0;
}

int wmain( int argc, WCHAR **argv )
{
    SetProcessDPIAware();
    if (argc > 5 && !wcscmp( argv[1], L"source" ))
    {
        effects = _wtoi( argv[4] );
        files = argv + 5;
        file_count = argc - 5;
        return run_source( _wtoi( argv[2] ), _wtoi( argv[3] ) );
    }
    if (argc == 2 && !wcscmp( argv[1], L"dialogs" )) return !EnumWindows( each_dialog, 0 );
    if (argc == 3 && !wcscmp( argv[1], L"press" )) return !EnumWindows( each_dialog, _wtoi( argv[2] ) );
    if (argc == 2 && !wcscmp( argv[1], L"alive" )) return answers( L"SHELLDLL_DefView" ) | answers( L"Shell_TrayWnd" );
    if (argc == 2 && !wcscmp( argv[1], L"start" )) return !IsWindowVisible( FindWindowW( L"WineStartMenuWnd", NULL ) );
    if (argc == 2 && !wcscmp( argv[1], L"close" )) return !EnumWindows( close_folder_window, 0 );
    if (argc == 3 && !wcscmp( argv[1], L"item" )) return print_item( argv[2] );
    fprintf( stderr, "usage: desktop-drag-probe source X Y EFFECTS FILE... | dialogs | press ID | alive | start | close | item NAME\n" );
    return 2;
}
