/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* textmatch-test.c: standalone tests and 200 MB ASCII benchmark for src/dlls/wexsearch/textmatch.c (B349). */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <windows.h>

#include "textmatch.h"

#define BENCH_CHUNK (1024 * 1024)
#define BENCH_CHUNKS 200

/* ---- Non-ASCII test words (pure ASCII WCHAR arrays, never raw non-ASCII bytes) ---- */

static const WCHAR W_LODZ_CAP[]     = { 0x0141, 0x00F3, 'd', 0x017A, 0 };          /* Lodz with Polish letters */
static const WCHAR W_LODZ_LOW[]     = { 0x0142, 0x00F3, 'd', 0x017A, 0 };          /* lowercase */
static const WCHAR W_MULLER_CAP[]   = { 'M', 0x00FC, 'l', 'l', 'e', 'r', 0 };      /* Muller with u umlaut */
static const WCHAR W_MULLER_LOW[]   = { 'm', 0x00FC, 'l', 'l', 'e', 'r', 0 };
static const WCHAR W_MULLER_UP[]    = { 'M', 0x00DC, 'L', 'L', 'E', 'R', 0 };
static const WCHAR W_ECOLE_UP[]     = { 0x00C9, 'C', 'O', 'L', 'E', 0 };           /* ECOLE with E acute */
static const WCHAR W_ECOLE_LOW[]    = { 0x00E9, 'c', 'o', 'l', 'e', 0 };
static const WCHAR W_CYRILLIC_UP[]  = { 0x041F, 0x0440, 0x0438, 0x0432, 0x0435, 0x0442, 0 };
static const WCHAR W_CYRILLIC_LOW[] = { 0x043F, 0x0440, 0x0438, 0x0432, 0x0435, 0x0442, 0 };
static const WCHAR W_ARABIC[]       = { 0x0645, 0x0631, 0x062D, 0x0628, 0x0627, 0 };
static const WCHAR W_CHINESE[]      = { 0x4E2D, 0x6587, 0 };
static const WCHAR W_EMOJI[]        = { 0xD83D, 0xDE00, 0 };                       /* surrogate pair */
static const WCHAR W_ASCII_CAP[]    = { 'S', 'e', 'a', 'r', 'c', 'h', 0 };
static const WCHAR W_ASCII_LOW[]    = { 's', 'e', 'a', 'r', 'c', 'h', 0 };
static const WCHAR W_MIX_EMOJI[]    = { 'A', 0xD83D, 0xDE00, 'z', 0 };
static const WCHAR W_MIX_EMOJI_LO[] = { 'a', 0xD83D, 0xDE00, 'Z', 0 };
static const WCHAR W_ABSENT[]       = { 'X', 'Q', 'Z', 'J', 'K', '9', '9', 0 };

enum enc_kind
{
    ENC_UTF8 = 0,
    ENC_UTF8_BOM,
    ENC_UTF16LE,
    ENC_UTF16LE_BOM,
    ENC_UTF16BE_BOM,
    ENC_CP1252
};

static const char *enc_name(enum enc_kind e)
{
    switch (e)
    {
    case ENC_UTF8:        return "utf8";
    case ENC_UTF8_BOM:    return "utf8-bom";
    case ENC_UTF16LE:     return "utf16le";
    case ENC_UTF16LE_BOM: return "utf16le-bom";
    case ENC_UTF16BE_BOM: return "utf16be-bom";
    case ENC_CP1252:      return "cp1252";
    }
    return "?";
}

struct word_case
{
    const char *name;
    const WCHAR *needle;
    const WCHAR *hay_same;
    const WCHAR *hay_alt;
    BOOL same_differs_from_alt;
    BOOL has_cp1252;
};

static const struct word_case WORDS[] =
{
    { "lodz",     W_LODZ_CAP,    W_LODZ_CAP,    W_LODZ_LOW,     TRUE,  FALSE },
    { "muller",   W_MULLER_CAP,  W_MULLER_CAP,  W_MULLER_UP,    TRUE,  TRUE  },
    { "muller-l", W_MULLER_CAP,  W_MULLER_CAP,  W_MULLER_LOW,   TRUE,  TRUE  },
    { "ecole",    W_ECOLE_UP,    W_ECOLE_UP,    W_ECOLE_LOW,    TRUE,  TRUE  },
    { "cyrillic", W_CYRILLIC_UP, W_CYRILLIC_UP, W_CYRILLIC_LOW, TRUE,  FALSE },
    { "arabic",   W_ARABIC,      W_ARABIC,      W_ARABIC,       FALSE, FALSE },
    { "chinese",  W_CHINESE,     W_CHINESE,     W_CHINESE,      FALSE, FALSE },
    { "emoji",    W_EMOJI,       W_EMOJI,       W_EMOJI,        FALSE, FALSE },
    { "mixemoji", W_MIX_EMOJI,   W_MIX_EMOJI,   W_MIX_EMOJI_LO, TRUE,  FALSE },
    { "ascii",    W_ASCII_CAP,   W_ASCII_CAP,   W_ASCII_LOW,    TRUE,  TRUE  },
};

/* ---- Encoding helpers for building test buffers ---- */

static size_t encode_word(const WCHAR *w, enum enc_kind enc, BYTE *out, size_t cap, BOOL *ok)
{
    size_t wlen = wcslen(w), i;
    *ok = TRUE;
    switch (enc)
    {
    case ENC_UTF8:
    case ENC_UTF8_BOM:
    {
        int n = WideCharToMultiByte(CP_UTF8, 0, w, (int)wlen, (char *)out, (int)cap, NULL, NULL);
        if (n <= 0) { *ok = FALSE; return 0; }
        return (size_t)n;
    }
    case ENC_CP1252:
    {
        BOOL used_def = FALSE;
        int n = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, w, (int)wlen, (char *)out, (int)cap, NULL, &used_def);
        if (n <= 0 || used_def) { *ok = FALSE; return 0; }
        return (size_t)n;
    }
    case ENC_UTF16LE:
    case ENC_UTF16LE_BOM:
        if (wlen * 2 > cap) { *ok = FALSE; return 0; }
        for (i = 0; i < wlen; i++)
        {
            out[2 * i] = (BYTE)(w[i] & 0xFF);
            out[2 * i + 1] = (BYTE)(w[i] >> 8);
        }
        return wlen * 2;
    case ENC_UTF16BE_BOM:
        if (wlen * 2 > cap) { *ok = FALSE; return 0; }
        for (i = 0; i < wlen; i++)
        {
            out[2 * i] = (BYTE)(w[i] >> 8);
            out[2 * i + 1] = (BYTE)(w[i] & 0xFF);
        }
        return wlen * 2;
    }
    *ok = FALSE;
    return 0;
}

static size_t write_bom(enum enc_kind enc, BYTE *out)
{
    if (enc == ENC_UTF8_BOM)    { out[0] = 0xEF; out[1] = 0xBB; out[2] = 0xBF; return 3; }
    if (enc == ENC_UTF16LE_BOM) { out[0] = 0xFF; out[1] = 0xFE; return 2; }
    if (enc == ENC_UTF16BE_BOM) { out[0] = 0xFE; out[1] = 0xFF; return 2; }
    return 0;
}

/* ---- Slow, obviously-right reference implementation ---- */

static size_t ref_decode_utf8_one(const BYTE *p, size_t avail, unsigned int *cp)
{
    if (!avail) return 0;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if ((p[0] & 0xE0) == 0xC0 && p[0] >= 0xC2 && avail >= 2 && (p[1] & 0xC0) == 0x80)
    {
        *cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && avail >= 3 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        !(p[0] == 0xE0 && p[1] < 0xA0) && !(p[0] == 0xED && p[1] >= 0xA0))
    {
        *cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[0] <= 0xF4 && avail >= 4 &&
        (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80 &&
        !(p[0] == 0xF0 && p[1] < 0x90) && !(p[0] == 0xF4 && p[1] > 0x8F))
    {
        *cp = ((p[0] & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    return 0;
}

static BOOL ref_eq_utf16(const WCHAR *a, const WCHAR *b, size_t n, BOOL cs)
{
    if (cs) return memcmp(a, b, n * sizeof(WCHAR)) == 0;
    return CompareStringOrdinal(a, (int)n, b, (int)n, TRUE) == CSTR_EQUAL;
}

static BOOL ref_match_utf8_at(const BYTE *buf, size_t len, size_t pos, const WCHAR *needle, size_t nlen, BOOL cs)
{
    WCHAR decoded[512];
    size_t dlen = 0;

    while (dlen < nlen)
    {
        unsigned int cp;
        size_t n = ref_decode_utf8_one(buf + pos, len - pos, &cp);
        if (!n) return FALSE;
        if (cp < 0x10000) decoded[dlen++] = (WCHAR)cp;
        else
        {
            if (dlen + 2 > nlen) return FALSE;
            cp -= 0x10000;
            decoded[dlen++] = (WCHAR)(0xD800 + (cp >> 10));
            decoded[dlen++] = (WCHAR)(0xDC00 + (cp & 0x3FF));
        }
        pos += n;
    }
    return ref_eq_utf16(decoded, needle, nlen, cs);
}

static BOOL ref_match_cp_at(const BYTE *buf, size_t len, size_t pos, UINT cp, const WCHAR *needle, size_t nlen, BOOL cs)
{
    WCHAR decoded[512];
    size_t i;

    if (pos + nlen > len) return FALSE;
    for (i = 0; i < nlen; i++)
    {
        char ch = (char)buf[pos + i];
        if (MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, &ch, 1, &decoded[i], 1) != 1) return FALSE;
    }
    return ref_eq_utf16(decoded, needle, nlen, cs);
}

static BOOL ref_match_utf16_at(const BYTE *buf, size_t len, size_t pos, BOOL be, const WCHAR *needle, size_t nlen, BOOL cs)
{
    WCHAR decoded[512];
    size_t i;

    if (pos + nlen * 2 > len) return FALSE;
    for (i = 0; i < nlen; i++)
    {
        BYTE b0 = buf[pos + 2 * i], b1 = buf[pos + 2 * i + 1];
        decoded[i] = be ? (WCHAR)((b0 << 8) | b1) : (WCHAR)(b0 | (b1 << 8));
    }
    return ref_eq_utf16(decoded, needle, nlen, cs);
}

static BOOL ref_contains(const BYTE *buf, size_t len, const WCHAR *needle, BOOL cs, UINT acp)
{
    size_t nlen = wcslen(needle), i;
    int bom = 0; /* 0=none, 1=utf8, 2=utf16le, 3=utf16be */
    const BYTE *body = buf;
    size_t blen = len;

    if (len >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF)
    {
        bom = 1; body = buf + 3; blen = len - 3;
    }
    else if (len >= 2 && buf[0] == 0xFF && buf[1] == 0xFE)
    {
        bom = 2; body = buf + 2; blen = len - 2;
    }
    else if (len >= 2 && buf[0] == 0xFE && buf[1] == 0xFF)
    {
        bom = 3; body = buf + 2; blen = len - 2;
    }

    if (bom == 1)
    {
        for (i = 0; i < blen; i++)
            if (ref_match_utf8_at(body, blen, i, needle, nlen, cs)) return TRUE;
        return FALSE;
    }
    if (bom == 2 || bom == 3)
    {
        for (i = 0; i + nlen * 2 <= blen; i += 2)
            if (ref_match_utf16_at(body, blen, i, bom == 3, needle, nlen, cs)) return TRUE;
        return FALSE;
    }
    for (i = 0; i < blen; i++)
    {
        if (ref_match_utf8_at(body, blen, i, needle, nlen, cs)) return TRUE;
        if (ref_match_cp_at(body, blen, i, acp, needle, nlen, cs)) return TRUE;
        if (ref_match_utf16_at(body, blen, i, FALSE, needle, nlen, cs)) return TRUE;
    }
    return FALSE;
}

static BOOL run_streamed(TEXTMATCH *tm, const BYTE *buf, size_t len, size_t chunk)
{
    size_t pos = 0;
    BOOL found = FALSE;

    textmatch_reset(tm);
    while (pos < len && !found)
    {
        size_t take = len - pos;
        if (take > chunk) take = chunk;
        found = textmatch_feed(tm, buf + pos, take);
        pos += take;
    }
    if (!found) found = textmatch_finish(tm);
    return found;
}

/* ---- Old algorithm from search_engine.c (for 200 MB speed comparison) ---- */

static BOOL old_bytes_equal(const char *a, const char *b, int len, BOOL case_sensitive)
{
    int i;
    if (case_sensitive) return !memcmp(a, b, len);
    for (i = 0; i < len; i++)
        if (a[i] != b[i] && tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return FALSE;
    return TRUE;
}

static BOOL old_wide_equal(const WCHAR *a, const BYTE *b, int len, BOOL case_sensitive)
{
    int i;
    for (i = 0; i < len; i++)
    {
        WCHAR ch = b[2 * i] | (b[2 * i + 1] << 8);
        if (ch != a[i] && (case_sensitive || towlower(ch) != towlower(a[i]))) return FALSE;
    }
    return TRUE;
}

static BOOL old_buffer_contains(const char *text_a, int len_a, const WCHAR *text_w, int len_w,
                                BOOL cs, const BYTE *buf, DWORD len)
{
    DWORD i;
    if (len_a)
        for (i = 0; i + len_a <= len; i++)
            if (old_bytes_equal((const char *)buf + i, text_a, len_a, cs)) return TRUE;
    if (len_w)
        for (i = 0; i + 2 * len_w <= len; i++)
            if (old_wide_equal(text_w, buf + i, len_w, cs)) return TRUE;
    return FALSE;
}

/* ---- Test runner ---- */

static int g_pass = 0, g_fail = 0;

static void check(BOOL ok, const char *label)
{
    if (ok) g_pass++;
    else { g_fail++; printf("FAIL: %s\n", label); }
}

static void test_word_matrix(void)
{
    static const size_t chunks[] = { 1, 7, 37, 64, 1024 };
    BYTE buf[512], wbuf[128];
    size_t wi, ei, csi, ci, alt, off;
    char msg[256];

    for (wi = 0; wi < ARRAYSIZE(WORDS); wi++)
    {
        const struct word_case *wc = &WORDS[wi];
        for (csi = 0; csi < 2; csi++)
        {
            BOOL cs = (csi == 1);
            TEXTMATCH *tm = textmatch_create(wc->needle, cs, 1252);
            check(tm != NULL, "textmatch_create returned non-NULL");
            if (!tm) continue;

            for (ei = 0; ei < 6; ei++)
            {
                enum enc_kind enc = (enum enc_kind)ei;
                if (enc == ENC_CP1252 && !wc->has_cp1252) continue;

                for (alt = 0; alt < 2; alt++)
                {
                    const WCHAR *hay = alt ? wc->hay_alt : wc->hay_same;
                    BOOL expect = (!alt || !cs || !wc->same_differs_from_alt);
                    BOOL enc_ok = FALSE;
                    size_t wlen = encode_word(hay, enc, wbuf, sizeof(wbuf), &enc_ok);
                    size_t bom_len, pad_ch_len = (enc == ENC_UTF16LE || enc == ENC_UTF16LE_BOM || enc == ENC_UTF16BE_BOM) ? 2 : 1;

                    if (!enc_ok)
                    {
                        snprintf(msg, sizeof(msg), "encode %s in %s", wc->name, enc_name(enc));
                        check(FALSE, msg);
                        continue;
                    }

                    /* Place phrase at every offset around a chunk border (around byte 64) */
                    for (off = 48; off <= 80; off += pad_ch_len)
                    {
                        size_t total, j;
                        bom_len = write_bom(enc, buf);
                        total = bom_len;
                        for (j = 0; j < off; j += pad_ch_len)
                        {
                            if (enc == ENC_UTF16BE_BOM) { buf[total++] = 0; buf[total++] = '.'; }
                            else if (enc == ENC_UTF16LE || enc == ENC_UTF16LE_BOM) { buf[total++] = '.'; buf[total++] = 0; }
                            else buf[total++] = '.';
                        }
                        memcpy(buf + total, wbuf, wlen);
                        total += wlen;
                        for (j = 0; j < 20; j += pad_ch_len)
                        {
                            if (enc == ENC_UTF16BE_BOM) { buf[total++] = 0; buf[total++] = '.'; }
                            else if (enc == ENC_UTF16LE || enc == ENC_UTF16LE_BOM) { buf[total++] = '.'; buf[total++] = 0; }
                            else buf[total++] = '.';
                        }

                        {
                            BOOL ref = ref_contains(buf, total, wc->needle, cs, 1252);
                            if (ref != expect)
                            {
                                snprintf(msg, sizeof(msg), "ref mismatch %s %s cs=%d alt=%d off=%u: ref=%d exp=%d",
                                         wc->name, enc_name(enc), (int)cs, (int)alt, (unsigned)off, (int)ref, (int)expect);
                                check(FALSE, msg);
                            }
                            for (ci = 0; ci < ARRAYSIZE(chunks); ci++)
                            {
                                BOOL got = run_streamed(tm, buf, total, chunks[ci]);
                                if (got != expect || got != ref)
                                {
                                    snprintf(msg, sizeof(msg), "%s %s cs=%d alt=%d off=%u chunk=%u: got=%d ref=%d exp=%d",
                                             wc->name, enc_name(enc), (int)cs, (int)alt, (unsigned)off,
                                             (unsigned)chunks[ci], (int)got, (int)ref, (int)expect);
                                    check(FALSE, msg);
                                }
                                else g_pass++;
                            }
                        }
                    }

                    /* Absent phrase test */
                    {
                        BYTE abuf[256];
                        size_t alen = write_bom(enc, abuf);
                        BOOL dummy = FALSE;
                        size_t aw = encode_word(W_ABSENT, enc, abuf + alen, sizeof(abuf) - alen, &dummy);
                        alen += aw;
                        for (ci = 0; ci < ARRAYSIZE(chunks); ci++)
                        {
                            BOOL got = run_streamed(tm, abuf, alen, chunks[ci]);
                            BOOL ref = ref_contains(abuf, alen, wc->needle, cs, 1252);
                            if (got || ref)
                            {
                                snprintf(msg, sizeof(msg), "absent %s %s cs=%d chunk=%u",
                                         wc->name, enc_name(enc), (int)cs, (unsigned)chunks[ci]);
                                check(FALSE, msg);
                            }
                            else g_pass++;
                        }
                    }
                }
            }
            textmatch_destroy(tm);
        }
    }
    printf("PASS word matrix (all encodings, case modes, chunk sizes, borders)\n");
}

static void test_edge_cases(void)
{
    static const BYTE bom_u8[3]    = { 0xEF, 0xBB, 0xBF };
    static const BYTE bom_u16le[2] = { 0xFF, 0xFE };
    static const BYTE bom_u16be[2] = { 0xFE, 0xFF };
    static const BYTE part_u8[2]   = { 0xEF, 0xBB };
    static const BYTE one_ff[1]    = { 0xFF };
    static const BYTE trunc_u8_2[] = { 'a', 0xC3 };
    static const BYTE trunc_u8_3[] = { 'a', 0xE4, 0xB8 };
    static const BYTE trunc_u8_4[] = { 'a', 0xF0, 0x9F, 0x98 };
    static const BYTE trunc_u16[]  = { 0x3D, 0xD8 };
    static const BYTE bad_u8[]     = { 0xC0, 0xAF, 0xED, 0xA0, 0x80, 0x80, 0xFF, 0xC5, 0x81, 0xC3, 0xB3, 'd', 0xC5, 0xBA };
    static const BYTE bad_cp1252[] = { 0x81, 0x8D, 0x8F, 0x90, 0x9D, 'M', 0xFC, 'l', 'l', 'e', 'r', 0x81 };
    static const BYTE lodz_ascii[] = { 'L', 'o', 'd', 'z' };
    static const BYTE lodz_q[]     = { '?', 0xF3, 'd', '?' };
    BYTE be_nobom[64];
    size_t n;
    BOOL ok;
    TEXTMATCH *tm;

    /* Empty file */
    tm = textmatch_create(W_ASCII_CAP, FALSE, 1252);
    check(!run_streamed(tm, NULL, 0, 16), "empty file returns FALSE");
    check(!run_streamed(tm, bom_u8, 3, 1), "UTF-8 BOM only returns FALSE");
    check(!run_streamed(tm, bom_u16le, 2, 1), "UTF-16LE BOM only returns FALSE");
    check(!run_streamed(tm, bom_u16be, 2, 1), "UTF-16BE BOM only returns FALSE");
    check(!run_streamed(tm, part_u8, 2, 1), "partial UTF-8 BOM returns FALSE");
    check(!run_streamed(tm, one_ff, 1, 1), "1-byte 0xFF returns FALSE");
    textmatch_destroy(tm);

    /* File ending inside a multi-byte character */
    tm = textmatch_create(W_CHINESE, FALSE, 1252);
    check(!run_streamed(tm, trunc_u8_2, sizeof(trunc_u8_2), 1), "truncated 2-byte UTF-8");
    check(!run_streamed(tm, trunc_u8_3, sizeof(trunc_u8_3), 1), "truncated 3-byte UTF-8");
    check(!run_streamed(tm, trunc_u8_4, sizeof(trunc_u8_4), 1), "truncated 4-byte UTF-8");
    textmatch_destroy(tm);

    tm = textmatch_create(W_EMOJI, FALSE, 1252);
    check(!run_streamed(tm, trunc_u8_4, sizeof(trunc_u8_4), 1), "truncated emoji UTF-8");
    check(!run_streamed(tm, trunc_u16, sizeof(trunc_u16), 1), "truncated surrogate pair UTF-16LE");
    textmatch_destroy(tm);

    /* Invalid UTF-8 bytes immediately before valid Lodz */
    tm = textmatch_create(W_LODZ_LOW, FALSE, 1252);
    check(run_streamed(tm, bad_u8, sizeof(bad_u8), 5), "valid Lodz after invalid UTF-8");
    check(!run_streamed(tm, lodz_ascii, sizeof(lodz_ascii), 2), "Lodz does not match ASCII Lodz");
    check(!run_streamed(tm, lodz_q, sizeof(lodz_q), 2), "Lodz does not match ?od? in CP1252");
    textmatch_destroy(tm);

    /* Unassigned CP1252 bytes around valid Muller */
    tm = textmatch_create(W_MULLER_UP, FALSE, 1252);
    check(run_streamed(tm, bad_cp1252, sizeof(bad_cp1252), 3), "valid Muller between unassigned CP1252 bytes");
    textmatch_destroy(tm);

    /* UTF-16BE WITHOUT BOM must not match */
    n = encode_word(W_MULLER_CAP, ENC_UTF16BE_BOM, be_nobom, sizeof(be_nobom), &ok);
    tm = textmatch_create(W_MULLER_CAP, FALSE, 1252);
    check(ok && !run_streamed(tm, be_nobom, n, 4), "UTF-16BE without BOM does not match");
    textmatch_destroy(tm);

    /* UTF-16LE WITHOUT BOM at odd byte offset */
    {
        BYTE odd[64];
        odd[0] = 'X';
        n = encode_word(W_MULLER_CAP, ENC_UTF16LE, odd + 1, sizeof(odd) - 1, &ok);
        tm = textmatch_create(W_MULLER_UP, FALSE, 1252);
        check(ok && run_streamed(tm, odd, n + 1, 5), "UTF-16LE without BOM at odd offset");
        textmatch_destroy(tm);
    }

    /* A phrase with an unpaired surrogate: no UTF-8 or ANSI form, so U+FFFD or '?' in the file is not it */
    {
        static const WCHAR lone[] = { 'a', 0xD800, 'b', 0 };
        static const BYTE fffd_u8[] = { 'a', 0xEF, 0xBF, 0xBD, 'b' };
        static const BYTE q_ansi[] = { 'a', '?', 'b' };
        static const BYTE lone_u16[] = { 'a', 0, 0x00, 0xD8, 'b', 0 };
        int cs;

        for (cs = 0; cs < 2; cs++)
        {
            tm = textmatch_create(lone, cs, 1252);
            check(tm && !run_streamed(tm, fffd_u8, sizeof(fffd_u8), 2), "unpaired surrogate does not find U+FFFD");
            check(tm && !run_streamed(tm, q_ansi, sizeof(q_ansi), 2), "unpaired surrogate does not find '?'");
            check(tm && run_streamed(tm, lone_u16, sizeof(lone_u16), 3), "unpaired surrogate found in UTF-16LE");
            textmatch_destroy(tm);
        }
    }

    printf("PASS edge cases (empty, BOM-only, truncated, invalid bytes, CP1252 fallback, odd offset, BE without BOM, unpaired surrogate)\n");
}

static void test_random_bytes(void)
{
    static const size_t sizes[] = { 0, 1, 2, 3, 17, 256, 4096 };
    static const size_t chunks[] = { 1, 13, 64, 512 };
    BYTE *buf = malloc(4096);
    unsigned int seed = 0x12345678u;
    size_t si, wi, csi, ci, i;
    int checks = 0;

    if (!buf) { check(FALSE, "random malloc"); return; }
    for (si = 0; si < ARRAYSIZE(sizes); si++)
    {
        size_t len = sizes[si];
        for (i = 0; i < len; i++)
        {
            seed = seed * 1664525u + 1013904223u;
            buf[i] = (BYTE)(seed >> 24);
        }
        /* Also test buffers with a forced BOM */
        if (len >= 3)
        {
            if (si % 4 == 1) { buf[0] = 0xEF; buf[1] = 0xBB; buf[2] = 0xBF; }
            else if (si % 4 == 2) { buf[0] = 0xFF; buf[1] = 0xFE; }
            else if (si % 4 == 3) { buf[0] = 0xFE; buf[1] = 0xFF; }
        }
        for (wi = 0; wi < ARRAYSIZE(WORDS); wi++)
        {
            for (csi = 0; csi < 2; csi++)
            {
                BOOL cs = (csi == 1);
                BOOL ref = ref_contains(buf, len, WORDS[wi].needle, cs, 1252);
                TEXTMATCH *tm = textmatch_create(WORDS[wi].needle, cs, 1252);
                for (ci = 0; ci < ARRAYSIZE(chunks); ci++)
                {
                    BOOL got = run_streamed(tm, buf, len, chunks[ci]);
                    if (got != ref)
                    {
                        char msg[128];
                        snprintf(msg, sizeof(msg), "random len=%u word=%s cs=%d chunk=%u got=%d ref=%d",
                                 (unsigned)len, WORDS[wi].name, (int)cs, (unsigned)chunks[ci], (int)got, (int)ref);
                        check(FALSE, msg);
                    }
                    else g_pass++;
                    checks++;
                }
                textmatch_destroy(tm);
            }
        }
    }
    free(buf);
    printf("PASS random bytes (%d checks vs reference)\n", checks);
}

static void benchmark_200mb(void)
{
    static const WCHAR needle_w[] = { 'Z', 'q', 'X', '9', 'j', 'K', 'v', '7', 0 };
    static const char needle_a[] = "ZqX9jKv7";
    BYTE *buf = malloc(BENCH_CHUNK);
    unsigned int seed = 0xDEADBEEFu;
    LARGE_INTEGER freq, t0, t1;
    int csi;
    size_t i;

    if (!buf) { check(FALSE, "bench malloc"); return; }
    for (i = 0; i < BENCH_CHUNK; i++)
    {
        seed = seed * 1664525u + 1013904223u;
        buf[i] = (BYTE)('a' + ((seed >> 24) % 26));
        if ((i & 31) == 31) buf[i] = ' ';
        if ((i & 127) == 127) buf[i] = '\n';
    }
    /* Ensure 'q' never follows 'Z' so the phrase never occurs. */
    for (i = 0; i < BENCH_CHUNK; i++) if (buf[i] == 'Z') buf[i] = 'z';

    QueryPerformanceFrequency(&freq);
    for (csi = 0; csi < 2; csi++)
    {
        BOOL cs = (csi == 1);
        BOOL old_found = FALSE, new_found = FALSE;
        double old_ms, new_ms;
        TEXTMATCH *tm = textmatch_create(needle_w, cs, 1252);
        int c;

        QueryPerformanceCounter(&t0);
        for (c = 0; c < BENCH_CHUNKS && !old_found; c++)
            old_found = old_buffer_contains(needle_a, 8, needle_w, 8, cs, buf, BENCH_CHUNK);
        QueryPerformanceCounter(&t1);
        old_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;

        textmatch_reset(tm);
        QueryPerformanceCounter(&t0);
        for (c = 0; c < BENCH_CHUNKS && !new_found; c++)
            new_found = textmatch_feed(tm, buf, BENCH_CHUNK);
        if (!new_found) new_found = textmatch_finish(tm);
        QueryPerformanceCounter(&t1);
        new_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;

        textmatch_destroy(tm);
        check(!old_found && !new_found, cs ? "bench cs=1 absent" : "bench cs=0 absent");
        printf("BENCH 200 MB ASCII cs=%d: old=%.1f ms  new=%.1f ms  ratio=%.2fx\n",
               (int)cs, old_ms, new_ms, old_ms > 0 ? new_ms / old_ms : 0.0);
    }
    free(buf);
}

int main(void)
{
    test_word_matrix();
    test_edge_cases();
    test_random_bytes();
    benchmark_200mb();

    if (g_fail)
    {
        printf("FAIL textmatch-test: %d failed, %d passed\n", g_fail, g_pass);
        return 1;
    }
    printf("PASS textmatch-test: %d checks passed\n", g_pass);
    return 0;
}
