/* SPDX-License-Identifier: GPL-2.0-or-later
 * WineExplorer port of ReactOS dll/cpl/access.
 */

/*
 * PROJECT:         ReactOS Accessibility Control Panel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            dll/cpl/access/display.c
 * PURPOSE:         Display-related accessibility settings
 * COPYRIGHT:       Copyright 2004 Johannes Anderwald (johannes.anderwald@reactos.org)
 *                  Copyright 2007 Eric Kohl
 */

#include "access_private.h"

#include <wingdi.h>

#define ID_BLINK_TIMER 346

static BOOL
UpdateCaretBlinkTimeReg(
    _In_ UINT uCaretBlinkTime)
{
    HKEY hKey;
    WCHAR szBuffer[12];
    LONG status;

    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Control Panel\\Desktop",
                      0, KEY_SET_VALUE,
                      &hKey) != ERROR_SUCCESS)
        return FALSE;

    swprintf(szBuffer, ARRAY_SIZE(szBuffer), L"%d", uCaretBlinkTime);

    status = RegSetValueExW(hKey, L"CursorBlinkRate", 0, REG_SZ, (const BYTE *)szBuffer,
                            (wcslen(szBuffer) + 1) * sizeof(WCHAR));

    RegCloseKey(hKey);
    return status == ERROR_SUCCESS;
}

static VOID
FillColorSchemeComboBox(HWND hwnd)
{
    static const WCHAR *const names[] =
    {
        L"High Contrast #1", L"High Contrast #2", L"High Contrast Black", L"High Contrast White"
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(names); ++i)
        SendMessageW(hwnd, CB_ADDSTRING, 0, (LPARAM)names[i]);
}


INT_PTR CALLBACK
HighContrastDlgProc(HWND hwndDlg,
                    UINT uMsg,
                    WPARAM wParam,
                    LPARAM lParam)
{
    PGLOBAL_DATA pGlobalData;

    pGlobalData = (PGLOBAL_DATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pGlobalData = (PGLOBAL_DATA)lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pGlobalData);

            FillColorSchemeComboBox(GetDlgItem(hwndDlg, IDC_CONTRAST_COMBO));

            SendDlgItemMessageW(hwndDlg,
                               IDC_CONTRAST_COMBO,
                               CB_SELECTSTRING,
                               (WPARAM)-1,
                               (LPARAM)pGlobalData->highContrast.lpszDefaultScheme);
            if (SendDlgItemMessageW(hwndDlg, IDC_CONTRAST_COMBO, CB_GETCURSEL, 0, 0) == CB_ERR)
                SendDlgItemMessageW(hwndDlg, IDC_CONTRAST_COMBO, CB_SELECTSTRING, -1, (LPARAM)L"High Contrast Black");
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                {
                    LRESULT index = SendDlgItemMessageW(hwndDlg, IDC_CONTRAST_COMBO, CB_GETCURSEL, 0, 0);
                    if (index != CB_ERR)
                    {
                        SendDlgItemMessageW(hwndDlg, IDC_CONTRAST_COMBO, CB_GETLBTEXT, index,
                                            (LPARAM)pGlobalData->highContrastScheme);
                        EndDialog(hwndDlg, TRUE);
                    }
                    break;
                }

                case IDCANCEL:
                    EndDialog(hwndDlg, FALSE);
                    break;

                default:
                    break;
            }
            break;
    }

    return FALSE;
}


/* Property page dialog callback */
INT_PTR CALLBACK
DisplayPageProc(HWND hwndDlg,
                UINT uMsg,
                WPARAM wParam,
                LPARAM lParam)
{
    PGLOBAL_DATA pGlobalData;
    LPPSHNOTIFY lppsn;
    INT i;

    pGlobalData = (PGLOBAL_DATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pGlobalData = (PGLOBAL_DATA)((LPPROPSHEETPAGEW)lParam)->lParam;
            if (pGlobalData == NULL)
                return FALSE;

            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pGlobalData);

            pGlobalData->fShowCaret = TRUE;
            GetWindowRect(GetDlgItem(hwndDlg, IDC_CURSOR_WIDTH_TEXT), &pGlobalData->rcCaret);
            ScreenToClient(hwndDlg, (LPPOINT)&pGlobalData->rcCaret.left);
            ScreenToClient(hwndDlg, (LPPOINT)&pGlobalData->rcCaret.right);
            pGlobalData->rcOldCaret = pGlobalData->rcCaret;

            pGlobalData->rcCaret.right = pGlobalData->rcCaret.left + pGlobalData->uCaretWidth;

            /* Set the checkbox */
            CheckDlgButton(hwndDlg,
                           IDC_CONTRAST_BOX,
                           pGlobalData->highContrast.dwFlags & HCF_HIGHCONTRASTON ? BST_CHECKED : BST_UNCHECKED);

            SendDlgItemMessageW(hwndDlg, IDC_CURSOR_BLINK_TRACK, TBM_SETRANGE, (WPARAM)TRUE, (LPARAM)MAKELONG(0, 10));
            SendDlgItemMessageW(hwndDlg, IDC_CURSOR_BLINK_TRACK, TBM_SETPOS, (WPARAM)TRUE, (LPARAM)(12 - (pGlobalData->uCaretBlinkTime / 100)));

            SendDlgItemMessageW(hwndDlg, IDC_CURSOR_WIDTH_TRACK, TBM_SETRANGE, (WPARAM)TRUE, (LPARAM)MAKELONG(0, 19));
            SendDlgItemMessageW(hwndDlg, IDC_CURSOR_WIDTH_TRACK, TBM_SETPOS, (WPARAM)TRUE, (LPARAM)(pGlobalData->uCaretWidth - 1));

            /* Start the blink timer */
            if ((INT)pGlobalData->uCaretBlinkTime > 0 && pGlobalData->uCaretBlinkTime < 1200)
            {
                SetTimer(hwndDlg, ID_BLINK_TIMER, pGlobalData->uCaretBlinkTime, NULL);
            }
            else
            {
                PostMessageW(hwndDlg, WM_TIMER, ID_BLINK_TIMER, 0);
            }

            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_CONTRAST_BOX:
                    pGlobalData->highContrast.dwFlags ^= HCF_HIGHCONTRASTON;
                    pGlobalData->contrastChanged = TRUE;
                    SettingsChanged(hwndDlg);
                    break;

                case IDC_CONTRAST_BUTTON:
                    if (EditSettings(hwndDlg, IDD_CONTRASTOPTIONS, HighContrastDlgProc, pGlobalData))
                    {
                        pGlobalData->contrastChanged = TRUE;
                        SettingsChanged(hwndDlg);
                    }
                    break;

                default:
                    break;
            }
            break;

        case WM_HSCROLL:
            switch (GetWindowLongPtrW((HWND) lParam, GWL_ID))
            {
                case IDC_CURSOR_BLINK_TRACK:
                    i = SendDlgItemMessageW(hwndDlg, IDC_CURSOR_BLINK_TRACK, TBM_GETPOS, 0, 0);
                    pGlobalData->caretBlinkChanged = TRUE;
                    pGlobalData->uCaretBlinkTime = (12 - (UINT)i) * 100;
                    KillTimer(hwndDlg, ID_BLINK_TIMER);
                    pGlobalData->uCaretBlinkTime = pGlobalData->uCaretBlinkTime >= 1200 ? -1 : pGlobalData->uCaretBlinkTime;
                    if ((INT)pGlobalData->uCaretBlinkTime > 0)
                    {
                        SetTimer(hwndDlg, ID_BLINK_TIMER, pGlobalData->uCaretBlinkTime, NULL);
                    }
                    else if (pGlobalData->fShowCaret)
                    {
                        SendMessageW(hwndDlg, WM_TIMER, ID_BLINK_TIMER, 0);
                    }
                    SettingsChanged(hwndDlg);
                    break;

                case IDC_CURSOR_WIDTH_TRACK:
                    i = SendDlgItemMessageW(hwndDlg, IDC_CURSOR_WIDTH_TRACK, TBM_GETPOS, 0, 0);
                    pGlobalData->caretWidthChanged = TRUE;
                    pGlobalData->uCaretWidth = (UINT)i + 1;
                    pGlobalData->rcCaret.right = pGlobalData->rcCaret.left + pGlobalData->uCaretWidth;
                    if (pGlobalData->fShowCaret)
                    {
                        HDC hDC = GetDC(hwndDlg);
                        HBRUSH hBrush = GetSysColorBrush(COLOR_BTNTEXT);
                        FillRect(hDC, &pGlobalData->rcCaret, hBrush);
                        ReleaseDC(hwndDlg, hDC);
                    }
                    else
                    {
                        InvalidateRect(hwndDlg, &pGlobalData->rcOldCaret, TRUE);
                    }
                    SettingsChanged(hwndDlg);
                    break;
            }
            break;

        case WM_TIMER:
            if (wParam == ID_BLINK_TIMER)
            {
                if (pGlobalData->fShowCaret)
                {
                    HDC hDC = GetDC(hwndDlg);
                    HBRUSH hBrush = GetSysColorBrush(COLOR_BTNTEXT);
                    FillRect(hDC, &pGlobalData->rcCaret, hBrush);
                    ReleaseDC(hwndDlg, hDC);
                }
                else
                {
                    InvalidateRect(hwndDlg, &pGlobalData->rcOldCaret, TRUE);
                }

                pGlobalData->fShowCaret = !pGlobalData->fShowCaret;
            }
            break;

        case WM_NOTIFY:
            lppsn = (LPPSHNOTIFY)lParam;
            if (lppsn->hdr.code == PSN_APPLY)
            {
                const UINT save = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
                BOOL ok = TRUE;

                if (!SettingsPending(hwndDlg)) return TRUE;
                if (pGlobalData->caretBlinkChanged)
                {
                    ok = SetCaretBlinkTime(pGlobalData->uCaretBlinkTime) &&
                         UpdateCaretBlinkTimeReg(pGlobalData->uCaretBlinkTime);
                    if (ok) pGlobalData->caretBlinkChanged = FALSE;
                }
                if (ok && pGlobalData->caretWidthChanged)
                {
                    ok = SystemParametersInfoW(SPI_SETCARETWIDTH, 0, UIntToPtr(pGlobalData->uCaretWidth), save);
                    if (ok) pGlobalData->caretWidthChanged = FALSE;
                }
                if (ok && pGlobalData->contrastChanged)
                {
                    if ((pGlobalData->highContrast.dwFlags & HCF_HIGHCONTRASTON) && !*pGlobalData->highContrastScheme)
                        lstrcpyW(pGlobalData->highContrastScheme, L"High Contrast Black");
                    ok = SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(HIGHCONTRASTW),
                                               &pGlobalData->highContrast, save);
                    if (ok) pGlobalData->contrastChanged = FALSE;
                }
                return SettingsApplied(hwndDlg, ok);
            }
            break;

        case WM_DESTROY:
            KillTimer(hwndDlg, ID_BLINK_TIMER);
            break;
    }

    return FALSE;
}
