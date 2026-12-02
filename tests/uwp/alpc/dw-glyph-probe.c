/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Probe (Windows host and Wine, own code only): does DirectWrite draw a glyph of a family? For each (family, code point): the
 * glyph index, the design-unit outline bounds (GetDesignGlyphMetrics), and the covered pixels of the glyph run's alpha texture
 * (CreateGlyphRunAnalysis, aliased and ClearType). XAML draws text through this path, so a glyph that GDI draws but this
 * leaves empty shows as blank in WinUI apps. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwrite_3.h>
#include <stdio.h>

/* a geometry sink that counts what GetGlyphRunOutline hands out (Direct2D draws large glyphs from these outlines) */
struct sink { ID2D1SimplifiedGeometrySink iface; int figures, lines, beziers; };
static HRESULT WINAPI sink_qi( IUnknown *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_ID2D1SimplifiedGeometrySink )) { *out = iface; return S_OK; }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI sink_addref( IUnknown *iface ) { return 2; }
static ULONG WINAPI sink_release( IUnknown *iface ) { return 1; }
static void WINAPI sink_fillmode( ID2D1SimplifiedGeometrySink *iface, D2D1_FILL_MODE mode ) {}
static void WINAPI sink_flags( ID2D1SimplifiedGeometrySink *iface, D2D1_PATH_SEGMENT flags ) {}
static void WINAPI sink_begin( ID2D1SimplifiedGeometrySink *iface, D2D1_POINT_2F p, D2D1_FIGURE_BEGIN b ) { ((struct sink *)iface)->figures++; }
static void WINAPI sink_lines( ID2D1SimplifiedGeometrySink *iface, const D2D1_POINT_2F *p, UINT32 n ) { ((struct sink *)iface)->lines += n; }
static void WINAPI sink_beziers( ID2D1SimplifiedGeometrySink *iface, const D2D1_BEZIER_SEGMENT *b, UINT32 n ) { ((struct sink *)iface)->beziers += n; }
static void WINAPI sink_end( ID2D1SimplifiedGeometrySink *iface, D2D1_FIGURE_END e ) {}
static HRESULT WINAPI sink_close( ID2D1SimplifiedGeometrySink *iface ) { return S_OK; }
static const ID2D1SimplifiedGeometrySinkVtbl sink_vtbl = { sink_qi, sink_addref, sink_release, sink_fillmode, sink_flags,
    sink_begin, sink_lines, sink_beziers, sink_end, sink_close };

static void probe( IDWriteFactory *factory, IDWriteFontCollection *collection, const WCHAR *family, UINT32 cp )
{
    IDWriteFontFamily *fam;
    IDWriteFont *font;
    IDWriteFontFace *face;
    DWRITE_GLYPH_METRICS gm;
    DWRITE_GLYPH_RUN run = {0};
    UINT16 glyph = 0;
    FLOAT advance = 0.0f;
    DWRITE_GLYPH_OFFSET offset = {0};
    UINT32 index;
    BOOL exists = FALSE;
    int t;

    printf( "%-22ls U+%04X: ", family, cp );
    if (FAILED( IDWriteFontCollection_FindFamilyName( collection, family, &index, &exists ) ) || !exists)
    {
        printf( "family not found\n" );
        return;
    }
    IDWriteFontCollection_GetFontFamily( collection, index, &fam );
    IDWriteFontFamily_GetFirstMatchingFont( fam, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font );
    IDWriteFont_CreateFontFace( font, &face );
    IDWriteFontFace_GetGlyphIndices( face, &cp, 1, &glyph );
    printf( "type %d glyph %u", IDWriteFontFace_GetType( face ), glyph );
    if (glyph && SUCCEEDED( IDWriteFontFace_GetDesignGlyphMetrics( face, &glyph, 1, &gm, FALSE ) ))
        printf( " advance %u lsb %d rsb %d", gm.advanceWidth, gm.leftSideBearing, gm.rightSideBearing );
    run.fontFace = face;
    run.fontEmSize = getenv( "EMSIZE" ) ? (FLOAT)atof( getenv( "EMSIZE" ) ) : 32.0f;
    run.glyphCount = 1;
    run.glyphIndices = &glyph;
    run.glyphAdvances = &advance;
    run.glyphOffsets = &offset;
    for (t = 0; t < 2; t++)
    {
        IDWriteGlyphRunAnalysis *analysis;
        DWRITE_TEXTURE_TYPE type = t ? DWRITE_TEXTURE_CLEARTYPE_3x1 : DWRITE_TEXTURE_ALIASED_1x1;
        DWRITE_RENDERING_MODE mode = t ? DWRITE_RENDERING_MODE_NATURAL : DWRITE_RENDERING_MODE_ALIASED;
        RECT bounds;
        HRESULT hr = IDWriteFactory_CreateGlyphRunAnalysis( factory, &run, 1.0f, NULL, mode, DWRITE_MEASURING_MODE_NATURAL,
                                                            0.0f, 0.0f, &analysis );
        if (FAILED( hr )) { printf( "; %s analysis hr %#lx", t ? "cleartype" : "aliased", hr ); continue; }
        if (SUCCEEDED( IDWriteGlyphRunAnalysis_GetAlphaTextureBounds( analysis, type, &bounds ) ))
        {
            UINT32 size = (bounds.right - bounds.left) * (bounds.bottom - bounds.top) * (t ? 3 : 1), i, ink = 0;
            BYTE *buf = size ? malloc( size ) : NULL;
            if (buf && SUCCEEDED( IDWriteGlyphRunAnalysis_CreateAlphaTexture( analysis, type, &bounds, buf, size ) ))
                for (i = 0; i < size; i++) if (buf[i]) ink++;
            printf( "; %s bounds %ldx%ld ink %u", t ? "cleartype" : "aliased", bounds.right - bounds.left,
                    bounds.bottom - bounds.top, ink );
            free( buf );
        }
        IDWriteGlyphRunAnalysis_Release( analysis );
    }
    {
        /* what XAML asks before it draws a run: colour layers in any image format (0xff) */
        IDWriteFactory4 *factory4;
        IDWriteColorGlyphRunEnumerator1 *layers = NULL;
        D2D1_POINT_2F origin = { 0.0f, 0.0f };
        if (SUCCEEDED( IDWriteFactory_QueryInterface( factory, &IID_IDWriteFactory4, (void **)&factory4 ) ))
        {
            HRESULT hr = IDWriteFactory4_TranslateColorGlyphRun( factory4, origin, &run, NULL, 0xff,
                                                                 DWRITE_MEASURING_MODE_NATURAL, NULL, 0, &layers );
            printf( "; colour(0xff) hr %#lx", hr );
            if (layers) IDWriteColorGlyphRunEnumerator1_Release( layers );
            IDWriteFactory4_Release( factory4 );
        }
    }
    {
        struct sink s = { { &sink_vtbl }, 0, 0, 0 };
        HRESULT hr = IDWriteFontFace_GetGlyphRunOutline( face, 32.0f, &glyph, &advance, &offset, 1, FALSE, FALSE,
                                                         (IDWriteGeometrySink *)&s.iface );
        printf( "; outline hr %#lx figures %d lines %d beziers %d", hr, s.figures, s.lines, s.beziers );
    }
    printf( "\n" );
    IDWriteFontFace_Release( face );
    IDWriteFont_Release( font );
    IDWriteFontFamily_Release( fam );
}

int wmain( void )
{
    IDWriteFactory *factory;
    IDWriteFontCollection *collection;

    setvbuf( stdout, NULL, _IONBF, 0 );
    printf( "%d-bit\n", (int)sizeof(void *) * 8 );
    if (FAILED( DWriteCreateFactory( DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory ) )) return 1;
    IDWriteFactory_GetSystemFontCollection( factory, &collection, FALSE );
    probe( factory, collection, L"DejaVu Sans", 'A' );
    probe( factory, collection, L"Selawik", 'A' );
    probe( factory, collection, L"Seagull Fluent Icons", 0xE710 );
    probe( factory, collection, L"Seagull Fluent Icons", 0xE700 );
    probe( factory, collection, L"Segoe Fluent Icons", 0xE710 );
    probe( factory, collection, L"Segoe Fluent Icons", 0xE77B );
    probe( factory, collection, L"Segoe MDL2 Assets", 0xE710 );
    probe( factory, collection, L"Segoe UI Emoji", 'A' );
    probe( factory, collection, L"Segoe UI Emoji", 0x26c4 );
    IDWriteFontCollection_Release( collection );
    IDWriteFactory_Release( factory );
    return 0;
}
