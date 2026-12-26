/*
 * The numbers of the active visual style: sizes, margins, colours and fade times of its parts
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
 * style-numbers-probe.exe LOG [DPI [CLASS...]]: opens no window and changes nothing. Every part is drawn into memory, 60x24 at 96 DPI
 * (glyphs at their own size), on white and on black. A line:
 *   CLASS part state: true size, draw size, content margins, text colour, fade from state 1, pixels of the middle row and of the middle column
 *   (three from each end and the centre), corner (the diagonal), the three most frequent colours with their share.
 *   A class of the form WxH, as 17x40, sets the size (at 96 DPI) of the parts after it that have none of their own, and has the runs
 *   of one colour along the middle row and column said for them: the thickness of a line, the size of an arrow.
 * A pixel is RRGGBB, with /AA when it is not opaque. "= N" is a state that looks like state N. It keeps no picture.
 *
 * Build: x86_64-w64-mingw32-gcc -municode -o style-numbers-probe.exe style-numbers-probe.c -luxtheme -lgdi32 -luser32
 */

#include <windows.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_STATES 21

typedef HTHEME (WINAPI *OPEN_FOR_DPI)( HWND, LPCWSTR, UINT );
typedef BOOL (WINAPI *SPI_FOR_DPI)( UINT, UINT, void *, UINT, UINT );

static FILE *out;
static HDC white_dc, black_dc;
static DWORD *white_bits, *black_bits;
static int width, height;
static int given_width, given_height;

static const WCHAR *all_classes[] =
{
    L"Button", L"Edit", L"Combobox", L"ScrollBar", L"Tab", L"Header", L"ListView", L"TreeView", L"Tooltip", L"Menu", L"Status",
    L"Toolbar", L"Spin", L"Progress", L"Trackbar", L"Rebar", L"Explorer::ListView", L"Explorer::TreeView",
    L"DarkMode_Explorer::Button", L"DarkMode_Explorer::Edit", L"DarkMode_CFD::Combobox", L"DarkMode_CFD::Edit",
    L"DarkMode_Explorer::ScrollBar", L"DarkMode_Explorer::ListView", L"DarkMode_Explorer::TreeView", L"DarkMode_Explorer::Tooltip",
};

static HDC make_dc( int w, int h, DWORD **bits )
{
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB }};
    HDC dc = CreateCompatibleDC( NULL );
    SelectObject( dc, CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)bits, NULL, 0 ));
    return dc;
}

static void release_dc( HDC dc )
{
    HBITMAP bmp = GetCurrentObject( dc, OBJ_BITMAP );
    DeleteDC( dc );
    DeleteObject( bmp );
}

/* colour and alpha from the two backgrounds */
static DWORD pixel( int x, int y )
{
    DWORD w = white_bits[y * width + x], b = black_bits[y * width + x], ret = 0;
    int i, alpha = 0;

    for (i = 0; i < 24; i += 8)
    {
        int a = 255 - ((int)((w >> i) & 0xff) - (int)((b >> i) & 0xff));
        if (a > alpha) alpha = min( a, 255 );
    }
    if (!alpha) return 0;
    for (i = 0; i < 24; i += 8) ret |= (DWORD)min( 255, ((b >> i) & 0xff) * 255 / alpha ) << i;
    return ret | (DWORD)alpha << 24;
}

static void say_colour( DWORD c )
{
    if (!(c >> 24)) fprintf( out, " -" );
    else if (c >> 24 == 255) fprintf( out, " %06lx", c & 0xffffff );
    else fprintf( out, " %06lx/%02lx", c & 0xffffff, c >> 24 );
}

static void say_common( void )
{
    static struct { DWORD colour; int count; } seen[4096];
    int i, j, k, best, n = 0;

    for (i = 0; i < width * height; i++)
    {
        DWORD c = pixel( i % width, i / width );
        for (j = 0; j < n && seen[j].colour != c; j++);
        if (j == n && n < 4096) { seen[n].colour = c; seen[n++].count = 0; }
        if (j < n) seen[j].count++;
    }
    fprintf( out, " | most" );
    for (k = 0; k < 3 && k < n; k++)
    {
        for (best = 0, j = 1; j < n; j++) if (seen[j].count > seen[best].count) best = j;
        if (!seen[best].count) break;
        say_colour( seen[best].colour );
        fprintf( out, " %d%%", seen[best].count * 100 / (width * height) );
        seen[best].count = 0;
    }
}

static unsigned hash_bits( void )
{
    unsigned h = 2166136261u;
    int i;
    for (i = 0; i < width * height; i++)
    {
        h = (h ^ (white_bits[i] & 0xffffff)) * 16777619u;
        h = (h ^ (black_bits[i] & 0xffffff)) * 16777619u;
    }
    return h;
}

static void do_part( HTHEME theme, const WCHAR *name, int part, int dpi )
{
    unsigned hashes[MAX_STATES] = {0};
    COLORREF colours[MAX_STATES];
    int state, i, x, y;

    for (state = 1; state < MAX_STATES; state++)
    {
        RECT rect;
        MARGINS m = {0};
        SIZE size = {0}, draw = {0};
        DWORD fade = 0;
        int sizing = -1;
        HRESULT hr, text;

        GetThemePartSize( theme, white_dc, part, state, NULL, TS_TRUE, &size );
        GetThemePartSize( theme, NULL, part, state, NULL, TS_DRAW, &draw );
        width = MulDiv( given_width ? given_width : 60, dpi, 96 );
        height = MulDiv( given_width ? given_height : 24, dpi, 96 );
        /* only a glyph has a size of its own; Wine says one for the pictures of boxes as well */
        if (GetThemeEnumValue( theme, part, state, 4004 /* TMT_SIZINGTYPE */, &sizing ) || sizing) draw.cx = draw.cy = 0;
        if (draw.cx > 6 && draw.cy > 6 && draw.cx <= 64 && draw.cy <= 64) { width = draw.cx; height = draw.cy; }
        white_dc = make_dc( width, height, &white_bits );
        black_dc = make_dc( width, height, &black_bits );
        SetRect( &rect, 0, 0, width, height );
        FillRect( white_dc, &rect, GetStockObject( WHITE_BRUSH ));
        FillRect( black_dc, &rect, GetStockObject( BLACK_BRUSH ));
        hr = DrawThemeBackground( theme, white_dc, part, state, &rect, NULL );
        DrawThemeBackground( theme, black_dc, part, state, &rect, NULL );
        GdiFlush();

        text = GetThemeColor( theme, part, state, 3803 /* TMT_TEXTCOLOR */, &colours[state] );
        if (text) colours[state] = 0xffffffff;
        hashes[state] = hash_bits();
        for (i = 1; i < state && (hashes[i] != hashes[state] || colours[i] != colours[state]); i++);

        fprintf( out, "%ls %d %d:", name, part, state );
        if (i < state) fprintf( out, " = %d", i );
        else
        {
            fprintf( out, " %ldx%ld draw %ldx%ld", size.cx, size.cy, draw.cx, draw.cy );
            if (hr) fprintf( out, " error %08lx", hr );
            if (!GetThemeMargins( theme, white_dc, part, state, 3602 /* TMT_CONTENTMARGINS */, NULL, &m ))
                fprintf( out, " margins %d,%d,%d,%d", m.cxLeftWidth, m.cyTopHeight, m.cxRightWidth, m.cyBottomHeight );
            if (!text) fprintf( out, " text %02x%02x%02x", GetRValue( colours[state] ), GetGValue( colours[state] ), GetBValue( colours[state] ));
            if (state > 1 && !GetThemeTransitionDuration( theme, part, 1, state, 6000, &fade ) && fade) fprintf( out, " fade %lu", fade );
            fprintf( out, " | row" );
            for (x = 0; x < 3; x++) say_colour( pixel( x, height / 2 ));
            say_colour( pixel( width / 2, height / 2 ));
            for (x = width - 3; x < width; x++) say_colour( pixel( x, height / 2 ));
            fprintf( out, " | column" );
            for (y = 0; y < 3; y++) say_colour( pixel( width / 2, y ));
            for (y = height - 3; y < height; y++) say_colour( pixel( width / 2, y ));
            fprintf( out, " | corner" );
            for (x = 0; x < 4; x++) say_colour( pixel( x, x ));
            say_common();
            if (given_width)
            {
                fprintf( out, " | row runs" );
                for (x = 0; x < width; x = i)
                {
                    for (i = x + 1; i < width && pixel( i, height / 2 ) == pixel( x, height / 2 ); i++);
                    say_colour( pixel( x, height / 2 ));
                    fprintf( out, "*%d", i - x );
                }
                fprintf( out, " | column runs" );
                for (y = 0; y < height; y = i)
                {
                    for (i = y + 1; i < height && pixel( width / 2, i ) == pixel( width / 2, y ); i++);
                    say_colour( pixel( width / 2, y ));
                    fprintf( out, "*%d", i - y );
                }
            }
        }
        fprintf( out, "\n" );
        release_dc( white_dc );
        release_dc( black_dc );
    }
}

static void say_font( const char *name, const LOGFONTW *f )
{
    fprintf( out, "font %s: %ls %ld weight %ld\n", name, f->lfFaceName, f->lfHeight, f->lfWeight );
}

int wmain( int argc, WCHAR **argv )
{
    HMODULE ux = LoadLibraryW( L"uxtheme.dll" ), user = GetModuleHandleW( L"user32.dll" );
    OPEN_FOR_DPI open_for_dpi = (OPEN_FOR_DPI)(void *)GetProcAddress( ux, "OpenThemeDataForDpi" );
    SPI_FOR_DPI spi_for_dpi = (SPI_FOR_DPI)(void *)GetProcAddress( user, "SystemParametersInfoForDpi" );
    BOOL (WINAPI *set_context)( HANDLE ) = (void *)GetProcAddress( user, "SetProcessDpiAwarenessContext" );
    int i, part, dpi = argc > 2 ? _wtoi( argv[2] ) : 96;
    int count = argc > 3 ? argc - 3 : (int)ARRAYSIZE(all_classes);
    const WCHAR **classes = argc > 3 ? (const WCHAR **)argv + 3 : all_classes;
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };

    if (argc < 2 || !(out = _wfopen( argv[1], L"w" ))) return 1;
    if (set_context) set_context( (HANDLE)-4 );
    fprintf( out, "active %d, %d DPI\n", IsThemeActive(), dpi );
    for (i = 0; i <= 30; i++) fprintf( out, "colour %d: %02x%02x%02x\n", i, GetRValue( GetSysColor(i) ), GetGValue( GetSysColor(i) ), GetBValue( GetSysColor(i) ));
    if (spi_for_dpi && spi_for_dpi( SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi ))
    {
        say_font( "caption", &ncm.lfCaptionFont );
        say_font( "menu", &ncm.lfMenuFont );
        say_font( "message", &ncm.lfMessageFont );
        say_font( "status", &ncm.lfStatusFont );
        fprintf( out, "scroll %d,%d menu %d,%d caption %d border %d padded %d\n", ncm.iScrollWidth, ncm.iScrollHeight,
                 ncm.iMenuWidth, ncm.iMenuHeight, ncm.iCaptionHeight, ncm.iBorderWidth, ncm.iPaddedBorderWidth );
    }
    for (i = 0; i < count; i++)
    {
        HTHEME theme;

        if (swscanf( classes[i], L"%dx%d", &given_width, &given_height ) == 2) continue;
        theme = open_for_dpi ? open_for_dpi( NULL, classes[i], dpi ) : OpenThemeData( NULL, classes[i] );
        fprintf( out, "== %ls%s\n", classes[i], theme ? "" : " none" );
        if (!theme) continue;
        for (part = 1; part <= 40; part++) if (IsThemePartDefined( theme, part, 0 )) do_part( theme, classes[i], part, dpi );
        CloseThemeData( theme );
    }
    fclose( out );
    return 0;
}
