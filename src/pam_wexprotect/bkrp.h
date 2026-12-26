/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One request to wex-bkrp, the helper that speaks to the domain controller (docs/DPAPI_SECRETS.md 4.9.6).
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

#ifndef BKRP_H
#define BKRP_H

#include <stddef.h>
#include <stdint.h>

/* the helper's answers. An end without a complete answer is BKRP_UNREACHABLE */
enum { BKRP_OK = 0, BKRP_UNREACHABLE, BKRP_REFUSED, BKRP_BAD_REQUEST, BKRP_BAD_KEY, BKRP_FAILED };

#define BKRP_WRAPPED_MAX     1024
#define BKRP_CERTIFICATE_MAX 8192

/* SECRET (32 bytes) wrapped for the key of the certificate, FORMAT 2 or 3; no network. OUT has BKRP_WRAPPED_MAX bytes */
int bkrp_wrap( uint32_t format, const void *cert, size_t cert_len, const void *sid, size_t sid_len, const uint8_t secret[32],
               uint8_t *out, size_t *out_len, unsigned int timeout_ms );

/* the secret back from a controller, asked with the tickets of CCACHE. QUIET: the helper's messages go nowhere */
int bkrp_restore( const char *ccache, const void *wrapped, size_t len, uint8_t secret[32], unsigned int timeout_ms, int quiet );

#endif /* BKRP_H */
