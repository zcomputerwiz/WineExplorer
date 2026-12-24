/*
 * WineExplorer Desktop Environment - intl.h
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

#ifndef _INTL_H
#define _INTL_H

#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#ifndef UNICODE
#define UNICODE   /* the ReactOS sources use the WCHAR names */
#endif
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#include <winuser.h>
#include <winternl.h>
#include <commctrl.h>
#include <prsht.h>
#include <cpl.h>
#include <setupapi.h>

#include "wine/debug.h"

#include "resource.h"

#define DECIMAL_RADIX          10

/* Limits */
#define MAX_FMT_SIZE           30
#define MAX_STR_SIZE          128
#define MAX_SAMPLES_STR_SIZE   70

#define MAX_NUMDECIMALSEP       4
#define MAX_NUMTHOUSANDSEP      4
#define MAX_NUMNEGATIVESIGN     5
#define MAX_NUMPOSITIVESIGN     5
#define MAX_NUMLISTSEP          4
#define MAX_NUMNATIVEDIGITS    11

#define MAX_CURRSYMBOL         13
#define MAX_CURRDECIMALSEP      4
#define MAX_CURRTHOUSANDSEP     4
#define MAX_CURRGROUPING       10

#define MAX_TIMEFORMAT         80
#define MAX_TIMESEPARATOR       4
#define MAX_TIMEAMSYMBOL       15
#define MAX_TIMEPMSYMBOL       15

#define MAX_SHORTDATEFORMAT    80
#define MAX_LONGDATEFORMAT     80
#define MAX_DATESEPARATOR       4
#define MAX_YEAR_EDIT           4

#define MAX_MISCCOUNTRY        80
#define MAX_MISCLANGUAGE        4

#define MAX_GROUPINGFORMATS     3


typedef struct _APPLET
{
    UINT idIcon;
    UINT idName;
    UINT idDescription;
    APPLET_PROC AppletProc;
} APPLET, *PAPPLET;

typedef struct _GLOBALDATA
{
    /* General */
    WCHAR szNumPositiveSign[MAX_NUMPOSITIVESIGN];
    WCHAR szNumNativeDigits[MAX_NUMNATIVEDIGITS];

    /* Number */
    WCHAR szNumDecimalSep[MAX_NUMDECIMALSEP];
    WCHAR szNumThousandSep[MAX_NUMTHOUSANDSEP];
    WCHAR szNumNegativeSign[MAX_NUMNEGATIVESIGN];
    WCHAR szNumListSep[MAX_NUMLISTSEP];
    INT nNumNegFormat;
    INT nNumDigits;
    INT nNumLeadingZero;
    INT nNumGrouping;
    INT nNumMeasure;
    INT nNumShape;

    /* Currency */
    WCHAR szCurrSymbol[MAX_CURRSYMBOL];
    WCHAR szCurrDecimalSep[MAX_CURRDECIMALSEP];
    WCHAR szCurrThousandSep[MAX_CURRTHOUSANDSEP];
    INT nCurrPosFormat;
    INT nCurrNegFormat;
    INT nCurrDigits;
    INT nCurrGrouping;

    /* Time */
    WCHAR szTimeFormat[MAX_TIMEFORMAT];
    WCHAR szTimeSep[MAX_TIMESEPARATOR];
    WCHAR szTimeAM[MAX_TIMEAMSYMBOL];
    WCHAR szTimePM[MAX_TIMEPMSYMBOL];
    INT nTime;
    INT nTimePrefix;
    INT nTimeLeadingZero;

    /* Date */
    WCHAR szLongDateFormat[MAX_LONGDATEFORMAT];
    WCHAR szShortDateFormat[MAX_SHORTDATEFORMAT];
    WCHAR szDateSep[MAX_DATESEPARATOR];
    INT nFirstDayOfWeek;
    INT nFirstWeekOfYear;
    INT nDate;
    INT nCalendarType;
    BOOL bEnableYearNotification;

    /* Other */
    WCHAR szMiscCountry[MAX_MISCCOUNTRY];
    WCHAR szMiscLanguage[MAX_MISCLANGUAGE];
    INT nMiscCountry;

    LCID UserLCID;
    LCID SystemLCID;
    BOOL bUserLocaleChanged;
    BOOL bApplyToDefaultUser;

    GEOID geoid;
    BOOL bGeoIdChanged;

    /* Misc */
    BOOL bIsUserAdmin;
} GLOBALDATA, *PGLOBALDATA;

typedef struct
{
    UINT nInteger;
    PWSTR pszString;
} GROUPINGDATA;

extern HINSTANCE hApplet;
extern DWORD IsUnattendedSetupEnabled;
extern DWORD UnattendLCID;
extern GROUPINGDATA GroupingFormats[MAX_GROUPINGFORMATS];

/* intl.c */
VOID PrintErrorMsgBox(UINT msg);

INT
ResourceMessageBox(
    HWND hwnd,
    UINT uType,
    UINT uCaptionId,
    UINT uMessageId);

VOID
ShowEmptyFieldError(
    HWND hwnd,
    UINT controlId);

/* languages.c */
INT_PTR CALLBACK
LanguagesPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* advanced.c */
INT_PTR CALLBACK
AdvancedPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* currency.c */
INT_PTR CALLBACK
CurrencyPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* date.c */
INT_PTR CALLBACK
DatePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* general.c */
INT_PTR CALLBACK
GeneralPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

PWSTR
GetLocaleString(
    PWSTR *pLocaleArray,
    LCTYPE lcType);

/* locale.c */
INT_PTR CALLBACK
InpLocalePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* numbers.h */
INT_PTR CALLBACK
NumbersPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* time.c */
INT_PTR CALLBACK
TimePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* sort.c */
BOOL
IsSortPageNeeded(LCID lcid);

INT_PTR CALLBACK
SortPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

/* misc.c */
PWSTR
InsSpacesFmt(PCWSTR szSourceStr, PCWSTR szFmtStr);

PWSTR
ReplaceSubStr(PCWSTR szSourceStr, PCWSTR szStrToReplace, PCWSTR szTempl);

VOID
GetSelectedComboBoxText(
    HWND hwndDlg,
    INT nIdDlgItem,
    PWSTR Buffer,
    UINT uSize);

VOID
GetSelectedComboBoxIndex(
    HWND hwndDlg,
    INT nIdDlgItem,
    PINT pValue);

/* kblayouts.c */
VOID AddNewKbLayoutsByLcid(LCID Lcid);

#endif /* _INTL_H */
