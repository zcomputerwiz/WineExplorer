/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Sound and General property pages for the ReactOS Accessibility Control Panel port.
 */

#include "access_private.h"

INT_PTR CALLBACK
SoundPageProc(HWND page, UINT msg, WPARAM wp, LPARAM lp)
{
    PGLOBAL_DATA data = (PGLOBAL_DATA)GetWindowLongPtrW(page, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        data = (PGLOBAL_DATA)((const PROPSHEETPAGEW *)lp)->lParam;
        SetWindowLongPtrW(page, DWLP_USER, (LONG_PTR)data);
        CheckDlgButton(page, IDC_SSHOW_BOX, data->bShowSounds ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_SSHOW_BOX && HIWORD(wp) == BN_CLICKED)
        {
            data->bShowSounds = IsDlgButtonChecked(page, IDC_SSHOW_BOX) == BST_CHECKED;
            SettingsChanged(page);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (((const NMHDR *)lp)->code == PSN_APPLY && SettingsPending(page))
            return SettingsApplied(page, SystemParametersInfoW(SPI_SETSHOWSOUNDS, data->bShowSounds, NULL,
                                                               SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
        break;
    }
    return FALSE;
}

INT_PTR CALLBACK
GeneralPageProc(HWND page, UINT msg, WPARAM wp, LPARAM lp)
{
    PGLOBAL_DATA data = (PGLOBAL_DATA)GetWindowLongPtrW(page, DWLP_USER);
    const UINT save = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;

    switch (msg)
    {
    case WM_INITDIALOG:
        data = (PGLOBAL_DATA)((const PROPSHEETPAGEW *)lp)->lParam;
        SetWindowLongPtrW(page, DWLP_USER, (LONG_PTR)data);
        return TRUE;
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED &&
            (LOWORD(wp) == IDC_NOTIFICATION_MESSAGE || LOWORD(wp) == IDC_NOTIFICATION_SOUND))
        {
            SettingsChanged(page);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        switch (((const NMHDR *)lp)->code)
        {
        case PSN_SETACTIVE:
            if (!SettingsPending(page))
            {
                UINT confirm = !!(data->stickyKeys.dwFlags & SKF_CONFIRMHOTKEY) +
                               !!(data->filterKeys.dwFlags & FKF_CONFIRMHOTKEY) +
                               !!(data->mouseKeys.dwFlags & MKF_CONFIRMHOTKEY);
                UINT sound = !!(data->stickyKeys.dwFlags & SKF_HOTKEYSOUND) +
                             !!(data->filterKeys.dwFlags & FKF_HOTKEYSOUND);
                CheckDlgButton(page, IDC_NOTIFICATION_MESSAGE, confirm == 3 ? BST_CHECKED :
                               confirm ? BST_INDETERMINATE : BST_UNCHECKED);
                CheckDlgButton(page, IDC_NOTIFICATION_SOUND, sound == 2 ? BST_CHECKED :
                               sound ? BST_INDETERMINATE : BST_UNCHECKED);
            }
            break;
        case PSN_APPLY:
            if (SettingsPending(page))
            {
                STICKYKEYS sticky = {sizeof(sticky)};
                FILTERKEYS filter = {sizeof(filter)};
                MOUSEKEYS mouse = {sizeof(mouse)};
                UINT confirm = IsDlgButtonChecked(page, IDC_NOTIFICATION_MESSAGE);
                UINT sound = IsDlgButtonChecked(page, IDC_NOTIFICATION_SOUND);

                if (!SystemParametersInfoW(SPI_GETSTICKYKEYS, 0, &sticky, 0) ||
                    !SystemParametersInfoW(SPI_GETFILTERKEYS, 0, &filter, 0) ||
                    !SystemParametersInfoW(SPI_GETMOUSEKEYS, 0, &mouse, 0))
                    return SettingsApplied(page, FALSE);
                if (confirm != BST_INDETERMINATE)
                {
                    sticky.dwFlags = (sticky.dwFlags & ~SKF_CONFIRMHOTKEY) | (confirm ? SKF_CONFIRMHOTKEY : 0);
                    filter.dwFlags = (filter.dwFlags & ~FKF_CONFIRMHOTKEY) | (confirm ? FKF_CONFIRMHOTKEY : 0);
                    mouse.dwFlags = (mouse.dwFlags & ~MKF_CONFIRMHOTKEY) | (confirm ? MKF_CONFIRMHOTKEY : 0);
                }
                if (sound != BST_INDETERMINATE)
                {
                    sticky.dwFlags = (sticky.dwFlags & ~SKF_HOTKEYSOUND) | (sound ? SKF_HOTKEYSOUND : 0);
                    filter.dwFlags = (filter.dwFlags & ~FKF_HOTKEYSOUND) | (sound ? FKF_HOTKEYSOUND : 0);
                }
                if (!SystemParametersInfoW(SPI_SETSTICKYKEYS, 0, &sticky, save) ||
                    !SystemParametersInfoW(SPI_SETFILTERKEYS, 0, &filter, save) ||
                    !SystemParametersInfoW(SPI_SETMOUSEKEYS, 0, &mouse, save))
                    return SettingsApplied(page, FALSE);
                data->stickyKeys.dwFlags = sticky.dwFlags;
                data->filterKeys.dwFlags = filter.dwFlags;
                data->mouseKeys.dwFlags = mouse.dwFlags;
                return SettingsApplied(page, TRUE);
            }
            break;
        }
        break;
    }
    return FALSE;
}
