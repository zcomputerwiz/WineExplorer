/*
 * Who is told which keyboard layout is active, and for whom a program changes it
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * keyboard-layout-probe.exe LOG: loads German and Russian beside the user's layout and changes between them from two threads and
 * another process, in front and behind, with the key combinations too; then the same with the layout kept for each thread
 * (SPI_SETTHREADLOCALINPUTSETTINGS, put back at the end). STATE lines have the layout of each thread:
 *   t1, t2  the probe's two threads with a window each;  c1  another process of the probe;  c2  one started after a change
 *   c2 with "early": it loads German with KLF_ACTIVATE before it has a window, as some games do
 * GOT lines are the messages the windows got. The added layouts are unloaded at the end. Makes only windows of its own.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -o keyboard-layout-probe.exe keyboard-layout-probe.c
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#ifndef SPI_GETTHREADLOCALINPUTSETTINGS
#define SPI_GETTHREADLOCALINPUTSETTINGS 0x104E
#define SPI_SETTHREADLOCALINPUTSETTINGS 0x104F
#endif

enum { WM_DO_ACTIVATE = WM_APP, WM_DO_FRONT };

static WCHAR log_name[MAX_PATH];
static const char *me = "t1";
static HWND main_window, second_window;
static DWORD second_thread;
static struct { HWND hwnd; DWORD tid; HANDLE process; } kids[2];

static void say( const char *format, ... )
{
    char text[600];
    va_list args;
    DWORD written;
    HANDLE file;
    va_start( args, format );
    vsnprintf( text, sizeof(text) - 3, format, args );
    va_end( args );
    strcat( text, "\r\n" );
    file = CreateFileW( log_name, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL );
    WriteFile( file, text, strlen( text ), &written, NULL );
    CloseHandle( file );
}

static DWORD hkl( HKL layout ) { return (DWORD)(ULONG_PTR)layout; }

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    const char *who = hwnd == second_window ? "t2" : me;
    LRESULT ret;
    switch (msg)
    {
    case WM_INPUTLANGCHANGEREQUEST:
    case WM_INPUTLANGCHANGE:
        say( "GOT %s %s wp %lx lp %08lx, layout now %08lx", who, msg == WM_INPUTLANGCHANGE ? "CHANGE" : "REQUEST", (DWORD)wp, (DWORD)lp,
             hkl( GetKeyboardLayout( 0 )));
        ret = DefWindowProcW( hwnd, msg, wp, lp );
        if (msg == WM_INPUTLANGCHANGEREQUEST) say( "  %s after DefWindowProc %08lx", who, hkl( GetKeyboardLayout( 0 )));
        return ret;
    case WM_DO_ACTIVATE:
        SetLastError( 0 );
        ret = (LRESULT)ActivateKeyboardLayout( (HKL)lp, wp );
        say( "  %s ActivateKeyboardLayout( %08lx, %lx ) = %08lx, error %lu", who, (DWORD)lp, (DWORD)wp, (DWORD)ret, GetLastError() );
        return ret;
    case WM_DO_FRONT:
        SetForegroundWindow( hwnd );
        SetFocus( hwnd );
        return GetForegroundWindow() == hwnd;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static HWND window( int x )
{
    HWND hwnd = CreateWindowExW( WS_EX_TOPMOST, L"keyboard layout probe", L"keyboard layout probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, 200, 260, 160, 0, 0,
                               GetModuleHandleW( NULL ), NULL );
    return hwnd;
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 30, QS_ALLINPUT );
    }
}

static DWORD CALLBACK second( void *arg )
{
    MSG msg;
    second_window = window( 320 );
    SetEvent( arg );
    while (GetMessageW( &msg, 0, 0, 0 )) DispatchMessageW( &msg );
    return 0;
}

static void start_kid( int i, const WCHAR *early )
{
    WCHAR self[MAX_PATH], line[3 * MAX_PATH], name[32];
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi;
    int n;
    GetModuleFileNameW( NULL, self, MAX_PATH );
    swprintf( line, 3 * MAX_PATH, L"\"%ls\" \"%ls\" child %d %ls", self, log_name, i, early );
    if (!CreateProcessW( NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) { say( "no process %lu", GetLastError() ); return; }
    kids[i].process = pi.hProcess;
    swprintf( name, 32, L"layout child %d", i );
    for (n = 0; n < 200 && !(kids[i].hwnd = FindWindowW( L"keyboard layout probe", name )); n++) pump( 50 );
    kids[i].tid = GetWindowThreadProcessId( kids[i].hwnd, NULL );
    pump( 800 );
}

static const char *front(void)
{
    HWND hwnd = GetForegroundWindow();
    return hwnd == main_window ? "t1" : hwnd == second_window ? "t2" : hwnd && hwnd == kids[0].hwnd ? "c1" : hwnd && hwnd == kids[1].hwnd ? "c2" :
           "other";
}

static void state( const char *when )
{
    pump( 700 );
    say( "STATE %s: front %s, t1 %08lx t2 %08lx c1 %08lx c2 %08lx", when, front(), hkl( GetKeyboardLayout( 0 )),
         hkl( GetKeyboardLayout( second_thread )), kids[0].tid ? hkl( GetKeyboardLayout( kids[0].tid )) : 0,
         kids[1].tid ? hkl( GetKeyboardLayout( kids[1].tid )) : 0 );
}

static void list( const char *when )
{
    HKL all[64];
    char text[400] = "";
    int i, n = GetKeyboardLayoutList( 64, all );
    for (i = 0; i < n && i < 16; i++) sprintf( text + strlen( text ), " %08lx", hkl( all[i] ));
    say( "LIST %s: %d:%s (count alone %d)", when, n, text, GetKeyboardLayoutList( 0, NULL ));
}

static void keys( const char *name, WORD hold, WORD press )
{
    INPUT in[4];
    int i;
    ZeroMemory( in, sizeof(in) );
    for (i = 0; i < 4; i++) in[i].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[3].ki.wVk = hold;
    in[1].ki.wVk = in[2].ki.wVk = press;
    in[2].ki.dwFlags = in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    for (i = 0; i < 4; i++) { in[i].ki.wScan = MapVirtualKeyW( in[i].ki.wVk, MAPVK_VK_TO_VSC ); }
    say( "KEYS %s", name );
    SendInput( 4, in, sizeof(INPUT) );
}

static void front_window( HWND hwnd )
{
    int i;
    AllowSetForegroundWindow( ASFW_ANY );
    if (!SendMessageW( hwnd, WM_DO_FRONT, 0, 0 )) /* another program had the last input: click on its caption */
    {
        INPUT in[2];
        RECT r;
        GetWindowRect( hwnd, &r );
        SetCursorPos( (r.left + r.right) / 2, r.top + 12 );
        ZeroMemory( in, sizeof(in) );
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput( 2, in, sizeof(INPUT) );
    }
    for (i = 0; i < 40 && GetForegroundWindow() != hwnd; i++) pump( 50 );
    if (GetForegroundWindow() != hwnd) say( "VOID: not in front" );
}

static void translate( const char *name, HKL layout )
{
    BYTE keys[256] = { 0 }, altgr[256] = { 0 };
    WCHAR plain[8] = { 0 }, third[8] = { 0 };
    int n1, n2;
    altgr[VK_CONTROL] = altgr[VK_LCONTROL] = altgr[VK_MENU] = altgr[VK_RMENU] = 0x80;
    n1 = ToUnicodeEx( 'Z', 0x15, keys, plain, 8, 0, layout );
    n2 = ToUnicodeEx( 'Q', 0x10, altgr, third, 8, 0, layout );
    say( "TRANSLATE %s %08lx: VkKeyScanEx z %04x, o-umlaut %04x, ru-ya %04x; scan 15 -> vk %02x, vk Z -> scan %02x, vk Z -> char %04x; "
         "ToUnicodeEx Z %d %04x, AltGr+Q %d %04x", name, hkl( layout ), (WORD)VkKeyScanExW( 'z', layout ), (WORD)VkKeyScanExW( 0xf6, layout ),
         (WORD)VkKeyScanExW( 0x44f, layout ), MapVirtualKeyExW( 0x15, MAPVK_VSC_TO_VK, layout ), MapVirtualKeyExW( 'Z', MAPVK_VK_TO_VSC, layout ),
         MapVirtualKeyExW( 'Z', MAPVK_VK_TO_CHAR, layout ), n1, plain[0], n2, third[0] );
}

static void round_of( HKL own, HKL de, HKL ru )
{
    front_window( main_window );
    state( "start" );
    SendMessageW( main_window, WM_DO_ACTIVATE, 0, (LPARAM)de );
    state( "t1, in front, took German" );
    start_kid( 1, L"" );
    state( "c2 was started" );
    front_window( kids[0].hwnd );
    state( "c1 is in front" );
    SendMessageW( kids[0].hwnd, WM_DO_ACTIVATE, 0, (LPARAM)ru );
    state( "c1, in front, took Russian" );
    SendMessageW( main_window, WM_DO_ACTIVATE, 0, (LPARAM)de );
    state( "t1, behind c1, took German" );
    front_window( main_window );
    state( "t1 is in front" );
    front_window( second_window );
    state( "t2 is in front" );
    SendMessageW( second_window, WM_DO_ACTIVATE, KLF_SETFORPROCESS, (LPARAM)own );
    state( "t2 took the user's with SETFORPROCESS" );
    say( "LoadKeyboardLayout with KLF_ACTIVATE = %08lx", hkl( LoadKeyboardLayoutW( L"00000407", KLF_ACTIVATE )));
    state( "t1, behind t2, loaded German with KLF_ACTIVATE" );
    PostMessageW( kids[0].hwnd, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)own );
    state( "c1, behind, was asked for the user's" );
    front_window( main_window );
    state( "t1, which had loaded German behind, is in front" );
    front_window( kids[0].hwnd );
    state( "c1 is in front" );
    SendMessageW( second_window, WM_DO_ACTIVATE, 0, (LPARAM)ru );
    state( "t2, behind c1, took Russian" );
    front_window( second_window );
    state( "t2 is in front" );
    SendMessageW( second_window, WM_DO_ACTIVATE, 0, (LPARAM)own );
    front_window( main_window );
    state( "t2 took the user's, t1 is in front" );
    SendMessageW( main_window, WM_DO_ACTIVATE, 0, (LPARAM)HKL_NEXT );
    state( "t1 took HKL_NEXT" );
    keys( "Alt+Shift", VK_LMENU, VK_LSHIFT );
    state( "Alt+Shift with t1 in front" );
    keys( "Win+Space", VK_LWIN, VK_SPACE );
    state( "Win+Space with t1 in front" );
    SendMessageW( main_window, WM_DO_ACTIVATE, 0, (LPARAM)own );
    SendMessageW( kids[0].hwnd, WM_DO_ACTIVATE, 0, (LPARAM)own );
    SendMessageW( second_window, WM_DO_ACTIVATE, 0, (LPARAM)own );
    TerminateProcess( kids[1].process, 0 );
    kids[1].hwnd = 0;
    kids[1].tid = 0;
    front_window( main_window );
    state( "all have the user's, t1 is in front" );
    start_kid( 1, L"early" );
    state( "c2, which loaded German early, was started" );
    front_window( kids[0].hwnd );
    state( "c1 is in front" );
    front_window( main_window );
    state( "t1 is in front" );
    TerminateProcess( kids[1].process, 0 );
    kids[1].hwnd = 0;
    kids[1].tid = 0;
    SendMessageW( main_window, WM_DO_ACTIVATE, 0, (LPARAM)own );
    SendMessageW( kids[0].hwnd, WM_DO_ACTIVATE, 0, (LPARAM)own );
    state( "end" );
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE prev, WCHAR *cmd, int show )
{
    WNDCLASSW cls = { .lpfnWndProc = proc, .hInstance = inst, .lpszClassName = L"keyboard layout probe", .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1) };
    HKL own, de, ru, ibm, intl, all[64];
    BOOL local = FALSE;
    DWORD session = 0;
    WCHAR name[KL_NAMELENGTH];
    HANDLE event;
    MSG msg;
    int i, n;

    if (__argc < 2) return 2;
    lstrcpynW( log_name, __wargv[1], MAX_PATH );
    RegisterClassW( &cls );
    if (__argc > 3)
    {
        n = _wtoi( __wargv[3] );
        me = n ? "c2" : "c1";
        if (__argc > 4)
        {
            DWORD was = hkl( GetKeyboardLayout( 0 )), got = hkl( LoadKeyboardLayoutW( L"00000407", KLF_ACTIVATE ));
            say( "  %s, no window yet, was %08lx, LoadKeyboardLayout = %08lx, now %08lx", me, was, got, hkl( GetKeyboardLayout( 0 )));
        }
        main_window = window( 580 + 260 * n );
        say( "  %s starts with %08lx", me, hkl( GetKeyboardLayout( 0 )));
        swprintf( name, KL_NAMELENGTH, L"" );
        {
            WCHAR title[32];
            swprintf( title, 32, L"layout child %d", n );
            SetWindowTextW( main_window, title );
        }
        while (GetMessageW( &msg, 0, 0, 0 )) DispatchMessageW( &msg );
        return 0;
    }
    DeleteFileW( log_name );
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    SystemParametersInfoW( SPI_GETTHREADLOCALINPUTSETTINGS, 0, &local, 0 );
    n = GetKeyboardLayoutList( 64, all );
    own = GetKeyboardLayout( 0 );
    GetKeyboardLayoutNameW( name );
    say( "RUN session %lu, for each thread %d, own %08lx name %ls", session, local, hkl( own ), name );
    list( "at first" );
    main_window = window( 40 );
    event = CreateEventW( NULL, FALSE, FALSE, NULL );
    CloseHandle( CreateThread( NULL, 0, second, event, 0, &second_thread ));
    WaitForSingleObject( event, 5000 );
    start_kid( 0, L"" );

    de = LoadKeyboardLayoutW( L"00000407", 0 );
    ru = LoadKeyboardLayoutW( L"00000419", 0 );
    ibm = LoadKeyboardLayoutW( L"00010407", 0 );
    intl = LoadKeyboardLayoutW( L"00020409", 0 );
    say( "LOADED German %08lx, Russian %08lx, German (IBM) %08lx, US international %08lx", hkl( de ), hkl( ru ), hkl( ibm ), hkl( intl ));
    list( "with them" );
    state( "loaded" );
    translate( "own", own );
    translate( "German", de );
    translate( "Russian", ru );
    translate( "German (IBM)", ibm );
    translate( "US international", intl );
    translate( "French, not loaded", (HKL)(ULONG_PTR)0x040c040c );
    translate( "US with German keys", (HKL)(ULONG_PTR)0x04070409 );
    UnloadKeyboardLayout( ibm );
    UnloadKeyboardLayout( intl );

    say( "==== as set (for each thread %d)", local );
    round_of( own, de, ru );
    if (SystemParametersInfoW( SPI_SETTHREADLOCALINPUTSETTINGS, 0, (void *)(ULONG_PTR)!local, 0 ))
    {
        say( "==== for each thread %d", !local );
        round_of( own, de, ru );
        SystemParametersInfoW( SPI_SETTHREADLOCALINPUTSETTINGS, 0, (void *)(ULONG_PTR)local, 0 );
    }
    else say( "the setting cannot be changed, error %lu", GetLastError() );

    ActivateKeyboardLayout( own, 0 );
    TerminateProcess( kids[0].process, 0 );
    n = GetKeyboardLayoutList( 64, all );
    for (i = 0; i < n; i++) if (all[i] == de || all[i] == ru || all[i] == ibm || all[i] == intl) if (all[i] != own) UnloadKeyboardLayout( all[i] );
    list( "at the end" );
    say( "END" );
    return 0;
}
