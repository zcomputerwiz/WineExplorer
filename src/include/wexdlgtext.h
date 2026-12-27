/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Typed passwords, and other text of a dialog, as UTF-8: what PAM gets, from every window the same bytes. GetDlgItemTextA gives
 * the ANSI code page: other bytes for a letter like a umlaut, and "?" for what the code page does not have. A password read that
 * way never fits at the logon screen (B325). The buffers are WEX_PASSWORD_UTF8_MAX bytes (wexhost.h). */
#ifndef __WEXDLGTEXT_H
#define __WEXDLGTEXT_H

#include <windows.h>

/* what every window lets somebody type; only the Welcome screen takes more, for a password that a Linux tool has set. In UTF-8
 * that is at most 381 bytes. */
#define WEX_PASSWORD_CHARS 127

/* FALSE, and out empty, when the text does not fit or is not valid Unicode: a password is never changed silently */
static inline BOOL wex_password_utf8( const WCHAR *text, char *out, int size )
{
    if (WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, size, NULL, NULL )) return TRUE;
    SecureZeroMemory( out, size );
    return FALSE;
}

/* the same for the text of a control: nothing is ever cut silently */
static inline BOOL wex_get_dlg_text( HWND dlg, int id, char *out, int size )
{
    WCHAR text[512];
    BOOL ret = FALSE;

    out[0] = 0;
    if (GetWindowTextLengthW( GetDlgItem( dlg, id ) ) < ARRAYSIZE(text))
    {
        GetDlgItemTextW( dlg, id, text, ARRAYSIZE(text) );
        ret = wex_password_utf8( text, out, size );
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
        ret = len <= chars && wex_password_utf8( text, out, size ) ? 1 : -1;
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
