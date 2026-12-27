/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* What a computer can be called. The name is the Linux host name, the NetBIOS name and, in a domain, the name of the machine
 * account, so the narrowest of the three decides: Windows cuts a longer name to its first 15 characters, and then the name of
 * the account and the computer's own differ. Setup, its answer file, System Properties and netdom ask here, and WexHostnameSet
 * for whoever forgets to. */
#ifndef __WEXHOSTNAME_H
#define __WEXHOSTNAME_H

#include <string.h>

#define WEX_COMPUTER_NAME_CHARS 15

/* letters a-z, digits and hyphens, no hyphen at an end and not digits alone */
static inline int wex_valid_computer_name( const char *name )
{
    size_t len = strlen( name );

    return len && len <= WEX_COMPUTER_NAME_CHARS && name[0] != '-' && name[len - 1] != '-' &&
           strspn( name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-" ) == len &&
           strspn( name, "0123456789" ) != len;
}

#endif /* __WEXHOSTNAME_H */
