/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Text that a Linux library takes only as valid UTF-8. libdbus ends the program over any other string, and a long name that
 * was cut to a buffer's size can end inside a letter (B352). */
#ifndef __WEXUTF8_H
#define __WEXUTF8_H

/* bytes of the valid UTF-8 sequence at s, 0 if there is none; no surrogates, nothing longer than needed, nothing above U+10FFFF */
static inline int wex_utf8_sequence( const unsigned char *s )
{
    unsigned int c = s[0], min, code;
    int len, i;

    if (c < 0x80) return 1;
    if (c >= 0xc2 && c <= 0xdf) { len = 2; min = 0x80; code = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { len = 3; min = 0x800; code = c & 0x0f; }
    else if (c >= 0xf0 && c <= 0xf4) { len = 4; min = 0x10000; code = c & 0x07; }
    else return 0;
    for (i = 1; i < len; i++)
    {
        if ((s[i] & 0xc0) != 0x80) return 0;   /* the terminating 0 as well */
        code = code << 6 | (s[i] & 0x3f);
    }
    if (code < min || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return 0;
    return len;
}

static inline int wex_utf8_valid( const char *text )
{
    const unsigned char *s = (const unsigned char *)text;
    int len;

    for (; *s; s += len) if (!(len = wex_utf8_sequence( s ))) return 0;
    return 1;
}

/* A letter that is cut off at the end goes, every other byte that is no text becomes a question mark. */
static inline void wex_utf8_repair( char *text )
{
    unsigned char *s = (unsigned char *)text;
    int len, i, want;

    while (*s)
    {
        if ((len = wex_utf8_sequence( s ))) { s += len; continue; }
        want = *s >= 0xf0 && *s <= 0xf4 ? 4 : *s >= 0xe0 && *s < 0xf0 ? 3 : *s >= 0xc2 && *s < 0xe0 ? 2 : 1;
        for (i = 1; i < want && (s[i] & 0xc0) == 0x80; i++) /* nothing */;
        if (want > 1 && !s[i]) { *s = 0; return; }
        *s++ = '?';
    }
}

#endif /* __WEXUTF8_H */
