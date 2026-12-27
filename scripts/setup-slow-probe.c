/*
 * The windows of Setup and of the first start (setup.exe, oobe.exe) from another process, for setup-slow-check.sh
 *
 * setup-slow-probe.exe SECONDS STEP ...
 *   prints the step that fails, status 1. A step waits up to SECONDS for its control:
 *     shows:TEXT        a visible window or page has TEXT in a control
 *     click:ID          the enabled control ID of a visible window or page (the wizard's buttons: 12323 Back, 12324 Next, 12325 Finish)
 *     text:ID=TEXT      the same for an edit control
 *     value:ID=TEXT     an edit control has this text
 *     box:ID=TEXT       a message box with TEXT, answered with ID (2 Cancel, 4 Retry)
 *     none:TEXT         no visible window has TEXT
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct search { const WCHAR *text; int id; BOOL box, quick; HWND found, top; };

/* quick: without a message, which a thread that is busy for long does not answer */
static BOOL has_text( HWND hwnd, const WCHAR *wanted, BOOL quick )
{
    WCHAR text[2000] = L"";

    if (quick) return GetWindowTextW( hwnd, text, ARRAYSIZE(text) ) && wcsstr( text, wanted );
    SendMessageTimeoutW( hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text, SMTO_ABORTIFHUNG, 2000, NULL );
    return wcsstr( text, wanted ) != NULL;
}

static BOOL CALLBACK child_proc( HWND hwnd, LPARAM lparam )
{
    struct search *s = (struct search *)lparam;

    if (!IsWindowVisible( hwnd ) || (s->id && (GetDlgCtrlID( hwnd ) != s->id || !IsWindowEnabled( hwnd )))) return TRUE;
    if (s->text && !has_text( hwnd, s->text, s->quick )) return TRUE;
    s->found = hwnd;
    return FALSE;
}

/* a message box: its text has the id 0xffff and it has no child dialog */
static BOOL CALLBACK top_proc( HWND hwnd, LPARAM lparam )
{
    struct search *s = (struct search *)lparam;
    WCHAR class[32];

    GetClassNameW( hwnd, class, ARRAYSIZE(class) );
    if (wcscmp( class, L"#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    if (s->box != (GetDlgItem( hwnd, 0xffff ) && !FindWindowExW( hwnd, NULL, L"#32770", NULL ))) return TRUE;
    if (!s->box && s->id && !IsWindowEnabled( hwnd )) return TRUE;
    EnumChildWindows( hwnd, child_proc, lparam );
    s->top = hwnd;
    return !s->found;
}

static BOOL try_step( const WCHAR *verb, int id, const WCHAR *value )
{
    struct search s = { NULL };
    WCHAR text[600] = L"";

    if (!wcscmp( verb, L"box" ))
    {
        s.box = TRUE;
        s.text = value;
        EnumWindows( top_proc, (LPARAM)&s );
        if (!s.found || !GetDlgItem( s.top, id )) return FALSE;
        PostMessageW( s.top, WM_COMMAND, id, 0 );
        while (IsWindow( s.top )) Sleep( 20 );
        return TRUE;
    }
    if (!wcscmp( verb, L"shows" ) || !wcscmp( verb, L"none" ))
    {
        s.text = value;
        s.quick = TRUE;
        EnumWindows( top_proc, (LPARAM)&s );
        s.quick = FALSE;
        if (!s.found) EnumWindows( top_proc, (LPARAM)&s );
        if (!s.found) { s.box = TRUE; EnumWindows( top_proc, (LPARAM)&s ); }
        return (verb[0] == 's') == (s.found != NULL);
    }
    s.id = id;
    EnumWindows( top_proc, (LPARAM)&s );
    if (!s.found) return FALSE;
    if (!wcscmp( verb, L"click" )) return PostMessageW( s.found, BM_CLICK, 0, 0 );
    if (!wcscmp( verb, L"text" )) SendMessageTimeoutW( s.found, WM_SETTEXT, 0, (LPARAM)value, SMTO_ABORTIFHUNG, 2000, NULL );
    /* a password box does not give its text to another process */
    if (GetWindowLongW( s.found, GWL_STYLE ) & ES_PASSWORD) return TRUE;
    SendMessageTimeoutW( s.found, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text, SMTO_ABORTIFHUNG, 2000, NULL );
    return !wcscmp( text, value );
}

int wmain( int argc, WCHAR **argv )
{
    int i;

    if (argc < 3) return 2;
    for (i = 2; i < argc; i++)
    {
        WCHAR *step = _wcsdup( argv[i] ), *value = wcschr( step, ':' );
        DWORD end = GetTickCount() + 1000 * _wtoi( argv[1] );
        int id = 0;
        BOOL done;

        if (!value) return 2;
        *value++ = 0;
        if (wcscmp( step, L"shows" ) && wcscmp( step, L"none" ))
        {
            id = _wtoi( value );
            value = (value = wcschr( value, '=' )) ? value + 1 : NULL;
        }
        while (!(done = try_step( step, id, value ? value : L"" )) && (int)(end - GetTickCount()) > 0) Sleep( 50 );
        if (!done)
        {
            printf( "step %d failed: %ls\n", i - 1, argv[i] );
            return 1;
        }
        /* a click changes the page a moment later: the next step must not find the old page's control */
        if (!wcscmp( step, L"click" )) Sleep( 400 );
        free( step );
    }
    return 0;
}
