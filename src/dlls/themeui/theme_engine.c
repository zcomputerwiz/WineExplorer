/*
 * WineExplorer Desktop Environment - Theme Engine Implementation
 *
 * Implements complete theme loading and rendering compatible with Windows XP/2003
 * and earlier themes (.theme, .msstyles, system colors, wallpapers, desktop icons, sounds).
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <uxtheme.h>
#include <vsstyle.h>

#include "wine/debug.h"
#include "wextheme.h"
#include "wexres.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

static THEME_CONFIG current_theme;
void theme_cleanup(void);
static HWND main_window = NULL;

/* uxtheme's unnamed exports, as used by themeui.dll on Windows */
typedef HRESULT (WINAPI *pfnOpenThemeFile)(LPCWSTR, LPCWSTR, LPCWSTR, HANDLE *, DWORD);
typedef HRESULT (WINAPI *pfnCloseThemeFile)(HANDLE);
typedef HRESULT (WINAPI *pfnApplyTheme)(HANDLE, char *, HWND);

static const WCHAR themes_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes";


/* System color name to index mapping */
typedef struct _COLOR_MAP
{
    const WCHAR *name;
    int index;
} COLOR_MAP;

static const COLOR_MAP color_table[] =
{
    { L"Scrollbar",           COLOR_SCROLLBAR },
    { L"Background",          COLOR_BACKGROUND },
    { L"ActiveTitle",         COLOR_ACTIVECAPTION },
    { L"InactiveTitle",       COLOR_INACTIVECAPTION },
    { L"Menu",                COLOR_MENU },
    { L"Window",              COLOR_WINDOW },
    { L"WindowFrame",         COLOR_WINDOWFRAME },
    { L"MenuText",            COLOR_MENUTEXT },
    { L"WindowText",          COLOR_WINDOWTEXT },
    { L"TitleText",           COLOR_CAPTIONTEXT },
    { L"ActiveBorder",        COLOR_ACTIVEBORDER },
    { L"InactiveBorder",      COLOR_INACTIVEBORDER },
    { L"AppWorkspace",        COLOR_APPWORKSPACE },
    { L"Hilight",             COLOR_HIGHLIGHT },
    { L"HilightText",         COLOR_HIGHLIGHTTEXT },
    { L"ButtonFace",          COLOR_BTNFACE },
    { L"ButtonShadow",        COLOR_BTNSHADOW },
    { L"GrayText",            COLOR_GRAYTEXT },
    { L"ButtonText",          COLOR_BTNTEXT },
    { L"InactiveTitleText",   COLOR_INACTIVECAPTIONTEXT },
    { L"ButtonHilight",       COLOR_BTNHIGHLIGHT },
    { L"ButtonDkShadow",      COLOR_3DDKSHADOW },
    { L"ButtonLight",         COLOR_3DLIGHT },
    { L"InfoText",            COLOR_INFOTEXT },
    { L"InfoWindow",          COLOR_INFOBK },
    { L"HotTrackingColor",    COLOR_HOTLIGHT },
    { L"GradientActiveTitle", COLOR_GRADIENTACTIVECAPTION },
    { L"GradientInactiveTitle", COLOR_GRADIENTINACTIVECAPTION },
    { L"MenuHilight",         COLOR_MENUHILIGHT },
    { L"MenuBar",             COLOR_MENUBAR }
};

#define COLOR_TABLE_SIZE (sizeof(color_table) / sizeof(color_table[0]))

static void expand_theme_path(const WCHAR *src, WCHAR *dst, DWORD dst_len)
{
    static const struct { const WCHAR *name, *folder; } vars[] =
    {
        { L"%ResourceDir%", L"\\Resources" }, { L"%WinDir%", L"" }, { L"%SystemRoot%", L"" },
    };
    WCHAR temp[MAX_PATH], windir[MAX_PATH];
    const WCHAR *folder = NULL, *rest = src;
    unsigned int i;
    DWORD len;

    /* the variables theme files start their paths with */
    for (i = 0; i < ARRAY_SIZE(vars) && !folder; i++)
    {
        if (wcsnicmp(src, vars[i].name, lstrlenW(vars[i].name))) continue;
        folder = vars[i].folder;
        rest = src + lstrlenW(vars[i].name);
    }

    /* a theme file comes from anywhere: a path that is too long is dropped, not written past the buffer */
    dst[0] = 0;
    if (folder)
    {
        GetWindowsDirectoryW(windir, MAX_PATH);
        if (lstrlenW(windir) + lstrlenW(folder) + 1 + lstrlenW(rest) >= MAX_PATH) return;
        lstrcpyW(temp, windir);
        lstrcatW(temp, folder);
        if (*rest != L'\\' && *rest != L'/') lstrcatW(temp, L"\\");
        lstrcatW(temp, rest);
        src = temp;
    }
    len = ExpandEnvironmentStringsW(src, dst, dst_len);
    if (!len || len > dst_len) dst[0] = 0;
}

static BOOL parse_rgb_string(const WCHAR *str, COLORREF *out_color)
{
    int r = 0, g = 0, b = 0;
    if (swscanf(str, L"%d %d %d", &r, &g, &b) == 3)
    {
        *out_color = RGB(r, g, b);
        return TRUE;
    }
    return FALSE;
}

BOOL theme_resolve_path(const WCHAR *in_path, WCHAR *out_path, DWORD out_len)
{
    WCHAR windir[MAX_PATH];
    WCHAR candidate[MAX_PATH];
    DWORD attrs;

    if (!in_path || !*in_path || !out_path || !out_len) return FALSE;

    /* Check if already a full/valid path */
    attrs = GetFileAttributesW(in_path);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        GetFullPathNameW(in_path, out_len, out_path, NULL);
        return TRUE;
    }

    GetWindowsDirectoryW(windir, MAX_PATH);

    /* 1. %WinDir%\Resources\Themes\<Name>\<Name>.theme */
    swprintf(candidate, MAX_PATH, L"%ls\\Resources\\Themes\\%ls\\%ls.theme", windir, in_path, in_path);
    attrs = GetFileAttributesW(candidate);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        lstrcpynW(out_path, candidate, out_len);
        return TRUE;
    }

    /* 2. %WinDir%\Resources\Themes\<Name>.theme */
    swprintf(candidate, MAX_PATH, L"%ls\\Resources\\Themes\\%ls.theme", windir, in_path);
    attrs = GetFileAttributesW(candidate);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        lstrcpynW(out_path, candidate, out_len);
        return TRUE;
    }

    /* 3. If in_path already contains .theme: %WinDir%\Resources\Themes\<in_path> */
    swprintf(candidate, MAX_PATH, L"%ls\\Resources\\Themes\\%ls", windir, in_path);
    attrs = GetFileAttributesW(candidate);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        lstrcpynW(out_path, candidate, out_len);
        return TRUE;
    }

    /* 4. Check user themes in %APPDATA%\Microsoft\Windows\Themes */
    {
        WCHAR appdata[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata)))
        {
            swprintf(candidate, MAX_PATH, L"%ls\\Microsoft\\Windows\\Themes\\%ls\\%ls.theme", appdata, in_path, in_path);
            attrs = GetFileAttributesW(candidate);
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
            {
                lstrcpynW(out_path, candidate, out_len);
                return TRUE;
            }

            swprintf(candidate, MAX_PATH, L"%ls\\Microsoft\\Windows\\Themes\\%ls.theme", appdata, in_path);
            attrs = GetFileAttributesW(candidate);
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
            {
                lstrcpynW(out_path, candidate, out_len);
                return TRUE;
            }

            swprintf(candidate, MAX_PATH, L"%ls\\Microsoft\\Windows\\Themes\\%ls", appdata, in_path);
            attrs = GetFileAttributesW(candidate);
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
            {
                lstrcpynW(out_path, candidate, out_len);
                return TRUE;
            }
        }
    }

    return FALSE;
}

BOOL theme_load_file(const WCHAR *path, THEME_CONFIG *cfg)
{
    WCHAR resolved[MAX_PATH];
    WCHAR buffer[MAX_PATH];
    unsigned int i;

    if (!path || !cfg) return FALSE;
    if (theme_resolve_path(path, resolved, MAX_PATH))
        path = resolved;
    else
    {
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        {
            if (GetFullPathNameW(path, MAX_PATH, resolved, NULL))
                path = resolved;
        }
    }

    memset(cfg, 0, sizeof(*cfg));
    lstrcpynW(cfg->theme_path, path, MAX_PATH);

    /* Theme Display Name */
    GetPrivateProfileStringW(L"Theme", L"DisplayName", L"", buffer, MAX_PATH, path);
    if (buffer[0] != '@' || FAILED(SHLoadIndirectString(buffer, cfg->display_name, ARRAY_SIZE(cfg->display_name), NULL)))
        lstrcpynW(cfg->display_name, buffer[0] ? buffer : PathFindFileNameW(path), ARRAY_SIZE(cfg->display_name));

    /* [VisualStyles] */
    GetPrivateProfileStringW(L"VisualStyles", L"Path", L"",
                             buffer, MAX_PATH, path);
    if (buffer[0])
    {
        expand_theme_path(buffer, cfg->msstyles_path, MAX_PATH);
        GetPrivateProfileStringW(L"VisualStyles", L"ColorStyle", L"NormalColor",
                                 cfg->color_style, sizeof(cfg->color_style)/sizeof(WCHAR), path);
        GetPrivateProfileStringW(L"VisualStyles", L"Size", L"NormalSize",
                                 cfg->size_name, sizeof(cfg->size_name)/sizeof(WCHAR), path);
        cfg->has_visual_styles = TRUE;
        cfg->start_menu_style = THEME_STARTMENU_TWOCOLUMN;
    }
    else
    {
        cfg->has_visual_styles = FALSE;
        cfg->start_menu_style = THEME_STARTMENU_CLASSIC;
    }

    /* [Control Panel\Desktop] */
    GetPrivateProfileStringW(L"Control Panel\\Desktop", L"Wallpaper", L"",
                             buffer, MAX_PATH, path);
    expand_theme_path(buffer, cfg->wallpaper_path, MAX_PATH);
    cfg->tile_wallpaper = GetPrivateProfileIntW(L"Control Panel\\Desktop", L"TileWallpaper", 0, path);
    cfg->wallpaper_style = GetPrivateProfileIntW(L"Control Panel\\Desktop", L"WallpaperStyle",
                                                cfg->tile_wallpaper ? WALLPAPER_STYLE_TILE : WALLPAPER_STYLE_STRETCH, path);

    /* [Control Panel\Colors] */
    cfg->num_colors = 0;
    for (i = 0; i < COLOR_TABLE_SIZE; i++)
    {
        WCHAR color_val[64];
        GetPrivateProfileStringW(L"Control Panel\\Colors", color_table[i].name, L"",
                                 color_val, sizeof(color_val)/sizeof(WCHAR), path);
        if (color_val[0])
        {
            COLORREF cr;
            if (parse_rgb_string(color_val, &cr))
            {
                cfg->color_indices[cfg->num_colors] = color_table[i].index;
                cfg->color_values[cfg->num_colors] = cr;
                cfg->num_colors++;
            }
        }
    }
    cfg->has_custom_colors = (cfg->num_colors > 0);

    /* Sound events */
    GetPrivateProfileStringW(L"AppEvents\\Schemes\\Apps\\.Default\\WindowsLogon\\.Current",
                             L"DefaultValue", L"", buffer, MAX_PATH, path);
    expand_theme_path(buffer, cfg->sounds.logon, MAX_PATH);

    GetPrivateProfileStringW(L"AppEvents\\Schemes\\Apps\\.Default\\WindowsLogoff\\.Current",
                             L"DefaultValue", L"", buffer, MAX_PATH, path);
    expand_theme_path(buffer, cfg->sounds.logoff, MAX_PATH);

    GetPrivateProfileStringW(L"AppEvents\\Schemes\\Apps\\.Default\\SystemStart\\.Current",
                             L"DefaultValue", L"", buffer, MAX_PATH, path);
    expand_theme_path(buffer, cfg->sounds.startup, MAX_PATH);

    GetPrivateProfileStringW(L"AppEvents\\Schemes\\Apps\\.Default\\SystemExit\\.Current",
                             L"DefaultValue", L"", buffer, MAX_PATH, path);
    expand_theme_path(buffer, cfg->sounds.shutdown, MAX_PATH);

    TRACE("Loaded theme: %s (visual styles: %d, colors: %d, wallpaper: %s)\n",
          debugstr_w(cfg->display_name), cfg->has_visual_styles, cfg->num_colors, debugstr_w(cfg->wallpaper_path));

    return TRUE;
}

/* Write every "section = value" pair of the theme's registry-like sections under HKCU.  Theme files carry
 * AppEvents (sounds), CLSID (desktop icons) and Control Panel (cursors, desktop) data that Windows imports as-is. */
static void apply_registry_section(const WCHAR *path, const WCHAR *section, const WCHAR *root, BOOL expand_values)
{
    WCHAR *names = HeapAlloc(GetProcessHeap(), 0, 8192 * sizeof(WCHAR));
    WCHAR full[MAX_PATH], value[MAX_PATH], exp[MAX_PATH];
    const WCHAR *n;
    HKEY key;

    if (!names) return;
    if (root[0]) swprintf(full, MAX_PATH, L"%s\\%s", root, section);
    else lstrcpynW(full, section, MAX_PATH);
    if (GetPrivateProfileStringW(section, NULL, L"", names, 8192, path) &&
        !RegCreateKeyExW(HKEY_CURRENT_USER, full, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
    {
        for (n = names; *n; n += lstrlenW(n) + 1)
        {
            const WCHAR *name = n;
            GetPrivateProfileStringW(section, n, L"", value, MAX_PATH, path);
            if (!wcscmp(n, L"DefaultValue")) name = L"";
            else if (!wcsicmp(n, L"DefaultValue.MUI") || wcsstr(n, L".MUI")) continue;
            if (expand_values)
            {
                expand_theme_path(value, exp, MAX_PATH);
                RegSetValueExW(key, name, 0, REG_EXPAND_SZ, (const BYTE *)exp, (lstrlenW(exp) + 1) * sizeof(WCHAR));
            }
            else
                RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (lstrlenW(value) + 1) * sizeof(WCHAR));
        }
        RegCloseKey(key);
    }
    HeapFree(GetProcessHeap(), 0, names);
}

static void apply_registry_sections(const WCHAR *path)
{
    WCHAR *sections = HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    const WCHAR *sec;
    BOOL has_cursors = FALSE;

    if (!sections) return;
    GetPrivateProfileSectionNamesW(sections, 32768, path);
    for (sec = sections; *sec; sec += lstrlenW(sec) + 1)
    {
        if (!wcsnicmp(sec, L"AppEvents\\", 10))
            apply_registry_section(path, sec, L"", TRUE);
        else if (!wcsnicmp(sec, L"CLSID\\", 6))
            apply_registry_section(path, sec, L"Software\\Classes", TRUE);
        else if (!wcsicmp(sec, L"Control Panel\\Cursors"))
        {
            apply_registry_section(path, sec, L"", TRUE);
            has_cursors = TRUE;
        }
        else if (!wcsicmp(sec, L"Control Panel\\Colors"))
            apply_registry_section(path, sec, L"", FALSE);
    }
    if (!has_cursors)
    {
        HKEY key;
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_SET_VALUE, &key))
        {
            static const WCHAR * const cursor_names[] = {
                L"Arrow", L"Help", L"AppStarting", L"Wait", L"Crosshair", L"IBeam",
                L"NWPen", L"No", L"SizeNS", L"SizeWE", L"SizeNWSE", L"SizeNESW",
                L"SizeAll", L"UpArrow", L"Hand", L""
            };
            int i;
            for (i = 0; i < ARRAY_SIZE(cursor_names); i++)
                RegSetValueExW(key, cursor_names[i], 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
            RegCloseKey(key);
        }
    }
    HeapFree(GetProcessHeap(), 0, sections);
}

/* DWM frame style and colorization from the theme file (DWM P13) */
static void apply_dwm_settings(const WCHAR *path)
{
    WCHAR value[64];
    DWORD frame_style = 3;
    HKEY key;

    /* [WineExplorer] FrameStyle: "aero"/"1" = Vista/7 glass; "flat8"/"2" = opaque accent; "modern"/"0" = Windows 10/11.
     * A theme without one keeps the frames of its visual style, or Classic's, as XP's themes do. */
    GetPrivateProfileStringW(L"WineExplorer", L"FrameStyle", L"", value, sizeof(value)/sizeof(WCHAR), path);
    if (!wcsicmp(value, L"aero") || !wcscmp(value, L"1")) frame_style = 1;
    else if (!wcsicmp(value, L"flat8") || !wcscmp(value, L"2")) frame_style = 2;
    else if (!wcsicmp(value, L"modern") || !wcscmp(value, L"0")) frame_style = 0;
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
    {
        RegSetValueExW(key, L"DwmFrameStyle", 0, REG_DWORD, (const BYTE *)&frame_style, sizeof(frame_style));
        RegCloseKey(key);
    }

    /* [VisualStyles] ColorizationColor: hex like "0X6B74B8FC". A theme without one takes back what the theme before it
     * set (visual audit, row 25), but not a colour the user or a program chose since. */
    GetPrivateProfileStringW(L"VisualStyles", L"ColorizationColor", L"", value, sizeof(value)/sizeof(WCHAR), path);
    if (!value[0])
    {
        DWORD color, set_by_theme, size = sizeof(DWORD);

        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"ThemeColorizationColor", RRF_RT_REG_DWORD,
                         NULL, &set_by_theme, &size))
            set_by_theme = 0x6B74B8FC; /* AeroOpen's, applied before this value was kept */
        size = sizeof(DWORD);
        if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"ColorizationColor", RRF_RT_REG_DWORD,
                          NULL, &color, &size) && color == set_by_theme)
            RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"ColorizationColor");
    }
    else
    {
        const WCHAR *start = value;
        DWORD color;
        WCHAR *end;

        if (value[0] == L'0' && (value[1] == L'x' || value[1] == L'X')) start += 2;
        color = wcstoul(start, &end, 16);
        if (end != start && *end == 0 &&
            !RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
        {
            RegSetValueExW(key, L"ColorizationColor", 0, REG_DWORD, (const BYTE *)&color, sizeof(color));
            RegCloseKey(key);
            RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"ThemeColorizationColor", REG_DWORD,
                            &color, sizeof(color));
        }
    }
}

/* [VisualStyles] HighContrast: 1 to 4 for the names Windows knows, 0 or nothing for a theme that is not one of high contrast */
static const WCHAR *const high_contrast_schemes[] =
{
    NULL, L"High Contrast #1", L"High Contrast #2", L"High Contrast Black", L"High Contrast White"
};
static const WCHAR high_contrast_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\HighContrast";

static int theme_high_contrast(const WCHAR *path)
{
    int scheme = *path ? GetPrivateProfileIntW(L"VisualStyles", L"HighContrast", 0, path) : 0;

    return scheme > 0 && scheme < (int)ARRAY_SIZE(high_contrast_schemes) ? scheme : 0;
}

static void read_current_theme(WCHAR *path)
{
    DWORD size = MAX_PATH * sizeof(WCHAR);

    if (RegGetValueW(HKEY_CURRENT_USER, themes_key, L"CurrentTheme", RRF_RT_REG_SZ, NULL, path, &size)) path[0] = 0;
}

/* The flag that programs ask for follows the theme, and the theme before it is kept for the way back. "old" is the theme until now. */
static void apply_high_contrast_flag(const WCHAR *path, const WCHAR *old)
{
    HIGHCONTRASTW info = { sizeof(info) };
    int scheme = theme_high_contrast(path);

    if (scheme && *old && !theme_high_contrast(old))
        RegSetKeyValueW(HKEY_CURRENT_USER, high_contrast_key, L"Pre-High Contrast Scheme", REG_SZ, old, (lstrlenW(old) + 1) * sizeof(WCHAR));
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(info), &info, 0)) return;
    if (!(info.dwFlags & HCF_HIGHCONTRASTON) == !scheme &&
        (!scheme || (info.lpszDefaultScheme && !wcscmp(info.lpszDefaultScheme, high_contrast_schemes[scheme])))) return;
    if (scheme)
    {
        info.dwFlags |= HCF_HIGHCONTRASTON;
        info.lpszDefaultScheme = (WCHAR *)high_contrast_schemes[scheme];
    }
    else info.dwFlags &= ~HCF_HIGHCONTRASTON;
    SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(info), &info, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

/* The sizes of Windows 11, which keeps them in high contrast; other themes without a visual style have those of Windows Classic. The
 * sizes until now, in pixels at the system's DPI, are kept for the next theme that is not one of high contrast, and so are the colours,
 * because a theme file does not have to name them all. */
static void switch_high_contrast_look(BOOL on, BOOL save)
{
    NONCLIENTMETRICSW metrics = { sizeof(metrics) };
    int dpi = GetDpiForSystem(), indices[COLOR_MENUBAR + 1], i;
    int sizes[6];   /* the DPI, border, captions, scroll bars */
    COLORREF colors[COLOR_MENUBAR + 1];
    DWORD size = sizeof(sizes), colors_size = sizeof(colors);

    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0x80000000 /* SPIF_WINE_SET_HEIGHTS */)) return;
    if (on)
    {
        int old[6] = { dpi, metrics.iBorderWidth, metrics.iCaptionHeight, metrics.iSmCaptionHeight, metrics.iScrollWidth, metrics.iScrollHeight };

        for (i = 0; i < (int)ARRAY_SIZE(colors); i++) colors[i] = GetSysColor(i);
        if (save)
        {
            RegSetKeyValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineSizes", REG_BINARY, old, sizeof(old));
            RegSetKeyValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineColors", REG_BINARY, colors, sizeof(colors));
        }
        metrics.iBorderWidth = MulDiv(5, dpi, 96);   /* with the padding, which programs see as a part of the frame here */
        metrics.iCaptionHeight = metrics.iSmCaptionHeight = MulDiv(22, dpi, 96);
        metrics.iScrollWidth = metrics.iScrollHeight = MulDiv(17, dpi, 96);
    }
    else
    {
        if (!RegGetValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineColors", RRF_RT_REG_BINARY, NULL, colors, &colors_size) &&
            colors_size == sizeof(colors))
        {
            for (i = 0; i < (int)ARRAY_SIZE(colors); i++) indices[i] = i;
            SetSysColors(ARRAY_SIZE(colors), indices, colors);
            RegDeleteKeyValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineColors");
        }
        if (RegGetValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineSizes", RRF_RT_REG_BINARY, NULL, sizes, &size) ||
            size != sizeof(sizes) || sizes[0] <= 0) return;
        metrics.iBorderWidth = MulDiv(sizes[1], dpi, sizes[0]);
        metrics.iCaptionHeight = MulDiv(sizes[2], dpi, sizes[0]);
        metrics.iSmCaptionHeight = MulDiv(sizes[3], dpi, sizes[0]);
        metrics.iScrollWidth = MulDiv(sizes[4], dpi, sizes[0]);
        metrics.iScrollHeight = MulDiv(sizes[5], dpi, sizes[0]);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, high_contrast_key, L"WineSizes");
    }
    SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(metrics), &metrics, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

/* A program switched high contrast with SystemParametersInfo: the shell applies the theme for it, or the one before. */
BOOL theme_follow_high_contrast(void)
{
    HIGHCONTRASTW info = { sizeof(info) };
    WCHAR current[MAX_PATH], path[MAX_PATH];
    DWORD size = sizeof(path);
    int scheme;

    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(info), &info, 0)) return FALSE;
    read_current_theme(current);
    scheme = theme_high_contrast(current);
    if (info.dwFlags & HCF_HIGHCONTRASTON)
    {
        BOOL white = info.lpszDefaultScheme && (!wcscmp(info.lpszDefaultScheme, high_contrast_schemes[4]));

        /* a theme file may have one of the other two names */
        if (scheme && info.lpszDefaultScheme && !wcscmp(info.lpszDefaultScheme, high_contrast_schemes[scheme])) return FALSE;
        if (scheme == (white ? 4 : 3)) return FALSE;
        return theme_apply_file(white ? L"HighContrastWhite" : L"HighContrastBlack");
    }
    if (!scheme) return FALSE;
    if (RegGetValueW(HKEY_CURRENT_USER, high_contrast_key, L"Pre-High Contrast Scheme", RRF_RT_REG_SZ, NULL, path, &size) || !path[0] ||
        theme_high_contrast(path)) lstrcpyW(path, L"Luna");
    return theme_apply_file(path) || theme_apply_file(L"Classic");
}

static BOOL CALLBACK post_theme_changed_child(HWND hwnd, LPARAM lparam)
{
    PostMessageW(hwnd, WM_THEMECHANGED, 0, 0);
    return TRUE;
}

static BOOL CALLBACK post_theme_changed(HWND hwnd, LPARAM lparam)
{
    PostMessageW(hwnd, WM_THEMECHANGED, 0, 0);
    EnumChildWindows(hwnd, post_theme_changed_child, 0);
    return TRUE;
}

/* The colours of a theme without a visual style. uxtheme has told all windows of the change before they are set, and a control that
 * was quick has read the colours from before the first theme, so the windows are told again when that made a difference. */
static void apply_classic_colors(THEME_CONFIG *cfg)
{
    BOOL changed = FALSE;
    int i;

    for (i = 0; i < cfg->num_colors; i++) if (GetSysColor(cfg->color_indices[i]) != cfg->color_values[i]) changed = TRUE;
    SetSysColors(cfg->num_colors, cfg->color_indices, cfg->color_values);
    if (changed) EnumWindows(post_theme_changed, 0);
}

BOOL theme_apply(THEME_CONFIG *cfg)
{
    WCHAR old_theme[MAX_PATH];
    HMODULE huxtheme;
    HKEY hkey;

    if (!cfg) return FALSE;

    /* Reject an unavailable style before changing the active theme registry or
     * shell resources. Display Properties must not silently apply Classic. */
    if (cfg->has_visual_styles && cfg->msstyles_path[0])
    {
        HANDLE file = NULL;
        HRESULT hr = E_FAIL;
        huxtheme = LoadLibraryW(L"uxtheme.dll");
        if (huxtheme)
        {
            pfnOpenThemeFile open_file = (pfnOpenThemeFile)GetProcAddress(huxtheme, (LPCSTR)2);
            pfnCloseThemeFile close_file = (pfnCloseThemeFile)GetProcAddress(huxtheme, (LPCSTR)3);
            if (open_file && close_file)
            {
                hr = open_file(cfg->msstyles_path, cfg->color_style, cfg->size_name, &file, 0);
                if (SUCCEEDED(hr)) close_file(file);
            }
            FreeLibrary(huxtheme);
        }
        if (FAILED(hr)) return FALSE;
    }

    read_current_theme(old_theme);
    /* before a visual style keeps the sizes it finds for the way back to a theme without one */
    if (theme_high_contrast(old_theme) && !theme_high_contrast(cfg->theme_path)) switch_high_contrast_look(FALSE, FALSE);

    /* Remember the theme first (Windows keeps the active theme in HKCU\\...\\Themes) */
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, themes_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &hkey, NULL))
    {
        RegSetValueExW(hkey, L"CurrentTheme", 0, REG_SZ, (const BYTE *)cfg->theme_path, (lstrlenW(cfg->theme_path) + 1) * sizeof(WCHAR));
        RegCloseKey(hkey);
    }

    /* DWM settings before WM_THEMECHANGED, so windows see the new values when they repaint */
    apply_dwm_settings(cfg->theme_path);
    apply_high_contrast_flag(cfg->theme_path, old_theme);

    /* shell32's icons follow the theme's icon pack; written before WM_THEMECHANGED goes out, which reloads them */
    shellres_reset();
    shellres_sync_shell_icons();

    /* 1. Visual style: open the msstyles file and make it the active style (uxtheme also applies the style's own
     *    colors, fonts and sizes and broadcasts WM_THEMECHANGED).  No style = Windows Classic. */
    huxtheme = LoadLibraryW(L"uxtheme.dll");
    if (huxtheme)
    {
        pfnOpenThemeFile pOpen = (pfnOpenThemeFile)GetProcAddress(huxtheme, (LPCSTR)2);
        pfnCloseThemeFile pClose = (pfnCloseThemeFile)GetProcAddress(huxtheme, (LPCSTR)3);
        pfnApplyTheme pApply = (pfnApplyTheme)GetProcAddress(huxtheme, (LPCSTR)4);

        if (pOpen && pClose && pApply)
        {
            HANDLE file = NULL;
            if (cfg->has_visual_styles && cfg->msstyles_path[0])
            {
                HRESULT hr = pOpen(cfg->msstyles_path, cfg->color_style, cfg->size_name, &file, 0);
                if (SUCCEEDED(hr))
                {
                    pApply(file, NULL, NULL);
                    pClose(file);
                }
                else
                {
                    WARN("could not open visual style %s: %#lx\n", debugstr_w(cfg->msstyles_path), hr);
                    cfg->has_visual_styles = FALSE;
                    pApply(NULL, NULL, NULL);
                }
            }
            else
                pApply(NULL, NULL, NULL);
        }
        FreeLibrary(huxtheme);
    }

    /* 2. System colors from the theme (the visual style supplies its own; Classic needs these) */
    if (cfg->has_custom_colors && cfg->num_colors > 0 && !cfg->has_visual_styles)
    {
        /* also from one high contrast theme to the other: ApplyTheme has put back the sizes from before the last visual style */
        if (theme_high_contrast(cfg->theme_path)) switch_high_contrast_look(TRUE, !theme_high_contrast(old_theme));
        apply_classic_colors(cfg);
    }

    /* 3. Sounds, desktop icons and cursors */
    apply_registry_sections(cfg->theme_path);
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));

    /* 4. Wallpaper */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_SET_VALUE, &hkey) == ERROR_SUCCESS)
    {
        WCHAR style_str[16];
        WCHAR tile_str[16];

        swprintf(style_str, 16, L"%d", cfg->wallpaper_style);
        swprintf(tile_str, 16, L"%d", cfg->tile_wallpaper ? 1 : 0);

        RegSetValueExW(hkey, L"WallpaperStyle", 0, REG_SZ, (const BYTE*)style_str, (lstrlenW(style_str)+1)*sizeof(WCHAR));
        RegSetValueExW(hkey, L"TileWallpaper", 0, REG_SZ, (const BYTE*)tile_str, (lstrlenW(tile_str)+1)*sizeof(WCHAR));
        RegCloseKey(hkey);
    }
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, cfg->wallpaper_path[0] ? (void *)cfg->wallpaper_path : (void *)L"",
                          SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);

    memcpy(&current_theme, cfg, sizeof(THEME_CONFIG));
    return TRUE;
}

void theme_get_current(THEME_CONFIG *config)
{
    *config = current_theme;
}

BOOL theme_apply_file(const WCHAR *path)
{
    THEME_CONFIG config;
    WCHAR resolved[MAX_PATH];
    DWORD attrs;
    HWND tray;

    if (!path || !*path) return FALSE;
    if (theme_resolve_path(path, resolved, MAX_PATH))
        path = resolved;

    attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    if (!theme_load_file(path, &config) || !theme_apply(&config)) return FALSE;
    /* Reload the shell after all registry sections and wallpaper are applied. */
    if ((tray = FindWindowW(L"Shell_TrayWnd", NULL))) PostMessageW(tray, WM_THEMECHANGED, 0, 0);
    return TRUE;
}

void theme_set_start_menu_style(int style)
{
    current_theme.start_menu_style = style;
}

/* Whether the shell is drawn with the visual style. A style for controls only has no parts for the taskbar;
 * the shell looks as with Windows Classic then. Asking is needed: "Start::Button" of such a style is a push button. */
BOOL theme_is_visual_styles_active(void)
{
    HTHEME theme;
    BOOL ret;

    if (!IsThemeActive() || !(theme = OpenThemeData(NULL, L"TaskBar"))) return FALSE;
    ret = IsThemePartDefined(theme, TBP_BACKGROUNDBOTTOM, 0);
    CloseThemeData(theme);
    return ret;
}

/* As measured on Windows XP: Windows Classic, high contrast and styles for controls only */
static const THEME_TASKBAR_SIZES classic_sizes =
{
    .first_row = 28, .row_pitch = 26, .sizing_border = 0,
    .start_left = 1, .start_top = 3, .start_less = 5, .start_gap = 7,
    .plate_top = 3, .plate_height = 22,
    .button_width = 160, .button_min_width = 40, .button_gap = 2, .button_icon = 16, .button_margin = 4,
    .active_bold = TRUE, .active_shift = TRUE,
    .gripper = 12, .band_gap = 0, .band_end = 2, .band_margin = 3,
    .toolbar_button = 23, .toolbar_icon = 16, .toolbar_margin = 3, .toolbar_chevron = 13,
    .tray_margin = 2, .tray_gap = 4, .clock_width = 64,
};

/* Luna, and every style that draws the taskbar. The pictures of the buttons have their own margins and cover the whole row. */
static const THEME_TASKBAR_SIZES styled_sizes =
{
    .first_row = 30, .row_pitch = 30, .sizing_border = 4,
    .start_left = 0, .start_top = 0, .start_less = 0, .start_gap = 4,
    .plate_top = 0, .plate_height = 30,
    .button_width = 160, .button_min_width = 40, .button_gap = 2, .button_icon = 16, .button_margin = 4,
    .active_bold = TRUE, .active_shift = TRUE,
    .gripper = 9, .band_gap = 2, .band_end = 0, .band_margin = 3,
    .toolbar_button = 23, .toolbar_icon = 16, .toolbar_margin = 3, .toolbar_chevron = 13,
    .tray_margin = 2, .tray_gap = 4, .clock_width = 64,
};

/* A style that names the height of the bar (Fluent), as measured on Windows 11 (docs/FLUENT_TASKBAR.md). A button reacts to the
 * mouse down to the edge of the screen, its plate is smaller. The height itself comes from the style. */
static THEME_TASKBAR_SIZES modern_sizes =
{
    .sizing_border = 0,
    .start_left = 0, .start_top = 0, .start_less = 0, .start_gap = 0, .start_width = 55, .start_lead = 10, .start_icon = 24,
    .plate_top = 0, .plate_side = 2, .plate_edge = 4,
    .button_width = 180, .button_min_width = 44, .button_gap = 0, .button_icon = 24, .button_margin = 8,
    .active_bold = FALSE, .active_shift = FALSE,
    .mark_height = 3, .mark_active = 16, .mark_idle = 6, .mark_attention = 32,
    .gripper = 9, .band_gap = 4, .band_end = 0, .band_margin = 0,
    .toolbar_button = 44, .toolbar_icon = 24, .toolbar_margin = 10, .toolbar_chevron = 24,
    .tray_icon = 32, .tray_margin = 0, .tray_gap = 0, .clock_width = 70, .clock_date = TRUE,
};

static const THEME_TASKBAR_SIZES *taskbar_sizes;
static BOOL start_panel;     /* the style draws the Start menu with two columns */

/* the height of the bar in pixels at 96 DPI, 0 when the style does not name it */
int theme_bar_height(void)
{
    HTHEME theme = theme_open(NULL, L"TaskBar");
    int height = 0;

    if (!theme) return 0;
    if (FAILED(GetThemeMetric(theme, NULL, TBP_BACKGROUNDBOTTOM, 0, TMT_HEIGHT, &height)) || height < 32 || height > 96) height = 0;
    CloseThemeData(theme);
    return height;
}

static BOOL style_has_start_panel(void)
{
    HTHEME theme = theme_open(NULL, L"StartPanel");

    if (theme) CloseThemeData(theme);
    return theme != NULL;
}

static void update_taskbar_sizes(void)
{
    int height = theme_bar_height();

    start_panel = style_has_start_panel();
    if (height)
    {
        modern_sizes.first_row = modern_sizes.plate_height = height;
        modern_sizes.row_pitch = height - modern_sizes.plate_edge;      /* the plates of two rows are one edge apart */
        modern_sizes.mark_top = height - 2 * modern_sizes.plate_edge;
        taskbar_sizes = &modern_sizes;
    }
    else taskbar_sizes = theme_is_visual_styles_active() ? &styled_sizes : &classic_sizes;
}

const THEME_TASKBAR_SIZES *theme_taskbar_sizes(void)
{
    if (!taskbar_sizes) update_taskbar_sizes();
    return taskbar_sizes;
}

/* As on Windows XP, with every style that has no table of its own */
static const THEME_START_SIZES classic_start_sizes =
{
    .left_width = 190, .right_width = 190,
    .user_height = 64, .middle_height = 336, .more_height = 30, .footer_height = 40,
    .client_row = 38, .program_row = 36, .program_row_small = 26, .place_row = 24, .separator = 6,
    .client_icon = 32, .program_icon = 32, .program_icon_small = 16, .place_icon = 16,
    .icon_left = 4, .icon_gap = 6, .place_icon_gap = 6, .more_left = 4,
    .button_height = 28, .button_left = 6, .button_gap = 4, .button_right = 8, .button_space = 6,
    .bold = TRUE,
};

/* From measurements on Windows 10 and 11, docs/FLUENT_START_MENU.md, section 3 */
static const THEME_START_SIZES modern_start_sizes =
{
    .modern = TRUE,
    .left_width = 320, .right_width = 256, .left_least = 200,
    .user_height = 0, .middle_height = 336, .more_height = 57, .footer_height = 64,
    .gap = 12, .room_above = 50,
    .client_row = 40, .program_row = 40, .program_row_small = 36, .place_row = 36, .separator = 9,
    .client_icon = 24, .program_icon = 24, .program_icon_small = 24, .place_icon = 24,
    .icon_left = 12, .icon_gap = 20, .place_icon_gap = 12, .more_left = 12,
    .margin = 8, .corner = 8,
    .button_height = 40, .button_left = 8, .button_gap = 8, .button_right = 12, .button_space = 4,
    .user_icon = 32,
    .bold = FALSE,
};

const THEME_START_SIZES *theme_start_sizes(BOOL skinned)
{
    return !skinned && theme_taskbar_sizes() == &modern_sizes && start_panel ? &modern_start_sizes : &classic_start_sizes;
}

HTHEME theme_open(HWND hwnd, const WCHAR *classes)
{
    return theme_is_visual_styles_active() ? OpenThemeData(hwnd, classes) : NULL;
}

void theme_play_sound(const WCHAR *event_name)
{
    const WCHAR *sound_file = NULL;

    if (!event_name) return;

    if (!wcscmp(event_name, L"Logon"))
        sound_file = current_theme.sounds.logon;
    else if (!wcscmp(event_name, L"Logoff"))
        sound_file = current_theme.sounds.logoff;
    else if (!wcscmp(event_name, L"Startup"))
        sound_file = current_theme.sounds.startup;
    else if (!wcscmp(event_name, L"Shutdown"))
        sound_file = current_theme.sounds.shutdown;

    if (sound_file && sound_file[0])
    {
        PlaySoundW(sound_file, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
    }
}

/* The system colors are cached by every process; another process (explorer /theme) changed them in the registry.
 * Without a visual style the colors of the registry are the ones to show: take them over in this process. */
void theme_sync_colors(void)
{
    static const struct { const WCHAR *name; int index; } colors[] =
    {
        { L"Scrollbar", COLOR_SCROLLBAR }, { L"Background", COLOR_BACKGROUND }, { L"ActiveTitle", COLOR_ACTIVECAPTION },
        { L"InactiveTitle", COLOR_INACTIVECAPTION }, { L"Menu", COLOR_MENU }, { L"Window", COLOR_WINDOW },
        { L"WindowFrame", COLOR_WINDOWFRAME }, { L"MenuText", COLOR_MENUTEXT }, { L"WindowText", COLOR_WINDOWTEXT },
        { L"TitleText", COLOR_CAPTIONTEXT }, { L"ActiveBorder", COLOR_ACTIVEBORDER }, { L"InactiveBorder", COLOR_INACTIVEBORDER },
        { L"AppWorkSpace", COLOR_APPWORKSPACE }, { L"Hilight", COLOR_HIGHLIGHT }, { L"HilightText", COLOR_HIGHLIGHTTEXT },
        { L"ButtonFace", COLOR_BTNFACE }, { L"ButtonShadow", COLOR_BTNSHADOW }, { L"GrayText", COLOR_GRAYTEXT },
        { L"ButtonText", COLOR_BTNTEXT }, { L"InactiveTitleText", COLOR_INACTIVECAPTIONTEXT }, { L"ButtonHilight", COLOR_BTNHIGHLIGHT },
        { L"ButtonDkShadow", COLOR_3DDKSHADOW }, { L"ButtonLight", COLOR_3DLIGHT }, { L"InfoText", COLOR_INFOTEXT },
        { L"InfoWindow", COLOR_INFOBK },
        { L"HotTrackingColor", COLOR_HOTLIGHT }, { L"GradientActiveTitle", COLOR_GRADIENTACTIVECAPTION },
        { L"GradientInactiveTitle", COLOR_GRADIENTINACTIVECAPTION }, { L"MenuHilight", COLOR_MENUHILIGHT },
        { L"MenuBar", COLOR_MENUBAR },
    };
    static BOOL syncing;
    INT indices[ARRAY_SIZE(colors)];
    COLORREF values[ARRAY_SIZE(colors)];
    unsigned int i, n = 0;
    HKEY key;

    if (syncing || IsThemeActive()) return;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Colors", 0, KEY_READ, &key)) return;
    for (i = 0; i < ARRAY_SIZE(colors); i++)
    {
        WCHAR text[32];
        DWORD size = sizeof(text), r, g, b;
        WCHAR *end;

        if (!lstrcmpW(colors[i].name, L"ButtonAlternateFace")) continue;
        if (RegQueryValueExW(key, colors[i].name, NULL, NULL, (BYTE *)text, &size)) continue;
        r = wcstoul(text, &end, 10);
        g = wcstoul(end, &end, 10);
        b = wcstoul(end, &end, 10);
        indices[n] = colors[i].index;
        values[n++] = RGB(r, g, b);
    }
    RegCloseKey(key);
    if (!n) return;
    syncing = TRUE;
    SetSysColors(n, indices, values);
    syncing = FALSE;
}

/* read the active theme back from the registry, so the shell knows the wallpaper, icons and Start menu style */
void theme_reload(void)
{
    WCHAR path[MAX_PATH];
    DWORD size = sizeof(path);
    HKEY key;

    theme_cleanup();
    current_theme.start_menu_style = THEME_STARTMENU_CLASSIC;

    path[0] = 0;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, themes_key, 0, KEY_QUERY_VALUE, &key))
    {
        if (RegQueryValueExW(key, L"CurrentTheme", NULL, NULL, (BYTE *)path, &size)) path[0] = 0;
        RegCloseKey(key);
    }
    if (path[0] && PathFileExistsW(path))
        theme_load_file(path, &current_theme);
    if (!IsThemeActive()) current_theme.has_visual_styles = FALSE;
    update_taskbar_sizes();
    /* the panel is for a style that draws it; Aero has always had it without */
    if (!theme_is_visual_styles_active() || (taskbar_sizes == &modern_sizes && !start_panel))
        current_theme.start_menu_style = THEME_STARTMENU_CLASSIC;
}

void theme_init(HWND hwnd_main)
{
    main_window = hwnd_main;
    /* uxtheme already activated the visual style in this process */
    theme_reload();
}

void theme_cleanup(void)
{
    if (current_theme.ht_taskbar) CloseThemeData(current_theme.ht_taskbar);
    if (current_theme.ht_taskband) CloseThemeData(current_theme.ht_taskband);
    if (current_theme.ht_startbutton) CloseThemeData(current_theme.ht_startbutton);
    if (current_theme.ht_tray) CloseThemeData(current_theme.ht_tray);
    if (current_theme.ht_clock) CloseThemeData(current_theme.ht_clock);
    memset(&current_theme, 0, sizeof(current_theme));
}

/* Authentic Classic 3D Bevel & Control Drawing Helpers */

void theme_draw_classic_bevel(HDC hdc, const RECT *rc, UINT edge, UINT flags)
{
    DrawEdge(hdc, (LPRECT)rc, edge, flags);
}

void theme_draw_sunken_well(HDC hdc, const RECT *rc)
{
    /* Classic 2-pixel sunken well (used in Server 2003 taskbar notification area and clock) */
    RECT r = *rc;
    DrawEdge(hdc, &r, BDR_SUNKENOUTER, BF_RECT | BF_ADJUST);
    DrawEdge(hdc, &r, BDR_SUNKENINNER, BF_RECT);
}

void theme_draw_raised_button(HDC hdc, const RECT *rc, BOOL pressed, BOOL focused)
{
    RECT r = *rc;
    HBRUSH face_brush = GetSysColorBrush(COLOR_BTNFACE);

    FillRect(hdc, &r, face_brush);

    if (pressed)
    {
        /* Sunken button edge */
        DrawEdge(hdc, &r, EDGE_SUNKEN, BF_RECT | BF_ADJUST);
    }
    else
    {
        /* Raised 3D button edge */
        DrawEdge(hdc, &r, EDGE_RAISED, BF_RECT | BF_ADJUST);
    }

    if (focused)
    {
        InflateRect(&r, -1, -1);
        DrawFocusRect(hdc, &r);
    }
}

void theme_refresh_wallpaper(void)
{
        DWORD size; WCHAR text[16];
        /* the registry, not SPI_GETDESKWALLPAPER: user32 keeps this process's value when another process sets it */
        size = MAX_PATH * sizeof(WCHAR);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"Wallpaper", RRF_RT_REG_SZ, NULL,
                         current_theme.wallpaper_path, &size))
            SystemParametersInfoW(SPI_GETDESKWALLPAPER,MAX_PATH,current_theme.wallpaper_path,0);
        size=sizeof(text);
        if(!RegGetValueW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",L"WallpaperStyle",RRF_RT_REG_SZ,NULL,text,&size)) current_theme.wallpaper_style=wcstol(text,NULL,10);
        size=sizeof(text);
        if(!RegGetValueW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",L"TileWallpaper",RRF_RT_REG_SZ,NULL,text,&size)) current_theme.tile_wallpaper=wcstol(text,NULL,10)!=0;
}
