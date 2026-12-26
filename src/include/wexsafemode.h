/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Is this Safe Mode, for what the shell, the logon screen and User Accounts show and save. Rights are never decided by it: the
 * elevation broker reads the file that only root can write (wexelevate's safe_boot). */
#ifndef __WEXSAFEMODE_H
#define __WEXSAFEMODE_H

#include <windows.h>

/* SM_CLEANBOOT, which Wine takes from the key that wineboot makes at the start of a session. The session scripts and wex-greeter.sh
 * know the mode from the same file and give it in WEXMODE: a Welcome screen whose session has not got the key (seen once,
 * B203) still shows the Administrator, the only account that may be able to repair the computer. */
static inline BOOL wex_safe_mode( void )
{
    WCHAR mode[16];

    if (GetSystemMetrics( SM_CLEANBOOT )) return TRUE;
    if (!GetEnvironmentVariableW( L"WEXMODE", mode, ARRAYSIZE(mode) )) return FALSE;
    return !lstrcmpW( mode, L"safe" ) || !lstrcmpW( mode, L"safenet" ) || !lstrcmpW( mode, L"safecmd" );
}

#endif /* __WEXSAFEMODE_H */
