/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * What ID2D1Geometry::Widen gives: result, fill mode, figures, lines and curves, bounds, area. No window, no device: an own factory and own geometries. */
#define COBJMACROS
#define INITGUID
#include <stdio.h>
#include <math.h>
#include <windows.h>
#include <d2d1.h>

struct sink
{
    ID2D1SimplifiedGeometrySink iface;
    ID2D1GeometrySink *to;
    int mode, figures, lines, beziers, hollow, open, flags;
    D2D1_POINT_2F first[8]; int firsts;
};
static HRESULT WINAPI s_qi(ID2D1SimplifiedGeometrySink *i, REFIID r, void **o) { *o = NULL; if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_ID2D1SimplifiedGeometrySink)) { *o = i; return S_OK; } return E_NOINTERFACE; }
static ULONG WINAPI s_ref(ID2D1SimplifiedGeometrySink *i) { return 1; }
static void WINAPI s_mode(ID2D1SimplifiedGeometrySink *i, D2D1_FILL_MODE m) { struct sink *s = (struct sink *)i; s->mode = m; ID2D1GeometrySink_SetFillMode(s->to, m); }
static void WINAPI s_flags(ID2D1SimplifiedGeometrySink *i, D2D1_PATH_SEGMENT f) { struct sink *s = (struct sink *)i; s->flags |= f; }
static void WINAPI s_begin(ID2D1SimplifiedGeometrySink *i, D2D1_POINT_2F p, D2D1_FIGURE_BEGIN b)
{ struct sink *s = (struct sink *)i; s->figures++; if (b == D2D1_FIGURE_BEGIN_HOLLOW) s->hollow++; if (s->firsts < 8) s->first[s->firsts++] = p; ID2D1GeometrySink_BeginFigure(s->to, p, b); }
static void WINAPI s_lines(ID2D1SimplifiedGeometrySink *i, const D2D1_POINT_2F *p, UINT32 n) { struct sink *s = (struct sink *)i; s->lines += n; ID2D1GeometrySink_AddLines(s->to, p, n); }
static void WINAPI s_bez(ID2D1SimplifiedGeometrySink *i, const D2D1_BEZIER_SEGMENT *b, UINT32 n) { struct sink *s = (struct sink *)i; s->beziers += n; ID2D1GeometrySink_AddBeziers(s->to, b, n); }
static void WINAPI s_end(ID2D1SimplifiedGeometrySink *i, D2D1_FIGURE_END e) { struct sink *s = (struct sink *)i; if (e == D2D1_FIGURE_END_OPEN) s->open++; ID2D1GeometrySink_EndFigure(s->to, e); }
static HRESULT WINAPI s_close(ID2D1SimplifiedGeometrySink *i) { return S_OK; }
static ID2D1SimplifiedGeometrySinkVtbl vtbl = { s_qi, s_ref, s_ref, s_mode, s_flags, s_begin, s_lines, s_bez, s_end, s_close };

static ID2D1Factory *factory;

static void show(const char *name, ID2D1Geometry *g, float width, ID2D1StrokeStyle *style, const D2D1_MATRIX_3X2_F *m, const D2D1_POINT_2F *points, int n)
{
    struct sink s = {{&vtbl}};
    ID2D1PathGeometry *path;
    D2D1_RECT_F b = {0};
    float area = -1;
    HRESULT hr, hr2;
    int i;

    ID2D1Factory_CreatePathGeometry(factory, &path);
    ID2D1PathGeometry_Open(path, &s.to);
    hr = ID2D1Geometry_Widen(g, width, style, m, 0.25f, &s.iface);
    hr2 = ID2D1GeometrySink_Close(s.to);
    ID2D1GeometrySink_Release(s.to);
    if (SUCCEEDED(hr2)) { ID2D1PathGeometry_GetBounds(path, NULL, &b); ID2D1PathGeometry_ComputeArea(path, NULL, 0.01f, &area); }
    printf("%-26s hr %08lx close %08lx mode %d fig %d (hollow %d open %d) lines %d bez %d flags %d | %.2f %.2f %.2f %.2f | area %.2f", name, hr, hr2,
            s.mode, s.figures, s.hollow, s.open, s.lines, s.beziers, s.flags, b.left, b.top, b.right, b.bottom, area);
    for (i = 0; i < n; i++) { BOOL in = 9; ID2D1PathGeometry_FillContainsPoint(path, points[i], NULL, 0.01f, &in); printf("%s%d", i ? "" : " | in ", in); }
    if (s.firsts) printf(" | from %.2f,%.2f", s.first[0].x, s.first[0].y);
    printf("\n");
    ID2D1PathGeometry_Release(path);
}

static ID2D1PathGeometry *lines(const D2D1_POINT_2F *p, int n, D2D1_FIGURE_END end, D2D1_FIGURE_BEGIN begin)
{
    ID2D1PathGeometry *path; ID2D1GeometrySink *s;
    ID2D1Factory_CreatePathGeometry(factory, &path);
    ID2D1PathGeometry_Open(path, &s);
    ID2D1GeometrySink_BeginFigure(s, p[0], begin);
    if (n > 1) ID2D1GeometrySink_AddLines(s, p + 1, n - 1);
    ID2D1GeometrySink_EndFigure(s, end);
    ID2D1GeometrySink_Close(s);
    ID2D1GeometrySink_Release(s);
    return path;
}

static ID2D1StrokeStyle *stroke(D2D1_CAP_STYLE start, D2D1_CAP_STYLE end, D2D1_LINE_JOIN join, float miter, D2D1_DASH_STYLE dash, float offset)
{
    D2D1_STROKE_STYLE_PROPERTIES p = { start, end, D2D1_CAP_STYLE_FLAT, join, miter, dash, offset };
    ID2D1StrokeStyle *ret = NULL;
    ID2D1Factory_CreateStrokeStyle(factory, &p, NULL, 0, &ret);
    return ret;
}

int main(void)
{
    static const D2D1_POINT_2F angle[] = {{0,0},{20,0},{20,20}}, sharp[] = {{0,0},{40,0},{0,4}}, very[] = {{0,0},{40,0},{0,1}}, one[] = {{0,0},{20,0}}, dot[] = {{5,5}},
            twice[] = {{5,5},{5,5}}, back[] = {{0,0},{20,0},{5,0}}, tri[] = {{0,0},{30,0},{0,30}}, probe[] = {{0,0},{5,5},{-0.9f,-0.9f},{20.9f,-0.9f},{23,-1}};
    D2D1_FACTORY_OPTIONS o = {0};
    D2D1_RECT_F r = {0,0,10,10};
    D2D1_ROUNDED_RECT rr = {{0,0,100,60},10,10}, card = {{-36,-36,236,136},44,44}, rr2 = {{0,0,100,60},20,10}, card0 = {{-36,-36,36,36},44,44};
    D2D1_ELLIPSE e = {{0,0},10,10}, e2 = {{0,0},20,10};
    D2D1_MATRIX_3X2_F scale = {{{2,0,0,3,0,0}}}, rot = {{{0,1,-1,0,5,0}}};
    ID2D1RectangleGeometry *rect; ID2D1RoundedRectangleGeometry *round; ID2D1EllipseGeometry *ellipse; ID2D1PathGeometry *p; ID2D1StrokeStyle *st;
    ID2D1TransformedGeometry *t; ID2D1GeometryGroup *group; ID2D1Geometry *two[2];
    static const char *joins[] = {"miter","bevel","round","miter-or-bevel"}, *caps[] = {"flat","square","round","triangle"};
    char name[64];
    int i;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, &o, (void **)&factory))) { printf("no factory\n"); return 1; }
    ID2D1Factory_CreateRectangleGeometry(factory, &r, &rect);
#define G(x) ((ID2D1Geometry *)(x))
    show("rect 2", G(rect), 2, NULL, NULL, probe, 5);
    show("rect 2 scaled 2,3", G(rect), 2, NULL, &scale, NULL, 0);
    show("rect 2 rotated", G(rect), 2, NULL, &rot, NULL, 0);
    show("rect 10", G(rect), 10, NULL, NULL, probe, 5);
    show("rect 30", G(rect), 30, NULL, NULL, probe, 5);
    show("rect 0", G(rect), 0, NULL, NULL, probe, 5);
    show("rect -2", G(rect), -2, NULL, NULL, probe, 5);
    for (i = 0; i < 4; i++) { st = stroke(0, 0, i, 10, 0, 0); sprintf(name, "rect 2 %s", joins[i]); show(name, G(rect), 2, st, NULL, probe, 5); ID2D1StrokeStyle_Release(st); }
    ID2D1Factory_CreateRoundedRectangleGeometry(factory, &rr, &round);
    show("rounded 4", G(round), 4, NULL, NULL, NULL, 0);
    show("rounded 30", G(round), 30, NULL, NULL, NULL, 0);
    ID2D1RoundedRectangleGeometry_Release(round);
    ID2D1Factory_CreateRoundedRectangleGeometry(factory, &rr2, &round);
    show("rounded 20,10 4", G(round), 4, NULL, NULL, NULL, 0);
    ID2D1RoundedRectangleGeometry_Release(round);
    ID2D1Factory_CreateRoundedRectangleGeometry(factory, &card, &round);
    { static const D2D1_POINT_2F c[] = {{100,50},{100,-1},{1,1},{4,4},{-71,50},{-73,50}}; show("card 72", G(round), 72, NULL, NULL, c, 6); }
    ID2D1RoundedRectangleGeometry_Release(round);
    ID2D1Factory_CreateRoundedRectangleGeometry(factory, &card0, &round);
    show("card of nothing 72", G(round), 72, NULL, NULL, probe, 5);
    ID2D1Factory_CreateEllipseGeometry(factory, &e, &ellipse);
    show("circle 4", G(ellipse), 4, NULL, NULL, probe, 5);
    show("circle 30", G(ellipse), 30, NULL, NULL, probe, 5);
    ID2D1Factory_CreateTransformedGeometry(factory, G(ellipse), &scale, &t);
    show("transformed circle 4", G(t), 4, NULL, NULL, NULL, 0);
    two[0] = G(rect); two[1] = G(ellipse);
    ID2D1Factory_CreateGeometryGroup(factory, D2D1_FILL_MODE_ALTERNATE, two, 2, &group);
    show("group 2", G(group), 2, NULL, NULL, NULL, 0);
    ID2D1Factory_CreateEllipseGeometry(factory, &e2, &ellipse);
    show("ellipse 20,10 4", G(ellipse), 4, NULL, NULL, NULL, 0);
    for (i = 0; i < 4; i++)
    {
        st = stroke(0, 0, i, 10, 0, 0);
        sprintf(name, "angle 4 %s", joins[i]); p = lines(angle, 3, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, probe, 5);
        sprintf(name, "sharp 4 %s", joins[i]); p = lines(sharp, 3, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        sprintf(name, "very sharp 4 %s", joins[i]); p = lines(very, 3, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        sprintf(name, "back 4 %s", joins[i]); p = lines(back, 3, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        sprintf(name, "triangle 4 %s", joins[i]); p = lines(tri, 3, D2D1_FIGURE_END_CLOSED, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        st = stroke(0, 0, i, 1, 0, 0);
        sprintf(name, "angle 4 %s limit 1", joins[i]); p = lines(angle, 3, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        st = stroke(i, i, 0, 10, 0, 0);
        sprintf(name, "line 4 %s caps", caps[i]); p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        sprintf(name, "dot 4 %s caps", caps[i]); p = lines(dot, 1, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
        sprintf(name, "twice 4 %s caps", caps[i]); p = lines(twice, 2, D2D1_FIGURE_END_OPEN, 0); show(name, G(p), 4, st, NULL, NULL, 0);
    }
    p = lines(tri, 3, D2D1_FIGURE_END_CLOSED, D2D1_FIGURE_BEGIN_HOLLOW); show("hollow triangle 4", G(p), 4, NULL, NULL, NULL, 0);
    p = lines(tri, 3, D2D1_FIGURE_END_OPEN, 0); show("open triangle 4", G(p), 4, NULL, NULL, NULL, 0);
    p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0);
    show("line 2 scaled 2,3", G(p), 2, NULL, &scale, NULL, 0);
    st = stroke(0, 0, 0, 10, D2D1_DASH_STYLE_DASH, 0); show("line 2 dash", G(p), 2, st, NULL, NULL, 0);
    st = stroke(0, 0, 0, 10, D2D1_DASH_STYLE_DASH, 1); show("line 2 dash offset 1", G(p), 2, st, NULL, NULL, 0);
    st = stroke(0, 0, 0, 10, D2D1_DASH_STYLE_DOT, 0); show("line 2 dot", G(p), 2, st, NULL, NULL, 0);
    show("rect 2 dash", G(rect), 2, stroke(0, 0, 0, 10, D2D1_DASH_STYLE_DASH, 0), NULL, NULL, 0);
    /* dashes where a closed figure begins inside of one, and at the end of an open line; the points tell joins and caps */
    {
        static const float d31[] = {3, 1}, d13[] = {1, 3};
        static const D2D1_POINT_2F corner[] = {{-0.9f,-0.9f},{-0.5f,-0.5f},{0.5f,0.5f},{-0.9f,0.5f},{0.5f,-0.9f},{10.9f,10.9f}},
                square[] = {{0,0},{10,0},{10,10},{0,10}}, ends[] = {{-0.9f,0.9f},{-0.9f,0},{20.9f,0.9f},{20.9f,0.8f},{20.5f,0},{20.9f,0}}, l19[] = {{0,0},{19,0}}, l18[] = {{0,0},{18,0}},
                curve_ends[] = {{0,0},{20,0},{20,20},{0,20}};
        D2D1_STROKE_STYLE_PROPERTIES q = { 0, 0, 0, 0, 10, D2D1_DASH_STYLE_CUSTOM, 1.5f };
        ID2D1StrokeStyle *c; int k, j;
        for (k = 0; k < 4; k++) for (j = 0; j < 3; j++)
        {
            q.dashCap = k; q.lineJoin = j; q.startCap = q.endCap = 0; q.dashOffset = 1.5f;
            ID2D1Factory_CreateStrokeStyle(factory, &q, d31, 2, &c);
            sprintf(name, "rect 3-1 o1.5 %s %s", caps[k], joins[j]); show(name, G(rect), 2, c, NULL, corner, 6);
            p = lines(square, 4, D2D1_FIGURE_END_CLOSED, 0);
            sprintf(name, "closed 3-1 o1.5 %s %s", caps[k], joins[j]); show(name, G(p), 2, c, NULL, corner, 6);
        }
        q.dashCap = 0; q.lineJoin = 0; q.dashOffset = 0; ID2D1Factory_CreateStrokeStyle(factory, &q, d31, 2, &c); show("closed 3-1 o0", G(p), 2, c, NULL, corner, 6);
        q.startCap = 2; q.endCap = 3; q.dashCap = 1; q.dashOffset = 0;   /* round, triangle, square */
        ID2D1Factory_CreateStrokeStyle(factory, &q, d31, 2, &c);
        p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0); show("line20 3-1 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        p = lines(l18, 2, D2D1_FIGURE_END_OPEN, 0); show("line18 3-1 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        ID2D1Factory_CreateStrokeStyle(factory, &q, d13, 2, &c);
        p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0); show("line20 1-3 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        p = lines(l18, 2, D2D1_FIGURE_END_OPEN, 0); show("line18 1-3 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        p = lines(l19, 2, D2D1_FIGURE_END_OPEN, 0); show("line19 1-3 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        q.dashStyle = D2D1_DASH_STYLE_DASH; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c);
        p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0); show("line20 DASH rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        q.dashStyle = D2D1_DASH_STYLE_DOT; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c);
        show("line20 DOT rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        q.startCap = q.endCap = 0; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("line20 DOT flat/flat/sq", G(p), 2, c, NULL, ends, 6);
        q.dashStyle = D2D1_DASH_STYLE_DASH; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("line20 DASH flat/flat/sq", G(p), 2, c, NULL, ends, 6);
        q.dashOffset = 4; q.dashStyle = D2D1_DASH_STYLE_DASH; q.startCap = 2; q.endCap = 3; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("line20 DASH o4 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        q.dashOffset = 2; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("line20 DASH o2 rnd/tri/sq", G(p), 2, c, NULL, ends, 6);
        /* the boundary of a dash exactly at the corner where a closed figure begins; square caps of dashes, and round ones of the line, which no closed figure has */
        p = lines(square, 4, D2D1_FIGURE_END_CLOSED, 0);
        q.dashStyle = D2D1_DASH_STYLE_CUSTOM; q.startCap = q.endCap = 2; q.dashCap = 1;
        for (k = 0; k <= 8; k += 1)
        {
            q.dashOffset = k * 0.5f; ID2D1Factory_CreateStrokeStyle(factory, &q, d31, 2, &c);
            sprintf(name, "closed 3-1 o%.1f sq", k * 0.5f); show(name, G(p), 2, c, NULL, corner, 6);
        }
        q.dashStyle = D2D1_DASH_STYLE_DOT; q.dashOffset = 0; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("closed DOT sq", G(p), 2, c, NULL, corner, 6);
        q.dashOffset = 1; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); show("closed DOT o1 sq", G(p), 2, c, NULL, corner, 6);
        /* an offset that ends with a gap inside of the pattern, and patterns of an odd length */
        p = lines(one, 2, D2D1_FIGURE_END_OPEN, 0); q.startCap = 2; q.endCap = 3;
        q.dashStyle = D2D1_DASH_STYLE_DASH_DOT;
        for (k = 0; k <= 6; k++) { q.dashOffset = k; ID2D1Factory_CreateStrokeStyle(factory, &q, NULL, 0, &c); sprintf(name, "line20 DASHDOT o%d r/t/s", k); show(name, G(p), 2, c, NULL, ends, 6); }
        { static const float d123[] = {1, 2, 3}; q.dashStyle = D2D1_DASH_STYLE_CUSTOM;
          for (k = -2; k <= 7; k++) { q.dashOffset = k; ID2D1Factory_CreateStrokeStyle(factory, &q, d123, 3, &c); sprintf(name, "line20 1-2-3 o%d r/t/s", k); show(name, G(p), 2, c, NULL, ends, 6); } }
        { static const float whole[] = {100, 1}; q.dashOffset = 1; q.dashCap = 1; ID2D1Factory_CreateStrokeStyle(factory, &q, whole, 2, &c);
          p = lines(square, 4, D2D1_FIGURE_END_CLOSED, 0); show("closed 100-1 o1 sq", G(p), 2, c, NULL, corner, 6); }
        /* a dash of no length at the corner, and one that ends there */
        p = lines(square, 4, D2D1_FIGURE_END_CLOSED, 0); q.dashStyle = D2D1_DASH_STYLE_CUSTOM; q.startCap = q.endCap = 0; q.lineJoin = 0;
        for (k = 0; k < 4; k++) for (j = 0; j < 2; j++)
        {
            q.dashCap = k; q.dashOffset = j ? 3 : 0; ID2D1Factory_CreateStrokeStyle(factory, &q, d31, 2, &c);
            sprintf(name, "closed 3-1 o%d %s end", j ? 3 : 0, caps[k]); show(name, G(p), 2, c, NULL, corner, 6);
        }
        /* one dash exactly as long as the closed figure (40 with a width of 2), and one a little longer */
        { static const float exact[] = {20, 1}, longer[] = {20.5f, 1}; q.dashOffset = 0;
          for (k = 0; k < 2; k++) { q.dashCap = k; ID2D1Factory_CreateStrokeStyle(factory, &q, exact, 2, &c); sprintf(name, "whole exactly %s", caps[k]); show(name, G(p), 2, c, NULL, corner, 6);
            ID2D1Factory_CreateStrokeStyle(factory, &q, longer, 2, &c); sprintf(name, "whole and longer %s", caps[k]); show(name, G(p), 2, c, NULL, corner, 6); } }
    }
    ID2D1Factory_CreatePathGeometry(factory, &p); show("path not closed", G(p), 2, NULL, NULL, NULL, 0);
    return 0;
}
