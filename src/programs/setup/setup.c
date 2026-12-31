/*
 * WineExplorer Desktop Environment - setup.c
 * GUI-mode Setup Billboard and Configuration Wizard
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
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_IE 0x0501
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

#ifndef PSH_WIZARD97
#define PSH_WIZARD97 PSH_WIZARD97_NEW
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <io.h>
#include <time.h>
#include <wchar.h>

#include "wexhost.h"
#include "wexpatience.h"
#include "wexdlgtext.h"
#include "wexhostname.h"
#include <wextimezone.h>
#include <wexregional.h>
#include "resource.h"

typedef struct {
    char owner[512];
    char org[512];
    char comp_name[64];
    char admin_pass[WEX_PASSWORD_UTF8_MAX];   /* UTF-8, as the logon screen sends it */
    char timezone[128];
    char workgroup[64];
    char locale[64];
    char locale_hex[16];
    DWORD locale_lcid;
    char klid[16];
    GEOID geo_id;
    bool typical_net;
    bool datetime_modified;
    bool unattended;
    bool completed;
    char unattend_path[MAX_PATH];
    int current_page;
    int panel_index;
    int minutes_remaining;
    int install_step;
} SetupContext;

static SetupContext g_ctx;
static HWND g_hBillboard = NULL;
static HINSTANCE g_hInstance = NULL;

typedef struct {
    const char *title;
    const char *desc;
} BillboardPanel;

static const BillboardPanel g_panels[] = {
    {
        "An exciting new look",
        "Debian GNU/Linux with WineExplorer features a clean, streamlined design with the classic Luna visual style, making it easy to access your favorite programs, files, and settings."
    },
    {
        "Authentic Shell Experience",
        "Experience the authentic Windows XP and Server 2003 shell, control panels, accessories, and system applets built seamlessly on top of Debian."
    },
    {
        "Rock-solid Debian base",
        "Built on Debian GNU/Linux 13 (Trixie), delivering unmatched security, reliability, and stability for your workstation."
    },
    {
        "Seamless Hardware Detection",
        "Automatic detection and support for audio, network interfaces, multi-monitor displays, and USB peripherals."
    },
    {
        "Productivity and Connectivity",
        "Integrated networking, modern web standards, and comprehensive terminal tools designed for developers and power users alike."
    }
};

static const int g_panelCount = sizeof(g_panels) / sizeof(g_panels[0]);

static void LogSetup(const char *msg)
{
    FILE *f = fopen("Z:\\var\\log\\wineexplorer-setup.log", "a");
    if (!f) f = fopen("/var/log/wineexplorer-setup.log", "a");
    if (!f) f = fopen("wineexplorer-setup.log", "a");
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
        fclose(f);
    }
}

static void PumpEvents(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;
    while (GetTickCount() - start < ms) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(20);
    }
}

static void StageFileText(const char *name, const char *text)
{
    char tmp_path[MAX_PATH], dst_path[MAX_PATH];
    char logmsg[256];
    FILE *f;
    int n1, n2;

    if (!name || !text || !text[0]) return;

    CreateDirectoryA("Z:\\etc\\wineexplorer\\setup", NULL);
    CreateDirectoryA("/etc/wineexplorer/setup", NULL);

    n1 = snprintf(tmp_path, sizeof(tmp_path), "Z:\\etc\\wineexplorer\\setup\\%s.tmp", name);
    n2 = snprintf(dst_path, sizeof(dst_path), "Z:\\etc\\wineexplorer\\setup\\%s", name);
    if (n1 < 0 || (size_t)n1 >= sizeof(tmp_path) || n2 < 0 || (size_t)n2 >= sizeof(dst_path))
        return;

    f = fopen(tmp_path, "w");
    if (f) {
        fprintf(f, "%s\n", text);
        fclose(f);
        if (MoveFileExA(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING))
            return;
        DeleteFileA(tmp_path);
    }

    n1 = snprintf(tmp_path, sizeof(tmp_path), "/etc/wineexplorer/setup/%s.tmp", name);
    n2 = snprintf(dst_path, sizeof(dst_path), "/etc/wineexplorer/setup/%s", name);
    if (n1 >= 0 && (size_t)n1 < sizeof(tmp_path) && n2 >= 0 && (size_t)n2 < sizeof(dst_path)) {
        f = fopen(tmp_path, "w");
        if (f) {
            fprintf(f, "%s\n", text);
            fclose(f);
            if (MoveFileExA(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING))
                return;
            DeleteFileA(tmp_path);
        }
    }

    snprintf(logmsg, sizeof(logmsg), "Warning: could not stage regional setting '%s'.", name);
    LogSetup(logmsg);
}

static void StageRegionalFile(const char *name, const char *hex8)
{
    if (!hex8 || !wex_parse_hex_id(hex8, NULL, 0, NULL)) return;
    StageFileText(name, hex8);
}

static void StageLocationFile(GEOID geo_id)
{
    char buf[16];
    if (geo_id <= 0) return;
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)geo_id);
    StageFileText("location", buf);
}

static BOOL ReadStagedOrPublished(const char *name, char *out, size_t out_sz)
{
    static const char *const fmt_paths[] = {
        "Z:\\etc\\wineexplorer\\setup\\%s",
        "/etc/wineexplorer/setup/%s",
        /* Fallback: if wex_setup_publish moved the file before the stage changed, resume from it. */
        "Z:\\etc\\wineexplorer\\%s",
        "/etc/wineexplorer/%s",
    };
    char path[MAX_PATH];
    FILE *f = NULL;
    size_t i, n;
    int len;

    if (!out || out_sz == 0) return FALSE;
    out[0] = '\0';

    for (i = 0; i < ARRAY_SIZE(fmt_paths); ++i) {
        len = snprintf(path, sizeof(path), fmt_paths[i], name);
        if (len >= 0 && (size_t)len < sizeof(path)) {
            f = fopen(path, "r");
            if (f) break;
        }
    }
    if (!f) return FALSE;

    n = fread(out, 1, out_sz - 1, f);
    fclose(f);
    out[n] = '\0';
    return TRUE;
}

static void ApplyKeyboardNow(const WEX_KEYBOARD_LAYOUT *kb)
{
    char model[32], layout[64], variant[64], options[64];
    char logmsg[256];
    DWORD err;

    if (!kb) return;
    if (!wex_kb_effective_xkb(kb, model, sizeof(model), layout, sizeof(layout),
                              variant, sizeof(variant), options, sizeof(options))) {
        LogSetup("Failed to compute effective XKB parameters for selected keyboard.");
        return;
    }

    err = WexKeyboardSetNow(model, layout, variant, options);
    snprintf(logmsg, sizeof(logmsg),
             "WexKeyboardSetNow(klid=%s, model=%s, layout=%s, variant=%s, options=%s) result: %lu",
             kb->klid, model, layout, variant, options, err);
    LogSetup(logmsg);
}

static void SetContextLocale(const WEX_LOCALE_FORMAT *loc)
{
    if (!loc) return;
    g_ctx.locale_lcid = loc->lcid;
    snprintf(g_ctx.locale_hex, sizeof(g_ctx.locale_hex), "%s", loc->lcid_hex);
    snprintf(g_ctx.locale, sizeof(g_ctx.locale), "%s", loc->posix_locale);
    g_ctx.geo_id = (GEOID)loc->geo_id;
}

static void LoadStagedRegional(void)
{
    char buf[32], clean[32];
    char logmsg[256];

    if (ReadStagedOrPublished("keyboard", buf, sizeof(buf))) {
        const WEX_KEYBOARD_LAYOUT *kb = wex_find_keyboard_by_klid(buf);
        if (kb) {
            snprintf(g_ctx.klid, sizeof(g_ctx.klid), "%s", kb->klid);
            snprintf(logmsg, sizeof(logmsg), "Resumed staged keyboard layout: %s", kb->klid);
            LogSetup(logmsg);
        } else {
            LogSetup("Ignoring invalid staged keyboard layout; keeping US English (00000409).");
        }
    }

    if (ReadStagedOrPublished("locale", buf, sizeof(buf))) {
        const WEX_LOCALE_FORMAT *loc = wex_find_locale_by_hex(buf);
        if (loc) {
            SetContextLocale(loc);
            snprintf(logmsg, sizeof(logmsg), "Resumed staged regional format: %s (%s)",
                     loc->lcid_hex, loc->posix_locale);
            LogSetup(logmsg);
        } else {
            LogSetup("Ignoring invalid staged regional format; keeping US English (00000409).");
        }
    }

    /* Load location after locale so an explicit saved GEOID overrides the locale's default. */
    if (ReadStagedOrPublished("location", buf, sizeof(buf)) && wex_trim_ascii(buf, clean, sizeof(clean))) {
        char *end = NULL;
        unsigned long gid = strtoul(clean, &end, 10);
        if (clean[0] && end && *end == '\0' && gid > 0 && gid <= 99999) {
            g_ctx.geo_id = (GEOID)gid;
            snprintf(logmsg, sizeof(logmsg), "Resumed staged location GEOID: %lu", gid);
            LogSetup(logmsg);
        } else {
            LogSetup("Ignoring invalid staged location GEOID.");
        }
    }
}

static BOOL ReadProfileUtf8(const WCHAR *wpath, const WCHAR *section, const WCHAR *key,
                            char *out, size_t out_sz)
{
    WCHAR wbuf[256];
    DWORD len;

    if (!out || out_sz == 0) return FALSE;
    out[0] = '\0';
    len = GetPrivateProfileStringW(section, key, L"", wbuf, ARRAY_SIZE(wbuf), wpath);
    if (!len) return FALSE;
    if (len >= ARRAY_SIZE(wbuf) - 1) return FALSE;
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wbuf, -1, out, (int)out_sz, NULL, NULL) != 0;
}

static void CheckUnattended(void)
{
    int i;
    WCHAR wpath[MAX_PATH];
    WCHAR buf[256];
    char raw[128];
    char logmsg[256];
    const char *paths[] = {
        "Z:\\etc\\wineexplorer\\setup\\unattend.sif",
        "Z:\\run\\live\\medium\\setup\\unattend.sif",
        "Z:\\setup\\unattend.sif",
        "/etc/wineexplorer/setup/unattend.sif",
        "/run/live/medium/setup/unattend.sif",
        "/setup/unattend.sif",
        NULL
    };

    for (i = 0; paths[i]; ++i) {
        if (access(paths[i], 0) == 0) {
            g_ctx.unattended = true;
            snprintf(g_ctx.unattend_path, sizeof(g_ctx.unattend_path), "%s", paths[i]);
            break;
        }
    }

    if (!g_ctx.unattended) return;

    MultiByteToWideChar(CP_UTF8, 0, g_ctx.unattend_path, -1, wpath, MAX_PATH);

    /* [UserData] */
    if (GetPrivateProfileStringW(L"UserData", L"FullName", L"", buf, ARRAY_SIZE(buf), wpath)) {
        if (!WideCharToMultiByte(CP_UTF8, 0, buf, -1, g_ctx.owner, sizeof(g_ctx.owner), NULL, NULL))
            g_ctx.owner[0] = '\0';
        g_ctx.owner[sizeof(g_ctx.owner) - 1] = '\0';
    }
    if (GetPrivateProfileStringW(L"UserData", L"OrgName", L"", buf, ARRAY_SIZE(buf), wpath)) {
        if (!WideCharToMultiByte(CP_UTF8, 0, buf, -1, g_ctx.org, sizeof(g_ctx.org), NULL, NULL))
            g_ctx.org[0] = '\0';
        g_ctx.org[sizeof(g_ctx.org) - 1] = '\0';
    }
    if (GetPrivateProfileStringW(L"UserData", L"ComputerName", L"", buf, ARRAY_SIZE(buf), wpath)) {
        char name[64];

        if (WideCharToMultiByte(CP_UTF8, 0, buf, -1, name, sizeof(name), NULL, NULL) && wex_valid_computer_name(name))
            snprintf(g_ctx.comp_name, sizeof(g_ctx.comp_name), "%s", name);
        else
            LogSetup("ComputerName in the answer file is not a valid name (15 letters, digits and hyphens at most): the computer keeps the default one.");
    }

    /* [GuiUnattended] */
    if (wex_get_answer(wpath, L"GuiUnattended", L"AdminPassword", WEX_PASSWORD_CHARS, g_ctx.admin_pass, sizeof(g_ctx.admin_pass)) < 0)
        LogSetup("AdminPassword in the answer file is longer than 127 characters: the Administrator account gets no password and stays locked.");
    if (GetPrivateProfileStringW(L"GuiUnattended", L"TimeZone", L"", buf, 256, wpath)) {
        WideCharToMultiByte(CP_UTF8, 0, buf, -1, raw, sizeof(raw), NULL, NULL);
        if (wex_resolve_timezone(raw, g_ctx.timezone, sizeof(g_ctx.timezone), NULL, 0) == NULL) {
            snprintf(g_ctx.timezone, sizeof(g_ctx.timezone), "%s", raw);
        }
    }

    /* [Identification] */
    if (GetPrivateProfileStringW(L"Identification", L"JoinWorkgroup", L"WORKGROUP", buf, 256, wpath)) {
        WideCharToMultiByte(CP_UTF8, 0, buf, -1, g_ctx.workgroup, sizeof(g_ctx.workgroup), NULL, NULL);
    }

    /* [RegionalSettings]: refuse nonsense, log it, keep US English, never abort unattended setup. */
    if (ReadProfileUtf8(wpath, L"RegionalSettings", L"Language", raw, sizeof(raw))) {
        const WEX_LOCALE_FORMAT *loc = wex_find_locale_by_hex(raw);
        if (!loc) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings Language='%s' is invalid; keeping US English (00000409).", raw);
            LogSetup(logmsg);
        } else if (loc->lcid != 0x0409) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings Language=%s accepted; display language stays English (en_US.UTF-8).",
                     loc->lcid_hex);
            LogSetup(logmsg);
        }
    }
    if (ReadProfileUtf8(wpath, L"RegionalSettings", L"SystemLocale", raw, sizeof(raw))) {
        const WEX_LOCALE_FORMAT *loc = wex_find_locale_by_hex(raw);
        if (!loc) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings SystemLocale='%s' is invalid; keeping US English (00000409).", raw);
            LogSetup(logmsg);
        } else if (loc->lcid != 0x0409) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings SystemLocale=%s accepted; system message language stays English (LC_MESSAGES=en_US.UTF-8).",
                     loc->lcid_hex);
            LogSetup(logmsg);
        }
    }
    if (ReadProfileUtf8(wpath, L"RegionalSettings", L"UserLocale", raw, sizeof(raw))) {
        const WEX_LOCALE_FORMAT *loc = wex_find_locale_by_hex(raw);
        if (!loc) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings UserLocale='%s' is invalid; keeping US English (00000409).", raw);
            LogSetup(logmsg);
        } else {
            SetContextLocale(loc);
            snprintf(logmsg, sizeof(logmsg), "RegionalSettings UserLocale=%s (%s).",
                     loc->lcid_hex, loc->posix_locale);
            LogSetup(logmsg);
        }
    }
    if (ReadProfileUtf8(wpath, L"RegionalSettings", L"InputLocale", raw, sizeof(raw))) {
        char parsed_klid[16];
        const WEX_KEYBOARD_LAYOUT *kb = wex_parse_input_locale(raw, parsed_klid, sizeof(parsed_klid));
        if (!kb) {
            snprintf(logmsg, sizeof(logmsg),
                     "RegionalSettings InputLocale='%s' is invalid; keeping US keyboard (00000409).", raw);
            LogSetup(logmsg);
        } else {
            snprintf(g_ctx.klid, sizeof(g_ctx.klid), "%s", parsed_klid);
            snprintf(logmsg, sizeof(logmsg), "RegionalSettings InputLocale='%s' -> KLID %s.",
                     raw, parsed_klid);
            LogSetup(logmsg);
        }
    }

    LogSetup("Parsed unattended answer file settings successfully.");
}

static void CopyLocaleInfoToReg(HKEY hKey, DWORD lcid, LCTYPE lctype, const WCHAR *val_name)
{
    WCHAR val[128];
    int n = GetLocaleInfoW(lcid, lctype | LOCALE_NOUSEROVERRIDE, val, ARRAY_SIZE(val));
    if (n > 0) {
        RegSetValueExW(hKey, val_name, 0, REG_SZ, (const BYTE *)val,
                       (DWORD)((wcslen(val) + 1) * sizeof(WCHAR)));
    }
}

static void WriteLocaleToKey(HKEY root, const WCHAR *subkey, DWORD lcid, GEOID geo_id)
{
    static const struct { LCTYPE lctype; const WCHAR *name; } fields[] = {
        { LOCALE_SNAME,            L"LocaleName" },
        { LOCALE_SDECIMAL,         L"sDecimal" },
        { LOCALE_STHOUSAND,        L"sThousand" },
        { LOCALE_SNEGATIVESIGN,    L"sNegativeSign" },
        { LOCALE_SPOSITIVESIGN,    L"sPositiveSign" },
        { LOCALE_SGROUPING,        L"sGrouping" },
        { LOCALE_SLIST,            L"sList" },
        { LOCALE_SNATIVEDIGITS,    L"sNativeDigits" },
        { LOCALE_INEGNUMBER,       L"iNegNumber" },
        { LOCALE_IDIGITS,          L"iDigits" },
        { LOCALE_ILZERO,           L"iLZero" },
        { LOCALE_IMEASURE,         L"iMeasure" },
        { LOCALE_IDIGITSUBSTITUTION, L"NumShape" },
        { LOCALE_SCURRENCY,        L"sCurrency" },
        { LOCALE_SMONDECIMALSEP,   L"sMonDecimalSep" },
        { LOCALE_SMONTHOUSANDSEP,  L"sMonThousandSep" },
        { LOCALE_SMONGROUPING,     L"sMonGrouping" },
        { LOCALE_ICURRENCY,        L"iCurrency" },
        { LOCALE_INEGCURR,         L"iNegCurr" },
        { LOCALE_ICURRDIGITS,      L"iCurrDigits" },
        { LOCALE_STIMEFORMAT,      L"sTimeFormat" },
        { LOCALE_STIME,            L"sTime" },
        { LOCALE_S1159,            L"s1159" },
        { LOCALE_S2359,            L"s2359" },
        { LOCALE_ITIME,            L"iTime" },
        { LOCALE_ITIMEMARKPOSN,    L"iTimePrefix" },
        { LOCALE_ITLZERO,          L"iTLZero" },
        { LOCALE_SLONGDATE,        L"sLongDate" },
        { LOCALE_SSHORTDATE,       L"sShortDate" },
        { LOCALE_SDATE,            L"sDate" },
        { LOCALE_IFIRSTDAYOFWEEK,  L"iFirstDayOfWeek" },
        { LOCALE_IFIRSTWEEKOFYEAR, L"iFirstWeekOfYear" },
        { LOCALE_IDATE,            L"iDate" },
        { LOCALE_ICALENDARTYPE,    L"iCalendarType" },
        { LOCALE_SCOUNTRY,         L"sCountry" },
        { LOCALE_SABBREVLANGNAME,  L"sLanguage" },
        { LOCALE_ICOUNTRY,         L"iCountry" },
    };
    static const WCHAR unix_locale[] = L"en-US";
    HKEY hKey = NULL, hGeo = NULL;
    WCHAR lcid_str[16];
    WCHAR geo_path[128];
    WCHAR geo_str[16];
    size_t i;

    if (RegCreateKeyExW(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;

    swprintf(lcid_str, ARRAY_SIZE(lcid_str), L"%08lx", (unsigned long)lcid);
    RegSetValueExW(hKey, L"Locale", 0, REG_SZ, (const BYTE *)lcid_str,
                   (DWORD)((wcslen(lcid_str) + 1) * sizeof(WCHAR)));

    for (i = 0; i < ARRAY_SIZE(fields); ++i)
        CopyLocaleInfoToReg(hKey, lcid, fields[i].lctype, fields[i].name);

    /* kernelbase (init_locale) keeps a chosen LocaleName only beside the name of the Unix locale it was chosen under;
     * without that it takes the Unix one and writes all of these values again. LANG and LC_MESSAGES stay en_US
     * (wex-apply-regional). */
    RegSetValueExW(hKey, L"WineUnixLocaleName", 0, REG_SZ, (const BYTE *)unix_locale, sizeof(unix_locale));

    RegFlushKey(hKey);
    RegCloseKey(hKey);

    if (geo_id > 0 && swprintf(geo_path, ARRAY_SIZE(geo_path), L"%s\\Geo", subkey) > 0) {
        if (RegCreateKeyExW(root, geo_path, 0, NULL, REG_OPTION_NON_VOLATILE,
                            KEY_SET_VALUE, NULL, &hGeo, NULL) == ERROR_SUCCESS) {
            swprintf(geo_str, ARRAY_SIZE(geo_str), L"%lu", (unsigned long)geo_id);
            RegSetValueExW(hGeo, L"Nation", 0, REG_SZ, (const BYTE *)geo_str,
                           (DWORD)((wcslen(geo_str) + 1) * sizeof(WCHAR)));
            RegFlushKey(hGeo);
            RegCloseKey(hGeo);
        }
    }
}

/* Note (B341 S1): Wine's win32u/sysparams.c writes the active X11/Wayland layout to
 * Keyboard Layout\Preload\1 at every process start and does not read Preload back.
 * We still write Preload here so the template prefix records the XP layout order
 * (with US first for non-Latin layouts); the actual active layout comes from XKB
 * (/etc/default/keyboard). */
static void WriteKeyboardPreloadToKey(HKEY root, const WCHAR *subkey, const WEX_KEYBOARD_LAYOUT *kb)
{
    HKEY hKey = NULL;
    WCHAR wklid[16];

    if (!kb) return;
    if (RegCreateKeyExW(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;

    MultiByteToWideChar(CP_UTF8, 0, kb->klid, -1, wklid, ARRAY_SIZE(wklid));
    if (kb->non_latin) {
        /* US first so logon screen and console default to Latin for account names/passwords. */
        static const WCHAR us_klid[] = L"00000409";
        RegSetValueExW(hKey, L"1", 0, REG_SZ, (const BYTE *)us_klid, sizeof(us_klid));
        RegSetValueExW(hKey, L"2", 0, REG_SZ, (const BYTE *)wklid,
                       (DWORD)((wcslen(wklid) + 1) * sizeof(WCHAR)));
    } else {
        RegSetValueExW(hKey, L"1", 0, REG_SZ, (const BYTE *)wklid,
                       (DWORD)((wcslen(wklid) + 1) * sizeof(WCHAR)));
        RegDeleteValueW(hKey, L"2");
    }
    RegFlushKey(hKey);
    RegCloseKey(hKey);
}

/* A setting was refused, or its answer never came: ask once more. In an unattended installation nobody is there: it goes on, and
 * the log has the error. */
static bool AskAgain(HWND hwnd, const char *what, DWORD err)
{
    char text[512];

    snprintf(text, sizeof(text), "%s could not be set: error %lu", what, err);
    LogSetup(text);
    if (g_ctx.unattended) return false;
    snprintf(text, sizeof(text), "Setup could not set %s (error %lu).\n\nClick Retry to try again. Click Cancel to go on without it: "
             "you can set it after the installation, as a computer administrator.%s", what, err,
             strstr(what, "password") ? " Until then nobody can log on as Administrator." : "");
    return MessageBoxA(hwnd, text, "Debian GNU/Linux with WineExplorer Setup", MB_RETRYCANCEL | MB_ICONERROR) == IDRETRY;
}

static void SaveSettings(HWND hwnd)
{
    DWORD err;
    char logmsg[256];
    FILE *fh, *fo, *fw;
    const WEX_KEYBOARD_LAYOUT *kb;

    LogSetup("Applying system settings via D-Bus and host integration...");

    /* 1. Hostname via WexHostnameSet (calls org.freedesktop.hostname1) */
    if (g_ctx.comp_name[0]) {
        WexPatience patience = { .limit = WEX_PATIENCE_SHORT };

        do err = WexHostnameSet(NULL, g_ctx.comp_name, FALSE); while (wex_try_again(&patience, err));
        snprintf(logmsg, sizeof(logmsg), "WexHostnameSet('%s') result: %lu", g_ctx.comp_name, err);
        LogSetup(logmsg);

        fh = fopen("Z:\\etc\\hostname", "w");
        if (!fh) fh = fopen("/etc/hostname", "w");
        if (fh) {
            fprintf(fh, "%s\n", g_ctx.comp_name);
            fclose(fh);
        }
    }

    /* 2. Registered Owner and Org: the root runner publishes these staged settings after completion. */
    CreateDirectoryA("Z:\\etc\\wineexplorer\\setup", NULL);
    CreateDirectoryA("/etc/wineexplorer/setup", NULL);
    fo = fopen("Z:\\etc\\wineexplorer\\setup\\owner", "w");
    if (!fo) fo = fopen("/etc/wineexplorer/setup/owner", "w");
    if (fo) {
        char owner_line[512], org_line[512];
        size_t j;
        snprintf(owner_line, sizeof(owner_line), "%s", g_ctx.owner[0] ? g_ctx.owner : "Wine User");
        snprintf(org_line, sizeof(org_line), "%s", g_ctx.org[0] ? g_ctx.org : "Home");
        /* Keep owner file strictly one key=value pair per line. */
        for (j = 0; owner_line[j]; ++j)
            if (owner_line[j] == '\r' || owner_line[j] == '\n') owner_line[j] = ' ';
        for (j = 0; org_line[j]; ++j)
            if (org_line[j] == '\r' || org_line[j] == '\n') org_line[j] = ' ';
        fprintf(fo, "RegisteredOwner=%s\nRegisteredOrganization=%s\n", owner_line, org_line);
        fclose(fo);
    }

    /* 3. Workgroup */
    fw = fopen("Z:\\etc\\wineexplorer\\setup\\workgroup", "w");
    if (!fw) fw = fopen("/etc/wineexplorer/setup/workgroup", "w");
    if (fw) {
        fprintf(fw, "%s\n", g_ctx.workgroup[0] ? g_ctx.workgroup : "WORKGROUP");
        fclose(fw);
    }

    /* 4. Root / Admin Password via WexRootPasswordSet (AccountsService User0) */
    if (g_ctx.admin_pass[0]) {
        do {
            WexPatience patience = {0};

            do err = WexRootPasswordSet(g_ctx.admin_pass); while (wex_try_again(&patience, err));
        } while (err && AskAgain(hwnd, "the Administrator password", err));
        SecureZeroMemory(g_ctx.admin_pass, sizeof(g_ctx.admin_pass));
        snprintf(logmsg, sizeof(logmsg), "WexRootPasswordSet result: %lu", err);
        LogSetup(logmsg);
    }

    /* 5. Timezone via WexTimedateSetTimezone (calls org.freedesktop.timedate1) */
    if (g_ctx.timezone[0]) {
        do {
            WexPatience patience = { .limit = WEX_PATIENCE_SHORT };

            do err = WexTimedateSetTimezone(NULL, g_ctx.timezone); while (wex_try_again(&patience, err));   /* timedate1 links /etc/localtime itself */
        } while (err && AskAgain(hwnd, "the time zone", err));
        snprintf(logmsg, sizeof(logmsg), "WexTimedateSetTimezone('%s') result: %lu", g_ctx.timezone, err);
        LogSetup(logmsg);
    }

    /* 6. Regional formats and keyboard layout:
     *    Stage only the validated 8-hex KLID and LCID; wex-gui-setup.sh publishes them as root and
     *    runs wex-apply-regional (which looks them up in wexregional.h and writes /etc/default/keyboard
     *    and /etc/default/locale atomically). Also write Wine's registry values into the template prefix
     *    (HKCU and HKU\.DEFAULT) so new user profiles inherit the chosen formats and preload layouts. */
    kb = wex_find_keyboard_by_klid(g_ctx.klid);
    if (!kb) kb = &g_wex_keyboards[0];
    StageRegionalFile("keyboard", kb->klid);
    StageRegionalFile("locale", g_ctx.locale_hex);
    StageLocationFile(g_ctx.geo_id);

    WriteLocaleToKey(HKEY_CURRENT_USER, L"Control Panel\\International", g_ctx.locale_lcid, g_ctx.geo_id);
    WriteLocaleToKey(HKEY_USERS, L".DEFAULT\\Control Panel\\International", g_ctx.locale_lcid, g_ctx.geo_id);
    WriteKeyboardPreloadToKey(HKEY_CURRENT_USER, L"Keyboard Layout\\Preload", kb);
    WriteKeyboardPreloadToKey(HKEY_USERS, L".DEFAULT\\Keyboard Layout\\Preload", kb);

    snprintf(logmsg, sizeof(logmsg), "Staged regional settings: locale=%s (%s) geo=%ld keyboard=%s",
             g_ctx.locale_hex, g_ctx.locale, (long)g_ctx.geo_id, kb->klid);
    LogSetup(logmsg);

    /* The template prefix in /etc/skel/.wine is built by wex-gui-setup.sh once setup.exe has finished: system()
     * here would run Wine's cmd.exe, not a Linux shell. */
}

/* Billboard Painting */
static void PaintBillboard(HWND hwnd, HDC hdc)
{
    RECT rc, rc_left, rc_right, rc_title, rc_est, rc_panel_title, rc_panel_desc;
    HBRUSH hbr_left, hbr_right;
    HPEN hPen, hOldPen;
    HFONT hTitleFont, hStepFont, hDescFont, hOldFont;
    int left_width, y, i;
    char est_time[128];
    const BillboardPanel *cur_panel;
    const char *steps[] = {
        "Collecting information",
        "Dynamic update",
        "Preparing installation",
        "Installing Debian & Wine",
        "Finalizing installation"
    };

    GetClientRect(hwnd, &rc);
    left_width = 240;

    /* Left panel: Dark blue / teal gradient background */
    rc_left.left = 0; rc_left.top = 0; rc_left.right = left_width; rc_left.bottom = rc.bottom;
    hbr_left = CreateSolidBrush(RGB(10, 36, 106));
    FillRect(hdc, &rc_left, hbr_left);
    DeleteObject(hbr_left);

    /* Right panel: Light gray / off-white background */
    rc_right.left = left_width; rc_right.top = 0; rc_right.right = rc.right; rc_right.bottom = rc.bottom;
    hbr_right = CreateSolidBrush(RGB(240, 240, 240));
    FillRect(hdc, &rc_right, hbr_right);
    DeleteObject(hbr_right);

    /* Separator line */
    hPen = CreatePen(PS_SOLID, 1, RGB(180, 180, 180));
    hOldPen = SelectObject(hdc, hPen);
    MoveToEx(hdc, left_width, 0, NULL);
    LineTo(hdc, left_width, rc.bottom);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    /* Left pane texts */
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));

    hTitleFont = CreateFontA(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Tahoma");
    hOldFont = SelectObject(hdc, hTitleFont);

    rc_title.left = 20; rc_title.top = 25; rc_title.right = left_width - 15; rc_title.bottom = 60;
    DrawTextA(hdc, "WineExplorer Setup", -1, &rc_title, DT_LEFT | DT_TOP);

    hStepFont = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Tahoma");
    SelectObject(hdc, hStepFont);

    y = 90;
    for (i = 0; i < 5; ++i) {
        if (i == g_ctx.install_step) {
            SetTextColor(hdc, RGB(100, 255, 100));
            TextOutA(hdc, 15, y, "->", 2);
            SetTextColor(hdc, RGB(255, 255, 255));
        } else {
            SetTextColor(hdc, RGB(180, 200, 230));
        }
        TextOutA(hdc, 35, y, steps[i], (int)strlen(steps[i]));
        y += 28;
    }

    /* Estimated time remaining */
    SetTextColor(hdc, RGB(255, 255, 255));
    snprintf(est_time, sizeof(est_time), "Setup will complete in\napproximately: %d minutes", g_ctx.minutes_remaining);
    rc_est.left = 20; rc_est.top = rc.bottom - 80; rc_est.right = left_width - 15; rc_est.bottom = rc.bottom - 15;
    DrawTextA(hdc, est_time, -1, &rc_est, DT_LEFT | DT_TOP);

    /* Right pane: Showcase panel */
    SelectObject(hdc, hTitleFont);
    SetTextColor(hdc, RGB(10, 36, 106));

    cur_panel = &g_panels[g_ctx.panel_index];
    rc_panel_title.left = left_width + 40; rc_panel_title.top = 50; rc_panel_title.right = rc.right - 40; rc_panel_title.bottom = 90;
    DrawTextA(hdc, cur_panel->title, -1, &rc_panel_title, DT_LEFT | DT_TOP);

    hDescFont = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Tahoma");
    SelectObject(hdc, hDescFont);
    SetTextColor(hdc, RGB(40, 40, 40));

    rc_panel_desc.left = left_width + 40; rc_panel_desc.top = 100; rc_panel_desc.right = rc.right - 60; rc_panel_desc.bottom = 280;
    DrawTextA(hdc, cur_panel->desc, -1, &rc_panel_desc, DT_LEFT | DT_TOP | DT_WORDBREAK);

    SelectObject(hdc, hOldFont);
    DeleteObject(hTitleFont);
    DeleteObject(hStepFont);
    DeleteObject(hDescFont);
}

/* Billboard Window Procedure */
static LRESULT CALLBACK BillboardWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintBillboard(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, uMsg, wParam, lParam);
}

/* Wizard Page Procedures */
static HWND g_hGeoEnumCombo = NULL;

static BOOL CALLBACK SetupGeoEnumProc(GEOID gId)
{
    WCHAR name[128];
    INT idx;

    if (!g_hGeoEnumCombo) return FALSE;
    if (GetGeoInfoW(gId, GEO_FRIENDLYNAME, name, ARRAY_SIZE(name), 0x0409) <= 0)
        return TRUE;

    idx = (INT)SendMessageW(g_hGeoEnumCombo, CB_ADDSTRING, 0, (LPARAM)name);
    if (idx >= 0)
        SendMessageW(g_hGeoEnumCombo, CB_SETITEMDATA, idx, (LPARAM)gId);
    return TRUE;
}

static void UpdateLocaleSamples(HWND hwnd, DWORD lcid)
{
    WCHAR buf[128];

    if (GetNumberFormatW(lcid, LOCALE_NOUSEROVERRIDE, L"123456789", NULL, buf, ARRAY_SIZE(buf)) > 0)
        SetDlgItemTextW(hwnd, IDC_SAMPLE_NUMBER, buf);
    else
        SetDlgItemTextW(hwnd, IDC_SAMPLE_NUMBER, L"");

    if (GetCurrencyFormatW(lcid, LOCALE_NOUSEROVERRIDE, L"123456789", NULL, buf, ARRAY_SIZE(buf)) > 0)
        SetDlgItemTextW(hwnd, IDC_SAMPLE_CURRENCY, buf);
    else
        SetDlgItemTextW(hwnd, IDC_SAMPLE_CURRENCY, L"");

    if (GetTimeFormatW(lcid, LOCALE_NOUSEROVERRIDE, NULL, NULL, buf, ARRAY_SIZE(buf)) > 0)
        SetDlgItemTextW(hwnd, IDC_SAMPLE_TIME, buf);
    else
        SetDlgItemTextW(hwnd, IDC_SAMPLE_TIME, L"");

    if (GetDateFormatW(lcid, LOCALE_NOUSEROVERRIDE | DATE_SHORTDATE, NULL, NULL, buf, ARRAY_SIZE(buf)) > 0)
        SetDlgItemTextW(hwnd, IDC_SAMPLE_SDATE, buf);
    else
        SetDlgItemTextW(hwnd, IDC_SAMPLE_SDATE, L"");

    if (GetDateFormatW(lcid, LOCALE_NOUSEROVERRIDE | DATE_LONGDATE, NULL, NULL, buf, ARRAY_SIZE(buf)) > 0)
        SetDlgItemTextW(hwnd, IDC_SAMPLE_LDATE, buf);
    else
        SetDlgItemTextW(hwnd, IDC_SAMPLE_LDATE, L"");
}

static INT_PTR CALLBACK LocaleDlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (uMsg) {
        case WM_INITDIALOG: {
            HWND hLoc = GetDlgItem(hwnd, IDC_LOCALE_COMBO);
            HWND hGeo = GetDlgItem(hwnd, IDC_GEO_COMBO);
            int i, count, sel = 0, geo_sel = -1;

            for (i = 0; i < (int)ARRAY_SIZE(g_wex_locales); ++i) {
                int idx = (int)SendMessageW(hLoc, CB_ADDSTRING, 0, (LPARAM)g_wex_locales[i].name);
                if (idx >= 0)
                    SendMessageW(hLoc, CB_SETITEMDATA, idx, (LPARAM)i);
            }
            count = (int)SendMessageW(hLoc, CB_GETCOUNT, 0, 0);
            for (i = 0; i < count; ++i) {
                int tbl_idx = (int)SendMessageW(hLoc, CB_GETITEMDATA, i, 0);
                if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_locales) &&
                    g_wex_locales[tbl_idx].lcid == g_ctx.locale_lcid) {
                    sel = i;
                    break;
                }
            }
            SendMessageW(hLoc, CB_SETCURSEL, sel, 0);
            UpdateLocaleSamples(hwnd, g_ctx.locale_lcid);

            g_hGeoEnumCombo = hGeo;
            EnumSystemGeoID(GEOCLASS_NATION, 0, SetupGeoEnumProc);
            g_hGeoEnumCombo = NULL;

            count = (int)SendMessageW(hGeo, CB_GETCOUNT, 0, 0);
            if (count <= 0) {
                EnableWindow(hGeo, FALSE);
            } else {
                for (i = 0; i < count; ++i) {
                    if ((GEOID)SendMessageW(hGeo, CB_GETITEMDATA, i, 0) == g_ctx.geo_id) {
                        geo_sel = i;
                        break;
                    }
                }
                SendMessageW(hGeo, CB_SETCURSEL, geo_sel >= 0 ? geo_sel : 0, 0);
            }
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_LOCALE_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_LOCALE_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    int tbl_idx = (int)SendDlgItemMessageW(hwnd, IDC_LOCALE_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_locales))
                        UpdateLocaleSamples(hwnd, g_wex_locales[tbl_idx].lcid);
                }
                return TRUE;
            }
            if (LOWORD(wParam) == IDOK) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_LOCALE_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    int tbl_idx = (int)SendDlgItemMessageW(hwnd, IDC_LOCALE_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_locales)) {
                        g_ctx.locale_lcid = g_wex_locales[tbl_idx].lcid;
                        snprintf(g_ctx.locale_hex, sizeof(g_ctx.locale_hex), "%s", g_wex_locales[tbl_idx].lcid_hex);
                        snprintf(g_ctx.locale, sizeof(g_ctx.locale), "%s", g_wex_locales[tbl_idx].posix_locale);
                    }
                }
                if (IsWindowEnabled(GetDlgItem(hwnd, IDC_GEO_COMBO))) {
                    int geo_sel = (int)SendDlgItemMessageW(hwnd, IDC_GEO_COMBO, CB_GETCURSEL, 0, 0);
                    if (geo_sel >= 0) {
                        LRESULT gid = SendDlgItemMessageW(hwnd, IDC_GEO_COMBO, CB_GETITEMDATA, geo_sel, 0);
                        if (gid != CB_ERR && gid > 0)
                            g_ctx.geo_id = (GEOID)gid;
                    }
                }
                StageRegionalFile("locale", g_ctx.locale_hex);
                StageLocationFile(g_ctx.geo_id);
                EndDialog(hwnd, IDOK);
                return TRUE;
            }
            if (LOWORD(wParam) == IDCANCEL) {
                EndDialog(hwnd, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static void UpdateKeyboardNote(HWND hwnd, const WEX_KEYBOARD_LAYOUT *kb)
{
    if (!kb) return;
    if (kb->non_latin) {
        SetDlgItemTextW(hwnd, IDC_KB_NOTE,
                        L"Paired with the US layout so account names and passwords remain typable "
                        L"at the logon screen and in the text console. Press Alt+Shift to switch "
                        L"between US and this layout.");
    } else {
        SetDlgItemTextW(hwnd, IDC_KB_NOTE,
                        L"This layout takes effect immediately for the remaining Setup pages, "
                        L"and is saved for OOBE, the logon screen, every session, and the text console.");
    }
}

static INT_PTR CALLBACK KeyboardDlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (uMsg) {
        case WM_INITDIALOG: {
            HWND hCombo = GetDlgItem(hwnd, IDC_KB_COMBO);
            int i, count, sel = 0;

            for (i = 0; i < (int)ARRAY_SIZE(g_wex_keyboards); ++i) {
                int idx = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)g_wex_keyboards[i].name);
                if (idx >= 0)
                    SendMessageW(hCombo, CB_SETITEMDATA, idx, (LPARAM)i);
            }
            count = (int)SendMessageW(hCombo, CB_GETCOUNT, 0, 0);
            for (i = 0; i < count; ++i) {
                int tbl_idx = (int)SendMessageW(hCombo, CB_GETITEMDATA, i, 0);
                if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_keyboards) &&
                    wex_ascii_iequal(g_wex_keyboards[tbl_idx].klid, g_ctx.klid)) {
                    sel = i;
                    break;
                }
            }
            SendMessageW(hCombo, CB_SETCURSEL, sel, 0);
            {
                int tbl_idx = (int)SendMessageW(hCombo, CB_GETITEMDATA, sel, 0);
                if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_keyboards))
                    UpdateKeyboardNote(hwnd, &g_wex_keyboards[tbl_idx]);
            }
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_KB_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_KB_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    int tbl_idx = (int)SendDlgItemMessageW(hwnd, IDC_KB_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_keyboards))
                        UpdateKeyboardNote(hwnd, &g_wex_keyboards[tbl_idx]);
                }
                return TRUE;
            }
            if (LOWORD(wParam) == IDOK) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_KB_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    int tbl_idx = (int)SendDlgItemMessageW(hwnd, IDC_KB_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tbl_idx >= 0 && tbl_idx < (int)ARRAY_SIZE(g_wex_keyboards)) {
                        const WEX_KEYBOARD_LAYOUT *kb = &g_wex_keyboards[tbl_idx];
                        snprintf(g_ctx.klid, sizeof(g_ctx.klid), "%s", kb->klid);
                        ApplyKeyboardNow(kb);
                        StageRegionalFile("keyboard", kb->klid);
                    }
                }
                EndDialog(hwnd, IDOK);
                return TRUE;
            }
            if (LOWORD(wParam) == IDCANCEL) {
                EndDialog(hwnd, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static void UpdateRegionalSummary(HWND hwnd)
{
    WCHAR text[256];
    const WEX_LOCALE_FORMAT *loc = wex_find_locale_by_lcid(g_ctx.locale_lcid);
    const WEX_KEYBOARD_LAYOUT *kb = wex_find_keyboard_by_klid(g_ctx.klid);

    if (!loc) loc = &g_wex_locales[0];
    if (!kb) kb = &g_wex_keyboards[0];

    swprintf(text, ARRAY_SIZE(text),
             L"Standards and formats are currently set to %s.", loc->name);
    SetDlgItemTextW(hwnd, IDC_LOCALETEXT, text);

    if (kb->non_latin) {
        swprintf(text, ARRAY_SIZE(text),
                 L"Text input language and method is set to %s keyboard layout (with US; Alt+Shift to switch).",
                 kb->name);
    } else {
        swprintf(text, ARRAY_SIZE(text),
                 L"Text input language and method is set to %s keyboard layout.",
                 kb->name);
    }
    SetDlgItemTextW(hwnd, IDC_LAYOUTTEXT, text);
}

static INT_PTR CALLBACK RegionalPageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG:
            UpdateRegionalSummary(hwnd);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_CUSTOMLOCALE) {
                if (DialogBoxW(g_hInstance, MAKEINTRESOURCEW(IDD_CUSTOM_LOCALE),
                               hwnd, LocaleDlgProc) == IDOK)
                    UpdateRegionalSummary(hwnd);
                return TRUE;
            }
            if (LOWORD(wParam) == IDC_CUSTOMLAYOUT) {
                if (DialogBoxW(g_hInstance, MAKEINTRESOURCEW(IDD_CUSTOM_KEYBOARD),
                               hwnd, KeyboardDlgProc) == IDOK)
                    UpdateRegionalSummary(hwnd);
                return TRUE;
            }
            break;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == PSN_SETACTIVE) {
                UpdateRegionalSummary(hwnd);
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0, (LPARAM)PSWIZB_NEXT);
                return TRUE;
            }
            if (pnmh->code == PSN_WIZNEXT) {
                StageRegionalFile("keyboard", g_ctx.klid);
                StageRegionalFile("locale", g_ctx.locale_hex);
                StageLocationFile(g_ctx.geo_id);
            }
            break;
        }
    }
    return FALSE;
}

static INT_PTR CALLBACK UserInfoPageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG: {
            WCHAR wowner[128], worg[128];
            wowner[0] = 0;
            worg[0] = 0;
            MultiByteToWideChar(CP_UTF8, 0, g_ctx.owner, -1, wowner, ARRAY_SIZE(wowner));
            MultiByteToWideChar(CP_UTF8, 0, g_ctx.org, -1, worg, ARRAY_SIZE(worg));
            wowner[ARRAY_SIZE(wowner) - 1] = 0;
            worg[ARRAY_SIZE(worg) - 1] = 0;
            SetDlgItemTextW(hwnd, IDC_OWNER_NAME, wowner);
            SetDlgItemTextW(hwnd, IDC_ORG_NAME, worg);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_OWNER_NAME && HIWORD(wParam) == EN_CHANGE) {
                BOOL has_name = (GetWindowTextLengthW(GetDlgItem(hwnd, IDC_OWNER_NAME)) > 0);
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0,
                             (LPARAM)(has_name ? (PSWIZB_BACK | PSWIZB_NEXT) : PSWIZB_BACK));
                return TRUE;
            }
            break;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == PSN_SETACTIVE) {
                BOOL has_name = (GetWindowTextLengthW(GetDlgItem(hwnd, IDC_OWNER_NAME)) > 0);
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0,
                             (LPARAM)(has_name ? (PSWIZB_BACK | PSWIZB_NEXT) : PSWIZB_BACK));
                return TRUE;
            } else if (pnmh->code == PSN_WIZNEXT) {
                WCHAR wowner[128], worg[128];
                /* Read Unicode and store UTF-8 so Cyrillic and other non-ASCII names survive intact. */
                GetDlgItemTextW(hwnd, IDC_OWNER_NAME, wowner, ARRAY_SIZE(wowner));
                GetDlgItemTextW(hwnd, IDC_ORG_NAME, worg, ARRAY_SIZE(worg));
                if (!WideCharToMultiByte(CP_UTF8, 0, wowner, -1, g_ctx.owner, sizeof(g_ctx.owner), NULL, NULL))
                    g_ctx.owner[0] = '\0';
                if (!WideCharToMultiByte(CP_UTF8, 0, worg, -1, g_ctx.org, sizeof(g_ctx.org), NULL, NULL))
                    g_ctx.org[0] = '\0';
                g_ctx.owner[sizeof(g_ctx.owner) - 1] = '\0';
                g_ctx.org[sizeof(g_ctx.org) - 1] = '\0';
                if (!g_ctx.owner[0]) {
                    MessageBoxA(hwnd, "You must enter your name before continuing.", "Setup", MB_OK | MB_ICONEXCLAMATION);
                    SetWindowLongPtrA(hwnd, DWLP_MSGRESULT, -1);
                    return TRUE;
                }
            }
            break;
        }
    }
    return FALSE;
}

static INT_PTR CALLBACK ComputerPageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG:
            SetDlgItemTextA(hwnd, IDC_COMP_NAME, g_ctx.comp_name);
            SendDlgItemMessageW(hwnd, IDC_ADMIN_PASS1, EM_LIMITTEXT, WEX_PASSWORD_CHARS, 0);
            SendDlgItemMessageW(hwnd, IDC_ADMIN_PASS2, EM_LIMITTEXT, WEX_PASSWORD_CHARS, 0);
            wex_set_dlg_text(hwnd, IDC_ADMIN_PASS1, g_ctx.admin_pass);
            wex_set_dlg_text(hwnd, IDC_ADMIN_PASS2, g_ctx.admin_pass);
            return TRUE;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == PSN_SETACTIVE) {
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0, (LPARAM)(PSWIZB_BACK | PSWIZB_NEXT));
                return TRUE;
            } else if (pnmh->code == PSN_WIZNEXT) {
                char comp[64], pass1[WEX_PASSWORD_UTF8_MAX], pass2[WEX_PASSWORD_UTF8_MAX];
                BOOL fits, same;
                GetDlgItemTextA(hwnd, IDC_COMP_NAME, comp, sizeof(comp));
                fits = wex_get_dlg_text(hwnd, IDC_ADMIN_PASS1, pass1, sizeof(pass1));
                fits = wex_get_dlg_text(hwnd, IDC_ADMIN_PASS2, pass2, sizeof(pass2)) && fits;
                same = fits && !strcmp(pass1, pass2);
                SecureZeroMemory(pass2, sizeof(pass2));

                if (!wex_valid_computer_name(comp)) {
                    SecureZeroMemory(pass1, sizeof(pass1));
                    MessageBoxA(hwnd,
                                "The computer name entered is invalid. Standard names may contain letters, numbers, and hyphens (up to 15 characters), but no spaces or quotes.",
                                "Setup", MB_OK | MB_ICONEXCLAMATION);
                    SetWindowLongPtrA(hwnd, DWLP_MSGRESULT, -1);
                    return TRUE;
                }

                if (!same) {
                    SecureZeroMemory(pass1, sizeof(pass1));
                    MessageBoxA(hwnd, fits ? "The passwords you entered do not match. Please re-enter your password."
                                           : "The password is too long. Please type a shorter password.", "Setup", MB_OK | MB_ICONEXCLAMATION);
                    SetWindowLongPtrA(hwnd, DWLP_MSGRESULT, -1);
                    return TRUE;
                }

                snprintf(g_ctx.comp_name, sizeof(g_ctx.comp_name), "%s", comp);
                snprintf(g_ctx.admin_pass, sizeof(g_ctx.admin_pass), "%s", pass1);
                SecureZeroMemory(pass1, sizeof(pass1));
            }
            break;
        }
    }
    return FALSE;
}

/* the rules of the time zone that is chosen in the list; the system gets it only at the end */
static bool ChosenTimeZone(HWND hwnd, USHORT year, TIME_ZONE_INFORMATION *tzi)
{
    DYNAMIC_TIME_ZONE_INFORMATION dtzi = {0};
    int sel = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETCURSEL, 0, 0);
    int i = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETITEMDATA, sel, 0);

    if (sel < 0 || i < 0 || i >= ARRAY_SIZE(g_xp_timezones)) return false;
    lstrcpynW(dtzi.TimeZoneKeyName, g_xp_timezones[i].key, ARRAY_SIZE(dtzi.TimeZoneKeyName));
    return GetTimeZoneInformationForYear(year, &dtzi, tzi);
}

/* the time now, as it is in the chosen time zone */
static void ShowDateTime(HWND hwnd)
{
    TIME_ZONE_INFORMATION tzi;
    SYSTEMTIME utc, st;

    GetSystemTime(&utc);
    if (!ChosenTimeZone(hwnd, utc.wYear, &tzi) || !SystemTimeToTzSpecificLocalTime(&tzi, &utc, &st)) GetLocalTime(&st);
    SendDlgItemMessageW(hwnd, IDC_DATEPICKER, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st);
    SendDlgItemMessageW(hwnd, IDC_TIMEPICKER, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st);
    g_ctx.datetime_modified = false;
}

static INT_PTR CALLBACK DateTimePageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG: {
            int i;
            HWND hCombo = GetDlgItem(hwnd, IDC_TZ_COMBO);
            int sel = -1;
            const WCHAR *matched_key = NULL;

            SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
            for (i = 0; i < ARRAY_SIZE(g_xp_timezones); ++i) {
                int idx = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)g_xp_timezones[i].display);
                SendMessageW(hCombo, CB_SETITEMDATA, idx, (LPARAM)i);
            }

            if (g_ctx.timezone[0]) {
                matched_key = wex_key_for_iana(g_ctx.timezone);
            }
            if (!matched_key) {
                DYNAMIC_TIME_ZONE_INFORMATION dtzi;
                if (GetDynamicTimeZoneInformation(&dtzi) != TIME_ZONE_ID_INVALID && dtzi.TimeZoneKeyName[0]) {
                    matched_key = dtzi.TimeZoneKeyName;
                }
            }

            if (matched_key) {
                for (i = 0; i < ARRAY_SIZE(g_xp_timezones); ++i) {
                    if (!_wcsicmp(g_xp_timezones[i].key, matched_key) ||
                        !_wcsicmp(g_xp_timezones[i].std, matched_key)) {
                        sel = i;
                        break;
                    }
                }
            }

            if (sel < 0) {
                for (i = 0; i < ARRAY_SIZE(g_xp_timezones); ++i) {
                    if (!_wcsicmp(g_xp_timezones[i].key, L"GMT Standard Time")) {
                        sel = i;
                        break;
                    }
                }
            }
            if (sel < 0) sel = 0;

            SendMessageW(hCombo, CB_SETCURSEL, sel, 0);

            CheckDlgButton(hwnd, IDC_AUTODAYLIGHT,
                           g_xp_timezones[sel].has_dst ? BST_CHECKED : BST_UNCHECKED);
            EnableWindow(GetDlgItem(hwnd, IDC_AUTODAYLIGHT), FALSE);
            ShowDateTime(hwnd);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_TZ_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < ARRAY_SIZE(g_xp_timezones)) {
                    int tz_idx = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tz_idx >= 0 && tz_idx < ARRAY_SIZE(g_xp_timezones)) {
                        CheckDlgButton(hwnd, IDC_AUTODAYLIGHT,
                                       g_xp_timezones[tz_idx].has_dst ? BST_CHECKED : BST_UNCHECKED);
                    }
                }
                if (!g_ctx.datetime_modified) ShowDateTime(hwnd);   /* what the user has typed stays */
                return TRUE;
            }
            break;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == DTN_DATETIMECHANGE &&
                (pnmh->idFrom == IDC_DATEPICKER || pnmh->idFrom == IDC_TIMEPICKER)) {
                g_ctx.datetime_modified = true;
                return TRUE;
            } else if (pnmh->code == PSN_SETACTIVE) {
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0, (LPARAM)(PSWIZB_BACK | PSWIZB_NEXT));
                return TRUE;
            } else if (pnmh->code == PSN_WIZNEXT) {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < ARRAY_SIZE(g_xp_timezones)) {
                    int tz_idx = (int)SendDlgItemMessageW(hwnd, IDC_TZ_COMBO, CB_GETITEMDATA, sel, 0);
                    if (tz_idx >= 0 && tz_idx < ARRAY_SIZE(g_xp_timezones)) {
                        const char *iana = wex_iana_for_key(g_xp_timezones[tz_idx].key);
                        if (iana) {
                            snprintf(g_ctx.timezone, sizeof(g_ctx.timezone), "%s", iana);
                        }
                    }
                }
                if (g_ctx.datetime_modified) {
                    HWND hDate = GetDlgItem(hwnd, IDC_DATEPICKER);
                    HWND hTime = GetDlgItem(hwnd, IDC_TIMEPICKER);
                    SYSTEMTIME stDate, stTime, stCombined, stNow, stNew;
                    TIME_ZONE_INFORMATION tzi;
                    FILETIME ftNow, ftNew;
                    ULARGE_INTEGER a, b;
                    DWORD err;
                    char logmsg[128];
                    if (hDate && hTime &&
                        SendMessageW(hDate, DTM_GETSYSTEMTIME, 0, (LPARAM)&stDate) == GDT_VALID &&
                        SendMessageW(hTime, DTM_GETSYSTEMTIME, 0, (LPARAM)&stTime) == GDT_VALID) {
                        stCombined = stDate;
                        stCombined.wHour = stTime.wHour;
                        stCombined.wMinute = stTime.wMinute;
                        stCombined.wSecond = stTime.wSecond;
                        stCombined.wMilliseconds = 0;
                        /* what was typed is the time in the chosen zone, which the system does not have yet */
                        GetSystemTime(&stNow);
                        if (ChosenTimeZone(hwnd, stCombined.wYear, &tzi) &&
                            TzSpecificLocalTimeToSystemTime(&tzi, &stCombined, &stNew) &&
                            SystemTimeToFileTime(&stNow, &ftNow) &&
                            SystemTimeToFileTime(&stNew, &ftNew)) {
                            a.LowPart = ftNow.dwLowDateTime;
                            a.HighPart = ftNow.dwHighDateTime;
                            b.LowPart = ftNew.dwLowDateTime;
                            b.HighPart = ftNew.dwHighDateTime;
                            err = WexTimedateSetTime(GetParent(hwnd), ((INT64)b.QuadPart - (INT64)a.QuadPart) / 10, TRUE);
                            snprintf(logmsg, sizeof(logmsg), "WexTimedateSetTime result: %lu", err);
                            LogSetup(logmsg);
                            if (!err) g_ctx.datetime_modified = false;   /* not once more after Back and Next */
                            if (err != ERROR_SUCCESS && err != ERROR_CANCELLED) {
                                MessageBoxA(hwnd,
                                            err == ERROR_NOT_SUPPORTED
                                                ? "The system time service is not available. The date and time were not changed."
                                                : "Setup could not change the date and time. You can adjust it later from Date and Time in Control Panel.",
                                            "Date and Time Settings", MB_OK | MB_ICONWARNING);
                            }
                        }
                    }
                }
            }
            break;
        }
    }
    return FALSE;
}

static INT_PTR CALLBACK NetworkPageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG:
            CheckRadioButton(hwnd, IDC_NET_TYPICAL, IDC_NET_CUSTOM, IDC_NET_TYPICAL);
            return TRUE;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == PSN_SETACTIVE) {
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0, (LPARAM)(PSWIZB_BACK | PSWIZB_NEXT));
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static INT_PTR CALLBACK WorkgrpPageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_INITDIALOG:
            CheckRadioButton(hwnd, IDC_RADIO_WORKGROUP, IDC_RADIO_DOMAIN, IDC_RADIO_WORKGROUP);
            SetDlgItemTextA(hwnd, IDC_WORKGROUP, g_ctx.workgroup[0] ? g_ctx.workgroup : "WORKGROUP");
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_RADIO_DOMAIN) {
                MessageBoxA(hwnd,
                            "Domain membership is not supported during setup. Your computer will be configured as a member of a workgroup.",
                            "Workgroup or Domain", MB_OK | MB_ICONINFORMATION);
                CheckRadioButton(hwnd, IDC_RADIO_WORKGROUP, IDC_RADIO_DOMAIN, IDC_RADIO_WORKGROUP);
                return TRUE;
            }
            break;
        case WM_NOTIFY: {
            LPNMHDR pnmh = (LPNMHDR)lParam;
            if (pnmh->code == PSN_SETACTIVE) {
                SendMessageA(GetParent(hwnd), PSM_SETWIZBUTTONS, 0, (LPARAM)(PSWIZB_BACK | PSWIZB_FINISH));
                return TRUE;
            } else if (pnmh->code == PSN_WIZFINISH) {
                GetDlgItemTextA(hwnd, IDC_WORKGROUP, g_ctx.workgroup, sizeof(g_ctx.workgroup));
                g_ctx.completed = true;
            }
            break;
        }
    }
    return FALSE;
}

static int CALLBACK PropSheetCallback(HWND hwndDlg, UINT uMsg, LPARAM lParam)
{
    (void)lParam;
    if (uMsg == PSCB_INITIALIZED) {
        RECT rc;
        int w, h, x, y;
        int screen_w = GetSystemMetrics(SM_CXSCREEN);
        int screen_h = GetSystemMetrics(SM_CYSCREEN);
        if (screen_w < 800) screen_w = 1024;
        if (screen_h < 600) screen_h = 768;

        SetWindowTheme(hwndDlg, L"", L"");

        GetWindowRect(hwndDlg, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        x = 240 + (screen_w - 240 - w) / 2;
        y = (screen_h - h) / 2;
        if (x < 240) x = 240;
        if (y < 40) y = 40;
        SetWindowPos(hwndDlg, HWND_TOP, x, y, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    return 0;
}

static void ShowSetupWizard(HWND hParent)
{
    PROPSHEETPAGEW psp[6];
    PROPSHEETHEADERW psh;
    int page_count = 0;

    if (g_ctx.unattended) {
        LogSetup("Unattended installation: skipping interactive wizard pages.");
        g_ctx.completed = true;
        return;
    }

    memset(psp, 0, sizeof(psp));

    #define ADD_PAGE(id, proc, title_id, subtitle_id) do { \
        psp[page_count].dwSize = sizeof(PROPSHEETPAGEW); \
        psp[page_count].dwFlags = PSP_USETITLE | PSP_USEHEADERTITLE | PSP_USEHEADERSUBTITLE; \
        psp[page_count].hInstance = g_hInstance; \
        psp[page_count].pszTemplate = MAKEINTRESOURCEW(id); \
        psp[page_count].pfnDlgProc = proc; \
        psp[page_count].pszTitle = L"Setup"; \
        psp[page_count].pszHeaderTitle = MAKEINTRESOURCEW(title_id); \
        psp[page_count].pszHeaderSubTitle = MAKEINTRESOURCEW(subtitle_id); \
        page_count++; \
    } while(0)

    ADD_PAGE(IDD_PAGE_REGIONAL, RegionalPageProc, IDS_TITLE_REGIONAL, IDS_SUBTITLE_REGIONAL);
    ADD_PAGE(IDD_PAGE_USERINFO, UserInfoPageProc, IDS_TITLE_USERINFO, IDS_SUBTITLE_USERINFO);
    ADD_PAGE(IDD_PAGE_COMPUTER, ComputerPageProc, IDS_TITLE_COMPUTER, IDS_SUBTITLE_COMPUTER);
    ADD_PAGE(IDD_PAGE_DATETIME, DateTimePageProc, IDS_TITLE_DATETIME, IDS_SUBTITLE_DATETIME);
    ADD_PAGE(IDD_PAGE_NETWORK,  NetworkPageProc,  IDS_TITLE_NETWORK,  IDS_SUBTITLE_NETWORK);
    ADD_PAGE(IDD_PAGE_WORKGRP,  WorkgrpPageProc,  IDS_TITLE_WORKGRP,  IDS_SUBTITLE_WORKGRP);

    memset(&psh, 0, sizeof(psh));
    psh.dwSize = sizeof(PROPSHEETHEADERW);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_WIZARD97 | PSH_HEADER | PSH_USECALLBACK;
    psh.pfnCallback = PropSheetCallback;
    psh.hwndParent = hParent;
    psh.hInstance = g_hInstance;
    psh.pszCaption = L"Debian GNU/Linux with WineExplorer Setup";
    psh.nPages = page_count;
    psh.nStartPage = 0;
    psh.ppsp = psp;

    PropertySheetW(&psh);
}

static void RunAutomaticSetupSteps(HWND hwnd)
{
    DWORD hw_needed = 0;
    char hw_log[128];

    /* Installing Devices (XP shows "Installing Windows" through GUI-mode setup) */
    g_ctx.install_step = 3;
    g_ctx.minutes_remaining = 32;
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    LogSetup("Stage: Installing Devices");

    WexHardwareList(NULL, 0, &hw_needed);
    snprintf(hw_log, sizeof(hw_log), "Detected hardware devices size: %lu bytes", hw_needed);
    LogSetup(hw_log);
    PumpEvents(2000);

    /* Installing Network */
    g_ctx.install_step = 3;
    g_ctx.minutes_remaining = 25;
    g_ctx.panel_index = (g_ctx.panel_index + 1) % g_panelCount;
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    LogSetup("Stage: Installing Network");
    WexNetEnable();
    PumpEvents(2000);

    /* Step 3: Installing Debian & Wine / Copying and configuring components */
    g_ctx.install_step = 3;
    g_ctx.minutes_remaining = 10;
    g_ctx.panel_index = (g_ctx.panel_index + 1) % g_panelCount;
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    LogSetup("Stage: Copying components");
    SaveSettings(hwnd);
    PumpEvents(2000);

    /* Step 4: Finalizing installation */
    g_ctx.install_step = 4;
    g_ctx.minutes_remaining = 1;
    g_ctx.panel_index = (g_ctx.panel_index + 1) % g_panelCount;
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    LogSetup("Stage: Finalizing Installation");
    PumpEvents(2000);

    /* The next stage is written by the runner (wex-gui-setup.sh): the machine's files are not made yet. */
    LogSetup("GUI Setup complete. Ready for OOBE.");
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASSA wc;
    int screen_w, screen_h;
    FILE *fdone;

    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    g_hInstance = hInstance;
    SetThemeAppProperties(0);
    {
        INITCOMMONCONTROLSEX iccex;
        iccex.dwSize = sizeof(iccex);
        iccex.dwICC = ICC_DATE_CLASSES | ICC_UPDOWN_CLASS | ICC_WIN95_CLASSES;
        InitCommonControlsEx(&iccex);
    }

    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.owner[0] = '\0';
    snprintf(g_ctx.org, sizeof(g_ctx.org), "Home");
    snprintf(g_ctx.comp_name, sizeof(g_ctx.comp_name), "WEX-PC");
    snprintf(g_ctx.workgroup, sizeof(g_ctx.workgroup), "WORKGROUP");
    snprintf(g_ctx.timezone, sizeof(g_ctx.timezone), "Etc/UTC");
    snprintf(g_ctx.locale, sizeof(g_ctx.locale), "en_US.UTF-8");
    snprintf(g_ctx.locale_hex, sizeof(g_ctx.locale_hex), "00000409");
    g_ctx.locale_lcid = 0x0409;
    snprintf(g_ctx.klid, sizeof(g_ctx.klid), "00000409");
    g_ctx.geo_id = 244;
    g_ctx.typical_net = true;
    g_ctx.minutes_remaining = 33;
    g_ctx.install_step = 3;   /* the pages are collected under "Installing Debian & Wine", as on XP */

    LogSetup("=== WineExplorer GUI-mode Setup (setup.exe) Started ===");
    CheckUnattended();
    if (!g_ctx.unattended) {
        LoadStagedRegional();
        if (!wex_ascii_iequal(g_ctx.klid, "00000409"))
            ApplyKeyboardNow(wex_find_keyboard_by_klid(g_ctx.klid));
    }

    /* Register and create Billboard Window */
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = BillboardWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "WexSetupBillboard";
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    RegisterClassA(&wc);

    screen_w = GetSystemMetrics(SM_CXSCREEN);
    screen_h = GetSystemMetrics(SM_CYSCREEN);
    if (screen_w < 800) screen_w = 1024;
    if (screen_h < 600) screen_h = 768;

    g_hBillboard = CreateWindowExA(
        0, "WexSetupBillboard", "Debian GNU/Linux with WineExplorer Setup",
        WS_POPUP | WS_VISIBLE, 0, 0, screen_w, screen_h,
        NULL, NULL, hInstance, NULL
    );

    UpdateWindow(g_hBillboard);
    PumpEvents(500);

    /* Show Interactive Wizard (or skip if unattended) */
    ShowSetupWizard(g_hBillboard);

    /* Continue automatic stages */
    RunAutomaticSetupSteps(g_hBillboard);
    SecureZeroMemory(g_ctx.admin_pass, sizeof(g_ctx.admin_pass));

    DestroyWindow(g_hBillboard);

    /* Signal completion to runner script */
    fdone = fopen("Z:\\etc\\wineexplorer\\setup\\stage-gui-done", "w");
    if (!fdone) fdone = fopen("/etc/wineexplorer/setup/stage-gui-done", "w");
    if (fdone) {
        fprintf(fdone, "done\n");
        fclose(fdone);
    }

    return 0;
}
