/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Is an account logged on automatically? lightdm itself is asked (docs/DPAPI_SECRETS.md 4.11).
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef LIGHTDM_H
#define LIGHTDM_H

#include <stddef.h>

#include "protect.h"

#define LIGHTDM_OUTPUT_MAX 65536

/* The output of "lightdm --show-config", LEN bytes. Lines are judged by their form, not by known keys. *why: a reason for
 * PROTECT_AUTOMATIC_UNKNOWN, else NULL */
enum protect_automatic lightdm_parse( const char *output, size_t len, const char *user, const char **why );

/* *why when the program is not on this machine at all */
extern const char lightdm_missing[];

/* Runs PROGRAM --show-config as nobody, with nothing of this process but one pipe, for at most DEADLINE_MS. Root only */
enum protect_automatic lightdm_ask( const char *program, const char *user, unsigned int deadline_ms, const char **why );

#endif /* LIGHTDM_H */
