/*
 * key-codes-probe.c: what every key of the main block gives a program (BINT-138)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * key-codes-probe.exe OUT.txt   a window with the focus writes the messages of the keys that somebody else types, one line for a
 *                               key: scan code, virtual key, characters (a dead key with d before it). It says READY first and ends
 *                               when it is closed or after 90 seconds. Before that, for each key: the virtual key and back, the
 *                               name, and for each character of ToUnicodeEx whether VkKeyScanEx finds that key or another one
 *                               that types it too. "lost" is a character that it finds nowhere or on a key that types another.
 */
#include <windows.h>
#include <stdio.h>

static FILE *out;
static HKL layout;
static BOOL line;

static WCHAR key_char( UINT vk, UINT scan, BOOL shift )
{
    BYTE state[256] = {0};
    WCHAR str[8] = {0};
    int ret;

    if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
    ret = ToUnicodeEx( vk, scan, state, str, ARRAYSIZE(str), 4, layout );
    if (ret < 0) /* it may stay for the next key */
    {
        WCHAR rest[8];
        memset( state, 0, sizeof(state) );
        ToUnicodeEx( VK_SPACE, 0x39, state, rest, ARRAYSIZE(rest), 0, layout );
    }
    return ret ? str[0] : 0;
}

static void tables(void)
{
    static const BYTE scans[] = { 0x02, 0x0d, 0x10, 0x1b, 0x1e, 0x29, 0x2b, 0x35, 0x39, 0x39, 0x56, 0x56 };
    UINT i, scan, shift, vk;
    WCHAR name[64], ch;
    SHORT found;

    fprintf( out, "layout %08x\n", (UINT)(UINT_PTR)layout );
    for (i = 0; i < ARRAYSIZE(scans); i += 2) for (scan = scans[i]; scan <= scans[i + 1]; scan++)
    {
        vk = MapVirtualKeyExW( scan, MAPVK_VSC_TO_VK_EX, layout );
        name[0] = 0;
        GetKeyNameTextW( scan << 16, name, ARRAYSIZE(name) );
        fprintf( out, "scan %02x vk %02x back %02x char %04x name", scan, vk, MapVirtualKeyExW( vk, MAPVK_VK_TO_VSC, layout ),
                 MapVirtualKeyExW( vk, MAPVK_VK_TO_CHAR, layout ) );
        for (ch = 0; name[ch]; ch++) fprintf( out, " %04x", name[ch] );
        for (shift = 0; shift < 2; shift++)
        {
            if (!(ch = key_char( vk, scan, shift ))) { fprintf( out, " | -" ); continue; }
            found = VkKeyScanExW( ch, layout );
            fprintf( out, " | %04x", ch );
            if (found == -1 || (!(HIBYTE(found) & ~1) &&
                                key_char( LOBYTE(found), MapVirtualKeyExW( LOBYTE(found), MAPVK_VK_TO_VSC, layout ), HIBYTE(found) & 1 ) != ch))
                fprintf( out, " lost %04x", (USHORT)found );
        }
        fprintf( out, "\n" );
    }
}

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU || wp == VK_CAPITAL) break;
        fprintf( out, "%skey %02x %02x", line ? "\n" : "", HIWORD(lp) & 0xff, (UINT)wp );
        line = TRUE;
        return 0;
    case WM_CHAR:
    case WM_SYSCHAR:
        fprintf( out, " %04x", (UINT)wp );
        return 0;
    case WM_DEADCHAR:
        fprintf( out, " d%04x", (UINT)wp );
        return 0;
    case WM_TIMER:
    case WM_CLOSE:
        fprintf( out, "\n" );
        fclose( out );
        ExitProcess( 0 );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .lpszClassName = L"key codes", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    HWND hwnd;
    MSG msg;

    if (argc < 2 || !(out = fopen( argv[1], "w" ))) return 1;
    setvbuf( out, NULL, _IONBF, 0 );
    RegisterClassW( &wc );
    hwnd = CreateWindowW( L"key codes", L"key codes", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 200, 0, 0, 0, NULL );
    SetForegroundWindow( hwnd );
    SetTimer( hwnd, 1, 90000, NULL );
    for (UINT end = GetTickCount() + 1500; GetTickCount() < end; Sleep( 10 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    layout = GetKeyboardLayout( 0 );
    tables();
    fprintf( out, "READY\n" );
    while (GetMessageW( &msg, 0, 0, 0 ))
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    return 0;
}
