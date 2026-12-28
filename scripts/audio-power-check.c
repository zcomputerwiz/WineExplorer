/*
 * audio-power-check.sh's hand: works the controls of a dialog in another process, one action for each run.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TITLE is a window's title; "class:NAME" finds it by its class.
 *   window TITLE                    1 or 0
 *   get TITLE ID                    enabled E visible V checked C text T
 *   items TITLE ID                  a combo box's lines
 *   choose TITLE ID TEXT            chooses a line, as the user does
 *   click TITLE ID                  presses a button
 *   type TITLE ID TEXT              text of an edit box
 *   command TITLE ID                a menu item
 *   menu TITLE ID                   gray or enabled
 *   page TITLE N                    a property sheet's page
 *   pos TITLE ID                    a trackbar's position
 *   play FILE                       plays a wave file again and again until it is ended
 *   track TITLE ID N                moves a horizontal trackbar
 *   strips                          Volume Control's strips: name|volume|balance|mute|select|enabled
 *   slide N volume|balance VALUE    moves a strip's slider
 *   press N mute|select             a strip's box
 *   lparam TITLE MSG WPARAM LPARAM  posts a message
 * The ids are those of powercfg.cpl's, stobject's and sndvol32's resource.h; the script has their numbers.
 */
#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <stdio.h>
#include <wchar.h>

#define IDC_STRIP_NAME    1001
#define IDC_STRIP_BALANCE 1002
#define IDC_STRIP_VOLUME  1003
#define IDC_STRIP_MUTE    1004
#define IDC_STRIP_SELECT  1005

static HWND strips[32];
static int strip_count;

static HWND find_window( const WCHAR *title )
{
    if (!wcsncmp( title, L"class:", 6 )) return FindWindowW( title + 6, NULL );
    return FindWindowW( NULL, title );
}

struct search { int id; HWND found; };

static BOOL CALLBACK match_id( HWND hwnd, LPARAM lp )
{
    struct search *search = (struct search *)lp;

    if (GetDlgCtrlID( hwnd ) != search->id) return TRUE;
    search->found = hwnd;
    return FALSE;
}

static HWND find_control( const WCHAR *title, const WCHAR *id )
{
    struct search search = { _wtoi( id ) };

    EnumChildWindows( find_window( title ), match_id, (LPARAM)&search );
    if (!search.found) { printf( "no control %ls in %ls\n", id, title ); exit( 3 ); }
    return search.found;
}

static BOOL CALLBACK match_strip( HWND hwnd, LPARAM lp )
{
    if (GetDlgItem( hwnd, IDC_STRIP_VOLUME ) && strip_count < 32) strips[strip_count++] = hwnd;
    return TRUE;
}

static int by_place( const void *a, const void *b )
{
    RECT first, second;

    GetWindowRect( *(const HWND *)a, &first );
    GetWindowRect( *(const HWND *)b, &second );
    return first.left - second.left;
}

static void find_strips(void)
{
    EnumChildWindows( FindWindowW( L"Volume Control", NULL ), match_strip, 0 );
    qsort( strips, strip_count, sizeof(strips[0]), by_place );
}

static HWND strip_number( const WCHAR *number )
{
    int n = _wtoi( number );

    find_strips();
    if (n < 1 || n > strip_count) { printf( "no strip %d of %d\n", n, strip_count ); exit( 3 ); }
    return strips[n - 1];
}

static int checked( HWND dialog, int id )
{
    return SendDlgItemMessageW( dialog, id, BM_GETCHECK, 0, 0 ) == BST_CHECKED;
}

int wmain( int argc, WCHAR **argv )
{
    WCHAR text[500] = L"";
    const WCHAR *action = argc > 1 ? argv[1] : L"";
    HWND hwnd;
    int i, count;

    if (!wcscmp( action, L"window" ) && argc == 3)
    {
        hwnd = find_window( argv[2] );
        printf( "%d\n", hwnd && IsWindowVisible( hwnd ));
    }
    else if (!wcscmp( action, L"get" ) && argc == 4)
    {
        hwnd = find_control( argv[2], argv[3] );
        SendMessageW( hwnd, WM_GETTEXT, ARRAYSIZE( text ), (LPARAM)text );
        printf( "enabled %d visible %d checked %d text %ls\n", !!IsWindowEnabled( hwnd ), !!IsWindowVisible( hwnd ),
                SendMessageW( hwnd, BM_GETCHECK, 0, 0 ) == BST_CHECKED, text );
    }
    else if ((!wcscmp( action, L"items" ) && argc == 4) || (!wcscmp( action, L"choose" ) && argc == 5))
    {
        hwnd = find_control( argv[2], argv[3] );
        count = SendMessageW( hwnd, CB_GETCOUNT, 0, 0 );
        for (i = 0; i < count; i++)
        {
            if (SendMessageW( hwnd, CB_GETLBTEXTLEN, i, 0 ) >= ARRAYSIZE( text )) continue;
            SendMessageW( hwnd, CB_GETLBTEXT, i, (LPARAM)text );
            if (argc == 4) printf( "%ls\n", text );
            else if (!wcscmp( text, argv[4] )) break;
        }
        if (argc == 4) return 0;
        if (i == count) { printf( "no line %ls\n", argv[4] ); return 3; }
        if (!IsWindowEnabled( hwnd )) { printf( "the list is gray\n" ); return 3; }
        SendMessageW( hwnd, CB_SETCURSEL, i, 0 );
        SendMessageW( GetParent( hwnd ), WM_COMMAND, MAKEWPARAM( GetDlgCtrlID( hwnd ), CBN_SELCHANGE ), (LPARAM)hwnd );
    }
    else if (!wcscmp( action, L"click" ) && argc == 4)
    {
        hwnd = find_control( argv[2], argv[3] );
        if (!IsWindowEnabled( hwnd )) { printf( "the button is gray\n" ); return 3; }
        PostMessageW( hwnd, BM_CLICK, 0, 0 );   /* it may open a dialog, which would keep a sent message */
    }
    else if (!wcscmp( action, L"type" ) && argc == 5)
        SendMessageW( find_control( argv[2], argv[3] ), WM_SETTEXT, 0, (LPARAM)argv[4] );
    else if (!wcscmp( action, L"command" ) && argc == 4)
        PostMessageW( find_window( argv[2] ), WM_COMMAND, _wtoi( argv[3] ), 0 );
    else if (!wcscmp( action, L"menu" ) && argc == 4)
        printf( "%s\n", GetMenuState( GetMenu( find_window( argv[2] )), _wtoi( argv[3] ), MF_BYCOMMAND ) &
                (MF_GRAYED | MF_DISABLED) ? "gray" : "enabled" );
    else if (!wcscmp( action, L"page" ) && argc == 4)
        SendMessageW( find_window( argv[2] ), PSM_SETCURSEL, _wtoi( argv[3] ), 0 );
    else if (!wcscmp( action, L"pos" ) && argc == 4)
        printf( "%d\n", (int)SendMessageW( find_control( argv[2], argv[3] ), TBM_GETPOS, 0, 0 ));
    else if (!wcscmp( action, L"play" ) && argc == 3)
    {
        if (!PlaySoundW( argv[2], NULL, SND_FILENAME | SND_LOOP | SND_ASYNC )) return 3;
        Sleep( INFINITE );
    }
    else if (!wcscmp( action, L"track" ) && argc == 5)
    {
        hwnd = find_control( argv[2], argv[3] );
        SendMessageW( hwnd, TBM_SETPOS, TRUE, _wtoi( argv[4] ));
        SendMessageW( GetParent( hwnd ), WM_HSCROLL, TB_ENDTRACK, (LPARAM)hwnd );
    }
    else if (!wcscmp( action, L"strips" ))
    {
        find_strips();
        for (i = 0; i < strip_count; i++)
        {
            hwnd = strips[i];
            SendDlgItemMessageW( hwnd, IDC_STRIP_NAME, WM_GETTEXT, ARRAYSIZE( text ), (LPARAM)text );
            printf( "%ls|%d|%d|%d|%d|%d\n", text, 100 - (int)SendDlgItemMessageW( hwnd, IDC_STRIP_VOLUME, TBM_GETPOS, 0, 0 ),
                    (int)SendDlgItemMessageW( hwnd, IDC_STRIP_BALANCE, TBM_GETPOS, 0, 0 ), checked( hwnd, IDC_STRIP_MUTE ),
                    checked( hwnd, IDC_STRIP_SELECT ), !!IsWindowEnabled( GetDlgItem( hwnd, IDC_STRIP_VOLUME )));
        }
    }
    else if (!wcscmp( action, L"slide" ) && argc == 5)
    {
        BOOL volume = !wcscmp( argv[3], L"volume" );
        HWND slider;

        hwnd = strip_number( argv[2] );
        slider = GetDlgItem( hwnd, volume ? IDC_STRIP_VOLUME : IDC_STRIP_BALANCE );
        SendMessageW( slider, TBM_SETPOS, TRUE, volume ? 100 - _wtoi( argv[4] ) : _wtoi( argv[4] ));
        SendMessageW( hwnd, volume ? WM_VSCROLL : WM_HSCROLL, TB_ENDTRACK, (LPARAM)slider );
    }
    else if (!wcscmp( action, L"press" ) && argc == 4)
        SendMessageW( GetDlgItem( strip_number( argv[2] ), !wcscmp( argv[3], L"mute" ) ? IDC_STRIP_MUTE : IDC_STRIP_SELECT ),
                      BM_CLICK, 0, 0 );
    else if (!wcscmp( action, L"lparam" ) && argc == 6)
        PostMessageW( find_window( argv[2] ), wcstoul( argv[3], NULL, 0 ), wcstoul( argv[4], NULL, 0 ), wcstoul( argv[5], NULL, 0 ));
    else
    {
        printf( "unknown action %ls\n", action );
        return 2;
    }
    return 0;
}
