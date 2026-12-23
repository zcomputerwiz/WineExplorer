/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Text of a dialog's control as UTF-8, for Setup and OOBE, which keep their strings in UTF-8. GetDlgItemTextA gives the ANSI
 * code page: other bytes for a letter like a umlaut, and "?" for what the code page does not have. A password read that way
 * never fits at the logon screen (B325). */
#ifndef __WEXDLGTEXT_H
#define __WEXDLGTEXT_H

#include <windows.h>

/* what the logon screens let somebody type */
#define WEX_PASSWORD_CHARS 127

/* FALSE, and out empty, when the text does not fit or is not valid Unicode: nothing is ever cut silently */
static inline BOOL wex_get_dlg_text( HWND dlg, int id, char *out, int size )
{
    WCHAR text[512];
    BOOL ret = FALSE;

    out[0] = 0;
    if (GetWindowTextLengthW( GetDlgItem( dlg, id ) ) < ARRAYSIZE(text))
    {
        GetDlgItemTextW( dlg, id, text, ARRAYSIZE(text) );
        ret = WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, size, NULL, NULL ) != 0;
        if (!ret) SecureZeroMemory( out, size );
    }
    SecureZeroMemory( text, sizeof(text) );
    return ret;
}

/* A value of an answer file as UTF-8, of at most chars characters. 0: it is not there; 1: read; -1: too long or not valid, and out
 * is empty: GetPrivateProfileString would cut it without a word. */
static inline int wex_get_answer( const WCHAR *file, const WCHAR *section, const WCHAR *key, int chars, char *out, int size )
{
    WCHAR text[512];
    int len = GetPrivateProfileStringW( section, key, L"", text, ARRAYSIZE(text), file ), ret = 0;

    out[0] = 0;
    if (len)
    {
        ret = len <= chars && WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, size, NULL, NULL ) ? 1 : -1;
        if (ret < 0) SecureZeroMemory( out, size );
    }
    SecureZeroMemory( text, sizeof(text) );
    return ret;
}

static inline void wex_set_dlg_text( HWND dlg, int id, const char *utf8 )
{
    WCHAR text[512];

    if (!MultiByteToWideChar( CP_UTF8, 0, utf8, -1, text, ARRAYSIZE(text) )) text[0] = 0;
    SetDlgItemTextW( dlg, id, text );
    SecureZeroMemory( text, sizeof(text) );
}

#endif /* __WEXDLGTEXT_H */
