/*
 * Installed .theme files and their pending sample. Apply runs the shell theme engine.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "wextheme.h"
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource.h"
#include "preview.h"

#define MAX_THEMES 96
static WCHAR themes[MAX_THEMES][MAX_PATH];
static int count;
static WCHAR selected[MAX_PATH];
static BOOL dirty;
static WCHAR open_file[MAX_PATH];   /* a .theme file given on the command line (double-click on a .theme) */

static const struct { const WCHAR *name; int index; } theme_colors[] = {
    { L"Scrollbar", COLOR_SCROLLBAR },
    { L"Background", COLOR_BACKGROUND },
    { L"ActiveTitle", COLOR_ACTIVECAPTION },
    { L"InactiveTitle", COLOR_INACTIVECAPTION },
    { L"Menu", COLOR_MENU },
    { L"Window", COLOR_WINDOW },
    { L"WindowFrame", COLOR_WINDOWFRAME },
    { L"MenuText", COLOR_MENUTEXT },
    { L"WindowText", COLOR_WINDOWTEXT },
    { L"TitleText", COLOR_CAPTIONTEXT },
    { L"ActiveBorder", COLOR_ACTIVEBORDER },
    { L"InactiveBorder", COLOR_INACTIVEBORDER },
    { L"AppWorkspace", COLOR_APPWORKSPACE },
    { L"Hilight", COLOR_HIGHLIGHT },
    { L"HilightText", COLOR_HIGHLIGHTTEXT },
    { L"ButtonFace", COLOR_BTNFACE },
    { L"ButtonShadow", COLOR_BTNSHADOW },
    { L"GrayText", COLOR_GRAYTEXT },
    { L"ButtonText", COLOR_BTNTEXT },
    { L"InactiveTitleText", COLOR_INACTIVECAPTIONTEXT },
    { L"ButtonHilight", COLOR_BTNHIGHLIGHT },
    { L"ButtonDkShadow", COLOR_3DDKSHADOW },
    { L"ButtonLight", COLOR_3DLIGHT },
    { L"InfoText", COLOR_INFOTEXT },
    { L"InfoWindow", COLOR_INFOBK },
    { L"HotTrackingColor", COLOR_HOTLIGHT },
    { L"GradientActiveTitle", COLOR_GRADIENTACTIVECAPTION },
    { L"GradientInactiveTitle", COLOR_GRADIENTINACTIVECAPTION },
    { L"MenuHilight", COLOR_MENUHILIGHT },
    { L"MenuBar", COLOR_MENUBAR },
};

static BOOL get_user_themes_dir(WCHAR *dir, DWORD len)
{
    WCHAR appdata[MAX_PATH];

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata)))
        return FALSE;
    return swprintf(dir, len, L"%s\\Microsoft\\Windows\\Themes", appdata) > 0;
}

/* a .theme file inside the user's own Themes folder: the only files that Delete removes */
static BOOL is_user_theme(const WCHAR *path)
{
    WCHAR dir[MAX_PATH], full[MAX_PATH];
    DWORD attrs, n;
    size_t len;

    if (!path || !path[0]) return FALSE;
    attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    if (!get_user_themes_dir(dir, ARRAY_SIZE(dir))) return FALSE;
    n = GetFullPathNameW(path, ARRAY_SIZE(full), full, NULL);   /* also takes out ".." */
    if (!n || n >= ARRAY_SIZE(full)) return FALSE;
    if (wcsicmp(PathFindExtensionW(full), L".theme")) return FALSE;
    len = wcslen(dir);
    return !wcsnicmp(full, dir, len) && full[len] == L'\\';
}

static void read_current_theme(WCHAR *path)
{
    DWORD size = MAX_PATH * sizeof(WCHAR);

    path[0] = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes", L"CurrentTheme",
                     RRF_RT_REG_SZ, NULL, path, &size))
        path[0] = 0;
}

/* The theme in use stays: the shell reads its file again at every start (icons, Start menu, wallpaper), and the
 * Appearance page copies it. */
static BOOL can_delete_theme(const WCHAR *path)
{
    WCHAR current[MAX_PATH], resolved[MAX_PATH];

    if (!is_user_theme(path)) return FALSE;
    read_current_theme(current);
    if (current[0] && theme_resolve_path(current, resolved, ARRAY_SIZE(resolved))) lstrcpyW(current, resolved);
    return wcsicmp(path, current) != 0;
}

static void save_cursors_section(const WCHAR *path)
{
    HKEY key;
    DWORD idx;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_QUERY_VALUE, &key))
        return;
    for (idx = 0; ; idx++)
    {
        WCHAR name[128], value[MAX_PATH + 1];
        DWORD name_len = ARRAY_SIZE(name), val_len = MAX_PATH * sizeof(WCHAR), type = 0;
        LONG res = RegEnumValueW(key, idx, name, &name_len, NULL, &type, (BYTE *)value, &val_len);

        if (res != ERROR_SUCCESS && res != ERROR_MORE_DATA) break;
        if (res != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        value[val_len / sizeof(WCHAR)] = 0;   /* a value may be stored without its end */
        WritePrivateProfileStringW(L"Control Panel\\Cursors", name[0] ? name : L"DefaultValue", value, path);
    }
    RegCloseKey(key);
}

static void save_sounds_section(const WCHAR *path)
{
    HKEY apps_key;
    DWORD idx;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"AppEvents\\Schemes\\Apps\\.Default", 0, KEY_ENUMERATE_SUB_KEYS, &apps_key))
        return;
    for (idx = 0; ; idx++)
    {
        WCHAR event_name[128], subkey[256], section[256], sound[MAX_PATH];
        DWORD name_len = ARRAY_SIZE(event_name), size = sizeof(sound);

        if (RegEnumKeyExW(apps_key, idx, event_name, &name_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\.Current", event_name);
        if (!RegGetValueW(apps_key, subkey, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                          NULL, sound, &size) && sound[0])
        {
            swprintf(section, ARRAY_SIZE(section), L"AppEvents\\Schemes\\Apps\\.Default\\%s\\.Current", event_name);
            WritePrivateProfileStringW(section, L"DefaultValue", sound, path);
        }
    }
    RegCloseKey(apps_key);
}

/* the icons of the desktop, as Desktop Items and the themes store them */
static void save_icons_section(const WCHAR *path)
{
    static const struct { const WCHAR *clsid, *value, *name; } icons[] =
    {
        { L"{450D8FBA-AD25-11D0-98A8-0800361B1103}", NULL,     L"DefaultValue" },
        { L"{20D04FE0-3AEA-1069-A2D8-08002B30309D}", NULL,     L"DefaultValue" },
        { L"{208D2C60-3AEA-1069-A2D7-08002B30309D}", NULL,     L"DefaultValue" },
        { L"{645FF040-5081-101B-9F08-00AA002F954E}", L"full",  L"full" },
        { L"{645FF040-5081-101B-9F08-00AA002F954E}", L"empty", L"empty" },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(icons); i++)
    {
        WCHAR key[160], section[96], icon[MAX_PATH];
        DWORD size = sizeof(icon);

        swprintf(section, ARRAY_SIZE(section), L"CLSID\\%s\\DefaultIcon", icons[i].clsid);
        swprintf(key, ARRAY_SIZE(key), L"Software\\Classes\\%s", section);
        if (!RegGetValueW(HKEY_CURRENT_USER, key, icons[i].value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                          NULL, icon, &size) && icon[0])
            WritePrivateProfileStringW(section, icons[i].name, icon, path);
    }
}

/* the frame style and the accent of the window frames, and whether it is a theme of high contrast, which the theme engine takes from
 * the file (apply_dwm_settings, theme_high_contrast) */
static void save_dwm_settings(const WCHAR *path)
{
    DWORD value, size = sizeof(value);
    WCHAR text[16], current[MAX_PATH], resolved[MAX_PATH];
    UINT scheme;

    read_current_theme(current);
    if (current[0] && theme_resolve_path(current, resolved, ARRAY_SIZE(resolved)) &&
        (scheme = GetPrivateProfileIntW(L"VisualStyles", L"HighContrast", 0, resolved)))
    {
        swprintf(text, ARRAY_SIZE(text), L"%u", scheme);
        WritePrivateProfileStringW(L"VisualStyles", L"HighContrast", text, path);
    }
    /* 3: the frames of the visual style, or of Windows Classic, which is what a file without a frame style means */
    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"DwmFrameStyle", RRF_RT_REG_DWORD, NULL, &value, &size) &&
        value != 3)
    {
        swprintf(text, ARRAY_SIZE(text), L"%u", value);
        WritePrivateProfileStringW(L"WineExplorer", L"FrameStyle", text, path);
    }
    size = sizeof(value);
    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"ColorizationColor", RRF_RT_REG_DWORD, NULL, &value, &size))
    {
        swprintf(text, ARRAY_SIZE(text), L"0X%08X", value);
        WritePrivateProfileStringW(L"VisualStyles", L"ColorizationColor", text, path);
    }
}

/* [Metrics] of a .theme file: the bytes of the structures for the ANSI functions as decimal numbers */
#define THEME_NCM_SIZE FIELD_OFFSET(NONCLIENTMETRICSA, iPaddedBorderWidth)

static void write_metrics(const WCHAR *path, const WCHAR *name, const void *data, UINT size)
{
    const BYTE *bytes = data;
    WCHAR text[sizeof(NONCLIENTMETRICSA) * 4 + 1];
    UINT i, len = 0;

    for (i = 0; i < size; i++) len += swprintf(text + len, ARRAY_SIZE(text) - len, i ? L" %u" : L"%u", bytes[i]);
    WritePrivateProfileStringW(L"Metrics", name, text, path);
}

static BOOL read_metrics(const WCHAR *path, const WCHAR *name, void *data, UINT size)
{
    BYTE *bytes = data;
    WCHAR text[sizeof(NONCLIENTMETRICSA) * 4 + 1], *p = text, *end;
    UINT i;

    GetPrivateProfileStringW(L"Metrics", name, L"", text, ARRAY_SIZE(text), path);
    for (i = 0; i < size; i++, p = end)
    {
        ULONG value = wcstoul(p, &end, 10);
        if (end == p || value > 255) return FALSE;
        bytes[i] = value;
    }
    return *(const UINT *)data == size;   /* cbSize */
}

void theme_page_save_metrics(const WCHAR *path)
{
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;

    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = THEME_NCM_SIZE;
    if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, ncm.cbSize, &ncm, 0))
        write_metrics(path, L"NonclientMetrics", &ncm, ncm.cbSize);
    memset(&icm, 0, sizeof(icm));
    icm.cbSize = sizeof(icm);
    if (SystemParametersInfoA(SPI_GETICONMETRICS, icm.cbSize, &icm, 0))
        write_metrics(path, L"IconMetrics", &icm, icm.cbSize);
}

static BOOL usable_font(LOGFONTA *lf)
{
    lf->lfFaceName[LF_FACESIZE - 1] = 0;
    return lf->lfHeight >= -200 && lf->lfHeight <= 200;
}

/* The sizes and fonts of a Windows Classic theme; a visual style brings its own.  The theme engine (themeui) applies
 * the rest of the file and puts back the sizes from before the last visual style, so this comes after it. */
static void apply_metrics_section(const WCHAR *path)
{
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;
    WCHAR style[MAX_PATH];

    GetPrivateProfileStringW(L"VisualStyles", L"Path", L"", style, ARRAY_SIZE(style), path);
    if (style[0]) return;
    memset(&ncm, 0, sizeof(ncm));
    if (read_metrics(path, L"NonclientMetrics", &ncm, THEME_NCM_SIZE) &&
        ncm.iBorderWidth >= 0 && ncm.iBorderWidth <= 50 && ncm.iScrollWidth > 0 && ncm.iScrollWidth <= 150 &&
        ncm.iScrollHeight > 0 && ncm.iScrollHeight <= 150 && ncm.iCaptionWidth > 0 && ncm.iCaptionWidth <= 150 &&
        ncm.iCaptionHeight > 0 && ncm.iCaptionHeight <= 150 && ncm.iSmCaptionWidth > 0 && ncm.iSmCaptionWidth <= 150 &&
        ncm.iSmCaptionHeight > 0 && ncm.iSmCaptionHeight <= 150 && ncm.iMenuWidth > 0 && ncm.iMenuWidth <= 150 &&
        ncm.iMenuHeight > 0 && ncm.iMenuHeight <= 150 && usable_font(&ncm.lfCaptionFont) &&
        usable_font(&ncm.lfSmCaptionFont) && usable_font(&ncm.lfMenuFont) && usable_font(&ncm.lfStatusFont) &&
        usable_font(&ncm.lfMessageFont))
        SystemParametersInfoA(SPI_SETNONCLIENTMETRICS, ncm.cbSize, &ncm, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    memset(&icm, 0, sizeof(icm));
    if (read_metrics(path, L"IconMetrics", &icm, sizeof(icm)) && icm.iHorzSpacing > 0 && icm.iHorzSpacing <= 500 &&
        icm.iVertSpacing > 0 && icm.iVertSpacing <= 500 && usable_font(&icm.lfFont))
        SystemParametersInfoA(SPI_SETICONMETRICS, icm.cbSize, &icm, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

static BOOL save_theme_file(const WCHAR *path)
{
    WCHAR display[MAX_PATH], style_path[MAX_PATH], color_name[64], size_name[64], buf[64];
    const WCHAR bom = 0xfeff;
    PREVIEW_DATA live;
    HANDLE file;
    DWORD written = 0;
    unsigned int i;

    /* a new file that starts as Unicode: without the mark the profile functions write the ANSI code page and lose
     * the other characters of a path */
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    WriteFile(file, &bom, sizeof(bom), &written, NULL);
    CloseHandle(file);
    if (written != sizeof(bom)) return FALSE;
    lstrcpynW(display, PathFindFileNameW(path), ARRAY_SIZE(display));
    PathRemoveExtensionW(display);
    if (!WritePrivateProfileStringW(L"Theme", L"DisplayName", display, path))
        return FALSE;

    /* Colors */
    for (i = 0; i < ARRAY_SIZE(theme_colors); i++)
    {
        COLORREF cr = GetSysColor(theme_colors[i].index);
        swprintf(buf, ARRAY_SIZE(buf), L"%u %u %u", GetRValue(cr), GetGValue(cr), GetBValue(cr));
        WritePrivateProfileStringW(L"Control Panel\\Colors", theme_colors[i].name, buf, path);
    }

    /* Wallpaper */
    preview_init_data(&live);
    WritePrivateProfileStringW(L"Control Panel\\Desktop", L"Wallpaper", live.wallpaper_path, path);
    swprintf(buf, ARRAY_SIZE(buf), L"%d", live.wallpaper_style == 1 ? 0 : live.wallpaper_style);
    WritePrivateProfileStringW(L"Control Panel\\Desktop", L"WallpaperStyle", buf, path);
    WritePrivateProfileStringW(L"Control Panel\\Desktop", L"TileWallpaper", live.wallpaper_style == 1 ? L"1" : L"0", path);
    WritePrivateProfileStringW(L"Control Panel\\Desktop", L"Pattern", L"", path);

    theme_page_save_metrics(path);
    save_icons_section(path);

    /* Visual style */
    style_path[0] = color_name[0] = size_name[0] = 0;
    if (IsThemeActive())
        GetCurrentThemeName(style_path, ARRAY_SIZE(style_path), color_name, ARRAY_SIZE(color_name), size_name, ARRAY_SIZE(size_name));
    WritePrivateProfileStringW(L"VisualStyles", L"Path", style_path, path);
    WritePrivateProfileStringW(L"VisualStyles", L"ColorStyle", color_name, path);
    WritePrivateProfileStringW(L"VisualStyles", L"Size", size_name, path);
    save_dwm_settings(path);

    save_cursors_section(path);
    save_sounds_section(path);
    return TRUE;
}

void theme_page_open_file(const WCHAR *file)
{
    lstrcpynW(open_file, file, MAX_PATH);
}

static void update_preview(HWND hwnd)
{
    PREVIEW_DATA pd;
    if(selected[0] && GetFileAttributesW(selected)!=INVALID_FILE_ATTRIBUTES) preview_theme_data(&pd,selected);
    else preview_init_data(&pd);
    preview_update(GetDlgItem(hwnd,IDC_THEME_PREVIEW),&pd);
}

static void refresh_list(HWND hwnd)
{
    HWND combo=GetDlgItem(hwnd,IDC_THEME_LIST);
    WCHAR title[MAX_PATH],text[MAX_PATH]; int i,choice=-1;
    WCHAR resolved_selected[MAX_PATH];

    if (selected[0] && theme_resolve_path(selected, resolved_selected, MAX_PATH))
        lstrcpyW(selected, resolved_selected);

    count=preview_find_files(L".theme",themes,MAX_THEMES);
    SendMessageW(combo,CB_RESETCONTENT,0,0);
    for(i=0;i<count;i++)
    {
        GetPrivateProfileStringW(L"Theme",L"DisplayName",L"",text,MAX_PATH,themes[i]);
        if(!text[0] || (text[0]=='@' && FAILED(SHLoadIndirectString(text,title,MAX_PATH,NULL))))
        { lstrcpyW(title,PathFindFileNameW(themes[i])); PathRemoveExtensionW(title); }
        else if(text[0]!='@') lstrcpyW(title,text);
        SendMessageW(combo,CB_ADDSTRING,0,(LPARAM)title);
        if(!wcsicmp(themes[i],selected)) choice=i;
        else if(choice < 0)
        {
            WCHAR base_theme[MAX_PATH], base_sel[MAX_PATH];
            lstrcpyW(base_theme, PathFindFileNameW(themes[i]));
            PathRemoveExtensionW(base_theme);
            lstrcpyW(base_sel, PathFindFileNameW(selected));
            PathRemoveExtensionW(base_sel);
            if(!wcsicmp(base_theme, base_sel)) choice=i;
        }
    }
    /* a theme file from elsewhere (opened by its file) is added to the list, as XP does */
    if(choice<0 && open_file[0] && !wcsicmp(selected,open_file) && count<MAX_THEMES &&
       GetFileAttributesW(open_file)!=INVALID_FILE_ATTRIBUTES)
    {
        lstrcpyW(themes[count],open_file);
        lstrcpyW(title,PathFindFileNameW(open_file)); PathRemoveExtensionW(title);
        GetPrivateProfileStringW(L"Theme",L"DisplayName",L"",text,MAX_PATH,open_file);
        if(text[0] && text[0]!='@') lstrcpyW(title,text);
        SendMessageW(combo,CB_ADDSTRING,0,(LPARAM)title);
        choice=count++;
    }
    SendMessageW(combo,CB_SETCURSEL,choice,0);
    EnableWindow(combo,count>0);
    EnableWindow(GetDlgItem(hwnd,IDC_THEME_DELETE),can_delete_theme(selected));
    update_preview(hwnd);
}

static void theme_message(HWND hwnd, UINT id)
{
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
    WCHAR text[128], caption[64];

    LoadStringW(instance, id, text, ARRAY_SIZE(text));
    LoadStringW(instance, IDS_CPL_NAME, caption, ARRAY_SIZE(caption));
    MessageBoxW(hwnd, text, caption, MB_OK | MB_ICONEXCLAMATION);
}

INT_PTR CALLBACK theme_page_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg)
    {
    case WM_INITDIALOG:
    {
        if(open_file[0])
        {
            /* opened with a theme file: that theme selected and pending, applied by OK or Apply */
            lstrcpyW(selected,open_file);
            dirty=TRUE; refresh_list(hwnd);
            SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0);
            return TRUE;
        }
        read_current_theme(selected);
        dirty=FALSE; refresh_list(hwnd); return TRUE;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==IDC_THEME_LIST && HIWORD(wp)==CBN_DROPDOWN) { refresh_list(hwnd); return TRUE; }
        if(LOWORD(wp)==IDC_THEME_LIST && HIWORD(wp)==CBN_SELCHANGE)
        {
            int index=SendDlgItemMessageW(hwnd,IDC_THEME_LIST,CB_GETCURSEL,0,0);
            if(index>=0 && index<count) lstrcpyW(selected,themes[index]);
            dirty=TRUE;
            EnableWindow(GetDlgItem(hwnd,IDC_THEME_DELETE),can_delete_theme(selected));
            update_preview(hwnd);
            SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0);
            return TRUE;
        }
        if(LOWORD(wp)==IDC_THEME_SAVEAS)
        {
            OPENFILENAMEW ofn;
            WCHAR file[MAX_PATH] = L"";
            WCHAR dir[MAX_PATH] = L"";
            WCHAR filter[256];

            if (get_user_themes_dir(dir, ARRAY_SIZE(dir)))
                SHCreateDirectoryExW(hwnd, dir, NULL);
            memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            preview_file_filter((HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE), IDS_THEME_FILTER, L"*.theme", filter);
            ofn.lpstrFilter = filter;
            ofn.lpstrFile = file;
            ofn.nMaxFile = ARRAY_SIZE(file);
            ofn.lpstrInitialDir = dir[0] ? dir : NULL;
            ofn.lpstrDefExt = L"theme";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn))
            {
                if (save_theme_file(file))
                {
                    lstrcpynW(selected, file, ARRAY_SIZE(selected));
                    lstrcpynW(open_file, file, ARRAY_SIZE(open_file));
                    dirty = TRUE;
                    refresh_list(hwnd);
                    SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
                }
                else theme_message(hwnd, IDS_THEME_SAVE_FAIL);
            }
            return TRUE;
        }
        if(LOWORD(wp)==IDC_THEME_DELETE)
        {
            if (can_delete_theme(selected))
            {
                if (DeleteFileW(selected))
                {
                    /* back to the theme in use, with nothing left to apply */
                    if (!wcsicmp(open_file, selected)) open_file[0] = 0;
                    read_current_theme(selected);
                    dirty = FALSE;
                    refresh_list(hwnd);
                    SetFocus(GetDlgItem(hwnd, IDC_THEME_LIST));   /* Delete had it and is gray now */
                    SendMessageW(GetParent(hwnd), PSM_UNCHANGED, (WPARAM)hwnd, 0);
                }
                else theme_message(hwnd, IDS_THEME_DEL_FAIL);
            }
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if(((NMHDR *)lp)->code==PSN_SETACTIVE && !dirty)
        {
            read_current_theme(selected);
            refresh_list(hwnd); return TRUE;
        }
        if(((NMHDR *)lp)->code==PSN_APPLY && dirty)
        {
            if (!theme_apply_file(selected))
            {
                MessageBoxW(hwnd,L"The selected theme could not be applied.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
                SetWindowLongPtrW(hwnd,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);
            }
            else
            {
                apply_metrics_section(selected);
                dirty=FALSE;
                EnableWindow(GetDlgItem(hwnd,IDC_THEME_DELETE),can_delete_theme(selected));   /* it is in use now */
            }
            return TRUE;
        }
        break;
    }
    return FALSE;
}
