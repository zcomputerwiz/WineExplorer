/*
 * altgr-keys-probe.c: what a program sees of the AltGr key (BINT-140)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * altgr-keys-probe.exe OUT.txt [LAYOUT|- [send|wait [raw]]]
 * altgr-keys-probe.exe OUT.txt - field CLASS
 *
 * A window with the focus writes every key message: name, virtual key, lParam without the repeat count, and the modifiers that
 * are down in it (GetKeyState; c left Ctrl, C right Ctrl, a left Alt, A right Alt, s Shift; behind a * GetAsyncKeyState, when it
 * differs), and what a low-level keyboard hook gets. It says READY first, and ends when it is closed or after 60 seconds.
 *   LAYOUT  a keyboard layout to load and make active, as 00000407
 *   send    the program types the keys itself (SendInput with scan codes) and ends
 *   field   a text field of the class with the text "wine"; writes the text whenever it changes, and where the selection begins
 *   raw     raw input too; on Windows a program that has it does not get its own low-level hook for these keys
 * Build: x86_64-w64-mingw32-gcc -o altgr-keys-probe.exe altgr-keys-probe.c -luser32
 */
#include <windows.h>
#include <stdio.h>

static FILE *out;

static const char *modifiers( BOOL async )
{
    static const struct { int vk; char ch; } keys[] =
        { { VK_LCONTROL, 'c' }, { VK_RCONTROL, 'C' }, { VK_LMENU, 'a' }, { VK_RMENU, 'A' }, { VK_SHIFT, 's' } };
    static char buffer[2][8];
    char *p = buffer[async];
    int i;

    for (i = 0; i < ARRAYSIZE(keys); i++)
        if ((async ? GetAsyncKeyState( keys[i].vk ) : GetKeyState( keys[i].vk )) & 0x8000) *p++ = keys[i].ch;
    if (p == buffer[async]) *p++ = '-';
    *p = 0;
    return buffer[async];
}

static LRESULT CALLBACK hook( int code, WPARAM wp, LPARAM lp )
{
    KBDLLHOOKSTRUCT *info = (KBDLLHOOKSTRUCT *)lp;

    if (code == HC_ACTION)
        fprintf( out, "  hook %s %02lx scan %03lx flags %02lx\n", wp == WM_KEYDOWN ? "KEYDOWN" : wp == WM_KEYUP ? "KEYUP" :
                 wp == WM_SYSKEYDOWN ? "SYSKEYDOWN" : "SYSKEYUP", info->vkCode, info->scanCode, info->flags & ~LLKHF_INJECTED );
    return CallNextHookEx( 0, code, wp, lp );
}

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    static const char *names[] = { "KEYDOWN", "KEYUP", "CHAR", "DEADCHAR", "SYSKEYDOWN", "SYSKEYUP", "SYSCHAR", "SYSDEADCHAR" };

    if (msg >= WM_KEYDOWN && msg <= WM_SYSDEADCHAR)
    {
        const char *state = modifiers( FALSE ), *async = modifiers( TRUE );
        fprintf( out, "%s %02x %08x %s%s%s\n", names[msg - WM_KEYDOWN], (UINT)wp, (UINT)lp & 0xffff0000, state,
                 strcmp( state, async ) ? " *" : "", strcmp( state, async ) ? async : "" );
        if (msg == WM_SYSKEYUP || msg == WM_SYSCHAR || msg == WM_SYSKEYDOWN) return 0;  /* no menu, no beep */
    }
    if (msg == WM_INPUT)
    {
        RAWINPUT raw;
        UINT size = sizeof(raw);

        if (GetRawInputData( (HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER) ) != (UINT)-1 && raw.header.dwType == RIM_TYPEKEYBOARD)
            fprintf( out, "  raw %04x vk %02x scan %03x flags %x\n", raw.data.keyboard.Message, raw.data.keyboard.VKey,
                     raw.data.keyboard.MakeCode, raw.data.keyboard.Flags );
    }
    if (msg == WM_SYSCOMMAND && (wp & 0xfff0) == SC_KEYMENU) { fprintf( out, "SC_KEYMENU %x\n", (UINT)lp ); return 0; }
    if (msg == WM_TIMER || msg == WM_CLOSE)
    {
        fprintf( out, "END\n" );
        fclose( out );
        ExitProcess( 0 );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( UINT ms )
{
    UINT start = GetTickCount();
    MSG msg;

    while (GetTickCount() - start < ms)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        Sleep( 5 );
    }
}

/* keys: scan codes in hex, 1xx an extended key, a minus sign in front lets the key go */
static void type( const char *what, const char *keys )
{
    fprintf( out, "== %s\n", what );
    while (*keys)
    {
        INPUT input = { .type = INPUT_KEYBOARD };
        char *end;
        long scan = strtol( keys, &end, 16 );

        input.ki.dwFlags = KEYEVENTF_SCANCODE | (scan < 0 ? KEYEVENTF_KEYUP : 0);
        if (labs( scan ) & 0x100) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        input.ki.wScan = labs( scan ) & 0xff;
        SendInput( 1, &input, sizeof(input) );
        pump( 60 );
        for (keys = end; *keys == ' '; keys++) ;
    }
}

static int field( const char *name, const char *class )
{
    WCHAR text[100], old[100] = {0};
    DWORD start, old_start = 0, i;
    HWND hwnd, edit;
    UINT begin = GetTickCount();
    MSG msg;

    LoadLibraryA( "riched20.dll" );
    LoadLibraryA( "msftedit.dll" );
    if (!(out = fopen( name, "w" ))) return 1;
    setvbuf( out, NULL, _IONBF, 0 );
    hwnd = CreateWindowA( "#32770", "altgr probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 200, 0, 0, 0, NULL );
    edit = CreateWindowA( class, "wine", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 0, 280, 160, hwnd, 0, 0, NULL );
    SetForegroundWindow( hwnd );
    SetFocus( edit );
    SendMessageW( edit, EM_SETSEL, 4, 4 );
    fprintf( out, "READY\n" );
    while (IsWindow( edit ) && GetTickCount() - begin < 60000)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (msg.message == WM_ACTIVATE || msg.message == WM_LBUTTONDOWN) continue;  /* the caret stays where it is */
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        if (GetForegroundWindow() == hwnd && GetFocus() != edit) SetFocus( edit );
        SendMessageW( edit, EM_GETSEL, (WPARAM)&start, 0 );
        GetWindowTextW( edit, text, ARRAYSIZE(text) );
        if (start != old_start || wcscmp( text, old ))
        {
            fprintf( out, "TEXT %lu", start );
            for (i = 0; text[i]; i++) fprintf( out, " %04x", text[i] );
            fprintf( out, "\n" );
            old_start = start;
            wcscpy( old, text );
        }
        Sleep( 10 );
    }
    return 0;
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .lpszClassName = L"altgr probe", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    RAWINPUTDEVICE device = { 1, 6 };
    HWND hwnd;
    MSG msg;

    if (argc > 4 && !strcmp( argv[3], "field" )) return field( argv[1], argv[4] );
    if (argc < 2 || !(out = fopen( argv[1], "w" ))) return 1;
    setvbuf( out, NULL, _IONBF, 0 );
    RegisterClassW( &wc );
    hwnd = CreateWindowW( L"altgr probe", L"altgr probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 200, 0, 0, 0, NULL );
    SetForegroundWindow( hwnd );
    SetWindowsHookExW( WH_KEYBOARD_LL, hook, GetModuleHandleW( NULL ), 0 );
    device.hwndTarget = hwnd;
    if (argc > 4) RegisterRawInputDevices( &device, 1, sizeof(device) );
    pump( 1500 );
    if (argc > 2 && argv[2][0] != '-')   /* when the window has the focus: Windows gives a new window the layout of the session */
    {
        HKL layout = LoadKeyboardLayoutA( argv[2], KLF_ACTIVATE | KLF_SUBSTITUTE_OK );
        fprintf( out, "load %08x", (UINT)(UINT_PTR)layout );
        fprintf( out, " activate %d\n", ActivateKeyboardLayout( layout, KLF_SETFORPROCESS ) != 0 );
        pump( 500 );
        if (GetKeyboardLayout( 0 ) != layout) SendMessageW( hwnd, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)layout );
        pump( 500 );
    }
    fprintf( out, "layout %08x focus %d\nREADY\n", (UINT)(UINT_PTR)GetKeyboardLayout( 0 ), GetFocus() == hwnd );
    if (argc > 3 && !strcmp( argv[3], "send" ))
    {
        type( "AltGr+Q", "138 10 -10 -138" );
        type( "AltGr alone", "138 -138" );
        type( "AltGr held: the key repeats", "138 138 138 -138" );
        type( "AltGr+F, no character", "138 21 -21 -138" );
        type( "Shift+AltGr+Q", "2a 138 10 -10 -138 -2a" );
        type( "left Ctrl+AltGr+Q", "1d 138 10 -10 -138 -1d" );
        type( "AltGr, then left Ctrl", "138 1d 10 -10 -1d -138" );
        type( "left Ctrl+left Alt+Q", "1d 38 10 -10 -38 -1d" );
        type( "left Alt+Q", "38 10 -10 -38" );
        type( "right Ctrl+AltGr+Q", "11d 138 10 -10 -138 -11d" );
        type( "AltGr and Space, Enter, Backspace, Tab, Escape", "138 39 -39 1c -1c e -e f -f 1 -1 -138" );
        type( "left Alt+AltGr+Q", "38 138 10 -10 -138 -38" );
        type( "AltGr goes up before Q", "138 10 -138 -10" );
        type( "AltGr goes up while left Ctrl, pressed after it, is held", "138 1d -138 10 -10 -1d" );
        type( "AltGr goes up while left Ctrl, pressed before it, is held", "1d 138 -138 10 -10 -1d" );
        type( "AltGr goes up while right Ctrl, pressed before it, is held", "11d 138 -138 10 -10 -11d" );
        SendMessageW( hwnd, WM_CLOSE, 0, 0 );
    }
    SetTimer( hwnd, 1, 60000, NULL );
    while (GetMessageW( &msg, 0, 0, 0 ))
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    return 0;
}
