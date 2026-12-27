/* SPDX-License-Identifier: GPL-2.0-or-later
 * WineExplorer port of ReactOS dll/cpl/access.
 */

/*
 * PROJECT:         ReactOS Accessibility Control Panel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            dll/cpl/access/mouse.c
 * PURPOSE:         Mouse-related accessibility settings
 * COPYRIGHT:       Copyright 2004 Johannes Anderwald (johannes.anderwald@reactos.org)
 *                  Copyright 2007 Eric Kohl
 */

#include "access_private.h"

#define SPEEDTICKS 9
#define ACCELTICKS 9

static const UINT nSpeedArray[SPEEDTICKS] = {10, 20, 30, 40, 60, 80, 120, 180, 360};


INT_PTR CALLBACK
MouseKeysDlgProc(HWND hwndDlg,
                 UINT uMsg,
                 WPARAM wParam,
                 LPARAM lParam)
{
    PGLOBAL_DATA pGlobalData;
    INT i;

    pGlobalData = (PGLOBAL_DATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pGlobalData = (PGLOBAL_DATA)lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pGlobalData);

            CheckDlgButton(hwndDlg,
                           IDC_MOUSEKEYS_ACTIVATE_CHECK,
                           pGlobalData->mouseKeys.dwFlags & MKF_HOTKEYACTIVE ? BST_CHECKED : BST_UNCHECKED);

            /* Set the number of ticks for the speed trackbar */
            SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_SPEED_TRACK, TBM_SETRANGE,
                               TRUE, MAKELONG(0, SPEEDTICKS - 1));

            /* Calculate the matching tick */
            for (i = 0; i < SPEEDTICKS; i++)
            {
                if (pGlobalData->mouseKeys.iMaxSpeed <= nSpeedArray[i])
                    break;
            }

            /* Set the thumb */
            SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_SPEED_TRACK, TBM_SETPOS, TRUE, min(i, SPEEDTICKS - 1));

            /* Set the number of ticks for the acceleration trackbar */
            SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_ACCEL_TRACK, TBM_SETRANGE,
                               TRUE, MAKELONG(0, ACCELTICKS - 1));

            /* Calculate the matching tick */
            i = (ACCELTICKS + 1) - pGlobalData->mouseKeys.iTimeToMaxSpeed / 500;
            if (i > ACCELTICKS - 1)
                i = ACCELTICKS - 1;

            if (i < 0)
                i = 0;

            /* Set the thumb */
            SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_ACCEL_TRACK, TBM_SETPOS, TRUE, i);

            CheckDlgButton(hwndDlg,
                           IDC_MOUSEKEYS_SPEED_CHECK,
                           pGlobalData->mouseKeys.dwFlags & MKF_MODIFIERS ? BST_CHECKED : BST_UNCHECKED);

            CheckRadioButton(hwndDlg,
                             IDC_MOUSEKEYS_ON_RADIO,
                             IDC_MOUSEKEYS_OFF_RADIO,
                             pGlobalData->mouseKeys.dwFlags & MKF_REPLACENUMBERS ? IDC_MOUSEKEYS_ON_RADIO : IDC_MOUSEKEYS_OFF_RADIO);

            CheckDlgButton(hwndDlg,
                           IDC_MOUSEKEYS_STATUS_CHECK,
                           pGlobalData->mouseKeys.dwFlags & MKF_INDICATOR ? BST_CHECKED : BST_UNCHECKED);
            break;

        case WM_HSCROLL:
            switch (GetDlgCtrlID((HWND)lParam))
            {
                case IDC_MOUSEKEYS_SPEED_TRACK:
                    i = SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_SPEED_TRACK, TBM_GETPOS, 0, 0);
                    if (i >= 0 && i < SPEEDTICKS)
                        pGlobalData->mouseKeys.iMaxSpeed = nSpeedArray[i];
                    break;

                case IDC_MOUSEKEYS_ACCEL_TRACK:
                    i = SendDlgItemMessageW(hwndDlg, IDC_MOUSEKEYS_ACCEL_TRACK, TBM_GETPOS, 0, 0);
                    if (i >= 0 && i < ACCELTICKS)
                        pGlobalData->mouseKeys.iTimeToMaxSpeed = (ACCELTICKS + 1 - i) * 500;
                    break;
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MOUSEKEYS_ACTIVATE_CHECK:
                    pGlobalData->mouseKeys.dwFlags ^= MKF_HOTKEYACTIVE;
                    break;

                case IDC_MOUSEKEYS_SPEED_CHECK:
                    pGlobalData->mouseKeys.dwFlags ^= MKF_MODIFIERS;
                    break;

                case IDC_MOUSEKEYS_ON_RADIO:
                    pGlobalData->mouseKeys.dwFlags |= MKF_REPLACENUMBERS;
                    break;

                case IDC_MOUSEKEYS_OFF_RADIO:
                    pGlobalData->mouseKeys.dwFlags &= ~MKF_REPLACENUMBERS;
                    break;

                case IDC_MOUSEKEYS_STATUS_CHECK:
                    pGlobalData->mouseKeys.dwFlags ^= MKF_INDICATOR;
                    break;

                case IDOK:
                    EndDialog(hwndDlg, TRUE);
                    break;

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
MousePageProc(HWND hwndDlg,
              UINT uMsg,
              WPARAM wParam,
              LPARAM lParam)
{
    PGLOBAL_DATA pGlobalData;
    LPPSHNOTIFY lppsn;

    pGlobalData = (PGLOBAL_DATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pGlobalData = (PGLOBAL_DATA)((LPPROPSHEETPAGEW)lParam)->lParam;
            if (pGlobalData == NULL)
                return FALSE;

            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pGlobalData);

            /* Set the checkbox */
            CheckDlgButton(hwndDlg,
                           IDC_MOUSE_BOX,
                           pGlobalData->mouseKeys.dwFlags & MKF_MOUSEKEYSON ? BST_CHECKED : BST_UNCHECKED);

            return TRUE;


        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MOUSE_BOX:
                    pGlobalData->mouseKeys.dwFlags ^= MKF_MOUSEKEYSON;
                    SettingsChanged(hwndDlg);
                    break;

                case IDC_MOUSE_BUTTON:
                    if (EditSettings(hwndDlg, IDD_MOUSEKEYSOPTIONS, MouseKeysDlgProc, pGlobalData))
                        SettingsChanged(hwndDlg);
                    break;

                default:
                    break;
            }
            break;

        case WM_NOTIFY:
            lppsn = (LPPSHNOTIFY)lParam;
            if (lppsn->hdr.code == PSN_APPLY)
            {
                if (!SettingsPending(hwndDlg)) return TRUE;
                return SettingsApplied(hwndDlg, SystemParametersInfoW(SPI_SETMOUSEKEYS, 0,
                                       &pGlobalData->mouseKeys, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
            }
            break;
    }

    return FALSE;
}
