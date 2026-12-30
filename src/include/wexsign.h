/*
 * The roots of the keys that sign WineExplorer's own programs (docs/PROGRAM_SIGNING.md)
 *
 * Known to the administrator's prompt alone and in no certificate store: whoever gets hold of such a key can pass for WineExplorer
 * in the prompt, but not for a web site or another publisher. A new root is added before the first program is signed under it, and
 * the old one is taken out when no program of it is left.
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

#ifndef __WEXSIGN_H
#define __WEXSIGN_H

/* SHA-256 of each root certificate */
static const BYTE wex_signing_roots[][32] =
{
    /* "WineExplorer (test) root", 2026-12-30: a test key, to go before the first release */
    {0xe1, 0x97, 0x0c, 0x5e, 0x68, 0xf9, 0x02, 0x63, 0x31, 0x74, 0x1b, 0x7e, 0xb2, 0x73, 0x21, 0xb3,
     0x93, 0x50, 0x67, 0xf5, 0xd1, 0x42, 0xa5, 0x60, 0x04, 0x8f, 0xcc, 0x42, 0x9f, 0xc2, 0x76, 0xae},
};

#endif /* __WEXSIGN_H */
