/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

/* Microsoft's generated SDK header uses this spelling; MinGW installs the
 * equivalent header in lower case on case-sensitive Linux filesystems.
 * Use include_next to avoid recursive inclusion on case-insensitive mounts. */
#if defined(__GNUC__)
#include_next <eventtoken.h>
#else
#include <eventtoken.h>
#endif
