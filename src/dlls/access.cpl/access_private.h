/* SPDX-License-Identifier: GPL-2.0-or-later
 * WineExplorer port of ReactOS dll/cpl/access (c139fd378bf08d81a1b57c8d3be4be496bd16c6f).
 */

#ifndef _ACCESS_H
#define _ACCESS_H

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <cpl.h>

#include "resource.h"

typedef struct _APPLET
{
    INT idIcon;
    INT idName;
    INT idDescription;
    APPLET_PROC AppletProc;
} APPLET, *PAPPLET;


typedef struct _GLOBAL_DATA
{
    /* Keyboard page */
    STICKYKEYS stickyKeys;
    FILTERKEYS filterKeys;
    TOGGLEKEYS toggleKeys;
    BOOL bKeyboardPref;

    /* Sound page */
    BOOL bShowSounds;

    /* Display page */
    HIGHCONTRASTW highContrast;
    WCHAR highContrastScheme[64];
    UINT uCaretBlinkTime;
    UINT uCaretWidth;
    BOOL contrastChanged;
    BOOL caretBlinkChanged;
    BOOL caretWidthChanged;
    BOOL fShowCaret;
    RECT rcCaret;
    RECT rcOldCaret;

    /* Mouse page */
    MOUSEKEYS mouseKeys;

} GLOBAL_DATA, *PGLOBAL_DATA;


extern HINSTANCE hApplet;

BOOL EditSettings(HWND owner, UINT dialog, DLGPROC proc, PGLOBAL_DATA data);
void SettingsChanged(HWND page);
BOOL SettingsPending(HWND page);
BOOL SettingsApplied(HWND page, BOOL success);

INT_PTR CALLBACK DisplayPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK GeneralPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK KeyboardPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK MousePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK SoundPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

#endif /* _ACCESS_H */
