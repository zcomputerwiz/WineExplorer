/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The checks of a notification message (include/wine/wex_toast.h) by themselves, with messages whose numbers are wrong. Every
 * message lies directly before a page that cannot be read, so that reading past its end ends the test.
 * build: tests/toast/build-messagetest.sh
 */

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <windows.h>
#include "wine/wex_toast.h"

static int failures, checks;
static BYTE *page_end;      /* the first byte that cannot be read */

#define check( ok, ... ) do { checks++; if (!(ok)) { failures++; printf( "FAIL %d: ", __LINE__ ); printf( __VA_ARGS__ ); printf( "\n" ); } } while (0)

struct build
{
    struct wex_toast_show show;
    WCHAR rest[WEX_TOAST_STRINGS_MAX + 1 + WEX_TOAST_PICTURE_MAX * WEX_TOAST_PICTURE_MAX * 2];
};
static struct build build;

/* a right message with these lengths; every string has its own letter, the picture's bytes are 0x55 */
static UINT32 make( UINT16 id, UINT16 title, UINT16 text, UINT16 tag, UINT16 group, UINT16 width, UINT16 height )
{
    UINT32 chars = 0, i;

    memset( &build, 0, sizeof(build) );
    build.show.hdr.magic = WEX_TOAST_MAGIC;
    build.show.hdr.version = WEX_TOAST_VERSION;
    build.show.hdr.kind = WEX_TOAST_SHOW;
    build.show.hdr.number = 7;
    build.show.id_len = id;
    build.show.title_len = title;
    build.show.text_len = text;
    build.show.tag_len = tag;
    build.show.group_len = group;
    build.show.picture_width = width;
    build.show.picture_height = height;
    for (i = 0; i < id; i++) build.rest[chars++] = 'i';
    for (i = 0; i < title; i++) build.rest[chars++] = 't';
    for (i = 0; i < text; i++) build.rest[chars++] = 'x';
    for (i = 0; i < tag; i++) build.rest[chars++] = 'g';
    for (i = 0; i < group; i++) build.rest[chars++] = 'r';
    chars += chars & 1;
    memset( build.rest + chars, 0x55, (size_t)width * height * 4 );
    return build.show.hdr.size = sizeof(build.show) + chars * sizeof(WCHAR) + (UINT32)width * height * 4;
}

/* the message as built, size bytes of it, at the end of the readable memory */
static BOOL parse( UINT32 size, struct wex_toast_parts *parts )
{
    BYTE *at = page_end - size;

    memcpy( at, &build, size );
    return wex_toast_parse_show( at, size, parts );
}

static BOOL all( const WCHAR *str, UINT32 len, WCHAR c )
{
    while (len--) if (*str++ != c) return FALSE;
    return TRUE;
}

static void test_good(void)
{
    static const UINT16 cases[][7] =
    {
        { 0, 0, 0, 0, 0, 0, 0 }, { 0, 5, 11, 0, 0, 0, 0 }, { 3, 4, 5, 6, 7, 2, 3 }, { 0, 1, 0, 0, 0, 1, 1 },
        { WEX_TOAST_ID_MAX, WEX_TOAST_TITLE_MAX, WEX_TOAST_TEXT_MAX, WEX_TOAST_TAG_MAX, WEX_TOAST_TAG_MAX,
          WEX_TOAST_PICTURE_MAX, WEX_TOAST_PICTURE_MAX },
        { WEX_TOAST_ID_MAX, WEX_TOAST_TITLE_MAX, WEX_TOAST_TEXT_MAX - 1, WEX_TOAST_TAG_MAX, WEX_TOAST_TAG_MAX, 256, 1 },
    };
    struct wex_toast_parts p;
    UINT32 i, j, size;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        const UINT16 *c = cases[i];
        size = make( c[0], c[1], c[2], c[3], c[4], c[5], c[6] );
        check( size <= WEX_TOAST_MESSAGE_MAX, "case %u: %u bytes", (UINT)i, (UINT)size );
        if (!parse( size, &p )) { check( FALSE, "case %u refused", (UINT)i ); continue; }
        check( all( p.id, c[0], 'i' ) && all( p.title, c[1], 't' ) && all( p.text, c[2], 'x' ) && all( p.tag, c[3], 'g' ) &&
               all( p.group, c[4], 'r' ), "case %u: strings", (UINT)i );
        check( p.picture_size == (UINT32)c[5] * c[6] * 4 && !p.picture == !p.picture_size, "case %u: picture", (UINT)i );
        for (j = 0; j < p.picture_size && p.picture[j] == 0x55; j++) ;
        check( j == p.picture_size, "case %u: pixels", (UINT)i );
    }
}

static void test_sizes(void)
{
    struct wex_toast_parts p;
    UINT32 size, cut;

    /* cut off at every length, once with the true size in the header and once with the size of what is there */
    size = make( 3, 4, 5, 1, 2, 3, 2 );
    for (cut = 0; cut < size; cut++)
    {
        build.show.hdr.size = size;
        check( !parse( cut, &p ), "cut to %u bytes", (UINT)cut );
        build.show.hdr.size = cut;
        check( !parse( cut, &p ), "cut to %u bytes, and says so", (UINT)cut );
    }
    build.show.hdr.size = size + 4;
    check( !parse( size + 4, &p ), "four bytes too many" );
    build.show.hdr.size = ~0u;
    check( !parse( size, &p ), "a size that is not the message's" );
}

#define WRONG( field, bad ) do { size = make( 2, 3, 4, 1, 1, 4, 4 ); build.show.field = (bad); \
                                 check( !parse( size, &p ), #field " = " #bad ); } while (0)

static void test_numbers(void)
{
    struct wex_toast_parts p;
    UINT32 size;

    WRONG( hdr.magic, 0 );
    WRONG( hdr.version, 2 );
    WRONG( hdr.kind, WEX_TOAST_HIDE );
    WRONG( hdr.kind, 0xffff );
    WRONG( hdr.value, 1 );
    WRONG( hdr.reserved, 1 );
    WRONG( reserved, 1 );
    WRONG( id_len, 0xffff );
    WRONG( title_len, 0xffff );
    WRONG( text_len, 0xffff );
    WRONG( tag_len, WEX_TOAST_TAG_MAX + 1 );
    WRONG( group_len, 0xffff );
    WRONG( picture_width, 0 );
    WRONG( picture_height, 0 );
    WRONG( picture_width, 5 );
    WRONG( picture_height, 3 );
    WRONG( picture_width, 0xffff );
    WRONG( picture_height, 0xffff );

    /* 65535 x 65535 x 4 is 0xfff80004 in 32 bits, and 32768 x 32768 x 4 is 0: neither may pass for a small picture */
    size = make( 2, 3, 4, 1, 0, 0, 0 );
    build.show.picture_width = build.show.picture_height = 0x8000;
    check( !parse( size, &p ), "a picture whose size overflows to nothing" );

    /* the lengths moved between the strings: the same sum is a right message, with other parts */
    size = make( 0, 3, 4, 0, 0, 0, 0 );
    build.show.title_len = 5;
    build.show.text_len = 2;
    check( parse( size, &p ) && p.text == p.title + 5, "the parts follow the lengths" );

    /* the filler of an odd number of characters */
    size = make( 0, 3, 0, 0, 0, 1, 1 );
    build.rest[3] = 'z';
    check( !parse( size, &p ), "a filler that is not 0" );

    /* a question about the setting has the id only */
    size = make( 4, 0, 0, 0, 0, 0, 0 );
    build.show.hdr.kind = WEX_TOAST_SETTING;
    check( parse( size, &p ) && p.show->id_len == 4, "a question about an id" );
    size = make( 4, 2, 0, 0, 0, 0, 0 );
    build.show.hdr.kind = WEX_TOAST_SETTING;
    check( !parse( size, &p ), "a question with a title" );
}

int main(void)
{
    SYSTEM_INFO si;
    DWORD old;
    SIZE_T size;
    BYTE *mem;

    GetSystemInfo( &si );
    size = (sizeof(build) + si.dwPageSize - 1) / si.dwPageSize * si.dwPageSize;
    if (!(mem = VirtualAlloc( NULL, size + si.dwPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE )) ||
        !VirtualProtect( mem + size, si.dwPageSize, PAGE_NOACCESS, &old ))
    {
        printf( "messagetest: no memory\n" );
        return 1;
    }
    page_end = mem + size;
    test_good();
    test_sizes();
    test_numbers();
    printf( "messagetest: %d checks, %d failures\n", checks, failures );
    return failures != 0;
}
