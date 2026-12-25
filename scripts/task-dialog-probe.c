/*
 * WineExplorer - pictures of task dialogs
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Shows three task dialogs one after the other and writes a picture of each to OUT-*.bmp and its size to OUT.txt, to be compared with
 * Windows. The pictures of a run on Windows stay out of the repository.
 * Usage: task-dialog-probe.exe OUT
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o task-dialog-probe.exe task-dialog-probe.c -lcomctl32 -lgdi32 -luser32
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static FILE *out;
static WCHAR prefix[MAX_PATH];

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

static HRESULT CALLBACK callback( HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, LONG_PTR name )
{
    if (message == TDN_CREATED) SendMessageW( hwnd, TDM_SET_PROGRESS_BAR_POS, 40, 0 );
    if (message == TDN_TIMER && wparam > 1200)
    {
        RECT rect, client;

        GetWindowRect( hwnd, &rect );
        GetClientRect( hwnd, &client );
        fprintf( out, "%ls: window %ldx%ld, client %ldx%ld\n", (const WCHAR *)name, rect.right - rect.left, rect.bottom - rect.top,
                 client.right, client.bottom );
        MapWindowPoints( hwnd, NULL, (POINT *)&client, 2 );
        picture( (const WCHAR *)name, &client );
        EndDialog( hwnd, 0 );
        SendMessageW( hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0 );
    }
    return S_OK;
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE previous, WCHAR *command, int show )
{
    static const TASKDIALOG_BUTTON links[] = { { 101, L"Copy and replace\nThe file in the folder is replaced" }, { 102, L"Do not copy" } };
    static const TASKDIALOG_BUTTON radios[] = { { 201, L"This file only" }, { 202, L"All files" } };
    HRESULT (WINAPI *task_dialog)( const TASKDIALOGCONFIG *, int *, int *, BOOL * );
    TASKDIALOGCONFIG config = { sizeof(config) };
    WCHAR path[MAX_PATH];
    HRESULT hr;

    lstrcpynW( prefix, __argc > 1 ? __wargv[1] : L"task", MAX_PATH - 20 );
    _snwprintf( path, MAX_PATH, L"%ls.txt", prefix );
    if (!(out = _wfopen( path, L"w" ))) return 2;
    if (!use_version_6()) { fprintf( out, "no version 6\n" ); return 2; }
    if (!(task_dialog = (void *)GetProcAddress( LoadLibraryW( L"comctl32.dll" ), "TaskDialogIndirect" )))
    {
        fprintf( out, "no TaskDialogIndirect\n" );
        return 2;
    }
    fprintf( out, "%u DPI\n", GetDpiForSystem() );

    config.pszWindowTitle = L"Task dialog";
    config.pszMainInstruction = L"There is a file with this name";
    config.pszContent = L"The folder has a file with the same name. What do you want to do?";
    config.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON | TDCBF_CANCEL_BUTTON;
    config.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pfCallback = callback;
    config.lpCallbackData = (LONG_PTR)L"simple";
    hr = task_dialog( &config, NULL, NULL, NULL );
    if (hr) fprintf( out, "simple: %08lx\n", (unsigned long)hr );

    config.dwFlags |= TDF_USE_COMMAND_LINKS | TDF_SHOW_PROGRESS_BAR | TDF_ENABLE_HYPERLINKS;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pButtons = links;
    config.cButtons = 2;
    config.pRadioButtons = radios;
    config.cRadioButtons = 2;
    config.pszVerificationText = L"Do the same from now on";
    config.pszExpandedInformation = L"The file was changed yesterday.";
    config.pszFooterIcon = TD_WARNING_ICON;
    config.pszFooter = L"Replaced files do not go to the <a href=\"x\">Recycle Bin</a>.";
    config.lpCallbackData = (LONG_PTR)L"full";
    hr = task_dialog( &config, NULL, NULL, NULL );
    if (hr) fprintf( out, "full: %08lx\n", (unsigned long)hr );

    config.dwFlags |= TDF_EXPANDED_BY_DEFAULT;
    config.lpCallbackData = (LONG_PTR)L"expanded";
    hr = task_dialog( &config, NULL, NULL, NULL );
    if (hr) fprintf( out, "expanded: %08lx\n", (unsigned long)hr );

    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}
