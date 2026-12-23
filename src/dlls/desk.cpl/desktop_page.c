/*
 * WineExplorer Desktop Environment - Display Properties Desktop (Background) Page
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

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>

#include "resource.h"
#include "preview.h"

static COLORREF g_desktop_color;
static WCHAR g_current_wallpaper[MAX_PATH];
static int g_wallpaper_style = 2; /* Stretch */

static const WCHAR *position_names[] = {
    L"Center",
    L"Tile",
    L"Stretch",
    L"Fit",
    L"Fill"
};

static const WCHAR hide_new_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel";
static const WCHAR hide_classic_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\ClassicStartMenu";
static const WCHAR explorer_clsid_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CLSID";

static const struct
{
    int ctrl_id;
    const WCHAR *clsid;
} g_desktop_toggles[] = {
    { IDC_CUST_MYDOCS, L"{450D8FBA-AD25-11D0-98A8-0800361B1103}" },
    { IDC_CUST_MYCOMP, L"{20D04FE0-3AEA-1069-A2D8-08002B30309D}" },
    { IDC_CUST_MYNET,  L"{208D2C60-3AEA-1069-A2D7-08002B30309D}" },
    { IDC_CUST_IE,     L"{871C5380-42A0-1069-A2EA-08002B30309D}" },
};

typedef struct
{
    UINT name_id;
    const WCHAR *clsid;
    const WCHAR *value_name;
    int default_index;
    WCHAR path[MAX_PATH];
    int icon_index;
    BOOL modified;
    BOOL restore_default;
} CUST_ICON_ITEM;

static CUST_ICON_ITEM g_cust_icons[5];
static HIMAGELIST g_cust_imagelist;

static void init_cust_icon_defaults(void)
{
    static const struct
    {
        UINT name_id;
        const WCHAR *clsid;
        const WCHAR *value_name;
        int default_index;
    } defs[5] = {
        { IDS_CUST_MYDOCS,   L"{450D8FBA-AD25-11D0-98A8-0800361B1103}", NULL,     235 },
        { IDS_CUST_MYCOMP,   L"{20D04FE0-3AEA-1069-A2D8-08002B30309D}", NULL,     16 },
        { IDS_CUST_MYNET,    L"{208D2C60-3AEA-1069-A2D7-08002B30309D}", NULL,     18 },
        { IDS_CUST_RB_FULL,  L"{645FF040-5081-101B-9F08-00AA002F954E}", L"full",  33 },
        { IDS_CUST_RB_EMPTY, L"{645FF040-5081-101B-9F08-00AA002F954E}", L"empty", 32 },
    };
    int i;

    for (i = 0; i < 5; i++)
    {
        WCHAR subkey[256], spec[MAX_PATH + 16];
        DWORD size = sizeof(spec);

        memset(&g_cust_icons[i], 0, sizeof(g_cust_icons[i]));
        g_cust_icons[i].name_id = defs[i].name_id;
        g_cust_icons[i].clsid = defs[i].clsid;
        g_cust_icons[i].value_name = defs[i].value_name;
        g_cust_icons[i].default_index = defs[i].default_index;
        lstrcpyW(g_cust_icons[i].path, L"%SystemRoot%\\system32\\shell32.dll");
        g_cust_icons[i].icon_index = defs[i].default_index;

        swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\DefaultIcon", explorer_clsid_key, defs[i].clsid);
        if (!RegGetValueW(HKEY_CURRENT_USER, subkey, defs[i].value_name,
                          RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, spec, &size) && spec[0])
        {
            WCHAR *comma = wcsrchr(spec, L',');
            if (comma)
            {
                g_cust_icons[i].icon_index = _wtoi(comma + 1);
                *comma = 0;
            }
            else
                g_cust_icons[i].icon_index = 0;
            lstrcpynW(g_cust_icons[i].path, spec, ARRAY_SIZE(g_cust_icons[i].path));
        }
    }
}

static HICON load_cust_icon(const WCHAR *raw_path, int index)
{
    WCHAR path[MAX_PATH];
    HICON hicon = NULL;

    ExpandEnvironmentStringsW(raw_path, path, ARRAY_SIZE(path));
    ExtractIconExW(path, index, &hicon, NULL, 1);
    if (!hicon)
        hicon = CopyIcon(LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION));
    return hicon;
}

static BOOL read_desktop_icon_shown(const WCHAR *clsid)
{
    DWORD hidden = 0, size = sizeof(hidden);

    if (!RegGetValueW(HKEY_CURRENT_USER, hide_new_key, clsid, RRF_RT_REG_DWORD, NULL, &hidden, &size))
        return !hidden;
    size = sizeof(hidden);
    if (!RegGetValueW(HKEY_CURRENT_USER, hide_classic_key, clsid, RRF_RT_REG_DWORD, NULL, &hidden, &size))
        return !hidden;
    return TRUE;
}

static void save_desktop_icon_shown(const WCHAR *clsid, BOOL show)
{
    DWORD hidden = show ? 0 : 1;
    HKEY key;

    if (!RegCreateKeyExW(HKEY_CURRENT_USER, hide_new_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
    {
        RegSetValueExW(key, clsid, 0, REG_DWORD, (const BYTE *)&hidden, sizeof(hidden));
        RegCloseKey(key);
    }
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, hide_classic_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
    {
        RegSetValueExW(key, clsid, 0, REG_DWORD, (const BYTE *)&hidden, sizeof(hidden));
        RegCloseKey(key);
    }
}

static INT_PTR CALLBACK custdesktop_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HINSTANCE hinst = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        HWND hlist = GetDlgItem(hwnd, IDC_CUST_ICONLIST);
        int i;

        for (i = 0; i < ARRAY_SIZE(g_desktop_toggles); i++)
        {
            BOOL shown = read_desktop_icon_shown(g_desktop_toggles[i].clsid);
            CheckDlgButton(hwnd, g_desktop_toggles[i].ctrl_id, shown ? BST_CHECKED : BST_UNCHECKED);
        }

        init_cust_icon_defaults();
        g_cust_imagelist = ImageList_Create(32, 32, ILC_COLOR32 | ILC_MASK, 5, 1);
        ListView_SetImageList(hlist, g_cust_imagelist, LVSIL_NORMAL);

        for (i = 0; i < ARRAY_SIZE(g_cust_icons); i++)
        {
            HICON hicon = load_cust_icon(g_cust_icons[i].path, g_cust_icons[i].icon_index);
            WCHAR label[64];
            LVITEMW item;
            int img;

            img = ImageList_AddIcon(g_cust_imagelist, hicon);
            DestroyIcon(hicon);
            LoadStringW(hinst, g_cust_icons[i].name_id, label, ARRAY_SIZE(label));
            memset(&item, 0, sizeof(item));
            item.mask = LVIF_TEXT | LVIF_IMAGE;
            item.iItem = i;
            item.pszText = label;
            item.iImage = img;
            ListView_InsertItem(hlist, &item);
        }
        ListView_SetItemState(hlist, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_CUST_CHANGEICON:
        {
            HWND hlist = GetDlgItem(hwnd, IDC_CUST_ICONLIST);
            int sel = ListView_GetNextItem(hlist, -1, LVNI_SELECTED);

            if (sel >= 0 && sel < ARRAY_SIZE(g_cust_icons))
            {
                WCHAR path[MAX_PATH];
                int index = g_cust_icons[sel].icon_index;

                ExpandEnvironmentStringsW(g_cust_icons[sel].path, path, ARRAY_SIZE(path));
                if (PickIconDlg(hwnd, path, ARRAY_SIZE(path), &index))
                {
                    HICON hicon;
                    lstrcpynW(g_cust_icons[sel].path, path, ARRAY_SIZE(g_cust_icons[sel].path));
                    g_cust_icons[sel].icon_index = index;
                    g_cust_icons[sel].modified = TRUE;
                    g_cust_icons[sel].restore_default = FALSE;
                    hicon = load_cust_icon(path, index);
                    ImageList_ReplaceIcon(g_cust_imagelist, sel, hicon);
                    DestroyIcon(hicon);
                    ListView_RedrawItems(hlist, sel, sel);
                }
            }
            return TRUE;
        }

        case IDC_CUST_DEFAULTICON:
        {
            HWND hlist = GetDlgItem(hwnd, IDC_CUST_ICONLIST);
            int sel = ListView_GetNextItem(hlist, -1, LVNI_SELECTED);

            if (sel >= 0 && sel < ARRAY_SIZE(g_cust_icons))
            {
                HICON hicon;
                lstrcpyW(g_cust_icons[sel].path, L"%SystemRoot%\\system32\\shell32.dll");
                g_cust_icons[sel].icon_index = g_cust_icons[sel].default_index;
                g_cust_icons[sel].modified = TRUE;
                g_cust_icons[sel].restore_default = TRUE;
                hicon = load_cust_icon(g_cust_icons[sel].path, g_cust_icons[sel].icon_index);
                ImageList_ReplaceIcon(g_cust_imagelist, sel, hicon);
                DestroyIcon(hicon);
                ListView_RedrawItems(hlist, sel, sel);
            }
            return TRUE;
        }

        case IDOK:
        {
            LPITEMIDLIST pidl = NULL;
            int i;

            for (i = 0; i < ARRAY_SIZE(g_desktop_toggles); i++)
            {
                BOOL show = (IsDlgButtonChecked(hwnd, g_desktop_toggles[i].ctrl_id) == BST_CHECKED);
                save_desktop_icon_shown(g_desktop_toggles[i].clsid, show);
            }

            for (i = 0; i < ARRAY_SIZE(g_cust_icons); i++)
            {
                WCHAR subkey[256], value[MAX_PATH + 16];
                HKEY key;

                if (!g_cust_icons[i].modified) continue;
                swprintf(subkey, ARRAY_SIZE(subkey), L"%s\\%s\\DefaultIcon", explorer_clsid_key, g_cust_icons[i].clsid);
                if (g_cust_icons[i].restore_default)
                {
                    if (!RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_SET_VALUE, &key))
                    {
                        RegDeleteValueW(key, g_cust_icons[i].value_name);
                        RegCloseKey(key);
                    }
                }
                else
                {
                    if (!RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
                    {
                        swprintf(value, ARRAY_SIZE(value), L"%s,%d", g_cust_icons[i].path, g_cust_icons[i].icon_index);
                        RegSetValueExW(key, g_cust_icons[i].value_name, 0, REG_EXPAND_SZ,
                                       (const BYTE *)value, (lstrlenW(value) + 1) * sizeof(WCHAR));
                        RegCloseKey(key);
                    }
                }
            }

            /* Notify Explorer as Windows XP does when desktop icons or visibility change */
            SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
            if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &pidl)))
            {
                SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, pidl, NULL);
                ILFree(pidl);
            }
            EndDialog(hwnd, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;

    case WM_DESTROY:
        if (g_cust_imagelist)
        {
            ImageList_Destroy(g_cust_imagelist);
            g_cust_imagelist = NULL;
        }
        break;
    }
    return FALSE;
}

static void update_desktop_preview(HWND hwnd)
{
    PREVIEW_DATA pd;
    static const int styles[] = {0,1,2,6,10};
    preview_init_data(&pd);
    pd.cr_desktop = g_desktop_color;
    lstrcpyW(pd.wallpaper_path,g_current_wallpaper);
    pd.wallpaper_style = styles[g_wallpaper_style];
    preview_update(GetDlgItem(hwnd,IDC_BG_PREVIEW),&pd);
}

static WCHAR wallpapers[256][MAX_PATH];
static int wallpaper_count;
static BOOL dirty;

static void add_wallpapers(HWND list,const WCHAR *directory)
{
    WCHAR pattern[MAX_PATH],title[MAX_PATH]; WIN32_FIND_DATAW fd; HANDLE find;
    swprintf(pattern,MAX_PATH,L"%s\\*",directory);
    find=FindFirstFileW(pattern,&fd); if(find==INVALID_HANDLE_VALUE) return;
    do {
        if(wallpaper_count>=256) break;
        if((fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
            (!PathMatchSpecW(fd.cFileName,L"*.bmp") && !PathMatchSpecW(fd.cFileName,L"*.jpg") && !PathMatchSpecW(fd.cFileName,L"*.png"))) continue;
        swprintf(wallpapers[wallpaper_count],MAX_PATH,L"%s\\%s",directory,fd.cFileName);
        lstrcpyW(title,fd.cFileName); PathRemoveExtensionW(title);
        SendMessageW(list,LB_ADDSTRING,0,(LPARAM)title); wallpaper_count++;
    } while(FindNextFileW(find,&fd));
    FindClose(find);
}

static void populate_wallpapers(HWND hwnd)
{
    HWND list=GetDlgItem(hwnd,IDC_BG_LIST); WCHAR windir[MAX_PATH],folder[MAX_PATH]; int i,selected=0;
    wallpaper_count=1; wallpapers[0][0]=0;
    SendMessageW(list,LB_RESETCONTENT,0,0); SendMessageW(list,LB_ADDSTRING,0,(LPARAM)L"(None)");
    GetWindowsDirectoryW(windir,MAX_PATH); swprintf(folder,MAX_PATH,L"%s\\Web\\Wallpaper",windir);
    add_wallpapers(list,folder); add_wallpapers(list,windir);
    for(i=1;i<wallpaper_count;i++) if(!wcsicmp(wallpapers[i],g_current_wallpaper)) selected=i;
    if(!selected && g_current_wallpaper[0] && wallpaper_count<256)
    {
        selected=wallpaper_count; lstrcpyW(wallpapers[wallpaper_count++],g_current_wallpaper);
        SendMessageW(list,LB_ADDSTRING,0,(LPARAM)PathFindFileNameW(g_current_wallpaper));
    }
    SendMessageW(list,LB_SETCURSEL,selected,0);
}

static void refresh_background(HWND hwnd)
{
    PREVIEW_DATA pd;
    preview_init_data(&pd);
    g_desktop_color=pd.cr_desktop;
    lstrcpyW(g_current_wallpaper,pd.wallpaper_path);
    g_wallpaper_style=pd.wallpaper_style==1?1:pd.wallpaper_style==2?2:pd.wallpaper_style==6?3:pd.wallpaper_style==10?4:0;
    SendDlgItemMessageW(hwnd,IDC_BG_POSITION,CB_SETCURSEL,g_wallpaper_style,0);
    populate_wallpapers(hwnd);
    update_desktop_preview(hwnd);
}

INT_PTR CALLBACK desktop_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hPos = GetDlgItem(hwnd, IDC_BG_POSITION);
        unsigned int i;

        dirty=FALSE;

        for (i = 0; i < 5; i++)
            SendMessageW(hPos, CB_ADDSTRING, 0, (LPARAM)position_names[i]);
        refresh_background(hwnd);
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_BG_LIST:
            if (HIWORD(wparam) == LBN_SELCHANGE)
            {
                int index=SendMessageW((HWND)lparam,LB_GETCURSEL,0,0);
                if(index>=0 && index<wallpaper_count) lstrcpyW(g_current_wallpaper,wallpapers[index]);
                dirty=TRUE;
                update_desktop_preview(hwnd);
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            break;

        case IDC_BG_POSITION:
            if (HIWORD(wparam) == CBN_SELCHANGE)
            {
                g_wallpaper_style = SendMessageW((HWND)lparam, CB_GETCURSEL, 0, 0);
                dirty=TRUE;
                update_desktop_preview(hwnd);
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            break;

        case IDC_BG_COLOR:
        {
            CHOOSECOLORW cc;
            static COLORREF custom_colors[16];
            memset(&cc, 0, sizeof(cc));
            cc.lStructSize = sizeof(cc);
            cc.hwndOwner = hwnd;
            cc.rgbResult = g_desktop_color;
            cc.lpCustColors = custom_colors;
            cc.Flags = CC_RGBINIT | CC_FULLOPEN;

            if (ChooseColorW(&cc))
            {
                g_desktop_color = cc.rgbResult;
                dirty=TRUE;
                update_desktop_preview(hwnd);
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            break;
        }

        case IDC_BG_BROWSE:
        {
            OPENFILENAMEW ofn;
            WCHAR file_buf[MAX_PATH] = L"";
            memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Pictures (*.bmp;*.jpg;*.png)\0*.bmp;*.jpg;*.png\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = file_buf;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

            if (GetOpenFileNameW(&ofn))
            {
                HWND hList = GetDlgItem(hwnd, IDC_BG_LIST);
                int idx = SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)PathFindFileNameW(file_buf));
                SendMessageW(hList, LB_SETCURSEL, idx, 0);
                lstrcpynW(g_current_wallpaper, file_buf, MAX_PATH);
                if(wallpaper_count<256) lstrcpyW(wallpapers[wallpaper_count++],file_buf);
                dirty=TRUE;
                update_desktop_preview(hwnd);
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            break;
        }

        case IDC_BG_CUSTDESK:
            /* the template is in this dll, not in the host exe (control.exe, rundll32): the page was created from it */
            DialogBoxW((HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE), MAKEINTRESOURCEW(IDD_CUSTDESKTOP), hwnd, custdesktop_dlg_proc);
            break;
        }
        break;

    case WM_NOTIFY:
    {
        NMHDR *nmhdr = (NMHDR *)lparam;
        if(nmhdr->code==PSN_SETACTIVE && !dirty) { refresh_background(hwnd); return TRUE; }
        if (nmhdr->code == PSN_APPLY && dirty)
        {
            int idx = COLOR_BACKGROUND;
            COLORREF clr = g_desktop_color;
            HKEY key;
            WCHAR text[16];
            static const int styles[] = {0,0,2,6,10};
            SetSysColors(1, &idx, &clr);
            if(!RegCreateKeyExW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",0,NULL,0,KEY_SET_VALUE,NULL,&key,NULL))
            {
                swprintf(text,16,L"%d",styles[g_wallpaper_style]);
                RegSetValueExW(key,L"WallpaperStyle",0,REG_SZ,(BYTE *)text,(lstrlenW(text)+1)*sizeof(WCHAR));
                RegSetValueExW(key,L"TileWallpaper",0,REG_SZ,(BYTE *)(g_wallpaper_style==1?L"1":L"0"),2*sizeof(WCHAR));
                RegCloseKey(key);
            }
            SystemParametersInfoW(SPI_SETDESKWALLPAPER,0,g_current_wallpaper,SPIF_UPDATEINIFILE|SPIF_SENDCHANGE);
            dirty=FALSE;

            PostMessageW(HWND_BROADCAST, WM_SYSCOLORCHANGE, 0, 0);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}
