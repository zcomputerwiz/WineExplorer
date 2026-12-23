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
#include "resource.h"
#include "preview.h"

#define MAX_THEMES 96
#define WEX_APPLY_THEME 0x57455448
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

static BOOL is_user_theme(const WCHAR *path)
{
    WCHAR dir[MAX_PATH], full[MAX_PATH];
    size_t len;

    if (!path || !path[0]) return FALSE;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return FALSE;
    if (!get_user_themes_dir(dir, ARRAY_SIZE(dir))) return FALSE;
    if (!GetFullPathNameW(path, ARRAY_SIZE(full), full, NULL)) return FALSE;
    len = wcslen(dir);
    return !wcsnicmp(full, dir, len) && (full[len] == L'\\' || full[len] == L'/');
}

static void save_cursors_section(const WCHAR *path)
{
    HKEY key;
    DWORD idx;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_QUERY_VALUE, &key))
        return;
    for (idx = 0; ; idx++)
    {
        WCHAR name[128], value[MAX_PATH];
        DWORD name_len = ARRAY_SIZE(name), val_len = sizeof(value), type = 0;
        LONG res = RegEnumValueW(key, idx, name, &name_len, NULL, &type, (BYTE *)value, &val_len);

        if (res == ERROR_NO_MORE_ITEMS) break;
        if (res != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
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

static BOOL save_theme_file(const WCHAR *path)
{
    WCHAR display[MAX_PATH], style_path[MAX_PATH], color_name[64], size_name[64], buf[64];
    PREVIEW_DATA live;
    NONCLIENTMETRICSW ncm;
    ICONMETRICSW icm;
    HKEY wm_key;
    unsigned int i;

    DeleteFileW(path);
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

    /* Metrics */
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
    {
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iBorderWidth * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"BorderWidth", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iScrollWidth * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"ScrollWidth", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iScrollHeight * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"ScrollHeight", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iCaptionWidth * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"CaptionWidth", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iCaptionHeight * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"CaptionHeight", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iSmCaptionWidth * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"SmCaptionWidth", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iSmCaptionHeight * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"SmCaptionHeight", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iMenuWidth * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"MenuWidth", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -ncm.iMenuHeight * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"MenuHeight", buf, path);
    }
    memset(&icm, 0, sizeof(icm));
    icm.cbSize = sizeof(icm);
    if (SystemParametersInfoW(SPI_GETICONMETRICS, sizeof(icm), &icm, 0))
    {
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -icm.iHorzSpacing * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"IconSpacing", buf, path);
        swprintf(buf, ARRAY_SIZE(buf), L"%d", -icm.iVertSpacing * 15);
        WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"IconVerticalSpacing", buf, path);
    }
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", 0, KEY_QUERY_VALUE, &wm_key))
    {
        DWORD size = sizeof(buf);
        if (!RegQueryValueExW(wm_key, L"Shell Icon Size", NULL, NULL, (BYTE *)buf, &size))
            WritePrivateProfileStringW(L"Control Panel\\Desktop\\WindowMetrics", L"Shell Icon Size", buf, path);
        RegCloseKey(wm_key);
    }

    /* Visual style */
    style_path[0] = color_name[0] = size_name[0] = 0;
    if (IsThemeActive())
        GetCurrentThemeName(style_path, ARRAY_SIZE(style_path), color_name, ARRAY_SIZE(color_name), size_name, ARRAY_SIZE(size_name));
    WritePrivateProfileStringW(L"VisualStyles", L"Path", style_path, path);
    WritePrivateProfileStringW(L"VisualStyles", L"ColorStyle", color_name, path);
    WritePrivateProfileStringW(L"VisualStyles", L"Size", size_name, path);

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
    EnableWindow(GetDlgItem(hwnd,IDC_THEME_DELETE),is_user_theme(selected));
    update_preview(hwnd);
}

INT_PTR CALLBACK theme_page_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg)
    {
    case WM_INITDIALOG:
    {
        DWORD size=sizeof(selected); selected[0]=0;
        if(open_file[0])
        {
            /* opened with a theme file: that theme selected and pending, applied by OK or Apply */
            lstrcpyW(selected,open_file);
            dirty=TRUE; refresh_list(hwnd);
            SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0);
            return TRUE;
        }
        RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",L"CurrentTheme",RRF_RT_REG_SZ,NULL,selected,&size);
        dirty=FALSE; refresh_list(hwnd); return TRUE;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==IDC_THEME_LIST && HIWORD(wp)==CBN_DROPDOWN) { refresh_list(hwnd); return TRUE; }
        if(LOWORD(wp)==IDC_THEME_LIST && HIWORD(wp)==CBN_SELCHANGE)
        {
            int index=SendDlgItemMessageW(hwnd,IDC_THEME_LIST,CB_GETCURSEL,0,0);
            if(index>=0 && index<count) lstrcpyW(selected,themes[index]);
            dirty=TRUE;
            EnableWindow(GetDlgItem(hwnd,IDC_THEME_DELETE),is_user_theme(selected));
            update_preview(hwnd);
            SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0);
            return TRUE;
        }
        if(LOWORD(wp)==IDC_THEME_SAVEAS)
        {
            OPENFILENAMEW ofn;
            WCHAR file[MAX_PATH] = L"";
            WCHAR dir[MAX_PATH] = L"";

            if (get_user_themes_dir(dir, ARRAY_SIZE(dir)))
                SHCreateDirectoryExW(hwnd, dir, NULL);
            memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Theme Files (*.theme)\0*.theme\0All Files (*.*)\0*.*\0";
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
                else
                {
                    WCHAR msg_text[128];
                    LoadStringW((HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE), IDS_THEME_SAVE_FAIL, msg_text, ARRAY_SIZE(msg_text));
                    MessageBoxW(hwnd, msg_text, L"Display Properties", MB_OK | MB_ICONEXCLAMATION);
                }
            }
            return TRUE;
        }
        if(LOWORD(wp)==IDC_THEME_DELETE)
        {
            if (is_user_theme(selected))
            {
                if (DeleteFileW(selected))
                {
                    WCHAR current[MAX_PATH] = L"";
                    DWORD size = sizeof(current);

                    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",
                                 L"CurrentTheme", RRF_RT_REG_SZ, NULL, current, &size);
                    if (!wcsicmp(current, selected))
                    {
                        HKEY key;
                        if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",
                                           0, KEY_SET_VALUE, &key))
                        {
                            RegDeleteValueW(key, L"CurrentTheme");
                            RegCloseKey(key);
                        }
                        current[0] = 0;
                    }
                    if (!wcsicmp(open_file, selected)) open_file[0] = 0;
                    lstrcpynW(selected, current, ARRAY_SIZE(selected));
                    dirty = FALSE;
                    refresh_list(hwnd);
                    if (!selected[0] && count > 0)
                    {
                        lstrcpynW(selected, themes[0], ARRAY_SIZE(selected));
                        SendDlgItemMessageW(hwnd, IDC_THEME_LIST, CB_SETCURSEL, 0, 0);
                        EnableWindow(GetDlgItem(hwnd, IDC_THEME_DELETE), is_user_theme(selected));
                        update_preview(hwnd);
                    }
                }
                else
                {
                    WCHAR msg_text[128];
                    LoadStringW((HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE), IDS_THEME_DEL_FAIL, msg_text, ARRAY_SIZE(msg_text));
                    MessageBoxW(hwnd, msg_text, L"Display Properties", MB_OK | MB_ICONEXCLAMATION);
                }
            }
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if(((NMHDR *)lp)->code==PSN_SETACTIVE && !dirty)
        {
            DWORD size=sizeof(selected); selected[0]=0;
            RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",L"CurrentTheme",RRF_RT_REG_SZ,NULL,selected,&size);
            refresh_list(hwnd); return TRUE;
        }
        if(((NMHDR *)lp)->code==PSN_APPLY && dirty)
        {
            if (!theme_apply_file(selected))
            {
                MessageBoxW(hwnd,L"The selected theme could not be applied.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
                SetWindowLongPtrW(hwnd,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);
            }
            else dirty=FALSE;
            return TRUE;
        }
        break;
    }
    return FALSE;
}
