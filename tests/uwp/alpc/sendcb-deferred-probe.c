/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Probe (Windows host and Wine, own code only): when does a deferred same-thread SendMessageCallback(hwnd, msg, wp, lp, NULL, 1)
 * reach the window procedure? CoreMessagingXP's Windows 10 path sends itself 0x60 this way; in Wine (KNOWN_BUGS B230) one such
 * delivery inside its timer tick, between SetTimer(0x7fffffff) and SetTimer(10), ends its loop. For each call that a tick
 * handler might make, the probe queues one deferred send and reports whether the call ran the window procedure, plus whether
 * SendMessageCallback itself ran it. Prints one line per case. */
#include <windows.h>
#include <stdio.h>

static volatile LONG calls;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == 0x60) { InterlockedIncrement( &calls ); return 0; }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void drain( HWND hwnd )
{
    MSG m;
    while (PeekMessageW( &m, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &m );
}

static void run( HWND hwnd, const char *name, int which )
{
    MSG m;
    LONG before, inside;
    DWORD st;

    drain( hwnd );
    calls = 0;
    SendMessageCallbackW( hwnd, 0x60, 5, 5, NULL, 1 );
    inside = calls;
    before = calls;
    switch (which)
    {
    case 0: PeekMessageW( &m, 0, 0, 0, PM_NOREMOVE ); break;
    case 1: PeekMessageW( &m, 0, 0, 0, PM_REMOVE ); if (m.message) DispatchMessageW( &m ); break;
    case 2: PeekMessageW( &m, 0, WM_TIMER, WM_TIMER, PM_NOREMOVE ); break;
    case 3: PeekMessageW( &m, hwnd, 0x60, 0x60, PM_NOREMOVE ); break;
    case 4: PeekMessageW( &m, 0, 0, 0, PM_NOREMOVE | PM_QS_POSTMESSAGE ); break;
    case 5: PeekMessageW( &m, 0, 0, 0, PM_NOREMOVE | (QS_TIMER << 16) ); break;
    case 6: PeekMessageW( &m, 0, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE ); break;
    case 7: st = GetQueueStatus( QS_ALLINPUT ); (void)st; break;
    case 8: MsgWaitForMultipleObjects( 0, NULL, FALSE, 0, QS_TIMER ); break;
    case 9: MsgWaitForMultipleObjects( 0, NULL, FALSE, 0, QS_ALLINPUT ); break;
    case 10: SetTimer( hwnd, 1, 0x7fffffff, NULL ); SetTimer( hwnd, 1, 10, NULL ); KillTimer( hwnd, 1 ); break;
    case 11: Sleep( 0 ); break;
    }
    printf( "%-44s in SendMessageCallback %ld, in the call %ld\n", name, inside, calls - before );
    drain( hwnd );
}

int main( void )
{
    WNDCLASSW wc = {0};
    HWND hwnd;

    setvbuf( stdout, NULL, _IONBF, 0 );
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"sendcb_probe";
    RegisterClassW( &wc );
    hwnd = CreateWindowW( L"sendcb_probe", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0 );
    printf( "%d-bit\n", (int)sizeof(void *) * 8 );
    run( hwnd, "PeekMessage(0,0,0,NOREMOVE)", 0 );
    run( hwnd, "PeekMessage(0,0,0,REMOVE)", 1 );
    run( hwnd, "PeekMessage(WM_TIMER..WM_TIMER,NOREMOVE)", 2 );
    run( hwnd, "PeekMessage(hwnd,0x60..0x60,NOREMOVE)", 3 );
    run( hwnd, "PeekMessage(NOREMOVE|PM_QS_POSTMESSAGE)", 4 );
    run( hwnd, "PeekMessage(NOREMOVE|QS_TIMER<<16)", 5 );
    run( hwnd, "PeekMessage(NOREMOVE|PM_QS_SENDMESSAGE)", 6 );
    run( hwnd, "GetQueueStatus(QS_ALLINPUT)", 7 );
    run( hwnd, "MsgWaitForMultipleObjects(0,QS_TIMER)", 8 );
    run( hwnd, "MsgWaitForMultipleObjects(0,QS_ALLINPUT)", 9 );
    run( hwnd, "SetTimer(inf), SetTimer(10)", 10 );
    run( hwnd, "Sleep(0)", 11 );
    DestroyWindow( hwnd );
    return 0;
}
