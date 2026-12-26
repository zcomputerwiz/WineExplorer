/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* dlgtext-test.c: src/include/wexdlgtext.h as Setup and OOBE use it, for dlgtext-check.sh (B325).
 *   type FILE    a wizard page like theirs (PropertySheetA) with a password field; what is typed is written to FILE as UTF-8 when
 *                Next is pressed. The window's title is "dlgtext-test".
 *   limits       what does not fit and what is not valid Unicode is refused and leaves nothing; the same for an answer file.
 *                Also what is a name for a computer (src/include/wexhostname.h), which Setup's page asks for with the password
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "wexhost.h"
#include "wexdlgtext.h"
#include "wexhostname.h"

static const char *file_name;

static INT_PTR CALLBACK page_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_INITDIALOG)
    {
        SendDlgItemMessageW( dlg, 100, EM_LIMITTEXT, 127, 0 );
        return TRUE;
    }
    if (msg == WM_NOTIFY && ((NMHDR *)lparam)->code == PSN_SETACTIVE)
    {
        SendMessageA( GetParent( dlg ), PSM_SETWIZBUTTONS, 0, PSWIZB_FINISH );
        return TRUE;
    }
    if (msg == WM_NOTIFY && ((NMHDR *)lparam)->code == PSN_WIZFINISH)
    {
        char text[WEX_PASSWORD_UTF8_MAX];
        BOOL ok = wex_get_dlg_text( dlg, 100, text, sizeof(text) );
        FILE *f = fopen( file_name, "wb" );

        if (f)
        {
            fputs( ok ? text : "refused", f );
            fclose( f );
        }
        return TRUE;
    }
    return FALSE;
}

/* a dialog template in memory with one edit control, so that the test needs no resource compiler */
static DLGTEMPLATE *make_template( void )
{
    static DWORD buffer[64];
    DLGTEMPLATE *dlg = (DLGTEMPLATE *)buffer;
    DLGITEMTEMPLATE *item;
    WORD *w;

    dlg->style = WS_CHILD | WS_VISIBLE | WS_CAPTION;
    dlg->cdit = 1;
    dlg->cx = 200;
    dlg->cy = 80;
    w = (WORD *)(dlg + 1);
    *w++ = 0; *w++ = 0; *w++ = 0;
    item = (DLGITEMTEMPLATE *)(((ULONG_PTR)w + 3) & ~(ULONG_PTR)3);
    item->style = WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL;
    item->x = 10; item->y = 10; item->cx = 180; item->cy = 14;
    item->id = 100;
    w = (WORD *)(item + 1);
    *w++ = 0xffff; *w++ = 0x81;   /* an edit control */
    *w++ = 0; *w++ = 0;
    return dlg;
}

static int type_test( void )
{
    PROPSHEETPAGEA page = { sizeof(page) };
    PROPSHEETHEADERA sheet = { sizeof(sheet) };

    page.dwFlags = PSP_DLGINDIRECT | PSP_USETITLE;
    page.pszTitle = "dlgtext-test";   /* a wizard's title is its page's */
    page.pResource = make_template();
    page.pfnDlgProc = page_proc;
    sheet.dwFlags = PSH_PROPSHEETPAGE | PSH_WIZARD;
    sheet.pszCaption = "dlgtext-test";
    sheet.nPages = 1;
    sheet.ppsp = &page;
    return PropertySheetA( &sheet ) < 0;
}

/* an answer file: 127 characters are taken, 128 and 300 are refused and leave nothing, a missing value is no error */
static int answers_test( void )
{
    static const struct { const WCHAR *key; int count, expect; } tests[] =
        { { L"Short", 127, 1 }, { L"Long", 128, -1 }, { L"Cut", 300, -1 }, { L"Longest", 600, -1 }, { L"Missing", 0, 0 } };
    WCHAR dir[MAX_PATH], file[MAX_PATH], text[601];
    char out[WEX_PASSWORD_UTF8_MAX];
    int i, j, ret, failed = 0;

    GetTempPathW( MAX_PATH, dir );
    GetTempFileNameW( dir, L"ans", 0, file );
    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        for (j = 0; j < tests[i].count; j++) text[j] = 'a' + j % 26;
        text[j] = 0;
        if (j) WritePrivateProfileStringW( L"Test", tests[i].key, text, file );
        memset( out, 'x', sizeof(out) );
        ret = wex_get_answer( file, L"Test", tests[i].key, WEX_PASSWORD_CHARS, out, sizeof(out) );
        if (ret == tests[i].expect && strlen( out ) == (ret == 1 ? tests[i].count : 0)) printf( "PASS answer file, %d characters\n", tests[i].count );
        else { printf( "FAIL answer file, %d characters: %d\n", tests[i].count, ret ); failed = 1; }
    }
    DeleteFileW( file );
    return failed;
}

static int limits_test( void )
{
    HWND parent = CreateWindowExW( 0, L"Static", NULL, WS_POPUP, 0, 0, 300, 100, NULL, NULL, NULL, NULL );
    HWND edit = CreateWindowExW( 0, L"Edit", NULL, WS_CHILD, 0, 0, 200, 20, parent, (HMENU)100, NULL, NULL );
    static const struct { WCHAR letter; int count; BOOL fits; } tests[] =
    {
        { 'a', 127, TRUE }, { 0x43f, 127, TRUE },      /* Cyrillic, 254 bytes */
        { 0x20ac, 127, TRUE },                         /* the euro sign, 381 bytes: as much as a window takes */
        { 0x20ac, 171, FALSE },                        /* 513 bytes */
        { 0xd800, 1, FALSE },                          /* half of a surrogate pair */
        { 'a', 600, FALSE },
    };
    WCHAR text[601];
    int i, j, failed = 0;

    SendMessageW( edit, EM_LIMITTEXT, 1000, 0 );
    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        char out[WEX_PASSWORD_UTF8_MAX];
        BOOL ret;

        for (j = 0; j < tests[i].count; j++) text[j] = tests[i].letter;
        text[j] = 0;
        SetWindowTextW( edit, text );
        memset( out, 'x', sizeof(out) );
        ret = wex_get_dlg_text( parent, 100, out, sizeof(out) );
        if (!!ret == tests[i].fits && (ret || !out[0])) printf( "PASS U+%04X, %d times\n", tests[i].letter, tests[i].count );
        else { printf( "FAIL U+%04X, %d times: %d\n", tests[i].letter, tests[i].count, ret ); failed = 1; }
    }
    DestroyWindow( parent );
    return answers_test() || failed;
}

static int names_test( void )
{
    static const char *const good[] = { "WEX-PC", "a", "pc1", "1pc", "ABCDEFGHIJKLMNO" };
    static const char *const bad[] = { "", "ABCDEFGHIJKLMNOP", "my pc", "my_pc", "pc.home", "pc!", "a@b", "-pc", "pc-", "123", "b\xc3\xbcro", "a/b" };
    int i, failed = 0;

    for (i = 0; i < ARRAYSIZE(good); i++) if (!wex_valid_computer_name( good[i] )) { printf( "FAIL the name %s is refused\n", good[i] ); failed = 1; }
    for (i = 0; i < ARRAYSIZE(bad); i++) if (wex_valid_computer_name( bad[i] )) { printf( "FAIL the name %s is taken\n", bad[i] ); failed = 1; }
    if (!failed) printf( "PASS names of computers\n" );
    return failed;
}

int main( int argc, char **argv )
{
    if (argc == 3 && !strcmp( argv[1], "type" ))
    {
        file_name = argv[2];
        return type_test();
    }
    return names_test() | limits_test();
}
