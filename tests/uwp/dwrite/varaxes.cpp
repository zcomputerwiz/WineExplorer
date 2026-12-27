/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What DirectWrite makes of a font face reference with axis values that are no named instance's (KNOWN_BUGS B15). The font is
 * Wine's wine_test_var.ttf (dlls/dwrite/tests, made by wine_test_var.py): axes wght 100-400-900 and opsz 8-12-36, glyph 1
 * is a triangle 500 wide that gains 400 at wght 900. It prints what it sees and changes nothing.
 *
 * x86_64-w64-mingw32-g++ -O2 -Wall -static -o varaxes64.exe varaxes.cpp -ldwrite -luuid
 * varaxes64.exe C:\full\path\wine_test_var.ttf
 */
#include <windows.h>
#include <initguid.h>
#include <d2d1.h>
#include <dwrite_3.h>
#include <stdio.h>
#include <math.h>

#define WGHT DWRITE_FONT_AXIS_TAG_WEIGHT
#define OPSZ DWRITE_MAKE_FONT_AXIS_TAG('o','p','s','z')
#define NONE DWRITE_MAKE_FONT_AXIS_TAG('X','X','X','X')

/* the bounds of an outline */
struct sink : IDWriteGeometrySink
{
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    void add( D2D1_POINT_2F p ) { x0 = fminf( x0, p.x ); x1 = fmaxf( x1, p.x ); y0 = fminf( y0, p.y ); y1 = fmaxf( y1, p.y ); }
    STDMETHODIMP QueryInterface( REFIID, void **out ) override { *out = this; return S_OK; }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP_(void) SetFillMode( D2D1_FILL_MODE ) override {}
    STDMETHODIMP_(void) SetSegmentFlags( D2D1_PATH_SEGMENT ) override {}
    STDMETHODIMP_(void) BeginFigure( D2D1_POINT_2F p, D2D1_FIGURE_BEGIN ) override { add( p ); }
    STDMETHODIMP_(void) AddLines( const D2D1_POINT_2F *p, UINT32 n ) override { while (n--) add( *p++ ); }
    STDMETHODIMP_(void) AddBeziers( const D2D1_BEZIER_SEGMENT *b, UINT32 n ) override { while (n--) add( (b++)->point3 ); }
    STDMETHODIMP_(void) EndFigure( D2D1_FIGURE_END ) override {}
    STDMETHODIMP Close() override { return S_OK; }
};

static void values( IDWriteFontFace5 *face )
{
    DWRITE_FONT_AXIS_VALUE v[16];
    UINT32 i, count = face->GetFontAxisValueCount();
    HRESULT hr = count <= 16 ? face->GetFontAxisValues( v, count ) : E_FAIL;
    printf( " face axes %u hr %#lx:", count, (unsigned long)hr );
    if (SUCCEEDED( hr )) for (i = 0; i < count; i++) printf( " %.4s=%g", (char *)&v[i].axisTag, v[i].value );
}

int wmain( int argc, WCHAR **argv )
{
    static const struct { const char *name; DWRITE_FONT_AXIS_VALUE v[3]; UINT32 count; } cases[] =
    {
        { "no values", {}, 0 },
        { "wght 400", {{ WGHT, 400 }}, 1 },
        { "wght 600", {{ WGHT, 600 }}, 1 },
        { "wght 600 opsz 12", {{ WGHT, 600 }, { OPSZ, 12 }}, 2 },
        { "wght 500", {{ WGHT, 500 }}, 1 },
        { "wght 500 again", {{ WGHT, 500 }}, 1 },
        { "opsz 12 wght 500", {{ OPSZ, 12 }, { WGHT, 500 }}, 2 },
        { "wght 500 opsz 20", {{ WGHT, 500 }, { OPSZ, 20 }}, 2 },
        { "wght 512.5", {{ WGHT, 512.5f }}, 1 },
        { "wght 750", {{ WGHT, 750 }}, 1 },
        { "wght 900", {{ WGHT, 900 }}, 1 },
        { "wght 1000 (above the axis)", {{ WGHT, 1000 }}, 1 },
        { "wght 50 (below the axis)", {{ WGHT, 50 }}, 1 },
        { "wght 500, then 700", {{ WGHT, 500 }, { WGHT, 700 }}, 2 },
        { "an axis that the font has not", {{ NONE, 5 }}, 1 },
        { "wght 500 and an axis it has not", {{ WGHT, 500 }, { NONE, 5 }}, 2 },
    };
    IDWriteFactory6 *factory;
    IDWriteFontFile *file;
    IDWriteFontFace5 *faces[ARRAYSIZE( cases )] = {};
    HRESULT hr;
    UINT32 i, j;
    UINT16 glyph = 1;

    if (argc < 2) return 1;
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (FAILED( hr = DWriteCreateFactory( DWRITE_FACTORY_TYPE_ISOLATED, __uuidof( IDWriteFactory6 ), (IUnknown **)&factory ) ) ||
        FAILED( hr = factory->CreateFontFileReference( argv[1], NULL, &file ) )) { printf( "no factory or file %#lx\n", (unsigned long)hr ); return 1; }
    for (i = 0; i < ARRAYSIZE( cases ); i++)
    {
        IDWriteFontFaceReference1 *ref;
        DWRITE_GLYPH_METRICS gm = {}, gdi = {};
        DWRITE_FONT_METRICS1 fm = {};
        DWRITE_GLYPH_RUN run = {};
        IDWriteFontFace3 *simulated;
        struct sink sink;
        INT32 advance = 0;

        printf( "%s:", cases[i].name );
        hr = factory->CreateFontFaceReference( file, 0, DWRITE_FONT_SIMULATIONS_NONE, cases[i].v, cases[i].count, &ref );
        if (FAILED( hr )) { printf( " reference %#lx\n", (unsigned long)hr ); continue; }
        hr = ref->CreateFontFace( &faces[i] );
        if (FAILED( hr )) { printf( " face %#lx\n", (unsigned long)hr ); ref->Release(); continue; }
        faces[i]->GetDesignGlyphMetrics( &glyph, 1, &gm, FALSE );
        faces[i]->GetDesignGlyphAdvances( 1, &glyph, &advance, FALSE );
        faces[i]->GetGdiCompatibleGlyphMetrics( 100.0f, 1.0f, NULL, TRUE, &glyph, 1, &gdi, FALSE );
        faces[i]->GetMetrics( &fm );
        printf( " advance %u and %d, bearings %d %d, gdi %u, ascent %u, weight %d stretch %d style %d, variations %d,", gm.advanceWidth, advance,
                gm.leftSideBearing, gm.rightSideBearing, gdi.advanceWidth, fm.ascent, faces[i]->GetWeight(), faces[i]->GetStretch(), faces[i]->GetStyle(),
                faces[i]->HasVariations() );
        faces[i]->GetGlyphRunOutline( 1000.0f, &glyph, NULL, NULL, 1, FALSE, FALSE, &sink );
        printf( " outline %g,%g-%g,%g,", sink.x0, sink.y0, sink.x1, sink.y1 );
        values( faces[i] );
        run.fontFace = faces[i];
        run.fontEmSize = 100;
        run.glyphCount = 1;
        run.glyphIndices = &glyph;
        IDWriteGlyphRunAnalysis *analysis;
        RECT rect = {};
        hr = factory->CreateGlyphRunAnalysis( &run, NULL, DWRITE_RENDERING_MODE1_ALIASED, DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DISABLED,
                                              DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, 0, 0, &analysis );
        if (SUCCEEDED( hr )) { analysis->GetAlphaTextureBounds( DWRITE_TEXTURE_ALIASED_1x1, &rect ); analysis->Release(); }
        printf( ", bitmap %ld,%ld-%ld,%ld", rect.left, rect.top, rect.right, rect.bottom );
        hr = ref->CreateFontFaceWithSimulations( DWRITE_FONT_SIMULATIONS_BOLD, &simulated );
        if (SUCCEEDED( hr ))
        {
            simulated->GetDesignGlyphMetrics( &glyph, 1, &gm, FALSE );
            printf( ", bold simulation: advance %u weight %d", gm.advanceWidth, simulated->GetWeight() );
            simulated->Release();
        }
        IDWriteFontFaceReference *own;
        IDWriteFontFace3 *again;
        hr = faces[i]->GetFontFaceReference( &own );
        if (SUCCEEDED( hr ))
        {
            if (SUCCEEDED( own->CreateFontFaceWithSimulations( DWRITE_FONT_SIMULATIONS_OBLIQUE, &again ) ))
            {
                again->GetDesignGlyphMetrics( &glyph, 1, &gm, FALSE );
                printf( ", its own reference, oblique: advance %u", gm.advanceWidth );
                again->Release();
            }
            own->Release();
        }
        printf( "\n" );
        ref->Release();
    }
    printf( "equal faces:\n" );
    for (i = 0; i < ARRAYSIZE( cases ); i++)
        for (j = i + 1; j < ARRAYSIZE( cases ); j++)
            if (faces[i] && faces[j] && faces[i]->Equals( faces[j] ))
                printf( "  %s == %s%s\n", cases[i].name, cases[j].name, faces[i] == faces[j] ? " (the same object)" : "" );

    /* in a font set: how such a face is named */
    for (i = 0; i < ARRAYSIZE( cases ); i++)
    {
        IDWriteFontFaceReference1 *ref;
        IDWriteFontSetBuilder2 *builder;
        IDWriteFontSet *set;
        IDWriteFontCollection2 *collection;
        IDWriteFontFamily2 *family;
        IDWriteLocalizedStrings *names;
        IDWriteFont3 *font;
        IDWriteFontFace3 *face;
        WCHAR family_name[64] = L"", face_name[64] = L"";
        DWRITE_GLYPH_METRICS gm = {};

        if (FAILED( factory->CreateFontFaceReference( file, 0, DWRITE_FONT_SIMULATIONS_NONE, cases[i].v, cases[i].count, &ref ) )) continue;
        factory->CreateFontSetBuilder( &builder );
        hr = builder->AddFontFaceReference( ref );
        builder->CreateFontSet( &set );
        printf( "set, %s: hr %#lx count %u", cases[i].name, (unsigned long)hr, set->GetFontCount() );
        if (set->GetFontCount() && SUCCEEDED( factory->CreateFontCollectionFromFontSet( set, DWRITE_FONT_FAMILY_MODEL_WEIGHT_STRETCH_STYLE, &collection ) ) &&
            collection->GetFontFamilyCount())
        {
            collection->GetFontFamily( 0, &family );
            family->GetFamilyNames( &names ); names->GetString( 0, family_name, 64 ); names->Release();
            family->GetFont( 0, &font );
            font->GetFaceNames( &names ); names->GetString( 0, face_name, 64 ); names->Release();
            font->CreateFontFace( &face );
            face->GetDesignGlyphMetrics( &glyph, 1, &gm, FALSE );
            printf( " family [%ls] face [%ls] weight %d advance %u", family_name, face_name, font->GetWeight(), gm.advanceWidth );
        }
        printf( "\n" );
    }
    return 0;
}
