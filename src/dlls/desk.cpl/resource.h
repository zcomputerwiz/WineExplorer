/*
 * Copyright 2024 Rémi Bernon for CodeWeavers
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
 */

#ifndef __WINE_DESKCPL_RESOURCE_H
#define __WINE_DESKCPL_RESOURCE_H

#include <stddef.h>
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <commctrl.h>

#define IDS_CPL_NAME        1
#define IDS_CPL_INFO        2

#define IDS_EFF_FADE        10
#define IDS_EFF_SCROLL      11
#define IDS_EFF_STANDARD    12
#define IDS_EFF_CLEARTYPE   13

#define IDS_THEME_FILTER    20
#define IDS_THEME_SAVE_FAIL 21
#define IDS_THEME_DEL_FAIL  22
#define IDS_ALL_FILES       23
#define IDS_ICON_FILTER     24
#define IDS_ICON_NONE       25

#define IDS_CUST_MYDOCS     30
#define IDS_CUST_MYCOMP     31
#define IDS_CUST_MYNET      32
#define IDS_CUST_RB_FULL    33
#define IDS_CUST_RB_EMPTY   34

#define IDS_ADV_STYLE_NOTE  40
#define IDS_ADV_DESKTOP     41
#define IDS_ADV_3DOBJECTS   42
#define IDS_ADV_ACTIVETITLE 43
#define IDS_ADV_ACTIVEBDR   44
#define IDS_ADV_APPWS       45
#define IDS_ADV_CAPBTNS     46
#define IDS_ADV_ICON        47
#define IDS_ADV_ICON_H      48
#define IDS_ADV_ICON_V      49
#define IDS_ADV_INACTTITLE  50
#define IDS_ADV_INACTBDR    51
#define IDS_ADV_MENU        52
#define IDS_ADV_MSGBOX      53
#define IDS_ADV_PALETTE     54
#define IDS_ADV_SCROLLBAR   55
#define IDS_ADV_SELECTED    56
#define IDS_ADV_TOOLTIP     57
#define IDS_ADV_WINDOW      58

#define ICO_MAIN            100

/* Dialog IDs */
#define IDD_DESKTOP         1000
#define IDD_THEMES          1001
#define IDD_BACKGROUND      1002
#define IDD_APPEARANCE      1003
#define IDD_SETTINGS        1004
#define IDD_ADVAPPEARANCE   1005
#define IDD_CUSTDESKTOP     1006
#define IDD_CONFIRMSETTINGS 1007
#define IDD_WAITSETTINGS    1008
#define IDD_EFFECTS         1009
#define IDD_PICKICON        1010
#define IDD_DPI_GENERAL     1011
#define IDD_DPI_CUSTOM      1012

/* Control IDs: Common */
#define IDC_STATIC          -1
#define IDC_CONFIRM_TEXT    2410

/* Themes Tab */
#define IDC_THEME_LIST      2100
#define IDC_THEME_SAVEAS    2101
#define IDC_THEME_DELETE    2102
#define IDC_THEME_PREVIEW   2103

/* Desktop / Background Tab */
#define IDC_BG_PREVIEW      2200
#define IDC_BG_LIST         2201
#define IDC_BG_BROWSE       2202
#define IDC_BG_POSITION     2203
#define IDC_BG_COLOR        2204
#define IDC_BG_CUSTDESK     2205

/* Customize Desktop Dialog */
#define IDC_CUST_MYDOCS     2210
#define IDC_CUST_MYCOMP     2211
#define IDC_CUST_MYNET      2212
#define IDC_CUST_IE         2213
#define IDC_CUST_CHANGEICON 2214
#define IDC_CUST_DEFAULTICON 2215
#define IDC_CUST_ICONLIST   2216

/* Change Icon Dialog */
#define IDC_PICK_FILE       2220
#define IDC_PICK_BROWSE     2221
#define IDC_PICK_LIST       2222

/* Appearance Tab */
#define IDC_APP_PREVIEW     2300
#define IDC_APP_STYLE       2301
#define IDC_APP_COLORSCHEME 2302
#define IDC_APP_FONTSIZE    2303
#define IDC_APP_EFFECTS     2304
#define IDC_APP_ADVANCED    2305

/* Advanced Appearance Dialog */
#define IDC_ADV_PREVIEW     2310
#define IDC_ADV_ELEMENT     2311
#define IDC_ADV_SIZE        2312
#define IDC_ADV_COLOR1      2313
#define IDC_ADV_COLOR2      2314
#define IDC_ADV_FONT        2315
#define IDC_ADV_FONTSIZE    2316
#define IDC_ADV_FONTBOLD    2317
#define IDC_ADV_FONTITALIC  2318
#define IDC_ADV_SIZE_SPIN   2319
#define IDC_ADV_FONTCOLOR   2320
#define IDC_ADV_SIZE_LBL    2321
#define IDC_ADV_COLOR1_LBL  2322
#define IDC_ADV_COLOR2_LBL  2323
#define IDC_ADV_FONT_LBL    2324
#define IDC_ADV_FONTSIZE_LBL 2325
#define IDC_ADV_FONTCOLOR_LBL 2326
#define IDC_ADV_STYLE_NOTE  2327

/* Effects Dialog */
#define IDC_EFF_TRANSITION       2350
#define IDC_EFF_TRANSITION_COMBO 2351
#define IDC_EFF_FONTSMOOTH       2352
#define IDC_EFF_FONTSMOOTH_COMBO 2353
#define IDC_EFF_LARGEICONS       2354
#define IDC_EFF_MENUSHADOWS      2355
#define IDC_EFF_DRAGFULL         2356
#define IDC_EFF_HIDECUES         2357
#define IDC_EFF_DESKTOP          2358
#define IDC_EFF_DARK             2359

/* Settings Tab */
#define IDC_SET_MONITOR_IMG 2400
#define IDC_SET_DISPLAY_LBL 2401
#define IDC_SET_RES_SLIDER  2402
#define IDC_SET_RES_TEXT    2403
#define IDC_SET_BPP_COMBO   2404
#define IDC_SET_ADVANCED    2405
#define IDC_SET_DISPLAY_COMBO 2406

/* Settings > Advanced > General */
#define IDC_DPI_SIZE            2420
#define IDC_DPI_TEXT            2421
#define IDC_DPI_NOTE            2422
#define IDC_DPI_COMPAT_RESTART  2423
#define IDC_DPI_COMPAT_APPLY    2424
#define IDC_DPI_COMPAT_ASK      2425
#define IDC_DPI_PERCENT         2426
#define IDC_DPI_RULER           2427
#define IDC_DPI_SAMPLE          2428

/* Original Virtual Desktop Dialog Controls */
#define IDC_VIRTUAL_DESKTOP         2000
#define IDC_DISPLAY_SETTINGS_LIST   2001
#define IDC_DISPLAY_SETTINGS_RESET  2002
#define IDC_DISPLAY_SETTINGS_APPLY  2003

#endif /* __WINE_DESKCPL_RESOURCE_H */
