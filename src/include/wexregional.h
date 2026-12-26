/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * WineExplorer Desktop Environment - wexregional.h
 * Regional formats and keyboard layout mapping table (single source of truth)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * --------------------------------------------------------------------------
 * Data sources (public documentation and standards only):
 *  - Windows KLIDs, LCIDs, and layout names: public documentation
 *    (kbdlayout.info and Windows language tag / LCID reference lists).
 *  - XKB layout, variant, and model names: freedesktop xkeyboard-config
 *    rules/evdev.lst (Debian trixie xkb-data 2.42-1).
 *  - POSIX locale names: glibc /usr/share/i18n/SUPPORTED.
 *
 * Note on machine readability:
 *  scripts/wex-apply-regional.py parses the table rows directly from this
 *  header so that C code and root publishing share one table with zero
 *  duplication. Keep each entry on a single line matching the existing format.
 * --------------------------------------------------------------------------
 */

#ifndef WEX_REGIONAL_H
#define WEX_REGIONAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

typedef struct {
    const char *klid;        /* 8 lowercase hex digits, e.g. "00000407" */
    const WCHAR *name;       /* Windows display name */
    const char *xkb_model;   /* xkeyboard-config model, e.g. "pc105" */
    const char *xkb_layout;  /* single xkeyboard-config layout, e.g. "de" */
    const char *xkb_variant; /* single xkeyboard-config variant, or "" */
    BOOL non_latin;          /* TRUE: paired with "us" and grp:alt_shift_toggle */
} WEX_KEYBOARD_LAYOUT;

typedef struct {
    DWORD lcid;                /* Windows LCID, e.g. 0x0407 */
    const char *lcid_hex;      /* 8 lowercase hex digits, e.g. "00000407" */
    const WCHAR *name;         /* Windows language/country display name */
    const char *posix_locale;  /* glibc UTF-8 locale, e.g. "de_DE.UTF-8" */
    const char *default_klid;  /* default KLID for this locale */
    DWORD geo_id;              /* Windows GEOID (Nation), e.g. 244 = US */
} WEX_LOCALE_FORMAT;

/* Toggle option used when a non-Latin layout is paired with US.
 * Alt+Shift matches Windows XP's default input language switching shortcut
 * and works across Xorg, Wayland/xkbcommon, and console-setup (setupcon). */
#define WEX_KB_TOGGLE_OPTION "grp:alt_shift_toggle"

/* Single source of truth for keyboard layouts.
 * Non-Latin entries store their single XKB layout/variant here so that
 * --check-evdev validates every entry directly against evdev.lst.
 * Effective XKB values are built by wex_kb_effective_xkb(). */
static const WEX_KEYBOARD_LAYOUT g_wex_keyboards[] = {
    { "00000409", L"US", "pc105", "us", "", FALSE },
    { "00020409", L"United States-International", "pc105", "us", "intl", FALSE },
    { "00000809", L"United Kingdom", "pc105", "gb", "", FALSE },
    { "00000407", L"German", "pc105", "de", "", FALSE },
    { "00000807", L"Swiss German", "pc105", "ch", "", FALSE },
    { "0000040c", L"French", "pc105", "fr", "", FALSE },
    { "0000080c", L"Belgian French", "pc105", "be", "", FALSE },
    { "0000100c", L"Swiss French", "pc105", "ch", "fr", FALSE },
    { "00000c0c", L"Canadian French (Legacy)", "pc105", "ca", "fr-legacy", FALSE },
    { "0000040a", L"Spanish", "pc105", "es", "", FALSE },
    { "0000080a", L"Latin American", "pc105", "latam", "", FALSE },
    { "00000410", L"Italian", "pc105", "it", "", FALSE },
    { "00000816", L"Portuguese", "pc105", "pt", "", FALSE },
    { "00010416", L"Portuguese (Brazil ABNT2)", "pc105", "br", "", FALSE },
    { "00000413", L"Dutch", "pc105", "nl", "", FALSE },
    { "00000406", L"Danish", "pc105", "dk", "", FALSE },
    { "00000414", L"Norwegian", "pc105", "no", "", FALSE },
    { "0000041d", L"Swedish", "pc105", "se", "", FALSE },
    { "0000040b", L"Finnish", "pc105", "fi", "", FALSE },
    { "0000040f", L"Icelandic", "pc105", "is", "", FALSE },
    { "00000415", L"Polish (Programmers)", "pc105", "pl", "", FALSE },
    { "00010415", L"Polish (214)", "pc105", "pl", "qwertz", FALSE },
    { "00000405", L"Czech", "pc105", "cz", "", FALSE },
    { "0000041b", L"Slovak", "pc105", "sk", "", FALSE },
    { "0000040e", L"Hungarian", "pc105", "hu", "", FALSE },
    /* xkb's plain "ro" is the Programmers layout; the legacy one has Y and Z exchanged */
    { "00000418", L"Romanian (Legacy)", "pc105", "ro", "winkeys", FALSE },
    { "00010418", L"Romanian (Standard)", "pc105", "ro", "std", FALSE },
    { "00020418", L"Romanian (Programmers)", "pc105", "ro", "", FALSE },
    { "0000041a", L"Croatian", "pc105", "hr", "", FALSE },
    { "00000424", L"Slovenian", "pc105", "si", "", FALSE },
    { "0000081a", L"Serbian (Latin)", "pc105", "rs", "latin", FALSE },
    { "00000c1a", L"Serbian (Cyrillic)", "pc105", "rs", "", TRUE },
    { "00000402", L"Bulgarian", "pc105", "bg", "", TRUE },
    { "00000408", L"Greek", "pc105", "gr", "", TRUE },
    { "0000041f", L"Turkish Q", "pc105", "tr", "", FALSE },
    { "0001041f", L"Turkish F", "pc105", "tr", "f", FALSE },
    { "00000419", L"Russian", "pc105", "ru", "", TRUE },
    { "00000422", L"Ukrainian", "pc105", "ua", "", TRUE },
    { "00000423", L"Belarusian", "pc105", "by", "", TRUE },
    { "00000425", L"Estonian", "pc105", "ee", "", FALSE },
    { "00000426", L"Latvian", "pc105", "lv", "", FALSE },
    { "00010427", L"Lithuanian", "pc105", "lt", "", FALSE },
    { "0000040d", L"Hebrew", "pc105", "il", "", TRUE },
    { "00000401", L"Arabic (101)", "pc105", "ara", "", TRUE },
    { "00000429", L"Persian", "pc105", "ir", "", TRUE },
    { "00000439", L"Devanagari - INSCRIPT (Hindi)", "pc105", "in", "", TRUE },
    { "0000041e", L"Thai Kedmanee", "pc105", "th", "", TRUE },
    { "00000411", L"Japanese", "pc105", "jp", "", FALSE },
    { "00000412", L"Korean", "pc105", "kr", "", FALSE },
};

/* Single source of truth for regional standards and formats. */
static const WEX_LOCALE_FORMAT g_wex_locales[] = {
    { 0x0409, "00000409", L"English (United States)", "en_US.UTF-8", "00000409", 244 },
    { 0x0809, "00000809", L"English (United Kingdom)", "en_GB.UTF-8", "00000809", 242 },
    { 0x1009, "00001009", L"English (Canada)", "en_CA.UTF-8", "00000409", 39 },
    { 0x0c09, "00000c09", L"English (Australia)", "en_AU.UTF-8", "00000409", 12 },
    { 0x1409, "00001409", L"English (New Zealand)", "en_NZ.UTF-8", "00000409", 183 },
    { 0x1809, "00001809", L"English (Ireland)", "en_IE.UTF-8", "00000809", 68 },
    { 0x0407, "00000407", L"German (Germany)", "de_DE.UTF-8", "00000407", 94 },
    { 0x0c07, "00000c07", L"German (Austria)", "de_AT.UTF-8", "00000407", 14 },
    { 0x0807, "00000807", L"German (Switzerland)", "de_CH.UTF-8", "00000807", 223 },
    { 0x040c, "0000040c", L"French (France)", "fr_FR.UTF-8", "0000040c", 84 },
    { 0x080c, "0000080c", L"French (Belgium)", "fr_BE.UTF-8", "0000080c", 21 },
    { 0x100c, "0000100c", L"French (Switzerland)", "fr_CH.UTF-8", "0000100c", 223 },
    { 0x0c0c, "00000c0c", L"French (Canada)", "fr_CA.UTF-8", "00000c0c", 39 },
    { 0x0c0a, "00000c0a", L"Spanish (Spain)", "es_ES.UTF-8", "0000040a", 217 },
    { 0x080a, "0000080a", L"Spanish (Mexico)", "es_MX.UTF-8", "0000080a", 166 },
    { 0x2c0a, "00002c0a", L"Spanish (Argentina)", "es_AR.UTF-8", "0000080a", 11 },
    { 0x0410, "00000410", L"Italian (Italy)", "it_IT.UTF-8", "00000410", 118 },
    { 0x0816, "00000816", L"Portuguese (Portugal)", "pt_PT.UTF-8", "00000816", 193 },
    { 0x0416, "00000416", L"Portuguese (Brazil)", "pt_BR.UTF-8", "00010416", 32 },
    { 0x0413, "00000413", L"Dutch (Netherlands)", "nl_NL.UTF-8", "00000413", 176 },
    { 0x0813, "00000813", L"Dutch (Belgium)", "nl_BE.UTF-8", "0000080c", 21 },
    { 0x0406, "00000406", L"Danish (Denmark)", "da_DK.UTF-8", "00000406", 61 },
    { 0x0414, "00000414", L"Norwegian (Bokmal)", "nb_NO.UTF-8", "00000414", 177 },
    { 0x041d, "0000041d", L"Swedish (Sweden)", "sv_SE.UTF-8", "0000041d", 221 },
    { 0x040b, "0000040b", L"Finnish (Finland)", "fi_FI.UTF-8", "0000040b", 77 },
    { 0x040f, "0000040f", L"Icelandic (Iceland)", "is_IS.UTF-8", "0000040f", 110 },
    { 0x0415, "00000415", L"Polish (Poland)", "pl_PL.UTF-8", "00000415", 191 },
    { 0x0405, "00000405", L"Czech (Czech Republic)", "cs_CZ.UTF-8", "00000405", 75 },
    { 0x041b, "0000041b", L"Slovak (Slovakia)", "sk_SK.UTF-8", "0000041b", 143 },
    { 0x040e, "0000040e", L"Hungarian (Hungary)", "hu_HU.UTF-8", "0000040e", 109 },
    { 0x0418, "00000418", L"Romanian (Romania)", "ro_RO.UTF-8", "00010418", 200 },
    { 0x041a, "0000041a", L"Croatian (Croatia)", "hr_HR.UTF-8", "0000041a", 108 },
    { 0x0424, "00000424", L"Slovenian (Slovenia)", "sl_SI.UTF-8", "00000424", 212 },
    { 0x241a, "0000241a", L"Serbian (Latin, Serbia)", "sr_RS@latin", "0000081a", 271 },
    { 0x281a, "0000281a", L"Serbian (Cyrillic, Serbia)", "sr_RS", "00000c1a", 271 },
    { 0x0402, "00000402", L"Bulgarian (Bulgaria)", "bg_BG.UTF-8", "00000402", 35 },
    { 0x0408, "00000408", L"Greek (Greece)", "el_GR.UTF-8", "00000408", 98 },
    { 0x041f, "0000041f", L"Turkish (Turkey)", "tr_TR.UTF-8", "0000041f", 235 },
    { 0x0419, "00000419", L"Russian (Russia)", "ru_RU.UTF-8", "00000419", 203 },
    { 0x0422, "00000422", L"Ukrainian (Ukraine)", "uk_UA.UTF-8", "00000422", 241 },
    { 0x0423, "00000423", L"Belarusian (Belarus)", "be_BY.UTF-8", "00000423", 29 },
    { 0x0425, "00000425", L"Estonian (Estonia)", "et_EE.UTF-8", "00000425", 70 },
    { 0x0426, "00000426", L"Latvian (Latvia)", "lv_LV.UTF-8", "00000426", 140 },
    { 0x0427, "00000427", L"Lithuanian (Lithuania)", "lt_LT.UTF-8", "00010427", 141 },
    { 0x040d, "0000040d", L"Hebrew (Israel)", "he_IL.UTF-8", "0000040d", 117 },
    { 0x0401, "00000401", L"Arabic (Saudi Arabia)", "ar_SA.UTF-8", "00000401", 205 },
    { 0x0429, "00000429", L"Persian (Iran)", "fa_IR", "00000429", 116 },
    { 0x0439, "00000439", L"Hindi (India)", "hi_IN", "00000439", 113 },
    { 0x041e, "0000041e", L"Thai (Thailand)", "th_TH.UTF-8", "0000041e", 227 },
    { 0x0411, "00000411", L"Japanese (Japan)", "ja_JP.UTF-8", "00000411", 122 },
    { 0x0412, "00000412", L"Korean (Korea)", "ko_KR.UTF-8", "00000412", 134 },
};

static inline BOOL wex_is_hex_char(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static inline char wex_lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline BOOL wex_ascii_iequal(const char *a, const char *b)
{
    if (!a || !b) return FALSE;
    while (*a && *b) {
        if (wex_lower_ascii(*a) != wex_lower_ascii(*b)) return FALSE;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Trim leading/trailing ASCII whitespace into out. Returns FALSE if it does not fit. */
static inline BOOL wex_trim_ascii(const char *src, char *out, size_t out_sz)
{
    const char *start, *end;
    size_t len;

    if (!out || out_sz == 0) return FALSE;
    out[0] = '\0';
    if (!src) return FALSE;

    start = src;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') start++;
    end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;

    len = (size_t)(end - start);
    if (len >= out_sz) return FALSE;
    memcpy(out, start, len);
    out[len] = '\0';
    return TRUE;
}

/* Parse strictly 4 or 8 hex digits into an 8-char lowercase hex string and optional DWORD. */
static inline BOOL wex_parse_hex_id(const char *spec, char *hex8_out, size_t hex8_sz, DWORD *val_out)
{
    char clean[32];
    size_t len, i;

    if (!wex_trim_ascii(spec, clean, sizeof(clean))) return FALSE;
    len = strlen(clean);
    if (len != 4 && len != 8) return FALSE;
    for (i = 0; i < len; ++i) {
        if (!wex_is_hex_char(clean[i])) return FALSE;
        clean[i] = wex_lower_ascii(clean[i]);
    }
    if (hex8_out) {
        if (hex8_sz < 9) return FALSE;
        if (len == 4) {
            snprintf(hex8_out, hex8_sz, "0000%s", clean);
        } else {
            snprintf(hex8_out, hex8_sz, "%s", clean);
        }
    }
    if (val_out) {
        *val_out = (DWORD)strtoul(clean, NULL, 16);
    }
    return TRUE;
}

static inline const WEX_KEYBOARD_LAYOUT *wex_find_keyboard_by_klid(const char *klid)
{
    char norm[16];
    size_t i;

    if (!wex_parse_hex_id(klid, norm, sizeof(norm), NULL)) return NULL;
    for (i = 0; i < ARRAY_SIZE(g_wex_keyboards); ++i) {
        if (wex_ascii_iequal(g_wex_keyboards[i].klid, norm))
            return &g_wex_keyboards[i];
    }
    return NULL;
}

/* Parse XP [RegionalSettings] InputLocale ("0407:00000407" or comma-separated list
 * "0407:00000407,0409:00000409") or bare KLID ("00000407"). Takes the first entry and
 * accepts only strictly 4-hex:8-hex or 8-hex whose KLID is in g_wex_keyboards[]. */
static inline const WEX_KEYBOARD_LAYOUT *wex_parse_input_locale(const char *spec, char *klid_out, size_t klid_sz)
{
    char clean[128], first[64];
    const char *comma, *klid_part;
    size_t len, i;
    const WEX_KEYBOARD_LAYOUT *kb;

    if (klid_out && klid_sz > 0) klid_out[0] = '\0';
    if (!wex_trim_ascii(spec, clean, sizeof(clean))) return NULL;
    comma = strchr(clean, ',');
    if (comma) {
        size_t flen = (size_t)(comma - clean);
        if (flen >= sizeof(first)) return NULL;
        memcpy(first, clean, flen);
        first[flen] = '\0';
        if (!wex_trim_ascii(first, clean, sizeof(clean))) return NULL;
    }
    len = strlen(clean);
    if (len == 13 && clean[4] == ':') {
        for (i = 0; i < 4; ++i) {
            if (!wex_is_hex_char(clean[i])) return NULL;
        }
        klid_part = clean + 5;
    } else if (len == 8) {
        klid_part = clean;
    } else {
        return NULL;
    }
    for (i = 0; i < 8; ++i) {
        if (!wex_is_hex_char(klid_part[i])) return NULL;
    }
    kb = wex_find_keyboard_by_klid(klid_part);
    if (!kb) return NULL;
    if (klid_out) {
        if (klid_sz < 9) return NULL;
        snprintf(klid_out, klid_sz, "%s", kb->klid);
    }
    return kb;
}

static inline const WEX_LOCALE_FORMAT *wex_find_locale_by_lcid(DWORD lcid)
{
    size_t i;
    for (i = 0; i < ARRAY_SIZE(g_wex_locales); ++i) {
        if (g_wex_locales[i].lcid == lcid)
            return &g_wex_locales[i];
    }
    return NULL;
}

static inline const WEX_LOCALE_FORMAT *wex_find_locale_by_hex(const char *hex)
{
    DWORD lcid = 0;
    if (!wex_parse_hex_id(hex, NULL, 0, &lcid)) return NULL;
    return wex_find_locale_by_lcid(lcid);
}

/* Compute effective XKB model, layout, variant, and options for a keyboard entry.
 * Non-Latin layouts are paired with "us" and grp:alt_shift_toggle so account names
 * and passwords remain typable at the logon screen and in the text console. */
static inline BOOL wex_kb_effective_xkb(const WEX_KEYBOARD_LAYOUT *kb,
                                        char *model, size_t msz,
                                        char *layout, size_t lsz,
                                        char *variant, size_t vsz,
                                        char *options, size_t osz)
{
    int n;

    if (!kb || !model || !layout || !variant || !options ||
        msz == 0 || lsz == 0 || vsz == 0 || osz == 0)
        return FALSE;

    n = snprintf(model, msz, "%s", kb->xkb_model[0] ? kb->xkb_model : "pc105");
    if (n < 0 || (size_t)n >= msz) return FALSE;

    if (kb->non_latin) {
        n = snprintf(layout, lsz, "us,%s", kb->xkb_layout);
        if (n < 0 || (size_t)n >= lsz) return FALSE;
        n = snprintf(variant, vsz, "%s", kb->xkb_variant[0] ? "," : "");
        if (n < 0 || (size_t)n >= vsz) return FALSE;
        if (kb->xkb_variant[0]) {
            n = snprintf(variant, vsz, ",%s", kb->xkb_variant);
            if (n < 0 || (size_t)n >= vsz) return FALSE;
        }
        n = snprintf(options, osz, "%s", WEX_KB_TOGGLE_OPTION);
        if (n < 0 || (size_t)n >= osz) return FALSE;
    } else {
        n = snprintf(layout, lsz, "%s", kb->xkb_layout);
        if (n < 0 || (size_t)n >= lsz) return FALSE;
        n = snprintf(variant, vsz, "%s", kb->xkb_variant);
        if (n < 0 || (size_t)n >= vsz) return FALSE;
        options[0] = '\0';
    }
    return TRUE;
}

#ifdef __cplusplus
}
#endif

#endif /* WEX_REGIONAL_H */
