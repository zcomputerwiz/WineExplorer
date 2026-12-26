/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Streaming multi-encoding phrase matcher for file content search (B349).
 * Supports UTF-8 (with and without BOM), an ANSI code page (single-byte or multi-byte), UTF-16LE (with and without
 * BOM), and UTF-16BE (with BOM). Uses only kernel32 functions so it can be tested standalone.
 * Known limits: in a double-byte code page a case-sensitive phrase can match from the second byte of a character.
 * A character that the code page can write in two ways is found only in the way Windows writes it.
 * A long phrase of one repeated letter is slow in a file full of that letter. */

#include "textmatch.h"

#include <stdlib.h>
#include <string.h>

enum bom_kind
{
    BOM_NONE = 0,
    BOM_UTF8,
    BOM_UTF16LE,
    BOM_UTF16BE
};

#define MAX_FIRST_W 32

struct textmatch
{
    WCHAR *needle;
    WCHAR *needle_up;
    WCHAR *needle_lo;
    BYTE *needle_extra;      /* non-zero if BMP needle[k] has > 2 ordinal case equivalents */
    size_t needle_len;
    BOOL case_sensitive;
    BOOL is_ascii;
    BOOL fast_bytes;         /* TRUE when exact byte search suffices (ASCII-only or case-sensitive) */
    BOOL first_is_pair;      /* TRUE when needle starts with a valid surrogate pair */
    UINT acp;
    UINT max_char_size;
    BYTE lead_bytes[MAX_LEADBYTES];
    BOOL ansi_enabled;
    BOOL ansi_is_single;
    BOOL ansi_same_as_utf8;
    int cp_table[256];       /* single-byte ACP -> WCHAR, or -1 if unassigned */

    /* Pre-encoded byte patterns (used when fast_bytes is TRUE) */
    BYTE *utf8_pat;
    size_t utf8_pat_len;
    BYTE *ansi_pat;
    size_t ansi_pat_len;
    BYTE *utf16le_pat;       /* needle_len * 2 bytes */
    BYTE *utf16be_pat;       /* needle_len * 2 bytes */
    size_t utf16_pat_len;

    /* First-codepoint candidate tables (used when fast_bytes is FALSE) */
    WCHAR first_w[MAX_FIRST_W];
    int first_w_count;
    WCHAR first_pair[2][2];  /* up to 2 surrogate-pair case equivalents */
    int first_pair_count;
    BYTE utf8_first[256];
    BYTE ansi_first[256];
    BYTE utf16le_hi[256];
    BYTE utf16be_hi[256];

    /* Streaming state */
    size_t keep;
    BYTE *carry;             /* capacity: 2 * keep */
    size_t carry_len;
    BOOL bom_decided;
    enum bom_kind bom;
    int body_parity;         /* 0 or 1: offset of carry[0] (or next data byte) mod 2 after BOM */
    BOOL found;
};

static inline BOOL is_ascii_alpha(unsigned int c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static inline BOOL is_high_surr(WCHAR c)
{
    return c >= 0xD800 && c <= 0xDBFF;
}

static inline BOOL is_low_surr(WCHAR c)
{
    return c >= 0xDC00 && c <= 0xDFFF;
}

static size_t encode_utf8_cp(unsigned int cp, BYTE out[4])
{
    if (cp < 0x80)
    {
        out[0] = (BYTE)cp;
        return 1;
    }
    if (cp < 0x800)
    {
        out[0] = (BYTE)(0xC0 | (cp >> 6));
        out[1] = (BYTE)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000)
    {
        if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
        out[0] = (BYTE)(0xE0 | (cp >> 12));
        out[1] = (BYTE)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (BYTE)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF)
    {
        out[0] = (BYTE)(0xF0 | (cp >> 18));
        out[1] = (BYTE)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (BYTE)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (BYTE)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

/* Strict UTF-8 decoder: rejects overlong sequences, UTF-16 surrogates, > U+10FFFF, and truncation. */
static inline size_t decode_utf8(const BYTE *p, size_t avail, unsigned int *cp)
{
    unsigned int b0, b1, b2, b3;

    if (!avail) return 0;
    b0 = p[0];
    if (b0 < 0x80)
    {
        *cp = b0;
        return 1;
    }
    if ((b0 & 0xE0) == 0xC0)
    {
        if (b0 < 0xC2 || avail < 2) return 0;
        b1 = p[1];
        if ((b1 & 0xC0) != 0x80) return 0;
        *cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
        return 2;
    }
    if ((b0 & 0xF0) == 0xE0)
    {
        if (avail < 3) return 0;
        b1 = p[1];
        b2 = p[2];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return 0;
        if (b0 == 0xE0 && b1 < 0xA0) return 0;
        if (b0 == 0xED && b1 >= 0xA0) return 0;
        *cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
        return 3;
    }
    if ((b0 & 0xF8) == 0xF0)
    {
        if (b0 > 0xF4 || avail < 4) return 0;
        b1 = p[1];
        b2 = p[2];
        b3 = p[3];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return 0;
        if (b0 == 0xF0 && b1 < 0x90) return 0;
        if (b0 == 0xF4 && b1 > 0x8F) return 0;
        *cp = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
        return 4;
    }
    return 0;
}

static BOOL is_lead_byte(const TEXTMATCH *tm, BYTE b)
{
    int i;
    for (i = 0; i + 1 < MAX_LEADBYTES && (tm->lead_bytes[i] || tm->lead_bytes[i + 1]); i += 2)
    {
        if (b >= tm->lead_bytes[i] && b <= tm->lead_bytes[i + 1]) return TRUE;
    }
    return FALSE;
}

static inline BOOL match_w(const TEXTMATCH *tm, WCHAR w, size_t k)
{
    if (w == tm->needle[k]) return TRUE;
    if (tm->case_sensitive) return FALSE;
    if (w == tm->needle_up[k] || w == tm->needle_lo[k]) return TRUE;
    if (tm->needle_extra[k])
        return CompareStringOrdinal(&w, 1, &tm->needle[k], 1, TRUE) == CSTR_EQUAL;
    return FALSE;
}

static inline BOOL match_pair(const TEXTMATCH *tm, WCHAR h, WCHAR l, size_t k)
{
    if (h == tm->needle[k] && l == tm->needle[k + 1]) return TRUE;
    if (!tm->case_sensitive)
    {
        WCHAR pair[2] = { h, l };
        return CompareStringOrdinal(pair, 2, &tm->needle[k], 2, TRUE) == CSTR_EQUAL;
    }
    return FALSE;
}

static inline BOOL match_first_w(const TEXTMATCH *tm, WCHAR w)
{
    int i;
    for (i = 0; i < tm->first_w_count; i++)
        if (tm->first_w[i] == w) return TRUE;
    if (tm->needle_extra[0])
        return CompareStringOrdinal(&w, 1, &tm->needle[0], 1, TRUE) == CSTR_EQUAL;
    return FALSE;
}

static void add_first_w(TEXTMATCH *tm, WCHAR w)
{
    int i;
    for (i = 0; i < tm->first_w_count; i++)
        if (tm->first_w[i] == w) return;
    if (tm->first_w_count < MAX_FIRST_W)
        tm->first_w[tm->first_w_count++] = w;
}

static BOOL build_case_tables(TEXTMATCH *tm)
{
    WCHAR *all = NULL, *up = NULL;
    size_t k;
    int c;

    tm->needle_up = malloc(tm->needle_len * sizeof(WCHAR));
    tm->needle_lo = malloc(tm->needle_len * sizeof(WCHAR));
    tm->needle_extra = calloc(tm->needle_len, 1);
    if (!tm->needle_up || !tm->needle_lo || !tm->needle_extra) return FALSE;

    if (tm->case_sensitive || tm->is_ascii)
    {
        for (k = 0; k < tm->needle_len; k++)
            tm->needle_up[k] = tm->needle_lo[k] = tm->needle[k];
        return TRUE;
    }

    /* Map all 65,536 BMP code units once with invariant casing so we can detect multi-way equivalence classes
     * (and populate first_w) without calling CompareStringOrdinal 65,536 times per character. */
    all = malloc(65536 * sizeof(WCHAR));
    up = malloc(65536 * sizeof(WCHAR));
    if (!all || !up) { free(all); free(up); return FALSE; }
    for (c = 0; c < 65536; c++) all[c] = (WCHAR)c;
    if (LCMapStringW(LOCALE_INVARIANT, LCMAP_UPPERCASE, all, 65536, up, 65536) != 65536)
    {
        /* Fallback: direct per-code-unit lookup */
        for (c = 0; c < 65536; c++)
        {
            WCHAR in = (WCHAR)c, out = in;
            if (LCMapStringW(LOCALE_INVARIANT, LCMAP_UPPERCASE, &in, 1, &out, 1) != 1) out = in;
            up[c] = out;
        }
    }

    for (k = 0; k < tm->needle_len; k++)
    {
        WCHAR ch = tm->needle[k], lo = ch, hi = up[ch];
        if (LCMapStringW(LOCALE_INVARIANT, LCMAP_LOWERCASE, &ch, 1, &lo, 1) != 1) lo = ch;
        /* Keep up/lo only when they agree with CompareStringOrdinal(..., TRUE). */
        if (hi != ch && CompareStringOrdinal(&ch, 1, &hi, 1, TRUE) != CSTR_EQUAL) hi = ch;
        if (lo != ch && CompareStringOrdinal(&ch, 1, &lo, 1, TRUE) != CSTR_EQUAL) lo = ch;
        tm->needle_up[k] = hi;
        tm->needle_lo[k] = lo;
    }

    if (tm->first_is_pair)
    {
        WCHAR pair[2] = { tm->needle[0], tm->needle[1] }, alt[2] = {0};
        tm->first_pair[0][0] = pair[0];
        tm->first_pair[0][1] = pair[1];
        tm->first_pair_count = 1;

        if (LCMapStringW(LOCALE_INVARIANT, LCMAP_UPPERCASE, pair, 2, alt, 2) == 2 &&
            (alt[0] != pair[0] || alt[1] != pair[1]) &&
            CompareStringOrdinal(pair, 2, alt, 2, TRUE) == CSTR_EQUAL)
        {
            tm->first_pair[tm->first_pair_count][0] = alt[0];
            tm->first_pair[tm->first_pair_count][1] = alt[1];
            tm->first_pair_count++;
        }
        if (tm->first_pair_count < 2 &&
            LCMapStringW(LOCALE_INVARIANT, LCMAP_LOWERCASE, pair, 2, alt, 2) == 2 &&
            (alt[0] != pair[0] || alt[1] != pair[1]) &&
            CompareStringOrdinal(pair, 2, alt, 2, TRUE) == CSTR_EQUAL)
        {
            tm->first_pair[tm->first_pair_count][0] = alt[0];
            tm->first_pair[tm->first_pair_count][1] = alt[1];
            tm->first_pair_count++;
        }
    }
    else
    {
        /* Find every BMP code unit ordinal-equal to needle[0] so first-letter scanning catches 3-way classes too. */
        WCHAR ch0 = tm->needle[0];
        for (c = 0; c < 65536; c++)
        {
            WCHAR wc = (WCHAR)c;
            if (wc == ch0 || CompareStringOrdinal(&wc, 1, &ch0, 1, TRUE) == CSTR_EQUAL)
            {
                if (tm->first_w_count < MAX_FIRST_W) add_first_w(tm, wc);
                else tm->needle_extra[0] = 1;
            }
        }
    }

    /* Check whether any non-pair BMP position k >= 1 has an equivalent outside {needle[k], needle_up[k], needle_lo[k]}. */
    for (k = 1; k < tm->needle_len; k++)
    {
        WCHAR ch = tm->needle[k], hi = tm->needle_up[k], lo = tm->needle_lo[k];
        WCHAR target_up = up[ch];
        for (c = 0; c < 65536; c++)
        {
            WCHAR wc = (WCHAR)c;
            if (up[c] == target_up && wc != ch && wc != hi && wc != lo &&
                CompareStringOrdinal(&wc, 1, &ch, 1, TRUE) == CSTR_EQUAL)
            {
                tm->needle_extra[k] = 1;
                break;
            }
        }
    }

    free(all);
    free(up);
    return TRUE;
}

static BOOL build_patterns(TEXTMATCH *tm)
{
    size_t i;
    int utf8_len;
    BOOL used_default = FALSE;

    tm->utf16_pat_len = tm->needle_len * 2;
    tm->utf16le_pat = malloc(tm->utf16_pat_len);
    tm->utf16be_pat = malloc(tm->utf16_pat_len);
    if (!tm->utf16le_pat || !tm->utf16be_pat) return FALSE;
    for (i = 0; i < tm->needle_len; i++)
    {
        tm->utf16le_pat[2 * i] = (BYTE)(tm->needle[i] & 0xFF);
        tm->utf16le_pat[2 * i + 1] = (BYTE)(tm->needle[i] >> 8);
        tm->utf16be_pat[2 * i] = (BYTE)(tm->needle[i] >> 8);
        tm->utf16be_pat[2 * i + 1] = (BYTE)(tm->needle[i] & 0xFF);
    }

    utf8_len = WideCharToMultiByte(CP_UTF8, 0, tm->needle, (int)tm->needle_len, NULL, 0, NULL, NULL);
    if (utf8_len > 0)
    {
        tm->utf8_pat = malloc((size_t)utf8_len);
        if (!tm->utf8_pat) return FALSE;
        WideCharToMultiByte(CP_UTF8, 0, tm->needle, (int)tm->needle_len, (char *)tm->utf8_pat, utf8_len, NULL, NULL);
        tm->utf8_pat_len = (size_t)utf8_len;
    }

    if (tm->acp != CP_UTF8)
    {
        CPINFO cpi;
        if (GetCPInfo(tm->acp, &cpi))
        {
            tm->max_char_size = cpi.MaxCharSize ? cpi.MaxCharSize : 1;
            memcpy(tm->lead_bytes, cpi.LeadByte, sizeof(tm->lead_bytes));
            tm->ansi_is_single = (tm->max_char_size == 1);
            if (tm->ansi_is_single)
            {
                int b;
                for (b = 0; b < 256; b++)
                {
                    char ch = (char)b;
                    WCHAR w = 0;
                    if (MultiByteToWideChar(tm->acp, MB_ERR_INVALID_CHARS, &ch, 1, &w, 1) == 1)
                        tm->cp_table[b] = w;
                    else
                        tm->cp_table[b] = -1;
                }
            }
            if (tm->fast_bytes)
            {
                int ansi_len = WideCharToMultiByte(tm->acp, WC_NO_BEST_FIT_CHARS, tm->needle, (int)tm->needle_len,
                                                   NULL, 0, NULL, &used_default);
                if (ansi_len > 0 && !used_default)
                {
                    tm->ansi_pat = malloc((size_t)ansi_len);
                    if (!tm->ansi_pat) return FALSE;
                    used_default = FALSE;
                    WideCharToMultiByte(tm->acp, WC_NO_BEST_FIT_CHARS, tm->needle, (int)tm->needle_len,
                                        (char *)tm->ansi_pat, ansi_len, NULL, &used_default);
                    if (!used_default)
                    {
                        tm->ansi_pat_len = (size_t)ansi_len;
                        tm->ansi_enabled = TRUE;
                        if (tm->ansi_pat_len == tm->utf8_pat_len && tm->utf8_pat &&
                            !memcmp(tm->ansi_pat, tm->utf8_pat, tm->ansi_pat_len))
                            tm->ansi_same_as_utf8 = TRUE;
                    }
                }
            }
            else if (tm->ansi_is_single)
            {
                /* Single-byte code page, non-ASCII case-insensitive: enable only if every WCHAR can be represented. */
                BOOL all_ok = TRUE;
                size_t k;
                for (k = 0; k < tm->needle_len; k++)
                {
                    int b;
                    BOOL found_b = FALSE;
                    if (is_high_surr(tm->needle[k]) && k + 1 < tm->needle_len && is_low_surr(tm->needle[k + 1]))
                    {
                        all_ok = FALSE;
                        break;
                    }
                    for (b = 0; b < 256; b++)
                    {
                        if (tm->cp_table[b] >= 0 && match_w(tm, (WCHAR)tm->cp_table[b], k))
                        {
                            found_b = TRUE;
                            break;
                        }
                    }
                    if (!found_b)
                    {
                        all_ok = FALSE;
                        break;
                    }
                }
                if (all_ok)
                {
                    int b;
                    tm->ansi_enabled = TRUE;
                    for (b = 0; b < 256; b++)
                        if (tm->cp_table[b] >= 0 && match_first_w(tm, (WCHAR)tm->cp_table[b]))
                            tm->ansi_first[b] = 1;
                }
            }
            else
            {
                /* Multi-byte ANSI code page (e.g. DBCS/GB18030), non-ASCII case-insensitive. */
                tm->ansi_enabled = TRUE;
            }
        }
    }
    if (!tm->max_char_size) tm->max_char_size = 1;

    if (!tm->fast_bytes)
    {
        BYTE u8[4];
        int j;
        if (tm->first_is_pair)
        {
            for (j = 0; j < tm->first_pair_count; j++)
            {
                WCHAR h = tm->first_pair[j][0], l = tm->first_pair[j][1];
                unsigned int cp = 0x10000u + (((unsigned int)h - 0xD800u) << 10) + ((unsigned int)l - 0xDC00u);
                if (encode_utf8_cp(cp, u8)) tm->utf8_first[u8[0]] = 1;
                tm->utf16le_hi[h >> 8] = 1;
                tm->utf16be_hi[h >> 8] = 1;
                if (tm->ansi_enabled && !tm->ansi_is_single)
                {
                    BYTE mb[8];
                    BOOL ud = FALSE;
                    int n = WideCharToMultiByte(tm->acp, WC_NO_BEST_FIT_CHARS, tm->first_pair[j], 2,
                                                (char *)mb, sizeof(mb), NULL, &ud);
                    if (n > 0 && !ud) tm->ansi_first[mb[0]] = 1;
                }
            }
        }
        else
        {
            for (j = 0; j < tm->first_w_count; j++)
            {
                WCHAR w = tm->first_w[j];
                if (encode_utf8_cp(w, u8)) tm->utf8_first[u8[0]] = 1;
                tm->utf16le_hi[w >> 8] = 1;
                tm->utf16be_hi[w >> 8] = 1;
                if (tm->ansi_enabled && !tm->ansi_is_single)
                {
                    BYTE mb[8];
                    BOOL ud = FALSE;
                    int n = WideCharToMultiByte(tm->acp, WC_NO_BEST_FIT_CHARS, &w, 1,
                                                (char *)mb, sizeof(mb), NULL, &ud);
                    if (n > 0 && !ud) tm->ansi_first[mb[0]] = 1;
                }
            }
            if (tm->ansi_enabled && !tm->ansi_is_single)
            {
                BOOL any = FALSE;
                for (j = 0; j < 256; j++) if (tm->ansi_first[j]) { any = TRUE; break; }
                if (!any) tm->ansi_enabled = FALSE;
            }
        }
    }

    /* an unpaired surrogate has no UTF-8 or ANSI form (it would become U+FFFD or '?' and find that): UTF-16 only */
    for (i = 0; i < tm->needle_len; i++)
    {
        if (is_high_surr(tm->needle[i]) && i + 1 < tm->needle_len && is_low_surr(tm->needle[i + 1])) i++;
        else if (is_high_surr(tm->needle[i]) || is_low_surr(tm->needle[i])) break;
    }
    if (i < tm->needle_len)
    {
        free(tm->utf8_pat);
        tm->utf8_pat = NULL;
        tm->utf8_pat_len = 0;
        memset(tm->utf8_first, 0, sizeof(tm->utf8_first));
        tm->ansi_enabled = FALSE;
    }

    return TRUE;
}

TEXTMATCH *textmatch_create(const WCHAR *needle, BOOL case_sensitive, UINT acp)
{
    TEXTMATCH *tm;
    size_t len, i, max_utf8, max_ansi, max_utf16;

    if (!needle || !needle[0]) return NULL;
    len = wcslen(needle);

    tm = calloc(1, sizeof(*tm));
    if (!tm) return NULL;
    tm->needle = malloc(len * sizeof(WCHAR));
    if (!tm->needle) { free(tm); return NULL; }
    memcpy(tm->needle, needle, len * sizeof(WCHAR));
    tm->needle_len = len;
    tm->case_sensitive = !!case_sensitive;
    tm->acp = (acp == CP_ACP) ? GetACP() : acp;
    tm->is_ascii = TRUE;
    for (i = 0; i < len; i++)
    {
        if (needle[i] >= 0x80)
        {
            tm->is_ascii = FALSE;
            break;
        }
    }
    tm->fast_bytes = tm->is_ascii || tm->case_sensitive;
    tm->first_is_pair = (len >= 2 && is_high_surr(needle[0]) && is_low_surr(needle[1]));

    if (!build_case_tables(tm) || !build_patterns(tm))
    {
        textmatch_destroy(tm);
        return NULL;
    }

    /* Upper bound on bytes a single match may occupy in any enabled encoding:
     * - UTF-8: every UTF-16 code unit takes at most 3 bytes (surrogate pairs: 2 units -> 4 bytes <= 6).
     * - ANSI: needle_len * max_char_size (1 for SBCS, 2 for DBCS, 4 for GB18030).
     * - UTF-16LE/BE: needle_len * 2 bytes. */
    max_utf8 = len * 3;
    max_ansi = len * (size_t)tm->max_char_size;
    max_utf16 = len * 2;
    tm->keep = max_utf8;
    if (max_ansi > tm->keep) tm->keep = max_ansi;
    if (max_utf16 > tm->keep) tm->keep = max_utf16;
    if (tm->keep < 4) tm->keep = 4;

    tm->carry = malloc(tm->keep * 2);
    if (!tm->carry)
    {
        textmatch_destroy(tm);
        return NULL;
    }
    textmatch_reset(tm);
    return tm;
}

void textmatch_reset(TEXTMATCH *tm)
{
    if (!tm) return;
    tm->carry_len = 0;
    tm->bom_decided = FALSE;
    tm->bom = BOM_NONE;
    tm->body_parity = 0;
    tm->found = FALSE;
}

void textmatch_destroy(TEXTMATCH *tm)
{
    if (!tm) return;
    free(tm->needle);
    free(tm->needle_up);
    free(tm->needle_lo);
    free(tm->needle_extra);
    free(tm->utf8_pat);
    free(tm->ansi_pat);
    free(tm->utf16le_pat);
    free(tm->utf16be_pat);
    free(tm->carry);
    free(tm);
}

/* ---- Scanning helpers ---- */

static BOOL scan_exact_bytes(const BYTE *buf, size_t total_len, size_t limit,
                             const BYTE *pat, size_t pat_len, size_t step, size_t start_off)
{
    size_t max_start, i;
    BYTE p0;

    if (!pat || !pat_len || total_len < pat_len) return FALSE;
    max_start = total_len - pat_len + 1;
    if (limit < max_start) max_start = limit;
    if (start_off >= max_start) return FALSE;

    p0 = pat[0];
    if (step == 1)
    {
        const BYTE *p = buf + start_off;
        const BYTE *end = buf + max_start;
        while (p < end)
        {
            const BYTE *hit = memchr(p, p0, (size_t)(end - p));
            if (!hit) return FALSE;
            if (pat_len == 1 || !memcmp(hit + 1, pat + 1, pat_len - 1)) return TRUE;
            p = hit + 1;
        }
        return FALSE;
    }
    else
    {
        BYTE p1 = pat[1];
        for (i = start_off; i < max_start; i += step)
        {
            if (buf[i] == p0 && buf[i + 1] == p1)
            {
                if (pat_len == 2 || !memcmp(buf + i + 2, pat + 2, pat_len - 2)) return TRUE;
            }
        }
        return FALSE;
    }
}

static BOOL scan_ascii_ci_bytes(const BYTE *buf, size_t total_len, size_t limit,
                                const BYTE *pat, size_t pat_len)
{
    size_t max_start, i, k;
    BYTE p0;

    if (!pat || !pat_len || total_len < pat_len) return FALSE;
    max_start = total_len - pat_len + 1;
    if (limit < max_start) max_start = limit;
    if (!max_start) return FALSE;

    p0 = pat[0];
    if (is_ascii_alpha(p0))
    {
        BYTE lo0 = (BYTE)(p0 | 0x20);
        for (i = 0; i < max_start; i++)
        {
            if ((buf[i] | 0x20) == lo0)
            {
                for (k = 1; k < pat_len; k++)
                {
                    BYTE a = buf[i + k], b = pat[k];
                    if (a != b && (!is_ascii_alpha(b) || (a | 0x20) != (b | 0x20))) break;
                }
                if (k == pat_len) return TRUE;
            }
        }
    }
    else
    {
        const BYTE *p = buf;
        const BYTE *end = buf + max_start;
        while (p < end)
        {
            const BYTE *hit = memchr(p, p0, (size_t)(end - p));
            if (!hit) return FALSE;
            for (k = 1; k < pat_len; k++)
            {
                BYTE a = hit[k], b = pat[k];
                if (a != b && (!is_ascii_alpha(b) || (a | 0x20) != (b | 0x20))) break;
            }
            if (k == pat_len) return TRUE;
            p = hit + 1;
        }
    }
    return FALSE;
}

static BOOL scan_ascii_ci_utf16(const BYTE *buf, size_t total_len, size_t limit,
                                const WCHAR *needle, size_t needle_len,
                                BOOL be, size_t step, size_t start_off)
{
    size_t pat_len = needle_len * 2;
    size_t max_start, i, k;
    int lo_idx = be ? 1 : 0;
    int hi_idx = be ? 0 : 1;
    BYTE p0 = (BYTE)needle[0];

    if (!needle_len || total_len < pat_len) return FALSE;
    max_start = total_len - pat_len + 1;
    if (limit < max_start) max_start = limit;
    if (start_off >= max_start) return FALSE;

    if (is_ascii_alpha(p0))
    {
        BYTE lo0 = (BYTE)(p0 | 0x20);
        for (i = start_off; i < max_start; i += step)
        {
            if (buf[i + hi_idx] == 0 && (buf[i + lo_idx] | 0x20) == lo0)
            {
                for (k = 1; k < needle_len; k++)
                {
                    BYTE ah = buf[i + 2 * k + hi_idx];
                    BYTE al = buf[i + 2 * k + lo_idx];
                    BYTE b = (BYTE)needle[k];
                    if (ah != 0) break;
                    if (al != b && (!is_ascii_alpha(b) || (al | 0x20) != (b | 0x20))) break;
                }
                if (k == needle_len) return TRUE;
            }
        }
    }
    else
    {
        for (i = start_off; i < max_start; i += step)
        {
            if (buf[i + hi_idx] == 0 && buf[i + lo_idx] == p0)
            {
                for (k = 1; k < needle_len; k++)
                {
                    BYTE ah = buf[i + 2 * k + hi_idx];
                    BYTE al = buf[i + 2 * k + lo_idx];
                    BYTE b = (BYTE)needle[k];
                    if (ah != 0) break;
                    if (al != b && (!is_ascii_alpha(b) || (al | 0x20) != (b | 0x20))) break;
                }
                if (k == needle_len) return TRUE;
            }
        }
    }
    return FALSE;
}

static BOOL verify_utf8_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t pos)
{
    size_t k = 0;

    while (k < tm->needle_len)
    {
        unsigned int cp;
        size_t n = decode_utf8(buf + pos, total_len - pos, &cp);
        if (!n) return FALSE;
        if (cp < 0x10000)
        {
            if (!match_w(tm, (WCHAR)cp, k)) return FALSE;
            k += 1;
        }
        else
        {
            WCHAR h, l;
            if (k + 2 > tm->needle_len) return FALSE;
            cp -= 0x10000;
            h = (WCHAR)(0xD800 + (cp >> 10));
            l = (WCHAR)(0xDC00 + (cp & 0x3FF));
            if (!match_pair(tm, h, l, k)) return FALSE;
            k += 2;
        }
        pos += n;
    }
    return TRUE;
}

static BOOL scan_utf8_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t limit)
{
    size_t i;
    for (i = 0; i < limit; i++)
    {
        if (tm->utf8_first[buf[i]] && verify_utf8_ci(tm, buf, total_len, i))
            return TRUE;
    }
    return FALSE;
}

static BOOL scan_ansi_single_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t limit)
{
    size_t max_start, i, k;

    if (total_len < tm->needle_len) return FALSE;
    max_start = total_len - tm->needle_len + 1;
    if (limit < max_start) max_start = limit;
    for (i = 0; i < max_start; i++)
    {
        if (!tm->ansi_first[buf[i]]) continue;
        for (k = 1; k < tm->needle_len; k++)
        {
            int w = tm->cp_table[buf[i + k]];
            if (w < 0 || !match_w(tm, (WCHAR)w, k)) break;
        }
        if (k == tm->needle_len) return TRUE;
    }
    return FALSE;
}

static BOOL verify_ansi_mb_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t pos)
{
    size_t k = 0;

    while (k < tm->needle_len)
    {
        size_t avail = total_len - pos;
        size_t mb_len = 1;
        WCHAR w[2];
        int got;

        if (!avail) return FALSE;
        if (is_lead_byte(tm, buf[pos]))
        {
            mb_len = 2;
            /* GB18030 (CP 54936) can use 4-byte sequences starting with lead + 0x30..0x39 */
            if (tm->max_char_size >= 4 && avail >= 4 && buf[pos + 1] >= 0x30 && buf[pos + 1] <= 0x39)
                mb_len = 4;
            if (avail < mb_len) return FALSE;
        }
        got = MultiByteToWideChar(tm->acp, MB_ERR_INVALID_CHARS, (const char *)(buf + pos), (int)mb_len, w, 2);
        if (got == 1)
        {
            if (!match_w(tm, w[0], k)) return FALSE;
            k += 1;
        }
        else if (got == 2)
        {
            if (k + 2 > tm->needle_len || !match_pair(tm, w[0], w[1], k)) return FALSE;
            k += 2;
        }
        else
        {
            return FALSE;
        }
        pos += mb_len;
    }
    return TRUE;
}

static BOOL scan_ansi_mb_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t limit)
{
    size_t i;
    for (i = 0; i < limit; i++)
    {
        if (tm->ansi_first[buf[i]] && verify_ansi_mb_ci(tm, buf, total_len, i))
            return TRUE;
    }
    return FALSE;
}

static BOOL verify_utf16_ci(const TEXTMATCH *tm, const BYTE *buf, size_t pos, BOOL be)
{
    size_t k = 0;
    while (k < tm->needle_len)
    {
        BYTE b0 = buf[pos + 2 * k];
        BYTE b1 = buf[pos + 2 * k + 1];
        WCHAR w = be ? (WCHAR)((b0 << 8) | b1) : (WCHAR)(b0 | (b1 << 8));
        if (k + 1 < tm->needle_len && is_high_surr(w))
        {
            BYTE c0 = buf[pos + 2 * k + 2];
            BYTE c1 = buf[pos + 2 * k + 3];
            WCHAR w2 = be ? (WCHAR)((c0 << 8) | c1) : (WCHAR)(c0 | (c1 << 8));
            if (is_low_surr(w2))
            {
                if (!match_pair(tm, w, w2, k)) return FALSE;
                k += 2;
                continue;
            }
        }
        if (!match_w(tm, w, k)) return FALSE;
        k += 1;
    }
    return TRUE;
}

static BOOL scan_utf16_ci(const TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t limit,
                          BOOL be, size_t step, size_t start_off)
{
    const BYTE *hi_map = be ? tm->utf16be_hi : tm->utf16le_hi;
    int hi_idx = be ? 0 : 1;
    size_t pat_len = tm->needle_len * 2;
    size_t max_start, i;

    if (total_len < pat_len) return FALSE;
    max_start = total_len - pat_len + 1;
    if (limit < max_start) max_start = limit;
    for (i = start_off; i < max_start; i += step)
    {
        if (hi_map[buf[i + hi_idx]] && verify_utf16_ci(tm, buf, i, be))
            return TRUE;
    }
    return FALSE;
}

static BOOL scan_range(TEXTMATCH *tm, const BYTE *buf, size_t total_len, size_t limit, int parity)
{
    size_t start_off = parity ? 1 : 0;

    if (tm->found || !limit || !total_len) return tm->found;

    if (tm->bom == BOM_UTF16LE)
    {
        if (tm->case_sensitive)
            tm->found = scan_exact_bytes(buf, total_len, limit, tm->utf16le_pat, tm->utf16_pat_len, 2, start_off);
        else if (tm->is_ascii)
            tm->found = scan_ascii_ci_utf16(buf, total_len, limit, tm->needle, tm->needle_len, FALSE, 2, start_off);
        else
            tm->found = scan_utf16_ci(tm, buf, total_len, limit, FALSE, 2, start_off);
        return tm->found;
    }

    if (tm->bom == BOM_UTF16BE)
    {
        if (tm->case_sensitive)
            tm->found = scan_exact_bytes(buf, total_len, limit, tm->utf16be_pat, tm->utf16_pat_len, 2, start_off);
        else if (tm->is_ascii)
            tm->found = scan_ascii_ci_utf16(buf, total_len, limit, tm->needle, tm->needle_len, TRUE, 2, start_off);
        else
            tm->found = scan_utf16_ci(tm, buf, total_len, limit, TRUE, 2, start_off);
        return tm->found;
    }

    if (tm->bom == BOM_UTF8)
    {
        if (tm->case_sensitive)
            tm->found = scan_exact_bytes(buf, total_len, limit, tm->utf8_pat, tm->utf8_pat_len, 1, 0);
        else if (tm->is_ascii)
            tm->found = scan_ascii_ci_bytes(buf, total_len, limit, tm->utf8_pat, tm->utf8_pat_len);
        else
            tm->found = scan_utf8_ci(tm, buf, total_len, limit);
        return tm->found;
    }

    /* BOM_NONE: check UTF-8, ANSI (when distinct and representable), and UTF-16LE (at any byte offset). */
    if (tm->case_sensitive)
    {
        if (scan_exact_bytes(buf, total_len, limit, tm->utf8_pat, tm->utf8_pat_len, 1, 0))
            return tm->found = TRUE;
        if (tm->ansi_enabled && !tm->ansi_same_as_utf8 &&
            scan_exact_bytes(buf, total_len, limit, tm->ansi_pat, tm->ansi_pat_len, 1, 0))
            return tm->found = TRUE;
        if (scan_exact_bytes(buf, total_len, limit, tm->utf16le_pat, tm->utf16_pat_len, 1, 0))
            return tm->found = TRUE;
    }
    else if (tm->is_ascii)
    {
        if (scan_ascii_ci_bytes(buf, total_len, limit, tm->utf8_pat, tm->utf8_pat_len))
            return tm->found = TRUE;
        if (scan_ascii_ci_utf16(buf, total_len, limit, tm->needle, tm->needle_len, FALSE, 1, 0))
            return tm->found = TRUE;
    }
    else
    {
        if (scan_utf8_ci(tm, buf, total_len, limit))
            return tm->found = TRUE;
        if (tm->ansi_enabled)
        {
            if (tm->ansi_is_single ? scan_ansi_single_ci(tm, buf, total_len, limit)
                                   : scan_ansi_mb_ci(tm, buf, total_len, limit))
                return tm->found = TRUE;
        }
        if (scan_utf16_ci(tm, buf, total_len, limit, FALSE, 1, 0))
            return tm->found = TRUE;
    }
    return FALSE;
}

static void decide_bom(TEXTMATCH *tm)
{
    size_t skip = 0;

    tm->bom = BOM_NONE;
    if (tm->carry_len >= 3 && tm->carry[0] == 0xEF && tm->carry[1] == 0xBB && tm->carry[2] == 0xBF)
    {
        tm->bom = BOM_UTF8;
        skip = 3;
    }
    else if (tm->carry_len >= 2 && tm->carry[0] == 0xFF && tm->carry[1] == 0xFE)
    {
        tm->bom = BOM_UTF16LE;
        skip = 2;
    }
    else if (tm->carry_len >= 2 && tm->carry[0] == 0xFE && tm->carry[1] == 0xFF)
    {
        tm->bom = BOM_UTF16BE;
        skip = 2;
    }
    if (skip)
    {
        tm->carry_len -= skip;
        if (tm->carry_len) memmove(tm->carry, tm->carry + skip, tm->carry_len);
    }
    tm->body_parity = 0;
    tm->bom_decided = TRUE;
}

BOOL textmatch_feed(TEXTMATCH *tm, const BYTE *data, size_t len)
{
    if (!tm || tm->found) return tm ? tm->found : FALSE;
    if (!data || !len) return FALSE;

    if (!tm->bom_decided)
    {
        size_t need = 3 - tm->carry_len;
        size_t take = len < need ? len : need;
        memcpy(tm->carry + tm->carry_len, data, take);
        tm->carry_len += take;
        data += take;
        len -= take;
        if (tm->carry_len < 3) return FALSE;
        decide_bom(tm);
        if (!len) return FALSE;
    }

    if (len < tm->keep)
    {
        size_t total = tm->carry_len + len;
        memcpy(tm->carry + tm->carry_len, data, len);
        if (total <= tm->keep)
        {
            tm->carry_len = total;
            return FALSE;
        }
        {
            size_t limit = total - tm->keep;
            if (scan_range(tm, tm->carry, total, limit, tm->body_parity)) return TRUE;
            tm->body_parity ^= (int)(limit & 1);
            memmove(tm->carry, tm->carry + limit, tm->keep);
            tm->carry_len = tm->keep;
        }
        return FALSE;
    }

    if (tm->carry_len)
    {
        memcpy(tm->carry + tm->carry_len, data, tm->keep);
        if (scan_range(tm, tm->carry, tm->carry_len + tm->keep, tm->carry_len, tm->body_parity))
            return TRUE;
        tm->body_parity ^= (int)(tm->carry_len & 1);
    }

    {
        size_t limit = len - tm->keep;
        if (limit && scan_range(tm, data, len, limit, tm->body_parity)) return TRUE;
        tm->body_parity ^= (int)(limit & 1);
        memcpy(tm->carry, data + limit, tm->keep);
        tm->carry_len = tm->keep;
    }
    return FALSE;
}

BOOL textmatch_finish(TEXTMATCH *tm)
{
    if (!tm) return FALSE;
    if (tm->found) return TRUE;
    if (!tm->bom_decided) decide_bom(tm);
    if (tm->carry_len)
    {
        scan_range(tm, tm->carry, tm->carry_len, tm->carry_len, tm->body_parity);
        tm->carry_len = 0;
    }
    return tm->found;
}
