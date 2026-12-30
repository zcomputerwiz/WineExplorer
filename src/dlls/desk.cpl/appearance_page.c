/*
 * Appearance choices are reported by installed visual style files.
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
#include <uxtheme.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource.h"
#include "preview.h"
#define MAX_STYLES 96
#define MAX_CHOICES 32
typedef struct { WCHAR name[MAX_PATH+1], display[MAX_PATH+1], tip[MAX_PATH+1]; } THEME_NAMES;
typedef HRESULT (WINAPI *ENUM_CHOICE)(LPWSTR,LPWSTR,DWORD,THEME_NAMES *);
static WCHAR styles[MAX_STYLES][MAX_PATH], classic[MAX_CHOICES][MAX_PATH];
static int style_count,classic_count;
static THEME_NAMES colors[MAX_CHOICES],sizes[MAX_CHOICES];
static int color_count,size_count;
static PREVIEW_DATA pending;
static WCHAR classic_selected[MAX_PATH];
static BOOL dirty;

static const WCHAR metrics_key[]=L"Control Panel\\Desktop\\WindowMetrics";
static const WCHAR personalize_key[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

/* Pending Advanced Appearance edits, written when OK or Apply is clicked */
static const struct { const WCHAR *name; int index; } adv_color_names[] = {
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
#define NUM_ADV_COLORS ARRAY_SIZE(adv_color_names)

typedef struct
{
    COLORREF colors[NUM_ADV_COLORS];
    NONCLIENTMETRICSW ncm;
    ICONMETRICSW icm;
    int icon_size;
} ADV_VALUES;

static BOOL adv_dirty;
static ADV_VALUES adv_new, adv_old;   /* only what differs from adv_old was edited, and only that is applied */

/* Effects: pending as well, applied with the page */
typedef struct
{
    BOOL transition, fade, smooth, cleartype, large_icons, shadows, drag_full, hide_cues, desktop, dark;
} EFFECTS;

static BOOL effects_dirty;
static EFFECTS effects_new;

static int read_icon_size(void)
{
    WCHAR text[16];
    DWORD size = sizeof(text);
    int value = 0;

    if (!RegGetValueW(HKEY_CURRENT_USER, metrics_key, L"Shell Icon Size", RRF_RT_REG_SZ, NULL, text, &size))
        value = _wtoi(text);
    return value > 0 ? value : 32;
}

/* the caller broadcasts the change with SPI_SETICONMETRICS */
static void write_icon_size(int value)
{
    WCHAR text[16];
    HKEY key;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, metrics_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)) return;
    swprintf(text, ARRAY_SIZE(text), L"%d", value);
    RegSetValueExW(key, L"Shell Icon Size", 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
}

static void read_effects(EFFECTS *e)
{
    UINT type = FE_FONTSMOOTHINGSTANDARD;
    DWORD light = 1, size = sizeof(light);
    BOOL cues = TRUE;

    memset(e, 0, sizeof(*e));
    SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &e->transition, 0);
    SystemParametersInfoW(SPI_GETMENUFADE, 0, &e->fade, 0);
    if (!e->transition) e->fade = TRUE;   /* the first choice, as the disabled list shows it */
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &e->smooth, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &type, 0);
    e->cleartype = type == FE_FONTSMOOTHINGCLEARTYPE;
    e->large_icons = read_icon_size() >= 48;
    SystemParametersInfoW(SPI_GETDROPSHADOW, 0, &e->shadows, 0);
    SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS, 0, &e->drag_full, 0);
    /* TRUE when the underlines are always shown; the check box says the opposite */
    SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &cues, 0);
    e->hide_cues = !cues;
    theme_get_desktop_effects(&e->desktop);
    RegGetValueW(HKEY_CURRENT_USER, personalize_key, L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
    e->dark = !light;
}

/* Every SPIF_SENDCHANGE goes to all windows and waits up to two seconds for one that does not answer: only what was
 * changed is set, and a group of settings is announced once. */
static void apply_effects(void)
{
    const DWORD save = SPIF_UPDATEINIFILE, flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    const EFFECTS *e = &effects_new;
    EFFECTS live;

    read_effects(&live);
    if (e->transition != live.transition || e->fade != live.fade)
    {
        BOOL fade = e->transition && e->fade;

        SystemParametersInfoW(SPI_SETMENUANIMATION, 0, (void *)(ULONG_PTR)e->transition, save);
        SystemParametersInfoW(SPI_SETTOOLTIPANIMATION, 0, (void *)(ULONG_PTR)e->transition, save);
        SystemParametersInfoW(SPI_SETTOOLTIPFADE, 0, (void *)(ULONG_PTR)fade, save);
        SystemParametersInfoW(SPI_SETMENUFADE, 0, (void *)(ULONG_PTR)fade, flags);
    }
    /* other programs read each of these two again when it is announced */
    if (e->smooth != live.smooth) SystemParametersInfoW(SPI_SETFONTSMOOTHING, e->smooth, NULL, flags);
    if (e->cleartype != live.cleartype)
        SystemParametersInfoW(SPI_SETFONTSMOOTHINGTYPE, 0,
                              (void *)(ULONG_PTR)(e->cleartype ? FE_FONTSMOOTHINGCLEARTYPE : FE_FONTSMOOTHINGSTANDARD), flags);
    if (e->large_icons != live.large_icons)
    {
        ICONMETRICSW icm;

        write_icon_size(e->large_icons ? 48 : 32);
        memset(&icm, 0, sizeof(icm));
        icm.cbSize = sizeof(icm);
        if (SystemParametersInfoW(SPI_GETICONMETRICS, sizeof(icm), &icm, 0))
            SystemParametersInfoW(SPI_SETICONMETRICS, sizeof(icm), &icm, flags);
    }
    if (e->shadows != live.shadows) SystemParametersInfoW(SPI_SETDROPSHADOW, 0, (void *)(ULONG_PTR)e->shadows, flags);
    if (e->drag_full != live.drag_full) SystemParametersInfoW(SPI_SETDRAGFULLWINDOWS, e->drag_full, NULL, flags);
    if (e->hide_cues != live.hide_cues) SystemParametersInfoW(SPI_SETKEYBOARDCUES, 0, (void *)(ULONG_PTR)!e->hide_cues, flags);
    if (e->desktop != live.desktop) theme_set_desktop_effects(e->desktop);
    if (e->dark != live.dark)
    {
        DWORD light = !e->dark;

        /* as Windows' Settings: programs read it again when they hear "ImmersiveColorSet"; a message with a string can only
         * be sent, not left for them (SendNotifyMessage) */
        RegSetKeyValueW(HKEY_CURRENT_USER, personalize_key, L"AppsUseLightTheme", REG_DWORD, &light, sizeof(light));
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 1000, NULL);
    }
}

/* Effects dialog */
static INT_PTR CALLBACK effects_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HINSTANCE hinst = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        HWND htrans = GetDlgItem(hwnd, IDC_EFF_TRANSITION_COMBO);
        HWND hsmooth = GetDlgItem(hwnd, IDC_EFF_FONTSMOOTH_COMBO);
        WCHAR buf[64];
        BOOL allowed;
        EFFECTS e;

        if (effects_dirty) e = effects_new;
        else read_effects(&e);

        LoadStringW(hinst, IDS_EFF_FADE, buf, ARRAY_SIZE(buf));
        SendMessageW(htrans, CB_ADDSTRING, 0, (LPARAM)buf);
        LoadStringW(hinst, IDS_EFF_SCROLL, buf, ARRAY_SIZE(buf));
        SendMessageW(htrans, CB_ADDSTRING, 0, (LPARAM)buf);

        LoadStringW(hinst, IDS_EFF_STANDARD, buf, ARRAY_SIZE(buf));
        SendMessageW(hsmooth, CB_ADDSTRING, 0, (LPARAM)buf);
        LoadStringW(hinst, IDS_EFF_CLEARTYPE, buf, ARRAY_SIZE(buf));
        SendMessageW(hsmooth, CB_ADDSTRING, 0, (LPARAM)buf);

        CheckDlgButton(hwnd, IDC_EFF_TRANSITION, e.transition ? BST_CHECKED : BST_UNCHECKED);
        SendMessageW(htrans, CB_SETCURSEL, e.fade ? 0 : 1, 0);
        EnableWindow(htrans, e.transition);
        CheckDlgButton(hwnd, IDC_EFF_FONTSMOOTH, e.smooth ? BST_CHECKED : BST_UNCHECKED);
        SendMessageW(hsmooth, CB_SETCURSEL, e.cleartype ? 1 : 0, 0);
        EnableWindow(hsmooth, e.smooth);
        CheckDlgButton(hwnd, IDC_EFF_LARGEICONS, e.large_icons ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_EFF_MENUSHADOWS, e.shadows ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_EFF_DRAGFULL, e.drag_full ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_EFF_HIDECUES, e.hide_cues ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_EFF_DESKTOP, e.desktop ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(hwnd, IDC_EFF_DESKTOP), theme_get_desktop_effects(&allowed));   /* gray with a theme that has none */
        CheckDlgButton(hwnd, IDC_EFF_DARK, e.dark ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wp))
        {
        case IDC_EFF_TRANSITION:
            EnableWindow(GetDlgItem(hwnd, IDC_EFF_TRANSITION_COMBO),
                         IsDlgButtonChecked(hwnd, IDC_EFF_TRANSITION) == BST_CHECKED);
            return TRUE;

        case IDC_EFF_FONTSMOOTH:
            EnableWindow(GetDlgItem(hwnd, IDC_EFF_FONTSMOOTH_COMBO),
                         IsDlgButtonChecked(hwnd, IDC_EFF_FONTSMOOTH) == BST_CHECKED);
            return TRUE;

        case IDOK:
        {
            EFFECTS *e = &effects_new, live;

            e->transition = IsDlgButtonChecked(hwnd, IDC_EFF_TRANSITION) == BST_CHECKED;
            e->fade = !e->transition || SendDlgItemMessageW(hwnd, IDC_EFF_TRANSITION_COMBO, CB_GETCURSEL, 0, 0) == 0;
            e->smooth = IsDlgButtonChecked(hwnd, IDC_EFF_FONTSMOOTH) == BST_CHECKED;
            e->cleartype = SendDlgItemMessageW(hwnd, IDC_EFF_FONTSMOOTH_COMBO, CB_GETCURSEL, 0, 0) == 1;
            e->large_icons = IsDlgButtonChecked(hwnd, IDC_EFF_LARGEICONS) == BST_CHECKED;
            e->shadows = IsDlgButtonChecked(hwnd, IDC_EFF_MENUSHADOWS) == BST_CHECKED;
            e->drag_full = IsDlgButtonChecked(hwnd, IDC_EFF_DRAGFULL) == BST_CHECKED;
            e->hide_cues = IsDlgButtonChecked(hwnd, IDC_EFF_HIDECUES) == BST_CHECKED;
            e->desktop = IsDlgButtonChecked(hwnd, IDC_EFF_DESKTOP) == BST_CHECKED;
            e->dark = IsDlgButtonChecked(hwnd, IDC_EFF_DARK) == BST_CHECKED;
            read_effects(&live);
            effects_dirty = memcmp(e, &live, sizeof(live)) != 0;
            EndDialog(hwnd, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* Advanced Appearance item descriptors */
typedef struct
{
    UINT name_id;
    int size_kind;   /* 0=none, 1=border, 2=caption_h, 3=caption_w, 4=smcaption_h, 5=menu_h, 6=scroll_w, 7=icon_sz, 8=icon_h, 9=icon_v */
    int color1_idx;  /* index into adv_color_names, or -1 */
    int color2_idx;
    int font_color_idx;
    int font_kind;   /* 0=none, 1=caption, 2=smcaption, 3=menu, 4=message, 5=status, 6=icon */
} ADV_ITEM_DEF;

static const ADV_ITEM_DEF adv_items[] = {
    { IDS_ADV_DESKTOP,     0,  1, -1, -1, 0 },
    { IDS_ADV_3DOBJECTS,   0, 15, -1, 18, 0 },
    { IDS_ADV_ACTIVETITLE, 2,  2, 26,  9, 1 },
    { IDS_ADV_ACTIVEBDR,   1, 10, -1, -1, 0 },
    { IDS_ADV_APPWS,       0, 12, -1, -1, 0 },
    { IDS_ADV_CAPBTNS,     3, -1, -1, -1, 0 },
    { IDS_ADV_ICON,        7, -1, -1, -1, 6 },
    { IDS_ADV_ICON_H,      8, -1, -1, -1, 0 },
    { IDS_ADV_ICON_V,      9, -1, -1, -1, 0 },
    { IDS_ADV_INACTTITLE,  2,  3, 27, 19, 1 },
    { IDS_ADV_INACTBDR,    1, 11, -1, -1, 0 },
    { IDS_ADV_MENU,        5,  4, -1,  7, 3 },
    { IDS_ADV_MSGBOX,      0, -1, -1,  8, 4 },
    { IDS_ADV_PALETTE,     4, -1, -1, -1, 2 },
    { IDS_ADV_SCROLLBAR,   6,  0, -1, -1, 0 },
    { IDS_ADV_SELECTED,    5, 13, -1, 14, 3 },
    { IDS_ADV_TOOLTIP,     0, 24, -1, 23, 5 },
    { IDS_ADV_WINDOW,      0,  5, -1,  8, 0 },
};

static const int adv_font_sizes[] = { 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24 };

typedef struct
{
    ADV_VALUES val, old;
    int sel;
    BOOL updating;
    PREVIEW_DATA preview;
} ADV_STATE;

static LOGFONTW *adv_item_font(ADV_STATE *st, int font_kind)
{
    switch (font_kind)
    {
    case 1: return &st->val.ncm.lfCaptionFont;
    case 2: return &st->val.ncm.lfSmCaptionFont;
    case 3: return &st->val.ncm.lfMenuFont;
    case 4: return &st->val.ncm.lfMessageFont;
    case 5: return &st->val.ncm.lfStatusFont;
    case 6: return &st->val.icm.lfFont;
    }
    return NULL;
}

static int adv_get_size(const ADV_STATE *st, int kind)
{
    switch (kind)
    {
    case 1: return st->val.ncm.iBorderWidth;
    case 2: return st->val.ncm.iCaptionHeight;
    case 3: return st->val.ncm.iCaptionWidth;
    case 4: return st->val.ncm.iSmCaptionHeight;
    case 5: return st->val.ncm.iMenuHeight;
    case 6: return st->val.ncm.iScrollWidth;
    case 7: return st->val.icon_size;
    case 8: return st->val.icm.iHorzSpacing;
    case 9: return st->val.icm.iVertSpacing;
    }
    return 0;
}

static void adv_set_size(ADV_STATE *st, int kind, int val)
{
    /* a typed number is not held in the range of the arrows */
    if (val < 1) val = 1;
    if (val > (kind == 1 ? 50 : 150)) val = kind == 1 ? 50 : 150;
    switch (kind)
    {
    case 1: st->val.ncm.iBorderWidth = val; break;
    case 2: st->val.ncm.iCaptionHeight = val; break;
    case 3: st->val.ncm.iCaptionWidth = val; break;
    case 4: st->val.ncm.iSmCaptionHeight = val; break;
    case 5: st->val.ncm.iMenuHeight = val; break;
    case 6: st->val.ncm.iScrollWidth = st->val.ncm.iScrollHeight = val; break;
    case 7: st->val.icon_size = max(16, min(val, 72)); break;
    case 8: st->val.icm.iHorzSpacing = val; break;
    case 9: st->val.icm.iVertSpacing = val; break;
    }
}

static void adv_colors_to_preview(const COLORREF *colors, PREVIEW_DATA *data)
{
    data->cr_desktop = colors[1];
    data->cr_active_caption = colors[2];
    data->cr_active_text = colors[9];
    data->cr_inactive_caption = colors[3];
    data->cr_inactive_text = colors[19];
    data->cr_btn_face = colors[15];
    data->cr_btn_text = colors[18];
    data->cr_window = colors[5];
    data->cr_window_text = colors[8];
    data->cr_menu = colors[4];
    data->cr_menu_text = colors[7];
}

/* The colors to start from: those in use, or those of the scheme or style chosen on the page and not applied yet */
static void adv_read_colors(HWND hwnd, COLORREF *colors)
{
    unsigned int i;

    for (i = 0; i < NUM_ADV_COLORS; i++) colors[i] = GetSysColor(adv_color_names[i].index);
    if (!dirty) return;
    if (!pending.theme_path[0])
    {
        for (i = 0; i < NUM_ADV_COLORS; i++)
        {
            WCHAR text[64];
            int r, g, b;

            GetPrivateProfileStringW(L"Control Panel\\Colors", adv_color_names[i].name, L"", text, ARRAY_SIZE(text), classic_selected);
            if (swscanf(text, L"%d %d %d", &r, &g, &b) == 3) colors[i] = RGB(r, g, b);
        }
    }
    else
    {
        typedef HRESULT (WINAPI *OPEN)(LPCWSTR, LPCWSTR, LPCWSTR, HANDLE *, DWORD);
        typedef HRESULT (WINAPI *CLOSE)(HANDLE);
        typedef HTHEME (WINAPI *OPEN_DATA)(HANDLE, HWND, LPCWSTR, DWORD);
        HMODULE module = GetModuleHandleW(L"uxtheme.dll");
        OPEN open = (OPEN)GetProcAddress(module, MAKEINTRESOURCEA(2));
        CLOSE close = (CLOSE)GetProcAddress(module, MAKEINTRESOURCEA(3));
        OPEN_DATA open_data = (OPEN_DATA)GetProcAddress(module, MAKEINTRESOURCEA(16));
        HANDLE file;
        HTHEME theme;

        if (!open || !close || !open_data ||
            FAILED(open(pending.theme_path, pending.color_name, pending.size_name, &file, 0))) return;
        if ((theme = open_data(file, hwnd, L"Window", 0)))
        {
            for (i = 0; i < NUM_ADV_COLORS; i++) colors[i] = GetThemeSysColor(theme, adv_color_names[i].index);
            CloseThemeData(theme);
        }
        close(file);
    }
}

static void adv_update_preview(HWND hwnd, ADV_STATE *st)
{
    adv_colors_to_preview(st->val.colors, &st->preview);
    preview_update(GetDlgItem(hwnd, IDC_ADV_PREVIEW), &st->preview);
}

static void adv_sync_controls(HWND hwnd, ADV_STATE *st)
{
    const ADV_ITEM_DEF *def = &adv_items[st->sel];
    LOGFONTW *lf = adv_item_font(st, def->font_kind);
    BOOL has_size = (def->size_kind != 0);
    BOOL has_c1 = (def->color1_idx >= 0);
    BOOL has_c2 = (def->color2_idx >= 0);
    BOOL has_fc = (def->font_color_idx >= 0);
    BOOL has_font = (lf != NULL);

    st->updating = TRUE;

    EnableWindow(GetDlgItem(hwnd, IDC_ADV_SIZE_LBL), has_size);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_SIZE), has_size);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_SIZE_SPIN), has_size);
    if (has_size)
        SetDlgItemInt(hwnd, IDC_ADV_SIZE, adv_get_size(st, def->size_kind), FALSE);
    else
        SetDlgItemTextW(hwnd, IDC_ADV_SIZE, L"");

    EnableWindow(GetDlgItem(hwnd, IDC_ADV_COLOR1_LBL), has_c1);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_COLOR1), has_c1);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_COLOR2_LBL), has_c2);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_COLOR2), has_c2);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTCOLOR_LBL), has_fc);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTCOLOR), has_fc);

    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONT_LBL), has_font);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONT), has_font);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTSIZE_LBL), has_font);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTSIZE), has_font);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTBOLD), has_font);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_FONTITALIC), has_font);

    if (has_font)
    {
        HDC hdc = GetDC(hwnd);
        int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
        int pt = MulDiv(abs(lf->lfHeight), 72, dpi ? dpi : 96);
        int idx, i, best = 2;

        if (hdc) ReleaseDC(hwnd, hdc);
        idx = SendDlgItemMessageW(hwnd, IDC_ADV_FONT, CB_FINDSTRINGEXACT, -1, (LPARAM)lf->lfFaceName);
        SendDlgItemMessageW(hwnd, IDC_ADV_FONT, CB_SETCURSEL, idx, 0);
        for (i = 0; i < ARRAY_SIZE(adv_font_sizes); i++)
            if (abs(adv_font_sizes[i] - pt) < abs(adv_font_sizes[best] - pt)) best = i;
        SendDlgItemMessageW(hwnd, IDC_ADV_FONTSIZE, CB_SETCURSEL, best, 0);
        CheckDlgButton(hwnd, IDC_ADV_FONTBOLD, lf->lfWeight >= FW_BOLD ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_ADV_FONTITALIC, lf->lfItalic ? BST_CHECKED : BST_UNCHECKED);
    }
    else
    {
        SendDlgItemMessageW(hwnd, IDC_ADV_FONT, CB_SETCURSEL, -1, 0);
        SendDlgItemMessageW(hwnd, IDC_ADV_FONTSIZE, CB_SETCURSEL, -1, 0);
        CheckDlgButton(hwnd, IDC_ADV_FONTBOLD, BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_ADV_FONTITALIC, BST_UNCHECKED);
    }

    InvalidateRect(GetDlgItem(hwnd, IDC_ADV_COLOR1), NULL, TRUE);
    InvalidateRect(GetDlgItem(hwnd, IDC_ADV_COLOR2), NULL, TRUE);
    InvalidateRect(GetDlgItem(hwnd, IDC_ADV_FONTCOLOR), NULL, TRUE);
    st->updating = FALSE;
}

static int CALLBACK enum_adv_fonts(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM lp)
{
    HWND combo = (HWND)lp;
    if (lf->lfFaceName[0] && lf->lfFaceName[0] != L'@' &&
        SendMessageW(combo, CB_FINDSTRINGEXACT, -1, (LPARAM)lf->lfFaceName) == CB_ERR)
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)lf->lfFaceName);
    return 1;
}

static void adv_pick_color(HWND hwnd, ADV_STATE *st, int color_idx, int ctrl_id)
{
    static COLORREF cust[16];
    CHOOSECOLORW cc;

    if (color_idx < 0 || color_idx >= (int)NUM_ADV_COLORS) return;
    memset(&cc, 0, sizeof(cc));
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd;
    cc.rgbResult = st->val.colors[color_idx];
    cc.lpCustColors = cust;
    cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (ChooseColorW(&cc))
    {
        st->val.colors[color_idx] = cc.rgbResult;
        InvalidateRect(GetDlgItem(hwnd, ctrl_id), NULL, TRUE);
        adv_update_preview(hwnd, st);
    }
}

static INT_PTR CALLBACK adv_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    ADV_STATE *st = (ADV_STATE *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HINSTANCE hinst = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        HWND helem = GetDlgItem(hwnd, IDC_ADV_ELEMENT);
        HWND hfont = GetDlgItem(hwnd, IDC_ADV_FONT);
        HWND hfsize = GetDlgItem(hwnd, IDC_ADV_FONTSIZE);
        WCHAR buf[128];
        LOGFONTW lf;
        HDC hdc;
        unsigned int i;

        st = calloc(1, sizeof(*st));
        if (!st) { EndDialog(hwnd, IDCANCEL); return TRUE; }
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)st);

        if (adv_dirty)
        {
            st->val = adv_new;
            st->old = adv_old;
        }
        else
        {
            adv_read_colors(hwnd, st->val.colors);
            st->val.ncm.cbSize = sizeof(st->val.ncm);
            SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(st->val.ncm), &st->val.ncm, 0);
            st->val.icm.cbSize = sizeof(st->val.icm);
            SystemParametersInfoW(SPI_GETICONMETRICS, sizeof(st->val.icm), &st->val.icm, 0);
            st->val.icon_size = read_icon_size();
            st->old = st->val;
        }
        st->preview = pending;

        for (i = 0; i < ARRAY_SIZE(adv_items); i++)
        {
            LoadStringW(hinst, adv_items[i].name_id, buf, ARRAY_SIZE(buf));
            SendMessageW(helem, CB_ADDSTRING, 0, (LPARAM)buf);
        }
        SendMessageW(helem, CB_SETCURSEL, 0, 0);

        SendDlgItemMessageW(hwnd, IDC_ADV_SIZE_SPIN, UDM_SETRANGE32, 1, 150);

        memset(&lf, 0, sizeof(lf));
        lf.lfCharSet = DEFAULT_CHARSET;
        hdc = GetDC(hwnd);
        if (hdc)
        {
            EnumFontFamiliesExW(hdc, &lf, enum_adv_fonts, (LPARAM)hfont, 0);
            ReleaseDC(hwnd, hdc);
        }

        for (i = 0; i < ARRAY_SIZE(adv_font_sizes); i++)
        {
            swprintf(buf, ARRAY_SIZE(buf), L"%d", adv_font_sizes[i]);
            SendMessageW(hfsize, CB_ADDSTRING, 0, (LPARAM)buf);
        }

        if (pending.theme_path[0])
        {
            LoadStringW(hinst, IDS_ADV_STYLE_NOTE, buf, ARRAY_SIZE(buf));
            SetDlgItemTextW(hwnd, IDC_ADV_STYLE_NOTE, buf);
        }

        st->sel = 0;
        adv_sync_controls(hwnd, st);
        adv_update_preview(hwnd, st);
        return TRUE;
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lp;
        if (st && (dis->CtlID == IDC_ADV_COLOR1 || dis->CtlID == IDC_ADV_COLOR2 || dis->CtlID == IDC_ADV_FONTCOLOR))
        {
            const ADV_ITEM_DEF *def = &adv_items[st->sel];
            int idx = dis->CtlID == IDC_ADV_COLOR1 ? def->color1_idx :
                      dis->CtlID == IDC_ADV_COLOR2 ? def->color2_idx : def->font_color_idx;
            RECT rc = dis->rcItem;

            DrawEdge(dis->hDC, &rc, (dis->itemState & ODS_SELECTED) ? EDGE_SUNKEN : EDGE_RAISED, BF_RECT | BF_ADJUST);
            if (idx >= 0 && !(dis->itemState & ODS_DISABLED))
            {
                HBRUSH brush = CreateSolidBrush(st->val.colors[idx]);
                FillRect(dis->hDC, &rc, brush);
                DeleteObject(brush);
            }
            else
                FillRect(dis->hDC, &rc, GetSysColorBrush(COLOR_BTNFACE));
            if (dis->itemState & ODS_FOCUS)
                DrawFocusRect(dis->hDC, &rc);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (!st || st->updating) break;
        switch (LOWORD(wp))
        {
        case IDC_ADV_ELEMENT:
            if (HIWORD(wp) == CBN_SELCHANGE)
            {
                int sel = (int)SendDlgItemMessageW(hwnd, IDC_ADV_ELEMENT, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < (int)ARRAY_SIZE(adv_items))
                {
                    st->sel = sel;
                    adv_sync_controls(hwnd, st);
                }
            }
            return TRUE;

        case IDC_ADV_SIZE:
            if (HIWORD(wp) == EN_CHANGE && adv_items[st->sel].size_kind)
            {
                BOOL ok = FALSE;
                UINT val = GetDlgItemInt(hwnd, IDC_ADV_SIZE, &ok, FALSE);
                if (ok) adv_set_size(st, adv_items[st->sel].size_kind, (int)val);
            }
            return TRUE;

        case IDC_ADV_COLOR1:
            adv_pick_color(hwnd, st, adv_items[st->sel].color1_idx, IDC_ADV_COLOR1);
            return TRUE;

        case IDC_ADV_COLOR2:
            adv_pick_color(hwnd, st, adv_items[st->sel].color2_idx, IDC_ADV_COLOR2);
            return TRUE;

        case IDC_ADV_FONTCOLOR:
            adv_pick_color(hwnd, st, adv_items[st->sel].font_color_idx, IDC_ADV_FONTCOLOR);
            return TRUE;

        case IDC_ADV_FONT:
            if (HIWORD(wp) == CBN_SELCHANGE)
            {
                LOGFONTW *lf = adv_item_font(st, adv_items[st->sel].font_kind);
                int idx = (int)SendDlgItemMessageW(hwnd, IDC_ADV_FONT, CB_GETCURSEL, 0, 0);
                if (lf && idx >= 0)
                    SendDlgItemMessageW(hwnd, IDC_ADV_FONT, CB_GETLBTEXT, idx, (LPARAM)lf->lfFaceName);
            }
            return TRUE;

        case IDC_ADV_FONTSIZE:
            if (HIWORD(wp) == CBN_SELCHANGE)
            {
                LOGFONTW *lf = adv_item_font(st, adv_items[st->sel].font_kind);
                int idx = (int)SendDlgItemMessageW(hwnd, IDC_ADV_FONTSIZE, CB_GETCURSEL, 0, 0);
                if (lf && idx >= 0 && idx < (int)ARRAY_SIZE(adv_font_sizes))
                {
                    HDC hdc = GetDC(hwnd);
                    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
                    if (hdc) ReleaseDC(hwnd, hdc);
                    lf->lfHeight = -MulDiv(adv_font_sizes[idx], dpi ? dpi : 96, 72);
                }
            }
            return TRUE;

        case IDC_ADV_FONTBOLD:
        {
            LOGFONTW *lf = adv_item_font(st, adv_items[st->sel].font_kind);
            if (lf)
                lf->lfWeight = (IsDlgButtonChecked(hwnd, IDC_ADV_FONTBOLD) == BST_CHECKED) ? FW_BOLD : FW_NORMAL;
            return TRUE;
        }

        case IDC_ADV_FONTITALIC:
        {
            LOGFONTW *lf = adv_item_font(st, adv_items[st->sel].font_kind);
            if (lf)
                lf->lfItalic = (IsDlgButtonChecked(hwnd, IDC_ADV_FONTITALIC) == BST_CHECKED) ? 1 : 0;
            return TRUE;
        }

        case IDOK:
            adv_new = st->val;
            adv_old = st->old;
            adv_dirty = memcmp(&adv_new, &adv_old, sizeof(adv_new)) != 0;
            adv_colors_to_preview(adv_new.colors, &pending);
            EndDialog(hwnd, IDOK);
            return TRUE;

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;

    case WM_DESTROY:
        free(st);
        SetWindowLongPtrW(hwnd, DWLP_USER, 0);
        break;
    }
    return FALSE;
}

/* put the edited sizes and fonts into the ones in use */
static void adv_merge_metrics(NONCLIENTMETRICSW *ncm, ICONMETRICSW *icm)
{
    const NONCLIENTMETRICSW *n=&adv_new.ncm,*o=&adv_old.ncm;
    const ICONMETRICSW *in=&adv_new.icm,*io=&adv_old.icm;
    if(n->iBorderWidth!=o->iBorderWidth) ncm->iBorderWidth=n->iBorderWidth;
    if(n->iScrollWidth!=o->iScrollWidth) ncm->iScrollWidth=n->iScrollWidth;
    if(n->iScrollHeight!=o->iScrollHeight) ncm->iScrollHeight=n->iScrollHeight;
    if(n->iCaptionWidth!=o->iCaptionWidth) ncm->iCaptionWidth=n->iCaptionWidth;
    if(n->iCaptionHeight!=o->iCaptionHeight) ncm->iCaptionHeight=n->iCaptionHeight;
    if(n->iSmCaptionHeight!=o->iSmCaptionHeight) ncm->iSmCaptionHeight=n->iSmCaptionHeight;
    if(n->iMenuHeight!=o->iMenuHeight) ncm->iMenuHeight=n->iMenuHeight;
    if(memcmp(&n->lfCaptionFont,&o->lfCaptionFont,sizeof(LOGFONTW))) ncm->lfCaptionFont=n->lfCaptionFont;
    if(memcmp(&n->lfSmCaptionFont,&o->lfSmCaptionFont,sizeof(LOGFONTW))) ncm->lfSmCaptionFont=n->lfSmCaptionFont;
    if(memcmp(&n->lfMenuFont,&o->lfMenuFont,sizeof(LOGFONTW))) ncm->lfMenuFont=n->lfMenuFont;
    if(memcmp(&n->lfMessageFont,&o->lfMessageFont,sizeof(LOGFONTW))) ncm->lfMessageFont=n->lfMessageFont;
    if(memcmp(&n->lfStatusFont,&o->lfStatusFont,sizeof(LOGFONTW))) ncm->lfStatusFont=n->lfStatusFont;
    if(in->iHorzSpacing!=io->iHorzSpacing) icm->iHorzSpacing=in->iHorzSpacing;
    if(in->iVertSpacing!=io->iVertSpacing) icm->iVertSpacing=in->iVertSpacing;
    if(memcmp(&in->lfFont,&io->lfFont,sizeof(LOGFONTW))) icm->lfFont=in->lfFont;
}

static void read_metrics(NONCLIENTMETRICSW *ncm, ICONMETRICSW *icm)
{
    memset(ncm,0,sizeof(*ncm)); ncm->cbSize=sizeof(*ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(*ncm),ncm,0);
    memset(icm,0,sizeof(*icm)); icm->cbSize=sizeof(*icm);
    SystemParametersInfoW(SPI_GETICONMETRICS,sizeof(*icm),icm,0);
}

static void update_preview(HWND hwnd)
{
    int style=SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_GETCURSEL,0,0);
    int color=SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_GETCURSEL,0,0);
    int size=SendDlgItemMessageW(hwnd,IDC_APP_FONTSIZE,CB_GETCURSEL,0,0);
    if(style<0 || style>=style_count) return;
    if(!style && color>=0 && color<classic_count)
    { lstrcpyW(classic_selected,classic[color]); preview_theme_data(&pending,classic[color]); }
    lstrcpyW(pending.theme_path,styles[style]);
    if(style && color>=0 && color<color_count) lstrcpynW(pending.color_name,colors[color].name,64);
    if(style && size>=0 && size<size_count) lstrcpynW(pending.size_name,sizes[size].name,64);
    pending.font_size=max(0,size);
    if(adv_dirty) adv_colors_to_preview(adv_new.colors,&pending);
    preview_update(GetDlgItem(hwnd,IDC_APP_PREVIEW),&pending);
}

static void fill_choices(HWND hwnd, BOOL reset)
{
    HMODULE module=GetModuleHandleW(L"uxtheme.dll");
    ENUM_CHOICE enum_color=(ENUM_CHOICE)GetProcAddress(module,MAKEINTRESOURCEA(9));
    ENUM_CHOICE enum_size=(ENUM_CHOICE)GetProcAddress(module,MAKEINTRESOURCEA(10));
    int style=SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_GETCURSEL,0,0), i,selection=0;
    WCHAR name[MAX_PATH];
    color_count=size_count=0;
    SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_RESETCONTENT,0,0);
    SendDlgItemMessageW(hwnd,IDC_APP_FONTSIZE,CB_RESETCONTENT,0,0);
    if(style<0 || style>=style_count)
    {
        EnableWindow(GetDlgItem(hwnd,IDC_APP_COLORSCHEME),FALSE);
        EnableWindow(GetDlgItem(hwnd,IDC_APP_FONTSIZE),FALSE);
        return;
    }
    if(style)
    {
        for(i=0;i<MAX_CHOICES && enum_color && SUCCEEDED(enum_color(styles[style],NULL,i,&colors[i]));i++)
        {
            SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_ADDSTRING,0,(LPARAM)(colors[i].display[0]?colors[i].display:colors[i].name));
            if(!reset && !wcsicmp(colors[i].name,pending.color_name)) selection=i;
        }
        color_count=i;
    }
    else
    {
        for(i=0;i<classic_count;i++)
        {
            GetPrivateProfileStringW(L"Theme",L"DisplayName",PathFindFileNameW(classic[i]),name,MAX_PATH,classic[i]);
            SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_ADDSTRING,0,(LPARAM)name);
            if(!reset && !wcsicmp(classic[i],classic_selected)) selection=i;
        }
    }
    SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_SETCURSEL,selection,0);
    selection=0;
    if(style)
    {
        WCHAR *color=color_count?colors[SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_GETCURSEL,0,0)].name:NULL;
        for(i=0;i<MAX_CHOICES && enum_size && SUCCEEDED(enum_size(styles[style],color,i,&sizes[i]));i++)
        {
            SendDlgItemMessageW(hwnd,IDC_APP_FONTSIZE,CB_ADDSTRING,0,(LPARAM)(sizes[i].display[0]?sizes[i].display:sizes[i].name));
            if(!reset && !wcsicmp(sizes[i].name,pending.size_name)) selection=i;
        }
        size_count=i;
    }
    else
    {
        SendDlgItemMessageW(hwnd,IDC_APP_FONTSIZE,CB_ADDSTRING,0,(LPARAM)L"Normal");
        size_count=1;
    }
    SendDlgItemMessageW(hwnd,IDC_APP_FONTSIZE,CB_SETCURSEL,selection,0);
    EnableWindow(GetDlgItem(hwnd,IDC_APP_COLORSCHEME),style?color_count>0:classic_count>0);
    EnableWindow(GetDlgItem(hwnd,IDC_APP_FONTSIZE),size_count>1);
    update_preview(hwnd);
}

/* Wine brings a style of its own, "aero", which none of our themes uses: beside our Aero it looked like a second one */
static BOOL is_wine_style(const WCHAR *path)
{
    WCHAR own[MAX_PATH];

    preview_expand_path(L"%ResourceDir%\\Themes\\aero\\aero.msstyles", own);
    return !wcsicmp(path, own);
}

static void refresh_styles(HWND hwnd)
{
    WCHAR paths[MAX_STYLES][MAX_PATH],name[MAX_PATH],value[MAX_PATH]; int n,i,selected=pending.theme_path[0]?-1:0;
    styles[0][0]=0; style_count=1;
    SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_RESETCONTENT,0,0);
    SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_ADDSTRING,0,(LPARAM)L"Windows Classic style");
    n=preview_find_files(L".msstyles",paths,MAX_STYLES-1);
    for(i=0;i<n;i++)
    {
        THEME_NAMES check;
        ENUM_CHOICE enumerate=(ENUM_CHOICE)GetProcAddress(GetModuleHandleW(L"uxtheme.dll"),MAKEINTRESOURCEA(9));
        if(!enumerate || FAILED(enumerate(paths[i],NULL,0,&check))) continue;
        if(is_wine_style(paths[i]) && wcsicmp(paths[i],pending.theme_path)) continue;
        lstrcpyW(styles[style_count],paths[i]);
        lstrcpyW(name,PathFindFileNameW(paths[i])); PathRemoveExtensionW(name);
        if(!wcsicmp(name,L"Luna")) lstrcpyW(name,L"Windows XP style");
        SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_ADDSTRING,0,(LPARAM)name);
        if(!wcsicmp(paths[i],pending.theme_path)) selected=style_count;
        style_count++;
    }
    classic_count=0; n=preview_find_files(L".theme",paths,MAX_STYLES);
    for(i=0;i<n && classic_count<MAX_CHOICES;i++)
    {
        GetPrivateProfileStringW(L"VisualStyles",L"Path",L"",value,MAX_PATH,paths[i]);
        if(!value[0]) lstrcpyW(classic[classic_count++],paths[i]);
    }
    SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_SETCURSEL,selected,0);
    fill_choices(hwnd,FALSE);
}

static BOOL apply_appearance(HWND hwnd)
{
    WCHAR dir[MAX_PATH],path[MAX_PATH],current[MAX_PATH],section[4096];
    WCHAR wallpaper_style[16]; PREVIEW_DATA live;
    NONCLIENTMETRICSW ncm,now_ncm; ICONMETRICSW icm,now_icm;
    int indices[NUM_ADV_COLORS]; COLORREF values[NUM_ADV_COLORS]; int changed=0;
    DWORD bytes=sizeof(current); int style,color; unsigned int i;
    if(pending.theme_path[0])
    {
        typedef HRESULT (WINAPI *OPEN)(LPCWSTR,LPCWSTR,LPCWSTR,HANDLE *,DWORD);
        typedef HRESULT (WINAPI *CLOSE)(HANDLE);
        HMODULE module=GetModuleHandleW(L"uxtheme.dll"); HANDLE file;
        OPEN open=(OPEN)GetProcAddress(module,MAKEINTRESOURCEA(2));
        CLOSE close=(CLOSE)GetProcAddress(module,MAKEINTRESOURCEA(3));
        if(!open || !close || FAILED(open(pending.theme_path,pending.color_name,pending.size_name,&file,0))) return FALSE;
        close(file);
    }
    if(FAILED(SHGetFolderPathW(NULL,CSIDL_APPDATA,NULL,SHGFP_TYPE_CURRENT,dir))) return FALSE;
    lstrcatW(dir,L"\\Microsoft\\Windows\\Themes"); SHCreateDirectoryExW(hwnd,dir,NULL);
    swprintf(path,MAX_PATH,L"%s\\WineExplorer Custom.theme",dir);
    current[0]=0; RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",L"CurrentTheme",RRF_RT_REG_SZ,NULL,current,&bytes);
    if(current[0] && wcsicmp(current,path) && !CopyFileW(current,path,FALSE)) return FALSE;
    preview_init_data(&live);
    swprintf(wallpaper_style,16,L"%d",live.wallpaper_style==1?0:live.wallpaper_style);
    if(!WritePrivateProfileStringW(L"Theme",L"DisplayName",L"Custom",path) ||
       !WritePrivateProfileStringW(L"VisualStyles",L"Path",pending.theme_path,path) ||
       !WritePrivateProfileStringW(L"VisualStyles",L"ColorStyle",pending.color_name,path) ||
       !WritePrivateProfileStringW(L"VisualStyles",L"Size",pending.size_name,path) ||
       !WritePrivateProfileStringW(L"Control Panel\\Desktop",L"Wallpaper",live.wallpaper_path,path) ||
       !WritePrivateProfileStringW(L"Control Panel\\Desktop",L"WallpaperStyle",wallpaper_style,path) ||
       !WritePrivateProfileStringW(L"Control Panel\\Desktop",L"TileWallpaper",live.wallpaper_style==1?L"1":L"0",path)) return FALSE;
    style=SendDlgItemMessageW(hwnd,IDC_APP_STYLE,CB_GETCURSEL,0,0);
    color=SendDlgItemMessageW(hwnd,IDC_APP_COLORSCHEME,CB_GETCURSEL,0,0);
    if(!style && color>=0 && color<classic_count)
    {
        GetPrivateProfileSectionW(L"Control Panel\\Colors",section,4096,classic[color]);
        if(!WritePrivateProfileSectionW(L"Control Panel\\Colors",section,path)) return FALSE;
    }
    for(i=0;adv_dirty && i<NUM_ADV_COLORS;i++)
    {
        WCHAR buf[64];
        if(adv_new.colors[i]==adv_old.colors[i]) continue;
        indices[changed]=adv_color_names[i].index; values[changed++]=adv_new.colors[i];
        swprintf(buf,ARRAY_SIZE(buf),L"%u %u %u",GetRValue(adv_new.colors[i]),GetGValue(adv_new.colors[i]),GetBValue(adv_new.colors[i]));
        if(!WritePrivateProfileStringW(L"Control Panel\\Colors",adv_color_names[i].name,buf,path)) return FALSE;
    }
    read_metrics(&ncm,&icm);
    if(!theme_apply_file(path)) return FALSE;

    /* The sizes and fonts come after the theme: a visual style sets its own, and going to Windows Classic puts back
     * those from before the last style, also when it was Windows Classic already; then they stay as they were. */
    read_metrics(&now_ncm,&now_icm);
    if(live.theme_path[0] || pending.theme_path[0]) { ncm=now_ncm; icm=now_icm; }
    if(adv_dirty) adv_merge_metrics(&ncm,&icm);
    if(adv_dirty && adv_new.icon_size!=adv_old.icon_size) { write_icon_size(adv_new.icon_size); now_icm.cbSize=0; }
    if(memcmp(&ncm,&now_ncm,sizeof(ncm))) SystemParametersInfoW(SPI_SETNONCLIENTMETRICS,sizeof(ncm),&ncm,SPIF_UPDATEINIFILE|SPIF_SENDCHANGE);
    if(memcmp(&icm,&now_icm,sizeof(icm))) SystemParametersInfoW(SPI_SETICONMETRICS,sizeof(icm),&icm,SPIF_UPDATEINIFILE|SPIF_SENDCHANGE);
    if(!pending.theme_path[0]) theme_page_save_metrics(path);
    /* the theme engine leaves the colors to a visual style; the edited ones are set as on Windows XP */
    if(changed && pending.theme_path[0]) SetSysColors(changed,indices,values);
    return TRUE;
}

INT_PTR CALLBACK appearance_page_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg)
    {
    case WM_INITDIALOG:
        dirty=FALSE;
        adv_dirty=effects_dirty=FALSE;
        /* The first activation below discovers the current style and scheme. */
        return TRUE;
    case WM_COMMAND:
        if(HIWORD(wp)==CBN_DROPDOWN && LOWORD(wp)==IDC_APP_STYLE) { refresh_styles(hwnd); return TRUE; }
        if(LOWORD(wp)==IDC_APP_EFFECTS)
        {
            if(DialogBoxW((HINSTANCE)GetWindowLongPtrW(hwnd,GWLP_HINSTANCE),MAKEINTRESOURCEW(IDD_EFFECTS),hwnd,effects_dlg_proc)==IDOK &&
               effects_dirty)
                SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0);
            return TRUE;
        }
        if(LOWORD(wp)==IDC_APP_ADVANCED)
        {
            if(DialogBoxW((HINSTANCE)GetWindowLongPtrW(hwnd,GWLP_HINSTANCE),MAKEINTRESOURCEW(IDD_ADVAPPEARANCE),hwnd,adv_dlg_proc)==IDOK)
            {
                preview_update(GetDlgItem(hwnd,IDC_APP_PREVIEW),&pending);
                if(adv_dirty) { dirty=TRUE; SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0); }
            }
            return TRUE;
        }
        if(HIWORD(wp)==CBN_SELCHANGE)
        {
            /* another style, scheme or size brings its own values in place of the edited ones */
            if(LOWORD(wp)==IDC_APP_STYLE) { adv_dirty=FALSE; fill_choices(hwnd,TRUE); }
            else if(LOWORD(wp)==IDC_APP_COLORSCHEME) { adv_dirty=FALSE; update_preview(hwnd); fill_choices(hwnd,FALSE); }
            else if(LOWORD(wp)==IDC_APP_FONTSIZE) { adv_dirty=FALSE; update_preview(hwnd); }
            else break;
            dirty=TRUE; SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0); return TRUE;
        }
        break;
    case WM_NOTIFY:
        if(((NMHDR *)lp)->code==PSN_SETACTIVE && !dirty)
        {
            DWORD bytes=sizeof(classic_selected); classic_selected[0]=0;
            RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes",L"CurrentTheme",RRF_RT_REG_SZ,NULL,classic_selected,&bytes);
            preview_init_data(&pending); refresh_styles(hwnd); return TRUE;
        }
        if(((NMHDR *)lp)->code==PSN_APPLY && effects_dirty)
        {
            apply_effects(); effects_dirty=FALSE;
            if(!dirty) return TRUE;
        }
        if(((NMHDR *)lp)->code==PSN_APPLY && dirty)
        {
            if(apply_appearance(hwnd)) { dirty=FALSE; adv_dirty=FALSE; }
            else { MessageBoxW(hwnd,L"The selected appearance could not be applied.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION); SetWindowLongPtrW(hwnd,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE); }
            return TRUE;
        }
        break;
    }
    return FALSE;
}
