/*
 * Random files, phrases and block sizes for src/dlls/wexsearch/textmatch.c (B349)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * textmatch-fuzz.exe [ROUNDS [SEED]]: each round makes a phrase and a file with the phrase, its beginning, its other case, other text and
 * junk, and reads the file in blocks of several sizes. For UTF-8, UTF-16 and code pages with one byte a letter the slow reference of
 * textmatch-test.c says what is right. For the other code pages there is none: every block size has to give what the whole file at once
 * gives. Each block is an allocation of its own, so that an address sanitizer sees a read past its end. The same seed gives the same rounds.
 * Last line: PASS or FAIL textmatch-fuzz.
 *
 * Build (textmatch-test.c is included for its reference, so it has to be beside this file):
 *   x86_64-w64-mingw32-gcc -O2 -Wall -I../src/dlls/wexsearch -o textmatch-fuzz.exe textmatch-fuzz.c ../src/dlls/wexsearch/textmatch.c
 *   cl /O1 /Zi /utf-8 /fsanitize=address /I..\src\dlls\wexsearch textmatch-fuzz.c ..\src\dlls\wexsearch\textmatch.c
 */

#define main textmatch_test_main
#include "textmatch-test.c"
#undef main

#define PHRASE_MAX 255      /* what the search page takes */

static unsigned int rnd_state;

static unsigned int rnd( unsigned int n )
{
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state % n;
}

/* letters whose other case has another length in UTF-8, letters with three forms, plain ones, and letters outside the BMP */
static const WCHAR letters[] =
{
    'a', 'B', 'k', 's', 'z', '1', ' ', 0xe9, 0xc9, 0xdf, 0xfc, 0x131, 0x130, 0x17f, 0x1c4, 0x1c5, 0x1c6, 0x23a, 0x2c65, 0x3a3, 0x3c2, 0x3c3,
    0x3b8, 0x3f4, 0x3d1, 0x412, 0x432, 0x1c80, 0x1e9e, 0x212a, 0x2126, 0x3c9, 0x10d0, 0x1c90, 0xa64a, 0xa64b, 0x4e2d, 0xff21, 0xff41, 0xfffd
};
static const WCHAR pairs[][2] = { { 0xd83d, 0xde00 }, { 0xd801, 0xdc00 }, { 0xd801, 0xdc28 }, { 0xd83a, 0xdd00 }, { 0xd83a, 0xdd22 } };

static size_t make_phrase( WCHAR *out, unsigned int max )
{
    size_t n = 0, want = 1 + rnd( max );

    while (n < want)
    {
        if (n + 2 <= want && !rnd( 9 ))
        {
            const WCHAR *pair = pairs[rnd( ARRAYSIZE(pairs) )];
            out[n++] = pair[0];
            out[n++] = pair[1];
        }
        else out[n++] = letters[rnd( ARRAYSIZE(letters) )];
    }
    out[n] = 0;
    return n;
}

static void change_case( WCHAR *str, size_t len )
{
    size_t i;
    WCHAR ch;

    for (i = 0; i < len; i++)
    {
        if (!rnd( 2 ) || (str[i] >= 0xd800 && str[i] < 0xe000)) continue;
        if (LCMapStringW( LOCALE_INVARIANT, rnd( 2 ) ? LCMAP_UPPERCASE : LCMAP_LOWERCASE, str + i, 1, &ch, 1 ) == 1) str[i] = ch;
    }
}

enum { FILE_UTF8, FILE_ANSI, FILE_UTF16LE, FILE_UTF16BE, FILE_KINDS };

static size_t put_text( const WCHAR *str, size_t len, int kind, UINT cp, BYTE *out, size_t size )
{
    size_t i;

    if (kind == FILE_UTF8 || kind == FILE_ANSI)
        return WideCharToMultiByte( kind == FILE_UTF8 ? CP_UTF8 : cp, 0, str, (int)len, (char *)out, (int)size, NULL, NULL );
    for (i = 0; i < len; i++)
    {
        BYTE lo = (BYTE)str[i], hi = (BYTE)(str[i] >> 8);
        out[2 * i] = kind == FILE_UTF16LE ? lo : hi;
        out[2 * i + 1] = kind == FILE_UTF16LE ? hi : lo;
    }
    return 2 * len;
}

/* block: the size of the blocks; 0: the whole file, 1: one byte each, else random up to this */
static BOOL search_in_blocks( TEXTMATCH *tm, const BYTE *file, size_t len, unsigned int block )
{
    size_t pos = 0;
    BOOL found = FALSE;

    textmatch_reset( tm );
    while (pos < len && !found)
    {
        size_t take = !block ? len : block == 1 ? 1 : 1 + rnd( block );
        BYTE *copy;

        if (take > len - pos) take = len - pos;
        if (!(copy = malloc( take ))) exit( 2 );
        memcpy( copy, file + pos, take );
        found = textmatch_feed( tm, copy, take );
        free( copy );
        pos += take;
    }
    return found ? found : textmatch_finish( tm );
}

int main( int argc, char **argv )
{
    static const UINT pages[] = { 1252, 1250, 1251, 1253, 1254, CP_UTF8, 932, 936, 950, 54936 };     /* the first six have a reference */
    static const unsigned int blocks[] = { 0, 1, 2, 5, 17, 64, 400, 2000 };
    unsigned int round, rounds = argc > 1 ? strtoul( argv[1], NULL, 10 ) : 20000, found = 0, checks = 0, wrong = 0, i;
    static BYTE file[8192];

    rnd_state = argc > 2 ? strtoul( argv[2], NULL, 10 ) : 1;
    if (!rnd_state) rnd_state = 1;

    for (round = 0; round < rounds; round++)
    {
        WCHAR needle[PHRASE_MAX + 1], part[PHRASE_MAX + 1];
        unsigned int page = rnd( ARRAYSIZE(pages) ), pieces = 1 + rnd( 8 );
        UINT cp = pages[page];
        BOOL case_sensitive = !rnd( 3 ), expect;
        size_t needle_len = make_phrase( needle, rnd( 12 ) ? 5 : PHRASE_MAX ), len = 0;
        int kind = rnd( FILE_KINDS );
        TEXTMATCH *tm = textmatch_create( needle, case_sensitive, cp );

        if (!tm)
        {
            printf( "round %u: no matcher\nFAIL textmatch-fuzz\n", round );
            return 1;
        }

        /* UTF-16BE is only known by its byte order mark */
        if (kind == FILE_UTF16BE || !rnd( 3 ))
        {
            if (kind == FILE_UTF8) len = write_bom( ENC_UTF8_BOM, file );
            else if (kind == FILE_UTF16LE) len = write_bom( ENC_UTF16LE_BOM, file );
            else if (kind == FILE_UTF16BE) len = write_bom( ENC_UTF16BE_BOM, file );
        }
        for (i = 0; i < pieces && len < 5500; i++)
        {
            size_t part_len = needle_len;
            unsigned int junk;

            switch (rnd( 5 ))
            {
            case 0:
                for (junk = rnd( 40 ); junk; junk--) file[len++] = (BYTE)rnd( 256 );
                continue;
            case 1:
                part_len = make_phrase( part, 20 );
                break;
            case 2:     /* only the beginning */
                memcpy( part, needle, needle_len * sizeof(WCHAR) );
                part_len = 1 + rnd( (unsigned int)needle_len );
                break;
            default:
                memcpy( part, needle, needle_len * sizeof(WCHAR) );
                if (rnd( 2 )) change_case( part, needle_len );
                break;
            }
            len += put_text( part, part_len, kind, cp, file + len, 1700 );
        }
        if (len && !rnd( 3 )) len -= rnd( (unsigned int)min( len, 7 ) );    /* ends anywhere */

        if (page < 6) expect = ref_contains( file, len, needle, case_sensitive, cp );
        else expect = search_in_blocks( tm, file, len, 0 );
        for (i = 0; i < ARRAYSIZE(blocks); i++)
        {
            BOOL got = search_in_blocks( tm, file, len, blocks[i] );

            checks++;
            if (got != expect && wrong++ < 12)
            {
                size_t j;
                printf( "round %u, code page %u, case sensitive %d, kind %d, %u bytes, blocks %u: got %d, expected %d, phrase", round, cp,
                        case_sensitive, kind, (unsigned int)len, blocks[i], got, expect );
                for (j = 0; j < needle_len && j < 12; j++) printf( " %04x", needle[j] );
                printf( "\n" );
            }
        }
        found += expect;
        textmatch_destroy( tm );
    }
    printf( "%u rounds, the phrase was there in %u, %u comparisons, %u wrong\n", rounds, found, checks, wrong );
    printf( "%s textmatch-fuzz\n", wrong || !found || found == rounds ? "FAIL" : "PASS" );
    return wrong != 0;
}
