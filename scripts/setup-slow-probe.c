/*
 * The windows of Setup and of the first start (setup.exe, oobe.exe) from another process, for setup-slow-check.sh and
 * setup-wifi-check.sh
 *
 * setup-slow-probe.exe SECONDS STEP ...
 *   prints the step that fails, status 1. A step waits up to SECONDS for its control:
 *     shows:TEXT        a visible window or page has TEXT in a control
 *     click:ID          the enabled control ID of a visible window or page (the wizard's buttons: 12323 Back, 12324 Next, 12325 Finish)
 *     text:ID=TEXT      the same for an edit control
 *     value:ID=TEXT     an edit control has this text
 *     box:ID=TEXT       a message box with TEXT, answered with ID (2 Cancel, 4 Retry)
 *     none:TEXT         no visible window has TEXT
 *     gray:ID           the control ID is visible and disabled
 *     cells:ID=A|B|C    the list ID has a row with these texts
 *     pick:ID=TEXT      the entry of the drop-down list that begins with TEXT is chosen
 *     row:ID=A          the row whose first text is A is selected (no text of a list of another bitness)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct search { const WCHAR *text; int id; BOOL box, quick, gray; HWND found, top; };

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

    if (!IsWindowVisible( hwnd ) || (s->id && (GetDlgCtrlID( hwnd ) != s->id || !IsWindowEnabled( hwnd ) != s->gray))) return TRUE;
    if (s->text && !has_text( hwnd, s->text, s->quick )) return TRUE;
    s->found = hwnd;
    return FALSE;
}

/* a message box: its text has the id 0xffff and it has no child dialog, and nothing to type into */
static BOOL CALLBACK top_proc( HWND hwnd, LPARAM lparam )
{
    struct search *s = (struct search *)lparam;
    WCHAR class[32];

    GetClassNameW( hwnd, class, ARRAYSIZE(class) );
    if (wcscmp( class, L"#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    if (s->box != (GetDlgItem( hwnd, 0xffff ) && !FindWindowExW( hwnd, NULL, L"#32770", NULL ) &&
                   !FindWindowExW( hwnd, NULL, L"Edit", NULL ))) return TRUE;
    if (!s->box && s->id && !IsWindowEnabled( hwnd )) return TRUE;
    EnumChildWindows( hwnd, child_proc, lparam );
    s->top = hwnd;
    return !s->found;
}

/* the texts of the list are read in its own process */
static BOOL find_row( HWND list, const WCHAR *wanted, BOOL select )
{
    struct { LVITEMW item; WCHAR text[200]; } here = { { 0 } }, *there;
    int row, column, rows = SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 );
    WCHAR cells[600];
    HANDLE process;
    BOOL ret = FALSE;
    DWORD pid;

    GetWindowThreadProcessId( list, &pid );
    process = OpenProcess( PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid );
    there = VirtualAllocEx( process, NULL, sizeof(*there), MEM_COMMIT, PAGE_READWRITE );
    for (row = 0; there && row < rows && !ret; row++)
    {
        cells[0] = 0;
        for (column = 0; column < (select ? 1 : 3); column++)
        {
            here.item.iSubItem = column;
            here.item.pszText = there->text;
            here.item.cchTextMax = ARRAYSIZE(there->text);
            WriteProcessMemory( process, there, &here.item, sizeof(here.item), NULL );
            SendMessageW( list, LVM_GETITEMTEXTW, row, (LPARAM)&there->item );
            ReadProcessMemory( process, there->text, here.text, sizeof(here.text), NULL );
            if (column) wcscat( cells, L"|" );
            wcscat( cells, here.text );
        }
        ret = !wcscmp( cells, wanted );
        if (!ret || !select) continue;
        here.item.state = here.item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        WriteProcessMemory( process, there, &here.item, sizeof(here.item), NULL );
        SendMessageW( list, LVM_SETITEMSTATE, row, (LPARAM)&there->item );
    }
    if (there) VirtualFreeEx( process, there, 0, MEM_RELEASE );
    CloseHandle( process );
    return ret;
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
    s.gray = !wcscmp( verb, L"gray" );
    EnumWindows( top_proc, (LPARAM)&s );
    if (!s.found || s.gray) return s.found != NULL;
    if (!wcscmp( verb, L"row" ) || !wcscmp( verb, L"cells" )) return find_row( s.found, value, verb[0] == 'r' );
    if (!wcscmp( verb, L"pick" ))
    {
        if (SendMessageW( s.found, CB_SELECTSTRING, -1, (LPARAM)value ) == CB_ERR) return FALSE;
        SendMessageW( GetParent( s.found ), WM_COMMAND, MAKEWPARAM( id, CBN_SELCHANGE ), (LPARAM)s.found );
        return TRUE;
    }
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
