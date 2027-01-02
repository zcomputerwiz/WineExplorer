/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Open-Shell Start menu skin loader and renderer for WineExplorer
 *
 * Portions based on Open-Shell-Menu / Classic Shell:
 *   Copyright (c) 2009-2017, Ivo Beltchev
 *   Copyright (c) 2017-2018, The Open-Shell Team
 *   SPDX-License-Identifier: MIT
 *
 * WineExplorer integration:
 *   Copyright 2026 WineExplorer Desktop Environment Project
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "shell_dpi.h"
#include "startskin.h"
#include "module.h"

#define MAX_OP_STACK  32
#define MAX_VAL_STACK 32
#define MAX_COND_VARS 64

enum op_type
{
    OP_AND,
    OP_OR,
    OP_NOT,
    OP_PAR /* '(' */
};

/* Forward declarations */
static void free_item_settings(struct start_skin_item_settings *item);
static void free_skin_bitmap(struct start_skin_bitmap *bmp);

/* -------------------------------------------------------------------------
 * Boolean condition evaluation
 * ------------------------------------------------------------------------- */

static BOOL apply_operator(BOOL *val_stack, int *vsp, enum op_type op)
{
    switch (op)
    {
    case OP_AND:
        if (*vsp < 2) return FALSE;
        (*vsp)--;
        val_stack[*vsp - 1] = val_stack[*vsp - 1] && val_stack[*vsp];
        return TRUE;
    case OP_OR:
        if (*vsp < 2) return FALSE;
        (*vsp)--;
        val_stack[*vsp - 1] = val_stack[*vsp - 1] || val_stack[*vsp];
        return TRUE;
    case OP_NOT:
        if (*vsp < 1) return FALSE;
        val_stack[*vsp - 1] = !val_stack[*vsp - 1];
        return TRUE;
    default:
        return FALSE;
    }
}

int startskin_eval_condition(const WCHAR *condition, const WCHAR * const *values, int count)
{
    WCHAR token[128];
    enum op_type op_stack[MAX_OP_STACK];
    int osp = 0;
    BOOL val_stack[MAX_VAL_STACK];
    int vsp = 0;

    if (!condition || !*condition)
        return 1; /* Empty condition defaults to true */

    while (*condition)
    {
        while (*condition == L' ' || *condition == L'\t')
            condition++;
        if (!*condition)
            break;

        if (*condition == L'(')
        {
            if (osp >= MAX_OP_STACK) return -1;
            op_stack[osp++] = OP_PAR;
            condition++;
            continue;
        }

        if (*condition == L')')
        {
            BOOL found = FALSE;
            while (osp > 0)
            {
                osp--;
                if (op_stack[osp] == OP_PAR)
                {
                    found = TRUE;
                    break;
                }
                if (!apply_operator(val_stack, &vsp, op_stack[osp]))
                    return -1;
            }
            if (!found) return -1; /* Unmatched ')' */
            condition++;
            continue;
        }

        /* Extract token */
        {
            const WCHAR *end = condition;
            int len;

            while (*end && *end != L' ' && *end != L'\t' && *end != L'(' && *end != L')')
                end++;

            len = (int)(end - condition);
            if (len >= (int)(sizeof(token) / sizeof(token[0])))
                return -1;

            wcsncpy(token, condition, len);
            token[len] = L'\0';
            condition = end;
        }

        if (_wcsicmp(token, L"and") == 0 || _wcsicmp(token, L"or") == 0)
        {
            while (osp > 0 && op_stack[osp - 1] != OP_PAR)
            {
                osp--;
                if (!apply_operator(val_stack, &vsp, op_stack[osp]))
                    return -1;
            }
            if (osp >= MAX_OP_STACK) return -1;
            op_stack[osp++] = (token[0] == L'a' || token[0] == L'A') ? OP_AND : OP_OR;
        }
        else if (_wcsicmp(token, L"not") == 0)
        {
            while (osp > 0 && op_stack[osp - 1] == OP_NOT)
            {
                osp--;
                if (!apply_operator(val_stack, &vsp, op_stack[osp]))
                    return -1;
            }
            if (osp >= MAX_OP_STACK) return -1;
            op_stack[osp++] = OP_NOT;
        }
        else
        {
            BOOL val = FALSE;
            int i;

            if (vsp >= MAX_VAL_STACK) return -1;

            if (_wcsicmp(token, L"true") == 0 || _wcsicmp(token, L"1") == 0)
            {
                val = TRUE;
            }
            else if (_wcsicmp(token, L"false") == 0 || _wcsicmp(token, L"0") == 0)
            {
                val = FALSE;
            }
            else
            {
                for (i = 0; i < count; i++)
                {
                    if (values[i] && _wcsicmp(token, values[i]) == 0)
                    {
                        val = TRUE;
                        break;
                    }
                }
            }
            val_stack[vsp++] = val;
        }
    }

    while (osp > 0)
    {
        osp--;
        if (op_stack[osp] == OP_PAR) return -1; /* Unclosed '(' */
        if (!apply_operator(val_stack, &vsp, op_stack[osp]))
            return -1;
    }

    if (vsp != 1) return -1;
    return val_stack[0] ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Text parsing and line handling
 * ------------------------------------------------------------------------- */

struct skin_parser
{
    WCHAR **lines;
    int    *made_for;      /* the DPI that the pixels in the line are meant for */
    int     line_count;
    int     line_capacity;
    WCHAR  *raw_buffer;
};

static void parser_init(struct skin_parser *parser)
{
    memset(parser, 0, sizeof(*parser));
}

static void parser_free(struct skin_parser *parser)
{
    int i;
    if (parser->lines)
    {
        for (i = 0; i < parser->line_count; i++)
            free(parser->lines[i]);
        free(parser->lines);
    }
    free(parser->made_for);
    if (parser->raw_buffer)
        free(parser->raw_buffer);
    memset(parser, 0, sizeof(*parser));
}

static BOOL parser_add_line(struct skin_parser *parser, const WCHAR *line)
{
    WCHAR *copy;
    if (parser->line_count >= parser->line_capacity)
    {
        int new_cap = parser->line_capacity ? parser->line_capacity * 2 : 256;
        WCHAR **new_lines = (WCHAR **)realloc(parser->lines, new_cap * sizeof(WCHAR *));
        int *new_made;
        if (!new_lines) return FALSE;
        parser->lines = new_lines;
        new_made = (int *)realloc(parser->made_for, new_cap * sizeof(int));
        if (!new_made) return FALSE;
        parser->made_for = new_made;
        parser->line_capacity = new_cap;
    }
    copy = _wcsdup(line);
    if (!copy) return FALSE;
    parser->made_for[parser->line_count] = 96;
    parser->lines[parser->line_count++] = copy;
    return TRUE;
}

static BOOL parser_load_text_buf(struct skin_parser *parser, const unsigned char *buf, int size)
{
    int wlen = 0;
    WCHAR *wbuf = NULL;
    WCHAR *p, *line_start;

    if (!buf || size < 2)
        return FALSE;

    /* UTF-16LE BOM check */
    if (buf[0] == 0xFF && buf[1] == 0xFE)
    {
        wlen = (size - 2) / sizeof(WCHAR);
        wbuf = (WCHAR *)malloc((wlen + 1) * sizeof(WCHAR));
        if (!wbuf) return FALSE;
        memcpy(wbuf, buf + 2, wlen * sizeof(WCHAR));
        wbuf[wlen] = L'\0';
    }
    /* UTF-8 BOM check */
    else if (size >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF)
    {
        wlen = MultiByteToWideChar(CP_UTF8, 0, (const char *)(buf + 3), size - 3, NULL, 0);
        wbuf = (WCHAR *)malloc((wlen + 1) * sizeof(WCHAR));
        if (!wbuf) return FALSE;
        MultiByteToWideChar(CP_UTF8, 0, (const char *)(buf + 3), size - 3, wbuf, wlen);
        wbuf[wlen] = L'\0';
    }
    else
    {
        /* Try UTF-8 first, fallback to ACP */
        wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)buf, size, NULL, 0);
        if (wlen > 0)
        {
            wbuf = (WCHAR *)malloc((wlen + 1) * sizeof(WCHAR));
            if (!wbuf) return FALSE;
            MultiByteToWideChar(CP_UTF8, 0, (const char *)buf, size, wbuf, wlen);
            wbuf[wlen] = L'\0';
        }
        else
        {
            wlen = MultiByteToWideChar(CP_ACP, 0, (const char *)buf, size, NULL, 0);
            wbuf = (WCHAR *)malloc((wlen + 1) * sizeof(WCHAR));
            if (!wbuf) return FALSE;
            MultiByteToWideChar(CP_ACP, 0, (const char *)buf, size, wbuf, wlen);
            wbuf[wlen] = L'\0';
        }
    }

    /* Split buffer into lines */
    p = wbuf;
    while (*p)
    {
        WCHAR *line_end;

        /* Skip leading whitespace */
        while (*p == L' ' || *p == L'\t')
            p++;

        if (*p == L'\r' || *p == L'\n')
        {
            p++;
            continue;
        }

        line_start = p;
        while (*p && *p != L'\r' && *p != L'\n')
            p++;

        line_end = p;
        while (line_end > line_start && (*(line_end - 1) == L' ' || *(line_end - 1) == L'\t'))
            line_end--;

        if (line_end > line_start && *line_start != L';')
        {
            WCHAR saved = *line_end;
            *line_end = L'\0';
            parser_add_line(parser, line_start);
            *line_end = saved;
        }

        while (*p == L'\r' || *p == L'\n')
            p++;
    }

    free(wbuf);
    return TRUE;
}

static BOOL parser_load_resource(struct skin_parser *parser, HMODULE hmod, int res_id)
{
    HRSRC hrsrc;
    HGLOBAL hglob;
    const unsigned char *data;
    DWORD size;

    if (!hmod) return FALSE;
    hrsrc = FindResourceW(hmod, MAKEINTRESOURCEW(res_id), L"SKIN");
    if (!hrsrc) return FALSE;

    hglob = LoadResource(hmod, hrsrc);
    if (!hglob) return FALSE;

    data = (const unsigned char *)LockResource(hglob);
    size = SizeofResource(hmod, hrsrc);
    if (!data || size == 0) return FALSE;

    return parser_load_text_buf(parser, data, (int)size);
}

static const WCHAR *parser_find_setting_dpi(const struct skin_parser *parser, const WCHAR *name, int *made_for)
{
    int i;
    size_t name_len = wcslen(name);

    /* Search from bottom to top so later lines override earlier ones */
    for (i = parser->line_count - 1; i >= 0; i--)
    {
        const WCHAR *line = parser->lines[i];
        if (_wcsnicmp(line, name, name_len) == 0)
        {
            const WCHAR *p = line + name_len;
            while (*p == L' ' || *p == L'\t')
                p++;
            if (*p != L'=')
                continue;
            p++;
            while (*p == L' ' || *p == L'\t')
                p++;
            if (made_for) *made_for = parser->made_for[i];
            return p;
        }
    }
    if (made_for) *made_for = 96;
    return NULL;
}

static const WCHAR *parser_find_setting(const struct skin_parser *parser, const WCHAR *name)
{
    return parser_find_setting_dpi(parser, name, NULL);
}

/* Whether a section would be there at a DPI; values: the conditions that have nothing to do with it */
static BOOL section_at_dpi(const WCHAR *condition, const WCHAR * const *values, int count, int dpi, BOOL high)
{
    const WCHAR *all[MAX_COND_VARS + 2];
    WCHAR name[32];
    int n = min(count, MAX_COND_VARS);

    memcpy(all, values, n * sizeof(*all));
    swprintf(name, 32, L"%d_DPI", dpi);
    all[n++] = name;
    if (high) all[n++] = L"HIGH_DPI";
    return startskin_eval_condition(condition, all, n) == 1;
}

/* The DPI that the pixels of a section are meant for.  What is there at 96 is meant for 96.  HIGH_DPI begins at 144 and is meant for that,
 * unless the section names the DPI in use. */
static int section_made_for(const WCHAR *condition, const WCHAR * const *values, int count, int dpi)
{
    if (section_at_dpi(condition, values, count, 96, FALSE)) return 96;
    if (dpi > 144 && !section_at_dpi(condition, values, count, dpi, FALSE) && section_at_dpi(condition, values, count, 144, TRUE)) return 144;
    return dpi;
}

static void parser_filter_conditions(struct skin_parser *parser, const WCHAR * const *values, int count, int dpi)
{
    BOOL enabled = TRUE;
    int i, write_idx = 0, made_for = 96;

    for (i = 0; i < parser->line_count; i++)
    {
        WCHAR *line = parser->lines[i];
        if (line[0] == L'[')
        {
            WCHAR *end = wcschr(line, L']');
            if (end)
            {
                *end = 0;
                enabled = section_at_dpi(line + 1, values, count, dpi, dpi >= 144);
                if (enabled) made_for = section_made_for(line + 1, values, count, dpi);
            }
            free(line);
            continue;
        }

        if (enabled)
        {
            parser->made_for[write_idx] = made_for;
            parser->lines[write_idx++] = line;
        }
        else
        {
            free(line);
        }
    }
    parser->line_count = write_idx;
}

/* -------------------------------------------------------------------------
 * Value and property parsers
 * ------------------------------------------------------------------------- */

static int scale_skin_element(int val, int scale_pct, int dpi)
{
    if (dpi <= 96 || scale_pct <= 0) return val;
    val = max(min(val, 16384), -16384);   /* from a file */
    return MulDiv(val, 9600 + (dpi - 96) * scale_pct, 9600);
}

static const struct
{
    const WCHAR *name;
    int          sys_idx;
} g_system_colors[] = {
    { L"SystemScrollbar",          COLOR_SCROLLBAR },
    { L"SystemBackground",         COLOR_BACKGROUND },
    { L"SystemActiveCaption",      COLOR_ACTIVECAPTION },
    { L"SystemInactiveCaption",    COLOR_INACTIVECAPTION },
    { L"SystemMenu",               COLOR_MENU },
    { L"SystemWindow",             COLOR_WINDOW },
    { L"SystemWindowFrame",        COLOR_WINDOWFRAME },
    { L"SystemMenuText",           COLOR_MENUTEXT },
    { L"SystemWindowText",         COLOR_WINDOWTEXT },
    { L"SystemCaptionText",        COLOR_CAPTIONTEXT },
    { L"SystemActiveBorder",       COLOR_ACTIVEBORDER },
    { L"SystemInactiveBorder",     COLOR_INACTIVEBORDER },
    { L"SystemAppWorkspace",       COLOR_APPWORKSPACE },
    { L"SystemHighlight",          COLOR_HIGHLIGHT },
    { L"SystemHighlightText",      COLOR_HIGHLIGHTTEXT },
    { L"SystemBtnFace",            COLOR_BTNFACE },
    { L"SystemBtnShadow",          COLOR_BTNSHADOW },
    { L"SystemGrayText",           COLOR_GRAYTEXT },
    { L"SystemBtnText",            COLOR_BTNTEXT },
    { L"SystemInactiveCaptionText", COLOR_INACTIVECAPTIONTEXT },
    { L"SystemBtnHighlight",       COLOR_BTNHIGHLIGHT },
    { L"System3DDKShadow",         COLOR_3DDKSHADOW },
    { L"System3DLight",            COLOR_3DLIGHT },
    { L"SystemInfoText",           COLOR_INFOTEXT },
    { L"SystemInfoBk",             COLOR_INFOBK }
};

static COLORREF parse_color(const WCHAR *str, COLORREF default_color)
{
    size_t i;
    if (!str || !*str)
        return default_color;

    if (str[0] == L'#')
    {
        unsigned long val = wcstoul(str + 1, NULL, 16);
        return RGB((val >> 16) & 0xFF, (val >> 8) & 0xFF, val & 0xFF);
    }

    if (str[0] == L'$')
    {
        const WCHAR *name = str + 1;
        for (i = 0; i < sizeof(g_system_colors) / sizeof(g_system_colors[0]); i++)
        {
            if (_wcsicmp(name, g_system_colors[i].name) == 0)
                return GetSysColor(g_system_colors[i].sys_idx);
        }
    }

    return default_color;
}

#define MAX_NUMBERS 9

/* The numbers of a setting.  Percentages behind them say how much of a larger DPI they follow: one is meant for all of them, a second
 * one for the second number and those after it.  Numbers without any grow from the DPI
 * they are made for. */
static int parse_numbers(const WCHAR *str, int *out, int max_count, int made_for, int dpi)
{
    int count = 0, percents = 0, i, scale[MAX_NUMBERS];
    const WCHAR *p = str;

    if (!str || !out) return 0;

    max_count = min(max_count, MAX_NUMBERS);
    for (i = 0; i < MAX_NUMBERS; i++) scale[i] = -1;

    for (;;)
    {
        WCHAR token[64];
        int tlen = 0;

        while (*p == L' ' || *p == L'\t' || *p == L',')
            p++;
        if (!*p) break;

        while (*p && *p != L',' && *p != L' ' && *p != L'\t')
        {
            if (tlen < 63) token[tlen++] = *p;
            p++;
        }
        token[tlen] = L'\0';

        if (token[tlen - 1] == L'%')
        {
            for (i = percents++; i < MAX_NUMBERS; i++) scale[i] = max(min(_wtoi(token), 100), 0);
        }
        else if (percents || count >= max_count)
        {
            continue;
        }
        else if (token[0] == L'#')
        {
            unsigned long num = wcstoul(token + 1, NULL, 16);
            out[count++] = (int)RGB((num >> 16) & 0xFF, (num >> 8) & 0xFF, num & 0xFF);
        }
        else if (token[0] == L'$')
        {
            out[count++] = (int)parse_color(token, RGB(0, 0, 0));
        }
        else
        {
            out[count++] = _wtoi(token);
        }
    }
    for (i = 0; i < count; i++)
    {
        if (scale[i] >= 0) out[i] = scale_skin_element(out[i], scale[i], dpi);
        else if (dpi > made_for) out[i] = MulDiv(max(min(out[i], 16384), -16384), dpi, made_for);
    }
    return count;
}

/* Paddings, places and sizes.  What a skin gives in pixels follows the DPI here too, as its pictures do, unless it is from a section that
 * the skin has for this DPI. */
static void read_measures(const struct skin_parser *parser, const WCHAR *name, int *out, int count, int dpi)
{
    int made_for;
    const WCHAR *str = parser_find_setting_dpi(parser, name, &made_for);

    if (str) parse_numbers(str, out, count, made_for, dpi);
}

/* angle: that of the text, in tenths of a degree */
static HFONT parse_font(const WCHAR *str, const WCHAR *def_face, int def_size, int def_weight, int angle, int dpi)
{
    WCHAR face[64];
    int size = def_size;
    int weight = def_weight;
    BOOL italic = FALSE;
    int scale = 100;

    wcsncpy(face, def_face ? def_face : L"Segoe UI", 63);
    face[63] = L'\0';

    if (str && *str)
    {
        const WCHAR *p = str;
        WCHAR token[64];
        int tlen;

        /* Font name */
        while (*p == L' ' || *p == L'\t') p++;
        if (*p == L'"')
        {
            p++;
            tlen = 0;
            while (*p && *p != L'"' && tlen < 63)
                face[tlen++] = *p++;
            face[tlen] = L'\0';
            if (*p == L'"') p++;
        }
        else
        {
            tlen = 0;
            while (*p && *p != L',' && *p != L' ' && *p != L'\t' && tlen < 63)
                face[tlen++] = *p++;
            face[tlen] = L'\0';
        }

        while (*p == L' ' || *p == L'\t' || *p == L',') p++;

        /* Weight / style */
        if (*p)
        {
            tlen = 0;
            while (*p && *p != L',' && *p != L' ' && *p != L'\t' && tlen < 63)
                token[tlen++] = *p++;
            token[tlen] = L'\0';

            if (_wcsicmp(token, L"bold") == 0)
                weight = FW_BOLD;
            else if (_wcsicmp(token, L"italic") == 0)
                italic = TRUE;
            else if (_wcsicmp(token, L"bold_italic") == 0)
            {
                weight = FW_BOLD;
                italic = TRUE;
            }
            else
                weight = FW_NORMAL;
        }

        while (*p == L' ' || *p == L'\t' || *p == L',') p++;

        /* Size */
        if (*p)
        {
            tlen = 0;
            while (*p && *p != L',' && *p != L' ' && *p != L'\t' && tlen < 63)
                token[tlen++] = *p++;
            token[tlen] = L'\0';
            size = _wtoi(token);
        }

        while (*p == L' ' || *p == L'\t' || *p == L',') p++;

        /* Scale */
        if (*p)
        {
            scale = _wtoi(p);
            if (scale <= 0) scale = 100;
        }
    }

    /* points, first in pixels at 96 DPI, and then larger once.  As in CreateFont, a negative size is that of the characters, a positive
     * one that of the whole line. */
    return CreateFontW(scale_skin_element(MulDiv(size, 96, 72), min(scale, 100), dpi), 0, angle, angle, weight,
                       italic, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                       face);
}

/* -------------------------------------------------------------------------
 * Bitmap loading and 32-bit alpha detection
 * ------------------------------------------------------------------------- */

static BOOL load_skin_bitmap(HMODULE hmod, int res_id, struct start_skin_bitmap *out_bmp)
{
    HBITMAP hbmp = NULL;
    BITMAP bm;
    int n, i;
    unsigned int *pixels;
    BOOL has_alpha = FALSE;

    memset(out_bmp, 0, sizeof(*out_bmp));
    if (!hmod || res_id <= 0)
        return FALSE;

    /* First try standard LoadImage with LR_CREATEDIBSECTION */
    hbmp = (HBITMAP)LoadImageW(hmod, MAKEINTRESOURCEW(res_id), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);

    /* Fallback: manual load from RT_BITMAP resource */
    if (!hbmp)
    {
        HRSRC hrsrc = FindResourceW(hmod, MAKEINTRESOURCEW(res_id), (LPCWSTR)RT_BITMAP);
        if (hrsrc)
        {
            HGLOBAL hglob = LoadResource(hmod, hrsrc);
            if (hglob)
            {
                const BITMAPINFOHEADER *bih = (const BITMAPINFOHEADER *)LockResource(hglob);
                DWORD rsize = SizeofResource(hmod, hrsrc);
                if (bih && rsize >= sizeof(BITMAPINFOHEADER))
                {
                    HDC hdc = CreateCompatibleDC(NULL);
                    void *bits = NULL;
                    int colors = bih->biClrUsed;
                    const BYTE *src_pixels;

                    if (colors == 0 && bih->biBitCount <= 8)
                        colors = 1 << bih->biBitCount;

                    src_pixels = (const BYTE *)bih + bih->biSize + colors * sizeof(RGBQUAD);
                    hbmp = CreateDIBSection(hdc, (const BITMAPINFO *)bih, DIB_RGB_COLORS, &bits, NULL, 0);
                    if (hbmp && bits)
                    {
                        DWORD copy_bytes = bih->biSizeImage;
                        if (copy_bytes == 0)
                        {
                            int stride = ((bih->biWidth * bih->biBitCount + 31) & ~31) / 8;
                            copy_bytes = stride * abs(bih->biHeight);
                        }
                        if ((DWORD)(src_pixels - (const BYTE *)bih) + copy_bytes <= rsize)
                            memcpy(bits, src_pixels, copy_bytes);
                    }
                    DeleteDC(hdc);
                }
            }
        }
    }

    if (!hbmp)
        return FALSE;

    if (!GetObjectW(hbmp, sizeof(bm), &bm) || !bm.bmBits)
    {
        DeleteObject(hbmp);
        return FALSE;
    }

    out_bmp->hbmp   = hbmp;
    out_bmp->width  = bm.bmWidth;
    out_bmp->height = bm.bmHeight;
    out_bmp->is_32  = FALSE;

    if (bm.bmBitsPixel < 32)
        return TRUE;

    /* Detect 32-bit ARGB with non-zero alpha channel */
    n = bm.bmWidth * bm.bmHeight;
    pixels = (unsigned int *)bm.bmBits;

    for (i = 0; i < n; i++)
    {
        if ((pixels[i] & 0xFF000000) != 0)
        {
            has_alpha = TRUE;
            break;
        }
    }

    if (has_alpha)
    {
        out_bmp->is_32 = TRUE;
        /* Premultiply alpha */
        for (i = 0; i < n; i++)
        {
            unsigned int p = pixels[i];
            int a = (p >> 24) & 0xFF;
            int r = (p >> 16) & 0xFF;
            int g = (p >> 8) & 0xFF;
            int b = p & 0xFF;

            r = (r * a) / 255;
            g = (g * a) / 255;
            b = (b * a) / 255;
            pixels[i] = ((unsigned int)a << 24) | ((unsigned int)r << 16) | ((unsigned int)g << 8) | (unsigned int)b;
        }
    }

    return TRUE;
}

/* A side of a picture is made of slices, of which some are stretched later: each is enlarged for itself, so that nothing of one runs into
 * the next.  What the slices do not cover is one more.  Fills in, for each new pixel, the two old ones it lies between and the part of the
 * second (0 to 256); the slices become those of the new picture.  Returns the new length, or 0. */
static int enlarge_side(int *slices, int count, int length, int from, int dpi, int **map)
{
    int cells[MAX_NUMBERS + 1][2], i, x, pos = 0, total = 0, *m;

    for (i = 0; i <= count; i++)
    {
        int old = i < count ? min(max(slices[i], 0), length - pos) : length - pos;

        cells[i][0] = old;
        cells[i][1] = old ? max(MulDiv(old, dpi, from), 1) : 0;
        if (i < count) slices[i] = cells[i][1];
        pos += old;
        total += cells[i][1];
    }
    if (total <= 0 || total > 16384 || !(m = malloc(total * 3 * sizeof(*m)))) return 0;
    *map = m;
    for (i = 0, pos = 0; i <= count; pos += cells[i++][0])
    {
        for (x = 0; x < cells[i][1]; x++, m += 3)
        {
            int at = MulDiv(2 * x + 1, cells[i][0] * 128, cells[i][1]) - 128;

            at = min(max(at, 0), (cells[i][0] - 1) * 256);
            m[0] = pos + at / 256;
            m[1] = min(m[0] + 1, pos + cells[i][0] - 1);
            m[2] = at % 256;
        }
    }
    return total;
}

/* from: the DPI that the picture is made for */
static void enlarge_skin_bitmap(struct start_skin_bitmap *bmp, int *slices_x, int count_x, int *slices_y, int count_y, int from, int dpi)
{
    BITMAPINFO info = {{ sizeof(info.bmiHeader), bmp->width, -bmp->height, 1, 32, BI_RGB }};
    int new_x[MAX_NUMBERS], new_y[MAX_NUMBERS], *map_x = NULL, *map_y = NULL, w, h, x, y, shift;
    DWORD *old = NULL, *bits;
    HBITMAP hbmp = NULL;
    HDC hdc;

    if (dpi <= from || !bmp->hbmp || bmp->width <= 0 || bmp->height <= 0) return;

    if (count_x) memcpy(new_x, slices_x, count_x * sizeof(int));
    if (count_y) memcpy(new_y, slices_y, count_y * sizeof(int));
    w = enlarge_side(new_x, count_x, bmp->width, from, dpi, &map_x);
    h = enlarge_side(new_y, count_y, bmp->height, from, dpi, &map_y);
    hdc = CreateCompatibleDC(NULL);
    if (w && h && h <= 0x1000000 / w && (old = malloc((size_t)bmp->width * bmp->height * 4)) &&
        GetDIBits(hdc, bmp->hbmp, 0, bmp->height, old, &info, DIB_RGB_COLORS))
    {
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biSizeImage = 0;
        hbmp = CreateDIBSection(hdc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    }
    if (hbmp)
    {
        for (y = 0; y < h; y++)
        {
            const int *my = map_y + 3 * y;
            const DWORD *row0 = old + (size_t)my[0] * bmp->width, *row1 = old + (size_t)my[1] * bmp->width;

            for (x = 0; x < w; x++)
            {
                const int *mx = map_x + 3 * x;
                DWORD pixel = 0;

                for (shift = 0; shift < 32; shift += 8)
                {
                    int top = ((row0[mx[0]] >> shift) & 0xff) * (256 - mx[2]) + ((row0[mx[1]] >> shift) & 0xff) * mx[2];
                    int bottom = ((row1[mx[0]] >> shift) & 0xff) * (256 - mx[2]) + ((row1[mx[1]] >> shift) & 0xff) * mx[2];

                    pixel |= (DWORD)((top * (256 - my[2]) + bottom * my[2] + 0x8000) >> 16) << shift;
                }
                *bits++ = pixel;
            }
        }
        DeleteObject(bmp->hbmp);
        bmp->hbmp = hbmp;
        bmp->width = w;
        bmp->height = h;
        if (count_x) memcpy(slices_x, new_x, count_x * sizeof(int));
        if (count_y) memcpy(slices_y, new_y, count_y * sizeof(int));
    }
    DeleteDC(hdc);
    free(old);
    free(map_x);
    free(map_y);
}

/* Loads the picture that a setting names and the slices of the two settings behind it, at the skin's DPI.  Those from a
 * section for a larger DPI grow from that one on. */
static BOOL read_bitmap(const struct start_skin *skin, const struct skin_parser *parser, const WCHAR *name, struct start_skin_bitmap *bmp,
                        const WCHAR *name_x, int *slices_x, int count_x, const WCHAR *name_y, int *slices_y, int count_y)
{
    int made_for, for_x = 96, for_y = 96;
    const WCHAR *str = parser_find_setting_dpi(parser, name, &made_for);

    if (!str || _wtoi(str) <= 0) return TRUE;
    if (!load_skin_bitmap(skin->hmod, _wtoi(str), bmp)) return FALSE;
    if (name_x) parse_numbers(parser_find_setting_dpi(parser, name_x, &for_x), slices_x, count_x, 96, 96);
    if (name_y) parse_numbers(parser_find_setting_dpi(parser, name_y, &for_y), slices_y, count_y, 96, 96);
    made_for = max(made_for, max(for_x, for_y));
    enlarge_skin_bitmap(bmp, slices_x, count_x, slices_y, count_y, made_for, skin->dpi);
    return TRUE;
}

/* -------------------------------------------------------------------------
 * Skin loading & orchestration
 * ------------------------------------------------------------------------- */

static BOOL find_skin_file(const WCHAR *skin_name, WCHAR *out_path, DWORD max_len, enum start_skin_type preferred_type);

struct start_skin *startskin_load(const WCHAR *skin_path, const WCHAR *variation,
                                 const WCHAR *options_str, enum start_skin_type skin_type,
                                 int dpi)
{
    struct start_skin *skin;
    struct skin_parser parser;
    HMODULE hmod;
    const WCHAR *str;
    const WCHAR *cond_values[MAX_COND_VARS];
    int cond_count = 0;
    WCHAR resolved_path[MAX_PATH];

    if (!skin_path || !*skin_path)
        return NULL;

    if (find_skin_file(skin_path, resolved_path, MAX_PATH, skin_type))
        skin_path = resolved_path;

    hmod = LoadLibraryExW(skin_path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!hmod)
        return NULL;

    parser_init(&parser);

    /* Open-Shell Win7 skins use resource 2 if Win7 style is selected, otherwise 1 */
    if (!parser_load_resource(&parser, hmod, (skin_type == STARTSKIN_TYPE_WIN7) ? 2 : 1))
    {
        if (!parser_load_resource(&parser, hmod, 1))
        {
            FreeLibrary(hmod);
            return NULL;
        }
    }

    skin = (struct start_skin *)calloc(1, sizeof(*skin));
    if (!skin)
    {
        parser_free(&parser);
        FreeLibrary(hmod);
        return NULL;
    }

    skin->hmod = hmod;
    skin->skin_type = skin_type;
    skin->dpi = (dpi > 0) ? dpi : 96;
    {
        const WCHAR *ext_check = wcsrchr(skin_path, L'.');
        BOOL is_ext_7 = (ext_check && _wcsicmp(ext_check, L".skin7") == 0);
        skin->two_columns = is_ext_7 ||
            (parser_find_setting(&parser, L"Main2_background") != NULL) ||
            (parser_find_setting(&parser, L"Main2_bitmap") != NULL);
    }

    /* Extract skin name from path */
    {
        const WCHAR *p = wcsrchr(skin_path, L'\\');
        const WCHAR *dot;
        if (!p) p = wcsrchr(skin_path, L'/');
        p = p ? p + 1 : skin_path;
        wcsncpy(skin->name, p, 63);
        skin->name[63] = L'\0';
        dot = wcsrchr(skin->name, L'.');
        if (dot) *(WCHAR *)dot = L'\0';
    }

    /* Parse variations */
    {
        int var_idx = 1;
        while (var_idx <= 32)
        {
            WCHAR var_key[32];
            swprintf(var_key, 32, L"Variation%d", var_idx);
            str = parser_find_setting(&parser, var_key);
            if (!str) break;

            skin->variations = (struct start_skin_variation *)realloc(
                skin->variations, (skin->variation_count + 1) * sizeof(struct start_skin_variation));
            if (skin->variations)
            {
                struct start_skin_variation *v = &skin->variations[skin->variation_count];
                WCHAR token[128];
                const WCHAR *p = str;
                int id = 0;

                while (*p == L' ' || *p == L'\t') p++;
                id = _wtoi(p);
                while (*p && *p != L',') p++;
                if (*p == L',') p++;
                while (*p == L' ' || *p == L'\t') p++;

                wcsncpy(token, p, 127);
                token[127] = L'\0';
                {
                    WCHAR *hash = wcschr(token, L'#');
                    if (hash)
                    {
                        *hash = L'\0';
                        wcsncpy(v->tip, hash + 1, 127);
                    }
                    else
                    {
                        v->tip[0] = L'\0';
                    }
                }
                v->res_id = id;
                wcsncpy(v->label, token, 63);
                v->label[63] = L'\0';
                skin->variation_count++;
            }
            var_idx++;
        }
    }

    /* Apply variation if requested */
    if (variation && *variation && skin->variation_count > 0)
    {
        int i;
        for (i = 0; i < skin->variation_count; i++)
        {
            if (_wcsicmp(variation, skin->variations[i].label) == 0)
            {
                struct skin_parser var_parser;
                parser_init(&var_parser);
                if (parser_load_resource(&var_parser, hmod, skin->variations[i].res_id))
                {
                    /* Append variation lines after base lines with [TRUE] delimiter (so variation overrides base) */
                    int j;
                    int old_base_count = parser.line_count;
                    int old_var_count = var_parser.line_count;
                    WCHAR **merged = (WCHAR **)malloc(
                        (old_base_count + 1 + old_var_count) * sizeof(WCHAR *));
                    if (merged)
                    {
                        for (j = 0; j < old_base_count; j++)
                            merged[j] = parser.lines[j];
                        merged[old_base_count] = _wcsdup(L"[TRUE]");
                        for (j = 0; j < old_var_count; j++)
                            merged[old_base_count + 1 + j] = var_parser.lines[j];

                        free(parser.lines);
                        free(var_parser.lines);
                        var_parser.lines = NULL;
                        var_parser.line_count = 0;

                        parser.lines = merged;
                        parser.line_count = old_base_count + 1 + old_var_count;
                        parser.line_capacity = parser.line_count;
                    }
                }
                parser_free(&var_parser);
                break;
            }
        }
    }

    /* Parse options before filtering conditions */
    {
        int line_idx;
        for (line_idx = 0; line_idx < parser.line_count; line_idx++)
        {
            const WCHAR *line = parser.lines[line_idx];
            const WCHAR *eq;
            const WCHAR *p;
            WCHAR opt_name[64];
            WCHAR opt_label[64];
            WCHAR opt_tip[128];
            int def_val = 0;
            int nlen = 0;
            int llen = 0;

            memset(opt_name, 0, sizeof(opt_name));
            memset(opt_label, 0, sizeof(opt_label));
            memset(opt_tip, 0, sizeof(opt_tip));

            while (*line == L' ' || *line == L'\t') line++;
            if (_wcsnicmp(line, L"OPTION", 6) != 0) continue;

            p = line + 6;
            while (*p == L' ' || *p == L'\t') p++;
            eq = wcschr(p, L'=');
            if (!eq) continue;

            while (p < eq && nlen < 63)
            {
                if (*p != L' ' && *p != L'\t')
                    opt_name[nlen++] = *p;
                p++;
            }
            opt_name[nlen] = L'\0';
            if (!opt_name[0]) continue;

            p = eq + 1;
            while (*p == L' ' || *p == L'\t') p++;

            /* Label up to next comma */
            while (*p && *p != L',' && llen < 63)
                opt_label[llen++] = *p++;
            opt_label[llen] = L'\0';

            /* If comma, parse default value */
            if (*p == L',')
            {
                p++;
                while (*p == L' ' || *p == L'\t') p++;
                def_val = _wtoi(p);
            }

            /* Resolve #<id> string resource */
            if (opt_label[0] == L'#')
            {
                int res_id = _wtoi(opt_label + 1);
                WCHAR loaded[128];
                memset(loaded, 0, sizeof(loaded));
                if (hmod && LoadStringW(hmod, res_id, loaded, 127) > 0)
                {
                    WCHAR *hash = wcschr(loaded, L'#');
                    if (hash)
                    {
                        *hash = L'\0';
                        wcsncpy(opt_tip, hash + 1, 127);
                    }
                    wcsncpy(opt_label, loaded, 63);
                    opt_label[63] = L'\0';
                }
                else
                {
                    wcsncpy(opt_label, opt_name, 63);
                }
            }

            /* Add to skin->options */
            {
                struct start_skin_option *new_opts = (struct start_skin_option *)realloc(
                    skin->options, (skin->option_count + 1) * sizeof(struct start_skin_option));
                if (new_opts)
                {
                    struct start_skin_option *opt;
                    skin->options = new_opts;
                    opt = &skin->options[skin->option_count++];
                    memset(opt, 0, sizeof(*opt));
                    wcsncpy(opt->name, opt_name, 63);
                    wcsncpy(opt->label, opt_label, 63);
                    wcsncpy(opt->tip, opt_tip, 127);
                    opt->type = STARTSKIN_OPTION_BOOL;
                    opt->def_value = (def_val != 0);
                    opt->value = opt->def_value;
                }
            }
        }
    }

    /* Apply user options */
    if (options_str && *options_str)
    {
        int i;
        for (i = 0; i < skin->option_count; i++)
        {
            if (wcsstr(options_str, skin->options[i].name))
                skin->options[i].value = TRUE;
            else
                skin->options[i].value = FALSE;
        }
    }

    /* Set up condition variables */
    if (skin->two_columns)
        cond_values[cond_count++] = L"TWO_COLUMNS";
    cond_values[cond_count++] = L"SEARCHBOX";

    /* Set condition variables from enabled options */
    {
        int i;
        for (i = 0; i < skin->option_count && cond_count < MAX_COND_VARS - 1; i++)
        {
            if (skin->options[i].value)
                cond_values[cond_count++] = skin->options[i].name;
        }
    }

    /* Filter sections by evaluating conditions */
    parser_filter_conditions(&parser, cond_values, cond_count, skin->dpi);

    /* General properties */
    str = parser_find_setting(&parser, L"About");
    if (str)
    {
        wcsncpy(skin->about, str, 511);
        skin->about[511] = L'\0';
    }

    str = parser_find_setting(&parser, L"Version");
    skin->version = str ? _wtoi(str) : 1;

    str = parser_find_setting(&parser, L"Main_thin_frame");
    skin->main_thin_frame = str ? (_wtoi(str) != 0) : FALSE;

    /* Backgrounds & colors */
    skin->main_background = parse_color(
        parser_find_setting(&parser, L"Main_background"), GetSysColor(COLOR_MENU));
    skin->main2_background = parse_color(
        parser_find_setting(&parser, L"Main2_background"), skin->main_background);

    /* Main background bitmap */
    if (!read_bitmap(skin, &parser, L"Main_bitmap", &skin->main_bitmap, L"Main_bitmap_slices_X", skin->main_bitmap_slices_x, 9,
                     L"Main_bitmap_slices_Y", skin->main_bitmap_slices_y, 6))
    {
        /* Clean fallback on missing or malformed required bitmap */
        startskin_free(skin);
        parser_free(&parser);
        return NULL;
    }

    /* Margins / Paddings */
    read_measures(&parser, L"Main_padding", (int *)&skin->main_padding, 4, skin->dpi);
    read_measures(&parser, L"Main2_padding", (int *)&skin->main2_padding, 4, skin->dpi);

    /* Fonts and item text colors */
    skin->main_item.font = parse_font(
        parser_find_setting(&parser, L"Main_font"), L"Segoe UI", -9, FW_NORMAL, 0, skin->dpi);
    skin->main_item.own_font = TRUE;

    skin->main2_item.font = parse_font(
        parser_find_setting(&parser, L"Main2_font"), L"Segoe UI", -9, FW_NORMAL, 0, skin->dpi);
    skin->main2_item.own_font = TRUE;

    /* Colors: normal, selected, disabled, disabled+selected */
    str = parser_find_setting(&parser, L"Main_text_color");
    if (str)
    {
        COLORREF cols[4] = {0};
        int n = parse_numbers(str, (int *)cols, 4, 96, 96);
        skin->main_item.text_color[0] = (n > 0) ? cols[0] : GetSysColor(COLOR_MENUTEXT);
        skin->main_item.text_color[1] = (n > 1) ? cols[1] : GetSysColor(COLOR_HIGHLIGHTTEXT);
        skin->main_item.text_color[2] = (n > 2) ? cols[2] : GetSysColor(COLOR_GRAYTEXT);
        skin->main_item.text_color[3] = (n > 3) ? cols[3] : GetSysColor(COLOR_GRAYTEXT);
    }
    else
    {
        skin->main_item.text_color[0] = GetSysColor(COLOR_MENUTEXT);
        skin->main_item.text_color[1] = GetSysColor(COLOR_HIGHLIGHTTEXT);
        skin->main_item.text_color[2] = GetSysColor(COLOR_GRAYTEXT);
        skin->main_item.text_color[3] = GetSysColor(COLOR_GRAYTEXT);
    }

    str = parser_find_setting(&parser, L"Main2_text_color");
    if (str)
    {
        COLORREF cols[4] = {0};
        int n = parse_numbers(str, (int *)cols, 4, 96, 96);
        skin->main2_item.text_color[0] = (n > 0) ? cols[0] : skin->main_item.text_color[0];
        skin->main2_item.text_color[1] = (n > 1) ? cols[1] : skin->main_item.text_color[1];
        skin->main2_item.text_color[2] = (n > 2) ? cols[2] : skin->main_item.text_color[2];
        skin->main2_item.text_color[3] = (n > 3) ? cols[3] : skin->main_item.text_color[3];
    }
    else
    {
        memcpy(skin->main2_item.text_color, skin->main_item.text_color, sizeof(skin->main2_item.text_color));
    }

    /* Selection bitmaps */
    read_bitmap(skin, &parser, L"Main_selection", &skin->main_item.bmp_selection, L"Main_selection_slices_X", skin->main_item.sel_slices_x, 6,
                L"Main_selection_slices_Y", skin->main_item.sel_slices_y, 3);

    read_bitmap(skin, &parser, L"Main2_selection", &skin->main2_item.bmp_selection, L"Main2_selection_slices_X", skin->main2_item.sel_slices_x, 6,
                L"Main2_selection_slices_Y", skin->main2_item.sel_slices_y, 3);

    /* Separators */
    read_bitmap(skin, &parser, L"Main_separator", &skin->main_item.bmp_separator, L"Main_separator_slices_X", skin->main_item.sep_slices_x, 3,
                NULL, NULL, 0);

    read_bitmap(skin, &parser, L"Main2_separator", &skin->main2_item.bmp_separator, L"Main2_separator_slices_X", skin->main2_item.sep_slices_x, 3,
                NULL, NULL, 0);

    /* Vertical column separator */
    read_bitmap(skin, &parser, L"Main_separatorV", &skin->main_separator_v, NULL, NULL, 0,
                L"Main_separator_slices_Y", skin->main_separator_slices_y, 3);

    /* Caption properties */
    skin->caption_font = parse_font(
        parser_find_setting(&parser, L"Caption_font"), L"Segoe UI", -18, FW_NORMAL, 900, skin->dpi);
    skin->own_caption_font = TRUE;
    skin->caption_text_color = parse_color(
        parser_find_setting(&parser, L"Caption_text_color"), RGB(255, 255, 255));
    skin->caption_background = parse_color(
        parser_find_setting(&parser, L"Caption_background"), skin->main_background);

    read_bitmap(skin, &parser, L"Caption_bitmap", &skin->caption_bitmap, NULL, NULL, 0, NULL, NULL, 0);

    read_measures(&parser, L"Caption_padding", (int *)&skin->caption_padding, 4, skin->dpi);

    /* User account tile & avatar */
    read_bitmap(skin, &parser, L"User_bitmap", &skin->user_bitmap, NULL, NULL, 0, NULL, NULL, 0);

    read_bitmap(skin, &parser, L"User_mask", &skin->user_mask, NULL, NULL, 0, NULL, NULL, 0);

    if (skin_type == STARTSKIN_TYPE_WIN7) skin->user_image_size = scale_skin_element(48, 100, skin->dpi);
    read_measures(&parser, L"User_image_size", &skin->user_image_size, 1, skin->dpi);

    read_measures(&parser, L"User_frame_position", (int *)&skin->user_frame_pos, 2, skin->dpi);

    read_measures(&parser, L"User_image_offset", (int *)&skin->user_image_offset, 2, skin->dpi);

    read_measures(&parser, L"User_name_position", (int *)&skin->user_name_pos, 4, skin->dpi);

    skin->user_font = parse_font(
        parser_find_setting(&parser, L"User_font"), L"Segoe UI", -16, FW_BOLD, 0, skin->dpi);
    skin->own_user_font = TRUE;

    skin->user_text_color = parse_color(
        parser_find_setting(&parser, L"User_text_color"), GetSysColor(COLOR_MENUTEXT));

    /* Search box */
    read_bitmap(skin, &parser, L"Search_background", &skin->search_background, L"Search_background_slices_X", skin->search_background_slices_x, 9,
                L"Search_background_slices_Y", skin->search_background_slices_y, 9);

    read_measures(&parser, L"Search_padding", (int *)&skin->search_padding, 4, skin->dpi);

    skin->search_hint_font = parse_font(
        parser_find_setting(&parser, L"Search_hint_font"), L"Segoe UI", -9, FW_NORMAL, 0, skin->dpi);
    skin->own_search_hint_font = TRUE;

    skin->search_text_color[0] = parse_color(
        parser_find_setting(&parser, L"Search_text_color"), GetSysColor(COLOR_WINDOWTEXT));
    skin->search_text_bg = parse_color(
        parser_find_setting(&parser, L"Search_text_background"), GetSysColor(COLOR_WINDOW));

    /* Shutdown / Logoff buttons */
    read_bitmap(skin, &parser, L"Shutdown_bitmap", &skin->shutdown_bitmap, NULL, NULL, 0, NULL, NULL, 0);

    read_measures(&parser, L"Shutdown_padding", (int *)&skin->shutdown_padding, 4, skin->dpi);

    read_bitmap(skin, &parser, L"Shutdown_selection", &skin->shutdown_btn.bmp_selection, L"Shutdown_selection_slices_X", skin->shutdown_btn.sel_slices_x, 6,
                L"Shutdown_selection_slices_Y", skin->shutdown_btn.sel_slices_y, 3);

    str = parser_find_setting(&parser, L"Shutdown_text_color");
    if (str)
    {
        COLORREF cols[4] = {0};
        int n = parse_numbers(str, (int *)cols, 4, 96, 96);
        skin->shutdown_btn.text_color[0] = (n > 0) ? cols[0] : RGB(255, 255, 255);
        skin->shutdown_btn.text_color[1] = (n > 1) ? cols[1] : RGB(255, 255, 255);
    }
    else
    {
        skin->shutdown_btn.text_color[0] = RGB(255, 255, 255);
        skin->shutdown_btn.text_color[1] = RGB(255, 255, 255);
    }

    /* Submenus */
    read_bitmap(skin, &parser, L"Submenu_bitmap", &skin->submenu_bitmap, L"Submenu_bitmap_slices_X", skin->submenu_slices_x, 6,
                L"Submenu_bitmap_slices_Y", skin->submenu_slices_y, 3);
    skin->submenu_background = parse_color(
        parser_find_setting(&parser, L"Submenu_background"), skin->main_background);

    skin->submenu_item.font = parse_font(
        parser_find_setting(&parser, L"Submenu_font"), L"Segoe UI", -9, FW_NORMAL, 0, skin->dpi);
    skin->submenu_item.own_font = TRUE;

    read_bitmap(skin, &parser, L"Submenu_selection", &skin->submenu_item.bmp_selection, L"Submenu_selection_slices_X", skin->submenu_item.sel_slices_x, 6,
                L"Submenu_selection_slices_Y", skin->submenu_item.sel_slices_y, 3);

    read_measures(&parser, L"Submenu_padding", (int *)&skin->submenu_padding, 4, skin->dpi);

    parser_free(&parser);
    return skin;
}

static void free_skin_bitmap(struct start_skin_bitmap *bmp)
{
    if (bmp->hbmp)
    {
        DeleteObject(bmp->hbmp);
        bmp->hbmp = NULL;
    }
}

static void free_item_settings(struct start_skin_item_settings *item)
{
    if (item->own_font && item->font)
    {
        DeleteObject(item->font);
        item->font = NULL;
    }
    free_skin_bitmap(&item->bmp_selection);
    free_skin_bitmap(&item->bmp_separator);
}

void startskin_free(struct start_skin *skin)
{
    if (!skin) return;

    free_skin_bitmap(&skin->main_bitmap);
    free_skin_bitmap(&skin->main_separator_v);
    free_skin_bitmap(&skin->caption_bitmap);
    free_skin_bitmap(&skin->user_bitmap);
    free_skin_bitmap(&skin->user_mask);
    free_skin_bitmap(&skin->search_background);
    free_skin_bitmap(&skin->shutdown_bitmap);
    free_skin_bitmap(&skin->submenu_bitmap);
    free_skin_bitmap(&skin->submenu_pager);
    free_skin_bitmap(&skin->submenu_pager_arrows);

    free_item_settings(&skin->main_item);
    free_item_settings(&skin->main2_item);
    free_item_settings(&skin->shutdown_btn);
    free_item_settings(&skin->submenu_item);

    if (skin->own_caption_font && skin->caption_font)
        DeleteObject(skin->caption_font);
    if (skin->own_user_font && skin->user_font)
        DeleteObject(skin->user_font);
    if (skin->own_search_hint_font && skin->search_hint_font)
        DeleteObject(skin->search_hint_font);

    if (skin->variations)
        free(skin->variations);
    if (skin->options)
        free(skin->options);

    if (skin->hmod)
        FreeLibrary(skin->hmod);

    free(skin);
}

/* -------------------------------------------------------------------------
 * Drawing routines
 * ------------------------------------------------------------------------- */

static void blit_chunk(HDC dst, int dx, int dy, int dw, int dh,
                       HDC src, int sx, int sy, int sw, int sh, BOOL alpha)
{
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;

    if (alpha)
    {
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(dst, dx, dy, dw, dh, src, sx, sy, sw, sh, bf);
    }
    else if (dw == sw && dh == sh)
    {
        BitBlt(dst, dx, dy, dw, dh, src, sx, sy, SRCCOPY);
    }
    else
    {
        StretchBlt(dst, dx, dy, dw, dh, src, sx, sy, sw, sh, SRCCOPY);
    }
}

void startskin_draw_slices(HDC hdc, const struct start_skin_bitmap *bmp,
                           const RECT *dst_rc, const RECT *src_rc,
                           const RECT *margins, BOOL alpha)
{
    HDC mem;
    HBITMAP prev;
    int x0a, x1a, x2a, x3a;
    int x0b, x1b, x2b, x3b;
    int y0a, y1a, y2a, y3a;
    int y0b, y1b, y2b, y3b;

    if (!hdc || !bmp || !bmp->hbmp || !dst_rc || !src_rc || !margins)
        return;

    x0a = dst_rc->left;
    x1a = dst_rc->left + margins->left;
    if (x1a > dst_rc->right) x1a = dst_rc->right;
    x2a = dst_rc->right - margins->right;
    if (x2a < dst_rc->left) x2a = dst_rc->left;
    if (x1a > x2a) x1a = x2a = (x1a + x2a) / 2;
    x3a = dst_rc->right;

    x0b = src_rc->left;
    x1b = src_rc->left + margins->left;
    x2b = src_rc->right - margins->right;
    x3b = src_rc->right;

    y0a = dst_rc->top;
    y1a = dst_rc->top + margins->top;
    if (y1a > dst_rc->bottom) y1a = dst_rc->bottom;
    y2a = dst_rc->bottom - margins->bottom;
    if (y2a < dst_rc->top) y2a = dst_rc->top;
    if (y1a > y2a) y1a = y2a = (y1a + y2a) / 2;
    y3a = dst_rc->bottom;

    y0b = src_rc->top;
    y1b = src_rc->top + margins->top;
    y2b = src_rc->bottom - margins->bottom;
    y3b = src_rc->bottom;

    mem = CreateCompatibleDC(hdc);
    prev = (HBITMAP)SelectObject(mem, bmp->hbmp);
    SetStretchBltMode(hdc, COLORONCOLOR);

    /* Row 1 */
    blit_chunk(hdc, x0a, y0a, x1a - x0a, y1a - y0a, mem, x0b, y0b, x1b - x0b, y1b - y0b, alpha && bmp->is_32);
    blit_chunk(hdc, x1a, y0a, x2a - x1a, y1a - y0a, mem, x1b, y0b, x2b - x1b, y1b - y0b, alpha && bmp->is_32);
    blit_chunk(hdc, x2a, y0a, x3a - x2a, y1a - y0a, mem, x2b, y0b, x3b - x2b, y1b - y0b, alpha && bmp->is_32);

    /* Row 2 */
    blit_chunk(hdc, x0a, y1a, x1a - x0a, y2a - y1a, mem, x0b, y1b, x1b - x0b, y2b - y1b, alpha && bmp->is_32);
    blit_chunk(hdc, x1a, y1a, x2a - x1a, y2a - y1a, mem, x1b, y1b, x2b - x1b, y2b - y1b, alpha && bmp->is_32);
    blit_chunk(hdc, x2a, y1a, x3a - x2a, y2a - y1a, mem, x2b, y1b, x3b - x2b, y2b - y1b, alpha && bmp->is_32);

    /* Row 3 */
    blit_chunk(hdc, x0a, y2a, x1a - x0a, y3a - y2a, mem, x0b, y2b, x1b - x0b, y3b - y2b, alpha && bmp->is_32);
    blit_chunk(hdc, x1a, y2a, x2a - x1a, y3a - y2a, mem, x1b, y2b, x2b - x1b, y3b - y2b, alpha && bmp->is_32);
    blit_chunk(hdc, x2a, y2a, x3a - x2a, y3a - y2a, mem, x2b, y2b, x3b - x2b, y3b - y2b, alpha && bmp->is_32);

    SelectObject(mem, prev);
    DeleteDC(mem);
}

void startskin_draw_bg_slices(HDC hdc, const struct start_skin_bitmap *bmp,
                              const RECT *dst_rc, const int *slices_x,
                              const int *slices_y, int col_idx, BOOL alpha)
{
    RECT src_rc, margins;
    int base_x;

    if (!bmp || !bmp->hbmp || !dst_rc || !slices_x || !slices_y)
        return;

    base_x = (col_idx == 0) ? 0 : (slices_x[0] + slices_x[1] + slices_x[2]);
    src_rc.left   = base_x;
    src_rc.top    = 0;
    src_rc.right  = base_x + slices_x[col_idx * 3 + 0] + slices_x[col_idx * 3 + 1] + slices_x[col_idx * 3 + 2];
    src_rc.bottom = slices_y[0] + slices_y[1] + slices_y[2];

    margins.left   = slices_x[col_idx * 3 + 0];
    margins.right  = slices_x[col_idx * 3 + 2];
    margins.top    = slices_y[0];
    margins.bottom = slices_y[2];

    startskin_draw_slices(hdc, bmp, dst_rc, &src_rc, &margins, alpha);
}

void startskin_draw_separator(HDC hdc, const struct start_skin_bitmap *bmp,
                              const RECT *dst_rc, const int *slices_x,
                              int height, BOOL alpha)
{
    RECT src_rc, margins, target;

    if (!bmp || !bmp->hbmp || !dst_rc || !slices_x)
        return;

    target = *dst_rc;
    if (height > 0)
    {
        target.top = dst_rc->top + (dst_rc->bottom - dst_rc->top - height) / 2;
        target.bottom = target.top + height;
    }

    src_rc.left   = 0;
    src_rc.top    = 0;
    src_rc.right  = slices_x[0] + slices_x[1] + slices_x[2];
    src_rc.bottom = bmp->height;

    margins.left   = slices_x[0];
    margins.right  = slices_x[2];
    margins.top    = 0;
    margins.bottom = 0;

    startskin_draw_slices(hdc, bmp, &target, &src_rc, &margins, alpha);
}

void startskin_draw_selection(HDC hdc, const struct start_skin_bitmap *bmp,
                              const RECT *dst_rc, const int *slices_x,
                              const int *slices_y, BOOL alpha)
{
    RECT src_rc, margins;

    if (!bmp || !bmp->hbmp || !dst_rc || !slices_x || !slices_y)
        return;

    src_rc.left   = 0;
    src_rc.top    = 0;
    src_rc.right  = slices_x[0] + slices_x[1] + slices_x[2];
    src_rc.bottom = slices_y[0] + slices_y[1] + slices_y[2];

    margins.left   = slices_x[0];
    margins.right  = slices_x[2];
    margins.top    = slices_y[0];
    margins.bottom = slices_y[2];

    startskin_draw_slices(hdc, bmp, dst_rc, &src_rc, &margins, alpha);
}

/* -------------------------------------------------------------------------
 * Skin enumeration
 * ------------------------------------------------------------------------- */

static void enum_dir_skins(const WCHAR *dir, startskin_enum_cb cb, void *param)
{
    WIN32_FIND_DATAW fd;
    HANDLE hfind;
    WCHAR pattern[MAX_PATH];

    swprintf(pattern, MAX_PATH, L"%s\\*.*", dir);
    hfind = FindFirstFileW(pattern, &fd);
    if (hfind == INVALID_HANDLE_VALUE)
        return;

    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            const WCHAR *ext = wcsrchr(fd.cFileName, L'.');
            if (ext)
            {
                BOOL is_skin  = (_wcsicmp(ext, L".skin") == 0);
                BOOL is_skin7 = (_wcsicmp(ext, L".skin7") == 0);

                if (is_skin || is_skin7)
                {
                    WCHAR full_path[MAX_PATH];
                    WCHAR name[64];
                    swprintf(full_path, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                    wcsncpy(name, fd.cFileName, 63);
                    name[63] = L'\0';
                    {
                        WCHAR *dot = wcsrchr(name, L'.');
                        if (dot) *dot = L'\0';
                    }
                    cb(name, full_path, is_skin7, param);
                }
            }
        }
    } while (FindNextFileW(hfind, &fd));

    FindClose(hfind);
}

int startskin_enumerate(startskin_enum_cb callback, void *param)
{
    WCHAR appdata[MAX_PATH];

    if (!callback) return 0;

    /* 1. System directory: /usr/local/share/wineexplorer/startskins or install dir */
    enum_dir_skins(L"C:\\usr\\local\\share\\wineexplorer\\startskins", callback, param);
    enum_dir_skins(L"Z:\\usr\\local\\share\\wineexplorer\\startskins", callback, param);

    /* 2. User directory: %APPDATA%\WineExplorer\StartSkins */
    if (SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata) == S_OK)
    {
        WCHAR user_skins[MAX_PATH];
        swprintf(user_skins, MAX_PATH, L"%s\\WineExplorer\\StartSkins", appdata);
        enum_dir_skins(user_skins, callback, param);
    }

    return 0;
}

/* -------------------------------------------------------------------------
 * Active skin management
 * ------------------------------------------------------------------------- */

static struct start_skin *s_cached_skin = NULL;
static WCHAR              s_cached_name[MAX_PATH] = {0};
static WCHAR              s_cached_var[64] = {0};
static WCHAR              s_cached_opts[256] = {0};
static enum start_skin_type s_cached_type = STARTSKIN_TYPE_COUNT;
static int                s_cached_dpi = 0;

void startskin_invalidate_active(void)
{
    if (s_cached_skin)
    {
        startskin_free(s_cached_skin);
        s_cached_skin = NULL;
    }
    s_cached_name[0] = L'\0';
    s_cached_var[0]  = L'\0';
    s_cached_opts[0] = L'\0';
    s_cached_type    = STARTSKIN_TYPE_COUNT;
    s_cached_dpi     = 0;
}

static BOOL find_skin_file(const WCHAR *skin_name, WCHAR *out_path, DWORD max_len, enum start_skin_type preferred_type)
{
    WCHAR appdata[MAX_PATH];
    const WCHAR *ext1 = L".skin";
    const WCHAR *ext2 = L".skin7";

    if (!skin_name || !*skin_name)
        return FALSE;

    if (preferred_type == STARTSKIN_TYPE_CLASSIC2 || preferred_type == STARTSKIN_TYPE_WIN7)
    {
        ext1 = L".skin7";
        ext2 = L".skin";
    }

    /* Absolute or direct path */
    if (wcschr(skin_name, L'\\') || wcschr(skin_name, L'/') || skin_name[1] == L':')
    {
        if (GetFileAttributesW(skin_name) != INVALID_FILE_ATTRIBUTES)
        {
            wcsncpy(out_path, skin_name, max_len - 1);
            out_path[max_len - 1] = L'\0';
            return TRUE;
        }
    }

    /* 1. %APPDATA%\WineExplorer\StartSkins\<skin_name> */
    if (SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata) == S_OK)
    {
        swprintf(out_path, max_len, L"%ls\\WineExplorer\\StartSkins\\%ls", appdata, skin_name);
        if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
        swprintf(out_path, max_len, L"%ls\\WineExplorer\\StartSkins\\%ls%ls", appdata, skin_name, ext1);
        if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
        swprintf(out_path, max_len, L"%ls\\WineExplorer\\StartSkins\\%ls%ls", appdata, skin_name, ext2);
        if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
    }

    /* 2. C:\usr\local\share\wineexplorer\startskins\<skin_name> */
    swprintf(out_path, max_len, L"C:\\usr\\local\\share\\wineexplorer\\startskins\\%ls", skin_name);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;
    swprintf(out_path, max_len, L"C:\\usr\\local\\share\\wineexplorer\\startskins\\%ls%ls", skin_name, ext1);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;
    swprintf(out_path, max_len, L"C:\\usr\\local\\share\\wineexplorer\\startskins\\%ls%ls", skin_name, ext2);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;

    /* 3. Z:\usr\local\share\wineexplorer\startskins\<skin_name> */
    swprintf(out_path, max_len, L"Z:\\usr\\local\\share\\wineexplorer\\startskins\\%ls", skin_name);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;
    swprintf(out_path, max_len, L"Z:\\usr\\local\\share\\wineexplorer\\startskins\\%ls%ls", skin_name, ext1);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;
    swprintf(out_path, max_len, L"Z:\\usr\\local\\share\\wineexplorer\\startskins\\%ls%ls", skin_name, ext2);
    if (GetFileAttributesW(out_path) != INVALID_FILE_ATTRIBUTES)
        return TRUE;

    return FALSE;
}

struct start_skin *startskin_get_active(enum start_skin_type preferred_type)
{
    HKEY hkey;
    WCHAR skin_val[MAX_PATH] = {0};
    WCHAR var_val[64] = {0};
    WCHAR opts_val[256] = {0};
    WCHAR full_path[MAX_PATH] = {0};
    DWORD type, size;
    int dpi = shell_dpi();
    enum start_skin_type actual_type;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\StartMenu", 0, KEY_READ, &hkey) == ERROR_SUCCESS)
    {
        size = sizeof(skin_val);
        RegQueryValueExW(hkey, L"Skin", NULL, &type, (LPBYTE)skin_val, &size);

        size = sizeof(var_val);
        RegQueryValueExW(hkey, L"SkinVariation", NULL, &type, (LPBYTE)var_val, &size);

        size = sizeof(opts_val);
        RegQueryValueExW(hkey, L"SkinOptions", NULL, &type, (LPBYTE)opts_val, &size);

        RegCloseKey(hkey);
    }

    if (!skin_val[0] || _wcsicmp(skin_val, L"None") == 0)
    {
        startskin_invalidate_active();
        return NULL;
    }

    if (!find_skin_file(skin_val, full_path, MAX_PATH, preferred_type))
    {
        startskin_invalidate_active();
        return NULL;
    }

    {
        const WCHAR *ext = wcsrchr(full_path, L'.');
        BOOL is_skin7 = (ext && _wcsicmp(ext, L".skin7") == 0);

        if (preferred_type == STARTSKIN_TYPE_CLASSIC1)
        {
            if (is_skin7)
            {
                startskin_invalidate_active();
                return NULL;
            }
            actual_type = STARTSKIN_TYPE_CLASSIC1;
        }
        else
        {
            if (!is_skin7)
            {
                startskin_invalidate_active();
                return NULL;
            }
            actual_type = STARTSKIN_TYPE_WIN7;
        }
    }

    /* Check if cache matches */
    if (s_cached_skin &&
        wcscmp(s_cached_name, full_path) == 0 &&
        wcscmp(s_cached_var, var_val) == 0 &&
        wcscmp(s_cached_opts, opts_val) == 0 &&
        s_cached_type == actual_type &&
        s_cached_dpi == dpi)
    {
        return s_cached_skin;
    }

    /* Reload skin */
    startskin_invalidate_active();

    s_cached_skin = startskin_load(full_path, var_val[0] ? var_val : NULL,
                                   opts_val[0] ? opts_val : NULL, actual_type, dpi);
    if (s_cached_skin)
    {
        if (preferred_type == STARTSKIN_TYPE_CLASSIC1 && s_cached_skin->two_columns)
        {
            startskin_invalidate_active();
            return NULL;
        }
        if (preferred_type == STARTSKIN_TYPE_CLASSIC2 && !s_cached_skin->two_columns)
        {
            startskin_invalidate_active();
            return NULL;
        }

        wcsncpy(s_cached_name, full_path, MAX_PATH - 1);
        wcsncpy(s_cached_var, var_val, 63);
        wcsncpy(s_cached_opts, opts_val, 255);
        s_cached_type = actual_type;
        s_cached_dpi = dpi;
    }

    return s_cached_skin;
}

BOOL startskin_get_panel_metrics(struct start_skin *skin,
                                 int *out_w, int *out_user_h,
                                 int *out_left_w, int *out_prog_h,
                                 int *out_places_h, int *out_logoff_h)
{
    int left_w, right_w, dpi;

    if (!skin) return FALSE;
    dpi = skin->dpi;

    left_w = skin->main_bitmap_slices_x[0] + skin->main_bitmap_slices_x[1] + skin->main_bitmap_slices_x[2];
    if (left_w < MulDiv(150, dpi, 96)) left_w = MulDiv(190, dpi, 96);

    right_w = skin->main_bitmap_slices_x[3] + skin->main_bitmap_slices_x[4] + skin->main_bitmap_slices_x[5];
    if (right_w < MulDiv(150, dpi, 96)) right_w = MulDiv(190, dpi, 96);

    if (out_w) *out_w = left_w + right_w;
    if (out_left_w) *out_left_w = left_w;
    if (out_user_h) *out_user_h = (skin->user_image_size > MulDiv(48, dpi, 96)) ? (skin->user_image_size + MulDiv(16, dpi, 96)) : MulDiv(64, dpi, 96);
    if (out_prog_h) *out_prog_h = MulDiv(306, dpi, 96);
    if (out_places_h) *out_places_h = MulDiv(336, dpi, 96);
    if (out_logoff_h) *out_logoff_h = MulDiv(40, dpi, 96);

    return TRUE;
}

void startskin_paint_panel(HDC hdc, struct start_skin *skin,
                           const RECT *zone_user, const RECT *zone_prog,
                           const RECT *zone_more, const RECT *zone_places,
                           const RECT *zone_logoff, int total_w, int total_h)
{
    RECT left_col, right_col;
    HBRUSH br;

    if (!hdc || !skin) return;

    left_col.left   = zone_prog->left;
    left_col.top    = zone_prog->top;
    left_col.right  = zone_prog->right;
    left_col.bottom = zone_more ? zone_more->bottom : zone_prog->bottom;

    right_col = *zone_places;

    /* 1. Main and second column background bitmaps / colors */
    if (skin->main_bitmap.hbmp)
    {
        startskin_draw_bg_slices(hdc, &skin->main_bitmap, &left_col,
                                 skin->main_bitmap_slices_x, skin->main_bitmap_slices_y, 0, TRUE);
        startskin_draw_bg_slices(hdc, &skin->main_bitmap, &right_col,
                                 skin->main_bitmap_slices_x, skin->main_bitmap_slices_y, 1, TRUE);
    }
    else
    {
        br = CreateSolidBrush(skin->main_background);
        FillRect(hdc, &left_col, br);
        DeleteObject(br);

        br = CreateSolidBrush(skin->main2_background);
        FillRect(hdc, &right_col, br);
        DeleteObject(br);
    }

    /* Vertical column separator */
    if (skin->main_separator_v.hbmp)
    {
        RECT sep_rc;
        sep_rc.left   = left_col.right;
        sep_rc.top    = left_col.top;
        sep_rc.right  = left_col.right + (skin->main_separator_width > 0 ? skin->main_separator_width : shell_scale(2));
        sep_rc.bottom = left_col.bottom;
        startskin_draw_slices(hdc, &skin->main_separator_v, &sep_rc, &sep_rc, NULL, TRUE);
    }

    /* 2. User banner header */
    if (zone_user && skin->caption_bitmap.hbmp)
    {
        startskin_draw_slices(hdc, &skin->caption_bitmap, zone_user, zone_user, NULL, TRUE);
    }

    /* 3. Bottom Logoff / Shutdown bar */
    if (zone_logoff && skin->shutdown_bitmap.hbmp)
    {
        startskin_draw_slices(hdc, &skin->shutdown_bitmap, zone_logoff, zone_logoff, NULL, TRUE);
    }
}

void startskin_paint_banner(HDC hdc, struct start_skin *skin,
                            const RECT *rc, const WCHAR *text)
{
    HBRUSH br;
    HFONT font, old_font;
    TEXTMETRICW tm;
    int h = rc->bottom - rc->top;

    if (!hdc || !rc) return;

    if (skin && skin->caption_bitmap.hbmp)
    {
        startskin_draw_slices(hdc, &skin->caption_bitmap, rc, rc, NULL, TRUE);
    }
    else if (skin && skin->main_bitmap.hbmp && skin->main_bitmap_slices_x[1] > 0)
    {
        startskin_draw_bg_slices(hdc, &skin->main_bitmap, rc,
                                 skin->main_bitmap_slices_x, skin->main_bitmap_slices_y, 0, TRUE);
    }
    else if (skin)
    {
        br = CreateSolidBrush(skin->caption_background);
        FillRect(hdc, rc, br);
        DeleteObject(br);
    }

    if (!text || !*text) return;

    /* Draw rotated vertical text */
    if (skin && skin->caption_font)
    {
        font = skin->caption_font;
    }
    else
    {
        LOGFONTW lf;
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = -shell_scale(18);
        lf.lfWeight = FW_BOLD;
        lf.lfEscapement = 900;
        lf.lfOrientation = 900;
        lstrcpyW(lf.lfFaceName, L"Tahoma");
        font = CreateFontIndirectW(&lf);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, skin ? skin->caption_text_color : RGB(255, 255, 255));

    old_font = (HFONT)SelectObject(hdc, font);
    GetTextMetricsW(hdc, &tm);
    TextOutW(hdc, (rc->left + rc->right - tm.tmHeight) / 2, h - shell_scale(8), text, (int)wcslen(text));
    SelectObject(hdc, old_font);

    if (!skin || !skin->caption_font)
        DeleteObject(font);
}
