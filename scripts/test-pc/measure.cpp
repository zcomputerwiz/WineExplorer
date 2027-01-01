/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * measure.exe: measurements on a real computer, from a USB stick by a double click; about four minutes. The report goes to the folder "results"
 * beside the program (or to the desktop if nothing can be written there). README.txt has the words for the user.
 *
 *   /quiet       no questions and no message at the end (the lab)
 *   /only:LIST   some parts: s system, d drives, c copy, p programs, f folders, w windows, g graphics, i idle, l Linux's messages
 *
 * It writes only to a folder of its own beside itself and to the temporary folder, and removes both. The report has no names of the computer, its
 * users, its disks or its files; the part "l" is Linux's own messages about graphics, USB and disks.
 *
 * Build: scripts/test-pc/build.sh */
#include <windows.h>
#include <commctrl.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>
using std::max;
using std::min;

static FILE *report;
static HWND status_window;
static WCHAR here[MAX_PATH], temp_dir[MAX_PATH];
static bool wayland;

static void say( const char *format, ... )
{
    va_list args;
    va_start( args, format );
    vfprintf( report, format, args );
    va_end( args );
    fflush( report );
}

static double now_ms(void)
{
    static LARGE_INTEGER frequency;
    LARGE_INTEGER count;
    if (!frequency.QuadPart) QueryPerformanceFrequency( &frequency );
    QueryPerformanceCounter( &count );
    return count.QuadPart * 1000.0 / frequency.QuadPart;
}

/* a wait that keeps this thread's windows alive */
static void wait_ms( DWORD ms )
{
    double end = now_ms() + ms, left;
    MSG msg;
    while ((left = end - now_ms()) > 0)
    {
        MsgWaitForMultipleObjects( 0, NULL, FALSE, (DWORD)left + 1, QS_ALLINPUT );
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
    }
}

/* what a command of Linux says; empty on Windows, or if Wine cannot start it. By a file that its shell
 * opens: Wine gives a program of Linux no output unless there is a console, and no process handle to wait for, so the last line says that it has ended */
static std::string linux_says( const char *command )
{
    static const char last[] = "\n-- end --\n";
    char *(CDECL *unix_name)( const WCHAR * ) = (char *(CDECL *)( const WCHAR * ))(void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "wine_get_unix_file_name" );
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    std::wstring path = std::wstring( temp_dir ) + L"\\linux.txt";
    WCHAR line[4096];
    HANDLE file;
    std::string out;
    char *name;

    file = CreateFileW( path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return out;
    name = unix_name ? unix_name( path.c_str() ) : NULL;
    if (name) swprintf( line, ARRAYSIZE(line), L"sh -c \"{ %hs; echo; echo '-- end --'; } >'%hs' 2>&1\"", command, name );
    if (name && CreateProcessW( L"\\\\?\\unix\\bin\\sh", line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        for (double end = now_ms() + 30000; now_ms() < end; wait_ms( 20 ))
        {
            LARGE_INTEGER size;
            OVERLAPPED at = {};
            DWORD done = 0;
            if (!GetFileSizeEx( file, &size ) || size.QuadPart < (LONGLONG)strlen( last )) continue;
            char tail[sizeof(last)] = {};
            at.Offset = size.LowPart - (DWORD)strlen( last );
            if (!ReadFile( file, tail, (DWORD)strlen( last ), &done, &at ) || strcmp( tail, last )) continue;
            out.resize( size.LowPart );
            at.Offset = 0;
            if (!ReadFile( file, &out[0], size.LowPart, &done, &at )) done = 0;
            out.resize( done > strlen( last ) ? done - strlen( last ) : 0 );
            break;
        }
        if (pi.hProcess) CloseHandle( pi.hProcess );
        if (pi.hThread) CloseHandle( pi.hThread );
    }
    CloseHandle( file );
    DeleteFileW( path.c_str() );
    return out;
}

/* processor time that the whole computer has used, all processors together */
static double computer_busy_ms(void)
{
    FILETIME idle, kernel, user;
    auto ms = []( FILETIME t ) { return (((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime) / 1e4; };
    if (!GetSystemTimes( &idle, &kernel, &user )) return 0;
    return ms( kernel ) + ms( user ) - ms( idle );
}

static DWORD reg_value( const WCHAR *key, const WCHAR *name )
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW( HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, NULL, &value, &size ) ? ~0u : value;
}

/* ---- system ---- */

static void part_system(void)
{
    static const WCHAR cpu_key[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    WCHAR text[256] = {}, theme[MAX_PATH] = {};
    MEMORYSTATUSEX memory = { sizeof(memory) };
    DWORD size = sizeof(text);
    IDXGIFactory1 *factory;
    IDXGIAdapter *adapter;
    DEVMODEW mode = {};
    HDC dc = GetDC( NULL );

    RegGetValueW( HKEY_LOCAL_MACHINE, cpu_key, L"ProcessorNameString", RRF_RT_REG_SZ, NULL, text, &size );
    GlobalMemoryStatusEx( &memory );
    say( "processor     %ls, %d processors\n", text, (int)GetActiveProcessorCount( ALL_PROCESSOR_GROUPS ) );
    say( "memory        %d MB, free %d MB\n", (int)(memory.ullTotalPhys >> 20), (int)(memory.ullAvailPhys >> 20) );
    if (SUCCEEDED(CreateDXGIFactory1( __uuidof(IDXGIFactory1), (void **)&factory )))
    {
        for (UINT i = 0; SUCCEEDED(factory->EnumAdapters( i, &adapter )); i++)
        {
            DXGI_ADAPTER_DESC desc = {};
            adapter->GetDesc( &desc );
            say( "graphics      %ls (%04x:%04x), %d MB\n", desc.Description, desc.VendorId, desc.DeviceId, (int)(desc.DedicatedVideoMemory >> 20) );
            adapter->Release();
        }
        factory->Release();
    }
    mode.dmSize = sizeof(mode);
    EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &mode );
    say( "screen        %dx%d, %d Hz, %d DPI, %d monitors\n", (int)mode.dmPelsWidth, (int)mode.dmPelsHeight, (int)mode.dmDisplayFrequency, GetDeviceCaps( dc, LOGPIXELSX ),
         GetSystemMetrics( SM_CMONITORS ) );
    ReleaseDC( NULL, dc );
    size = sizeof(theme);
    RegGetValueW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager", L"DllName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, theme, &size );
    say( "appearance    %ls, effects %d %d\n", theme[0] ? PathFindFileNameW( theme ) : L"classic", (int)reg_value( L"Software\\WineExplorer\\Shell", L"Composition" ),
         (int)reg_value( L"Software\\WineExplorer\\Shell", L"DwmService" ) );
    say( "up for        %d minutes\n", (int)(GetTickCount64() / 60000) );
    say( "%s", linux_says( "cat /usr/lib/wineexplorer/release; uname -sr; systemd-analyze 2>/dev/null | head -2" ).c_str() );
}

/* ---- drives ---- */

static void part_drives(void)
{
    static const char *const types[] = { "unknown", "no root", "removable", "fixed", "network", "disc", "memory" };
    DWORD drives = GetLogicalDrives();
    WCHAR root[] = L"A:\\", system[MAX_PATH];

    for (int i = 0; i < 26; i++)
    {
        ULARGE_INTEGER free = {}, total = {};
        DWORD flags = 0;
        WCHAR name[32] = {};
        if (!(drives & (1 << i))) continue;
        root[0] = 'A' + i;
        double start = now_ms();
        BOOL ready = GetVolumeInformationW( root, NULL, 0, NULL, NULL, &flags, name, ARRAYSIZE(name) );
        GetDiskFreeSpaceExW( root, NULL, &total, &free );
        say( "%c:  %-9s %-6ls %8.1f GB, free %8.1f GB%s%s, asked for %.0f ms\n", 'A' + i, types[min( GetDriveTypeW( root ), 6u )], ready ? name : L"-", total.QuadPart / 1e9,
             free.QuadPart / 1e9, flags & FILE_READ_ONLY_VOLUME ? ", read only" : "", ready ? "" : ", NOT READY", now_ms() - start );
    }
    GetWindowsDirectoryW( system, ARRAYSIZE(system) );
    say( "this program runs from %c:, Windows is on %c:\n", (char)here[0], (char)system[0] );
    /* the kind of each file system and how it is mounted, not where: that would have the user's and the disk's name */
    say( "%s", linux_says( "lsblk -rno NAME,TYPE,TRAN,FSTYPE,SIZE,RM,RO; grep ^/dev/ /proc/mounts | cut -d' ' -f1,3,4" ).c_str() );
}

/* ---- copy ---- */

static bool shell_operation( UINT what, const std::wstring &from, const std::wstring &to )
{
    std::wstring a = from + L'\0', b = to + L'\0';
    SHFILEOPSTRUCTW op = {};
    op.wFunc = what;
    op.pFrom = a.c_str();
    op.pTo = to.empty() ? NULL : b.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_SILENT | FOF_NOERRORUI;
    return !SHFileOperationW( &op ) && !op.fAnyOperationsAborted;
}

static bool write_file( const std::wstring &path, const std::vector<char> &data, bool flush )
{
    HANDLE file = CreateFileW( path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    DWORD done;
    bool ok = file != INVALID_HANDLE_VALUE;
    for (size_t at = 0; ok && at < data.size(); at += done)
        ok = WriteFile( file, data.data() + at, (DWORD)min( data.size() - at, (size_t)1 << 20 ), &done, NULL ) && done;
    if (ok && flush) ok = FlushFileBuffers( file );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    return ok;
}

static bool same_file( const std::wstring &path, const std::vector<char> &data )
{
    HANDLE file = CreateFileW( path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    std::vector<char> got( data.size() + 1 );
    size_t at = 0;
    DWORD done;
    if (file == INVALID_HANDLE_VALUE) return false;
    while (at < got.size() && ReadFile( file, got.data() + at, (DWORD)min( got.size() - at, (size_t)1 << 20 ), &done, NULL ) && done) at += done;
    CloseHandle( file );
    return at == data.size() && !memcmp( got.data(), data.data(), at );
}

static DWORD CALLBACK stop_half_way( LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, void * )
{
    return done.QuadPart * 2 > total.QuadPart ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

static void part_copy(void)
{
    std::wstring there = std::wstring( here ) + L"\\measure-files", mine = std::wstring( temp_dir ) + L"\\small";
    std::vector<char> big( 64 << 20 ), small( 4096 );
    double start;
    bool ok;

    for (size_t i = 0; i < big.size(); i += 4) *(UINT *)&big[i] = (UINT)(i * 2654435761u);
    memcpy( small.data(), big.data(), small.size() );
    if (!CreateDirectoryW( there.c_str(), NULL )) { say( "cannot write beside the program (error %d): not measured\n", (int)GetLastError() ); return; }

    start = now_ms();
    ok = write_file( there + L"\\big.bin", big, true );
    say( "64 MB written to %c:             %7.1f MB a second%s\n", (char)here[0], 64000 / (now_ms() - start), ok ? "" : ", FAILED" );
    say( "read again, the same             %s\n", same_file( there + L"\\big.bin", big ) ? "yes" : "NO" );

    ok = CopyFileExW( (there + L"\\big.bin").c_str(), (there + L"\\half.bin").c_str(), stop_half_way, NULL, NULL, 0 );
    say( "a cancelled copy leaves nothing  %s\n", !ok && GetFileAttributesW( (there + L"\\half.bin").c_str() ) == INVALID_FILE_ATTRIBUTES ? "yes" : "NO" );

    CreateDirectoryW( mine.c_str(), NULL );
    for (int i = 0; i < 300; i++) write_file( mine + L"\\" + std::to_wstring( i ) + L".txt", small, false );
    start = now_ms();
    ok = shell_operation( FO_COPY, mine, there );
    say( "300 small files by the shell     %7.0f ms%s\n", now_ms() - start, ok ? "" : ", FAILED" );
    ok = true;
    for (int i = 0; i < 300 && ok; i++) ok = same_file( there + L"\\small\\" + std::to_wstring( i ) + L".txt", small );
    say( "all the same                     %s\n", ok ? "yes" : "NO" );
    start = now_ms();
    ok = shell_operation( FO_DELETE, there, L"" );
    say( "deleted again                    %7.0f ms%s\n", now_ms() - start, ok && GetFileAttributesW( there.c_str() ) == INVALID_FILE_ATTRIBUTES ? "" : ", FAILED" );
}

/* ---- programs and folders ---- */

static BOOL CALLBACK add_window( HWND hwnd, LPARAM param )
{
    WCHAR title[8];
    RECT rect;
    if (IsWindowVisible( hwnd ) && GetWindowTextW( hwnd, title, ARRAYSIZE(title) ) && GetWindowRect( hwnd, &rect ) && rect.right - rect.left > 100)
        ((std::vector<HWND> *)param)->push_back( hwnd );
    return TRUE;
}

static std::vector<HWND> windows_now(void)
{
    std::vector<HWND> list;
    EnumWindows( add_window, (LPARAM)&list );
    return list;
}

/* the first new window of that class (any with NULL) after a program was started */
static HWND wait_for_window( const std::vector<HWND> &before, const WCHAR *class_name, DWORD limit )
{
    for (double end = now_ms() + limit; now_ms() < end; wait_ms( 4 ))
        for (HWND hwnd : windows_now())
        {
            WCHAR name[64];
            if (std::find( before.begin(), before.end(), hwnd ) != before.end() || hwnd == status_window) continue;
            if (class_name && (!GetClassNameW( hwnd, name, ARRAYSIZE(name) ) || wcscmp( name, class_name ))) continue;
            return hwnd;
        }
    return NULL;
}

static bool start( std::wstring command )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW( NULL, &command[0], NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi )) return false;
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return true;
}

static void close_window( HWND hwnd )
{
    PostMessageW( hwnd, WM_CLOSE, 0, 0 );
    for (double end = now_ms() + 5000; IsWindow( hwnd ) && IsWindowVisible( hwnd ) && now_ms() < end; ) wait_ms( 20 );
    wait_ms( 500 );
}

/* the window's place on the screen, small: 48x36 */
static bool picture_of( HWND hwnd, std::vector<DWORD> &pixels )
{
    BITMAPINFO info = { { sizeof(info.bmiHeader), 48, -36, 1, 32, BI_RGB } };
    HDC screen = GetDC( NULL ), dc = CreateCompatibleDC( screen );
    DWORD *bits;
    HBITMAP bitmap = CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    HGDIOBJ old = SelectObject( dc, bitmap );
    RECT r;
    bool ok;

    GetWindowRect( hwnd, &r );
    InflateRect( &r, -(r.right - r.left) / 12, -(r.bottom - r.top) / 8 );
    SetStretchBltMode( dc, COLORONCOLOR );
    ok = StretchBlt( dc, 0, 0, 48, 36, screen, r.left, r.top, r.right - r.left, r.bottom - r.top, SRCCOPY );
    GdiFlush();
    pixels.assign( bits, bits + 48 * 36 );
    for (DWORD &p : pixels) p &= 0xffffff;
    SelectObject( dc, old );
    DeleteObject( bitmap );
    DeleteDC( dc );
    ReleaseDC( NULL, screen );
    return ok && std::count( pixels.begin(), pixels.end(), 0u ) < 48 * 36;
}

static int differing( const std::vector<DWORD> &a, const std::vector<DWORD> &b )
{
    int n = 0;
    for (size_t i = 0; i < a.size(); i++)
        for (int shift = 0; shift < 24; shift += 8)
            if (abs( (int)(a[i] >> shift & 255) - (int)(b[i] >> shift & 255) ) > 24) { n++; break; }
    return n * 100 / (int)a.size();
}

/* minimized and restored: until its picture is on the screen again as it was */
static void restore_test( HWND hwnd )
{
    std::vector<DWORD> before, after;
    double started, end;
    bool can_see;

    SetForegroundWindow( hwnd );
    wait_ms( 1500 );
    can_see = picture_of( hwnd, before );
    PostMessageW( hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0 );
    for (end = now_ms() + 3000; !IsIconic( hwnd ) && now_ms() < end; ) wait_ms( 5 );
    if (!IsIconic( hwnd )) { say( ", DID NOT MINIMIZE" ); return; }
    wait_ms( 1000 );
    started = now_ms();
    PostMessageW( hwnd, WM_SYSCOMMAND, SC_RESTORE, 0 );
    for (end = now_ms() + 3000; IsIconic( hwnd ) && now_ms() < end; ) wait_ms( 5 );
    if (IsIconic( hwnd )) { say( ", DID NOT COME BACK" ); return; }
    if (!can_see) { say( ", restored in %.0f ms (the screen cannot be read)", now_ms() - started ); return; }
    for (int percent = 100; ; wait_ms( 10 ))
    {
        if (picture_of( hwnd, after ) && (percent = differing( before, after )) <= 3) { say( ", restored with its picture in %.0f ms", now_ms() - started ); return; }
        if (now_ms() > end) { say( ", RESTORED WITH ANOTHER PICTURE (%d%% of it)", percent ); return; }
    }
}

static void time_program( const char *name, const std::wstring &command, const WCHAR *class_name, int rounds, DWORD limit )
{
    HWND hwnd = NULL;
    say( "%-22s", name );
    for (int i = 0; i < rounds; i++)
    {
        std::vector<HWND> before = windows_now();
        double busy = computer_busy_ms(), started = now_ms();
        if (!start( command )) { say( " cannot be started (error %d)", (int)GetLastError() ); break; }
        if (!(hwnd = wait_for_window( before, class_name, limit ))) { say( " NO WINDOW after %d s", (int)limit / 1000 ); break; }
        say( "%s %.0f ms", i ? "," : "", now_ms() - started );
        SendMessageTimeoutW( hwnd, WM_NULL, 0, 0, SMTO_NORMAL, 5000, NULL );
        wait_ms( 1500 );
        if (!i) say( " (processors %.0f ms until 1.5 s later)", computer_busy_ms() - busy );
        if (i == rounds - 1) restore_test( hwnd );
        close_window( hwnd );
    }
    say( "\n" );
}

static std::wstring in_folder( int csidl, const WCHAR *name )
{
    WCHAR path[MAX_PATH] = {};
    SHGetFolderPathW( NULL, csidl, NULL, 0, path );
    return std::wstring( path ) + L"\\" + name;
}

static bool any_file( const std::wstring &pattern )
{
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW( pattern.c_str(), &data );
    if (find == INVALID_HANDLE_VALUE) return false;
    FindClose( find );
    return true;
}

static void part_programs(void)
{
    std::wstring edge = in_folder( CSIDL_PROGRAM_FILESX86, L"Microsoft\\Edge\\Application\\msedge.exe" );

    time_program( "Notepad", L"notepad.exe", NULL, 3, 20000 );
    time_program( "Control Panel", L"control.exe", NULL, 2, 20000 );
    if (any_file( in_folder( CSIDL_PROGRAM_FILES, L"WindowsApps\\Microsoft.WindowsCalculator_*" ) ))
        time_program( "Calculator", L"explorer.exe shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", NULL, 3, 60000 );
    else say( "%-22s is not installed\n", "Calculator" );
    if (any_file( edge ))
        time_program( "Edge", L"\"" + edge + L"\" --no-first-run --no-default-browser-check --disable-sync --user-data-dir=\"" + temp_dir + L"\\edge\" about:blank",
                      L"Chrome_WidgetWin_1", 3, 60000 );
    else say( "%-22s is not installed\n", "Edge" );
}

static BOOL CALLBACK find_list( HWND hwnd, LPARAM param )
{
    WCHAR name[64];
    if (!GetClassNameW( hwnd, name, ARRAYSIZE(name) ) || wcscmp( name, L"SysListView32" )) return TRUE;
    if (!GetClassNameW( GetParent( hwnd ), name, ARRAYSIZE(name) ) || wcscmp( name, L"SHELLDLL_DefView" )) return TRUE;
    *(HWND *)param = hwnd;
    return FALSE;
}

static void time_folder( const char *name, const std::wstring &path, int rounds )
{
    int want = 0;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW( (path + L"\\*").c_str(), &data );
    if (find != INVALID_HANDLE_VALUE)
    {
        do if (wcscmp( data.cFileName, L"." ) && wcscmp( data.cFileName, L".." ) && !(data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) want++;
        while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    say( "%-22s %5d files:", name, want );
    for (int i = 0; i < rounds; i++)
    {
        std::vector<HWND> before = windows_now();
        double busy = computer_busy_ms(), started = now_ms(), shown;
        DWORD_PTR count = 0;
        HWND hwnd, list = NULL;
        if (!start( L"explorer.exe \"" + path + L"\"" ) || !(hwnd = wait_for_window( before, L"CabinetWClass", 20000 ))) { say( " NO WINDOW" ); break; }
        shown = now_ms() - started;
        for (double end = now_ms() + 30000; (int)count < want && now_ms() < end; wait_ms( 5 ))
        {
            if (!list || !IsWindow( list )) { list = NULL; EnumChildWindows( hwnd, find_list, (LPARAM)&list ); }
            if (list) SendMessageTimeoutW( list, LVM_GETITEMCOUNT, 0, 0, SMTO_NORMAL, 5000, &count );
        }
        if ((int)count >= want) say( "%s window %.0f ms, all there %.0f ms", i ? ";" : "", shown, now_ms() - started );
        else say( "%s window %.0f ms, ONLY %d THERE", i ? ";" : "", shown, (int)count );
        wait_ms( 2000 );
        if (!i) say( " (processors %.0f ms until 2 s later)", computer_busy_ms() - busy );
        close_window( hwnd );
    }
    say( "\n" );
}

static void part_folders(void)
{
    std::wstring many = std::wstring( temp_dir ) + L"\\many";
    std::vector<char> data( 100, 'x' );
    static const WCHAR *const kinds[] = { L"txt", L"jpg", L"exe", L"doc", L"zip" };

    CreateDirectoryW( many.c_str(), NULL );
    for (int i = 0; i < 2000; i++) write_file( many + L"\\file " + std::to_wstring( i ) + L"." + kinds[i % 5], data, false );
    time_folder( "a small folder", in_folder( CSIDL_WINDOWS, L"Fonts\\.." ), 3 );
    time_folder( "many files", many, 3 );
    time_folder( "system32", in_folder( CSIDL_SYSTEM, L"." ), 2 );
}

/* ---- windows ---- */

static LRESULT CALLBACK grid_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT r, cell;
        HDC dc = BeginPaint( hwnd, &ps );
        GetClientRect( hwnd, &r );
        for (int y = 0; y < r.bottom; y += 40) for (int x = 0; x < r.right; x += 40)
        {
            HBRUSH brush = CreateSolidBrush( RGB( x * 255 / max( r.right, 1L ), y * 255 / max( r.bottom, 1L ), 120 ) );
            SetRect( &cell, x, y, x + 40, y + 40 );
            FillRect( dc, &cell, brush );
            DeleteObject( brush );
        }
        EndPaint( hwnd, &ps );
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void time_steps( const char *name, HWND hwnd, int steps, void (*step)( HWND, int ) )
{
    std::vector<double> times;
    double busy = computer_busy_ms(), begin = now_ms(), total;
    for (int i = 0; i < steps; i++)
    {
        double started = now_ms();
        step( hwnd, i );
        UpdateWindow( hwnd );
        DwmFlush();
        times.push_back( now_ms() - started );
        wait_ms( 1 );
    }
    total = now_ms() - begin;
    busy = computer_busy_ms() - busy;
    std::sort( times.begin(), times.end() );
    say( "%-22s middle %.1f ms, one in twenty over %.1f ms, longest %.1f ms; processors %.1f ms a step; %.0f steps a second\n", name, times[steps / 2], times[steps * 19 / 20],
         times[steps - 1], busy / steps, steps * 1000 / total );
}

static void part_windows(void)
{
    WNDCLASSW wc = {};
    HWND hwnd;
    wc.lpfnWndProc = grid_proc;
    wc.lpszClassName = L"MeasureGrid";
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( 0, L"MeasureGrid", L"Measuring", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 40, 500, 400, NULL, NULL, GetModuleHandleW( NULL ), NULL );
    SetForegroundWindow( hwnd );
    wait_ms( 800 );
    time_steps( "move", hwnd, 200, []( HWND w, int i ) { SetWindowPos( w, 0, 60 + (i < 100 ? i : 200 - i) * 3, 40 + (i % 50), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE ); } );
    time_steps( "resize", hwnd, 200, []( HWND w, int i ) { int d = i < 100 ? i : 200 - i; SetWindowPos( w, 0, 0, 0, 500 + d * 4, 400 + d * 2, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE ); } );
    time_steps( "maximize and back", hwnd, 20, []( HWND w, int i ) { ShowWindow( w, i & 1 ? SW_RESTORE : SW_MAXIMIZE ); } );
    say( "%-22s", "minimize and back" );
    restore_test( hwnd );
    say( "\n" );
    DestroyWindow( hwnd );
}

/* ---- graphics: frame-cost.exe, one run for each kind ---- */

static void part_graphics(void)
{
    static const WCHAR *const modes[] = { L"gdi", L"flip", L"commit", L"blend", L"move", L"glass" };
    std::wstring log = std::wstring( temp_dir ) + L"\\frame.txt";

    for (const WCHAR *mode : modes)
    {
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        WCHAR command[MAX_PATH + 64];
        char line[512] = {};
        double busy = computer_busy_ms();
        DWORD wait;
        FILE *in;

        DeleteFileW( log.c_str() );
        swprintf( command, ARRAYSIZE(command), L"\"%ls\\frame-cost.exe\" %ls 240 frame.txt", here, mode );
        say( "%-7ls ", mode );
        if (!CreateProcessW( NULL, command, NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi )) { say( "frame-cost.exe cannot be started (error %d)\n", (int)GetLastError() ); continue; }
        for (double end = now_ms() + 60000; (wait = WaitForSingleObject( pi.hProcess, 0 )) && now_ms() < end; ) wait_ms( 50 );
        if (wait) TerminateProcess( pi.hProcess, 1 );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
        busy = computer_busy_ms() - busy;
        if ((in = _wfopen( log.c_str(), L"r" ))) { if (!fgets( line, sizeof(line), in )) line[0] = 0; fclose( in ); }
        line[strcspn( line, "\r\n" )] = 0;
        say( "%s; whole computer %.1f ms a frame\n", line[0] ? line : wait ? "DID NOT END" : "NO RESULT", busy / 270 );
    }
}

/* ---- idle: who wakes up while nobody does anything ---- */

struct process { std::string name; double switches, cpu; int memory; };

static std::map<int, process> processes(void)
{
    std::string text = linux_says( "grep -s -E '^(Name|VmRSS)' /proc/[0-9]*/status; grep -s ^voluntary /proc/[0-9]*/task/*/status; grep -s '' /proc/[0-9]*/stat" );
    std::map<int, process> list;
    size_t at = 0, end;

    for (; (end = text.find( '\n', at )) != std::string::npos; at = end + 1)
    {
        std::string line = text.substr( at, end - at );
        size_t colon = line.find( ':' );
        int pid;
        if (colon == std::string::npos || sscanf( line.c_str(), "/proc/%d/", &pid ) != 1) continue;
        const char *value = line.c_str() + colon + 1;
        process &p = list[pid];
        if (!strncmp( value, "Name:\t", 6 )) p.name = value + 6;
        else if (!strncmp( value, "VmRSS:", 6 )) p.memory = atoi( value + 6 );
        else if (!strncmp( value, "voluntary", 9 )) p.switches += atof( strchr( value, '\t' ) + 1 );
        else if (const char *p2 = strrchr( value, ')' ))
        {
            double user = 0, kernel = 0;
            sscanf( p2 + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lf %lf", &user, &kernel );
            p.cpu = (user + kernel) * 10;
        }
    }
    return list;
}

static void part_idle(void)
{
    std::map<int, process> first, second;
    std::vector<process> list;
    double busy, started, seconds, all = 0;

    wait_ms( 8000 );
    first = processes();
    busy = computer_busy_ms(); started = now_ms();
    wait_ms( 20000 );
    seconds = (now_ms() - started) / 1000;
    busy = computer_busy_ms() - busy;
    second = processes();
    say( "for %.0f seconds nothing happened: processors %.1f%% busy\n", seconds, busy / 10 / seconds / GetActiveProcessorCount( ALL_PROCESSOR_GROUPS ) );
    if (second.empty()) { say( "(the processes cannot be read here)\n" ); return; }
    for (auto &it : second)
    {
        process p = it.second;
        auto old = first.find( it.first );
        if (old == first.end()) continue;
        p.switches = (p.switches - old->second.switches) / seconds;
        p.cpu -= old->second.cpu;
        all += p.switches;
        list.push_back( p );
    }
    std::sort( list.begin(), list.end(), []( const process &a, const process &b ) { return a.switches > b.switches; } );
    say( "%.0f wake-ups a second in all, %d processes. The most:\n", all, (int)list.size() );
    for (size_t i = 0; i < list.size() && i < 20 && list[i].switches >= 0.05; i++) say( "  %-16s %7.1f a second, processor %5.0f ms\n", list[i].name.c_str(), list[i].switches, list[i].cpu );
    std::sort( list.begin(), list.end(), []( const process &a, const process &b ) { return a.memory > b.memory; } );
    say( "The largest in memory:\n" );
    for (size_t i = 0; i < list.size() && i < 12; i++) say( "  %-16s %7d MB\n", list[i].name.c_str(), list[i].memory / 1024 );
}

/* ---- Linux's messages ---- */

static void part_messages(void)
{
    static const char what[] = "i915|amdgpu|radeon|nouveau|drm|gpu|watchdog|hung|blocked for|lockup|ntfs|exfat|usb.*error|usb disconnect|I/O error|labwc|segfault|out of memory";
    char command[1024];
    std::string text;
    for (int boot = 0; boot >= -1; boot--)
    {
        say( "%s:\n", boot ? "the start before" : "since this start" );
        snprintf( command, sizeof(command), "journalctl -q -b %d -p warning --no-hostname -o short-monotonic 2>&1 | grep -i -E '%s' | cut -c1-220 | tail -60", boot, what );
        text = linux_says( command );
        say( "%s", text.empty() ? "  nothing, or this user may not read them\n" : text.c_str() );
    }
}

/* ---- */

/* ---- the report's file and the folder for temporary files; path has MAX_PATH + 64 characters */

static bool open_report( const WCHAR *kind, WCHAR *path )
{
    WCHAR name[80];
    SYSTEMTIME t;

    ReleaseDC( NULL, GetDC( NULL ) );   /* loads the display driver */
    wayland = GetModuleHandleW( L"winewayland.drv" ) != NULL;
    GetModuleFileNameW( NULL, here, ARRAYSIZE(here) );
    PathRemoveFileSpecW( here );
    PathRemoveBackslashW( here );       /* D:\ itself */
    GetLocalTime( &t );
    swprintf( name, ARRAYSIZE(name), L"%04d-%02d-%02d %02d.%02d %ls%ls%ls.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
              !GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "wine_get_version" ) ? L"windows" : wayland ? L"wayland" : L"x11", *kind ? L" " : L"", kind );
    swprintf( path, MAX_PATH + 64, L"%ls\\results", here );
    CreateDirectoryW( path, NULL );
    wcscat( path, L"\\" ); wcscat( path, name );
    if (!(report = _wfopen( path, L"w" )))
    {
        SHGetFolderPathW( NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, path );
        wcscat( path, L"\\Measured " ); wcscat( path, name );
        if (!(report = _wfopen( path, L"w" ))) { MessageBoxW( NULL, path, L"Cannot write the report", MB_OK | MB_ICONERROR ); return false; }
    }
    GetTempPathW( ARRAYSIZE(temp_dir), temp_dir );
    swprintf( temp_dir + wcslen( temp_dir ), 64, L"measure-%u", (UINT)GetCurrentProcessId() );
    CreateDirectoryW( temp_dir, NULL );
    return true;
}

static void make_status( HINSTANCE inst )
{
    RECT work;

    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    status_window = CreateWindowExW( WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"Static", NULL, WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE, work.right - 330, work.bottom - 50, 320, 40,
                                     NULL, NULL, inst, NULL );
    SendMessageW( status_window, WM_SETFONT, (WPARAM)GetStockObject( DEFAULT_GUI_FONT ), 0 );
    ShowWindow( status_window, SW_SHOWNOACTIVATE );
}

#ifndef WEX_NO_MAIN

static const struct { char letter; const WCHAR *title; void (*run)(void); } parts[] =
{
    { 's', L"The computer", part_system },
    { 'd', L"Drives", part_drives },
    { 'i', L"Doing nothing", part_idle },
    { 'c', L"Copying to this drive", part_copy },
    { 'p', L"Starting programs", part_programs },
    { 'f', L"Opening folders", part_folders },
    { 'w', L"Moving and resizing", part_windows },
    { 'g', L"Graphics", part_graphics },
    { 'l', L"Messages of Linux", part_messages },
};

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, WCHAR *cmd, int )
{
    static const WCHAR title[] = L"WineExplorer measurements";
    bool quiet = wcsstr( cmd, L"/quiet" ) != NULL;
    const WCHAR *only = wcsstr( cmd, L"/only:" );
    WCHAR path[MAX_PATH + 64];
    SYSTEMTIME t;

    if (!quiet && MessageBoxW( NULL, L"This takes about four minutes. Windows open and close by themselves.\n\nSave your work and close other programs first, then leave the mouse and the "
                                     L"keyboard alone until the message at the end.", title, MB_OKCANCEL | MB_ICONINFORMATION ) != IDOK) return 1;

    if (!open_report( L"", path )) return 1;
    make_status( inst );
    GetLocalTime( &t );
    say( "WineExplorer measurements 1, session %s, %04d-%02d-%02d %02d:%02d\n", wayland ? "wayland" : "x11", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute );
    CoInitialize( NULL );
    for (int i = 0; i < (int)ARRAYSIZE(parts); i++)
    {
        WCHAR text[128];
        double started = now_ms();
        if (only && !wcschr( only + 6, parts[i].letter )) continue;
        swprintf( text, ARRAYSIZE(text), L"%d of %d: %ls. Please wait.", i + 1, (int)ARRAYSIZE(parts), parts[i].title );
        SetWindowTextW( status_window, text );
        wait_ms( 200 );
        say( "\n== %ls\n", parts[i].title );
        parts[i].run();
        say( "(%.0f s)\n", (now_ms() - started) / 1000 );
    }
    say( "\nEND\n" );
    fclose( report );
    DestroyWindow( status_window );
    shell_operation( FO_DELETE, temp_dir, L"" );
    if (!quiet) MessageBoxW( NULL, path, L"Done. The report is here:", MB_OK | MB_ICONINFORMATION );
    return 0;
}

#endif
