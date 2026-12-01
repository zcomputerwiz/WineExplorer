/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Probe (Windows host and Wine, own code only): how many of the Segoe icon fonts' private-use code points (U+E700 to U+F8FF)
 * a font family has, through GDI (GetGlyphIndicesW) and DirectWrite (HasCharacter), and which face GDI really selects for the
 * name. With a font file as argument it is first loaded privately (GDI only), to measure a substitute next to the real fonts.
 * Prints, per family: the face GDI chose, the GDI and DirectWrite counts, and how many of Segoe Fluent Icons' code points it
 * covers. Also renders U+E700 (GlobalNavButton) and U+E8BB (ChromeClose) and reports whether any pixel was drawn. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite.h>
#include <stdio.h>

#define FIRST 0xE700
#define LAST  0xF8FF
#define COUNT (LAST - FIRST + 1)

static const WCHAR *families[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets", L"Seagull Fluent Icons" };
static BOOL have[3][COUNT];

static int gdi_count( HDC dc, const WCHAR *family, BOOL *out, WCHAR *face )
{
    WCHAR chars[COUNT];
    WORD glyphs[COUNT];
    HFONT font, old;
    int i, n = 0;

    for (i = 0; i < COUNT; i++) chars[i] = FIRST + i;
    font = CreateFontW( -32, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family );
    old = SelectObject( dc, font );
    GetTextFaceW( dc, LF_FACESIZE, face );
    if (GetGlyphIndicesW( dc, chars, COUNT, glyphs, GGI_MARK_NONEXISTING_GLYPHS ) == GDI_ERROR) n = -1;
    else for (i = 0; i < COUNT; i++) if ((out[i] = glyphs[i] != 0xffff && glyphs[i] != 0)) n++;
    SelectObject( dc, old );
    DeleteObject( font );
    return n;
}

static int drawn( HDC dc, const WCHAR *family, WCHAR ch )
{
    HBITMAP bmp = CreateCompatibleBitmap( dc, 48, 48 ), oldbmp;
    HFONT font = CreateFontW( -32, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, family ), old;
    RECT r = { 0, 0, 48, 48 };
    int x, y, ink = 0;

    oldbmp = SelectObject( dc, bmp );
    FillRect( dc, &r, GetStockObject( WHITE_BRUSH ) );
    old = SelectObject( dc, font );
    SetTextColor( dc, RGB( 0, 0, 0 ) );
    SetBkMode( dc, TRANSPARENT );
    TextOutW( dc, 8, 8, &ch, 1 );
    for (y = 0; y < 48; y++) for (x = 0; x < 48; x++) if (GetPixel( dc, x, y ) != RGB( 255, 255, 255 )) ink++;
    SelectObject( dc, old );
    SelectObject( dc, oldbmp );
    DeleteObject( font );
    DeleteObject( bmp );
    return ink;
}

static int dwrite_count( IDWriteFontCollection *collection, const WCHAR *family )
{
    IDWriteFontFamily *fam;
    IDWriteFont *font;
    UINT32 index, i;
    BOOL exists = FALSE, has;
    int n = 0;

    if (FAILED( IDWriteFontCollection_FindFamilyName( collection, family, &index, &exists ) ) || !exists) return -1;
    if (FAILED( IDWriteFontCollection_GetFontFamily( collection, index, &fam ) )) return -2;
    if (SUCCEEDED( IDWriteFontFamily_GetFirstMatchingFont( fam, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                          DWRITE_FONT_STYLE_NORMAL, &font ) ))
    {
        for (i = FIRST; i <= LAST; i++) if (SUCCEEDED( IDWriteFont_HasCharacter( font, i, &has ) ) && has) n++;
        IDWriteFont_Release( font );
    }
    IDWriteFontFamily_Release( fam );
    return n;
}

int wmain( int argc, WCHAR **argv )
{
    IDWriteFactory *factory = NULL;
    IDWriteFontCollection *collection = NULL;
    HDC dc = CreateCompatibleDC( NULL );
    WCHAR face[LF_FACESIZE];
    int f, i;

    setvbuf( stdout, NULL, _IONBF, 0 );
    printf( "%d-bit\n", (int)sizeof(void *) * 8 );
    if (argc > 1) printf( "loaded %ls privately: %d font(s)\n", argv[1], AddFontResourceExW( argv[1], FR_PRIVATE, 0 ) );
    if (SUCCEEDED( DWriteCreateFactory( DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory ) ))
        IDWriteFactory_GetSystemFontCollection( factory, &collection, FALSE );
    for (f = 0; f < 3; f++)
    {
        int gdi = gdi_count( dc, families[f], have[f], face ), common = 0, dw = collection ? dwrite_count( collection, families[f] ) : -3;
        for (i = 0; i < COUNT; i++) if (have[f][i] && have[0][i]) common++;
        printf( "%-22ls GDI face \"%ls\": %4d code points; of Segoe Fluent Icons' %d it has %4d; DirectWrite %d; ink E700 %d, E8BB %d\n",
                families[f], face, gdi, 0, common, dw, drawn( dc, families[f], 0xE700 ), drawn( dc, families[f], 0xE8BB ) );
    }
    {
        int segoe = 0, mdl2 = 0, both = 0, seagull_fluent = 0, seagull_mdl2 = 0;
        for (i = 0; i < COUNT; i++)
        {
            segoe += have[0][i]; mdl2 += have[1][i]; both += have[0][i] && have[1][i];
            seagull_fluent += have[2][i] && have[0][i]; seagull_mdl2 += have[2][i] && have[1][i];
        }
        printf( "summary: Segoe Fluent Icons %d, Segoe MDL2 Assets %d (shared %d); Seagull covers %d of Fluent Icons' and %d of MDL2's\n",
                segoe, mdl2, both, seagull_fluent, seagull_mdl2 );
    }
    {
        /* common WinUI / Notepad glyphs (Segoe Fluent Icons names) */
        static const struct { WORD cp; const char *name; } common[] = {
            {0xE700, "GlobalNavButton"}, {0xE70D, "ChevronDown"}, {0xE70E, "ChevronUp"}, {0xE76B, "ChevronLeft"},
            {0xE76C, "ChevronRight"}, {0xE710, "Add"}, {0xE711, "Cancel"}, {0xE712, "More"}, {0xE713, "Setting"},
            {0xE721, "Search"}, {0xE72D, "Share"}, {0xE74E, "Save"}, {0xE792, "SaveAs"}, {0xE8A5, "Document"},
            {0xE8E5, "OpenFile"}, {0xE8C8, "Copy"}, {0xE77F, "Paste"}, {0xE8C6, "Cut"}, {0xE7A7, "Undo"}, {0xE7A6, "Redo"},
            {0xE8D2, "Font"}, {0xE8B3, "SelectAll"}, {0xE71E, "Zoom"}, {0xE73E, "CheckMark"}, {0xE7BA, "Warning"},
            {0xE946, "Info"}, {0xE8BB, "ChromeClose"}, {0xE921, "ChromeMinimize"}, {0xE922, "ChromeMaximize"},
            {0xE923, "ChromeRestore"}, {0xE8A7, "OpenInNewWindow"}, {0xE749, "Print"}, {0xE72C, "Refresh"},
            {0xE734, "FavoriteStar"}, {0xE7E8, "PowerButton"}, {0xE8F4, "NewFolder"}, {0xE74D, "Delete"},
            {0xE70F, "Edit"}, {0xE8FD, "BulletedList"}, {0xE9E9, "Settings (gear alt)"}, {0xE897, "Help"},
            {0xF8AA, "TabNew"}, {0xEDE3, "Tabs"}, {0xE8AB, "Switch"}, {0xE96D, "ChevronUpSmall"}, {0xE96E, "ChevronDownSmall"},
        };
        int i2, has_n = 0, total = 0;
        printf( "common glyphs missing from Seagull:" );
        for (i2 = 0; i2 < ARRAYSIZE(common); i2++)
        {
            int k = common[i2].cp - FIRST;
            if (!have[0][k]) continue;   /* not in Segoe Fluent Icons either */
            total++;
            if (have[2][k]) has_n++;
            else printf( " %04X %s,", common[i2].cp, common[i2].name );
        }
        printf( "\ncommon glyphs: Seagull has %d of %d that Segoe Fluent Icons has\n", has_n, total );
    }
    if (collection) IDWriteFontCollection_Release( collection );
    if (factory) IDWriteFactory_Release( factory );
    DeleteDC( dc );
    return 0;
}
