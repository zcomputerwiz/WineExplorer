/*
 * WineExplorer Desktop Environment - secureboot.h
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

#ifndef WEX_SECUREBOOT_H
#define WEX_SECUREBOOT_H

#include <stdbool.h>
#include <stddef.h>

/* UEFI SecureBoot efivarfs entry: 4 attribute bytes followed by 1 value byte (1 = enabled). */
#define WEX_SECUREBOOT_EFIVAR "/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c"

/* Generated one-time MOK password: 8 lowercase letters/digits without l, o, i, 0, 1, and without the letters that a German or French
 * keyboard has in another place than the US layout that MokManager assumes (a, m, q, w, y, z), and
 * without u and v, which look alike in Setup's font: 23 characters, about 36 bits. */
#define WEX_MOK_PASSWORD_LEN 8
#define WEX_MOK_PASSWORD_MAX_LEN 256
#define WEX_MOK_PASSWORD_ALPHABET "bcdefghjknprstx23456789"

/* Zero memory without the compiler optimising the wipe away. */
void wex_secure_zero(void *buf, size_t len);

/* Return true only when path contains a 5-byte SecureBoot efivar whose value byte is 1. */
bool wex_secureboot_enabled_from_path(const char *path);
bool wex_secureboot_enabled(void);
/* The variable is not there: BIOS, no efivarfs, or a firmware without Secure Boot. */
bool wex_secureboot_unknown(void);

/* Generate an unbiased WEX_MOK_PASSWORD_LEN-character password into out. */
bool wex_mok_password_generate_from_fd(int fd, char *out, size_t out_size);
bool wex_mok_password_generate(char *out, size_t out_size);

/* Return true if pw is 1..256 printable ASCII characters without spaces. */
bool wex_mok_password_valid(const char *pw);

/* Create a mode-0600 file in dir containing pw (no trailing newline). */
bool wex_mok_password_create_temp(const char *dir, char *out_path, size_t out_path_size, const char *pw);

/* Extract the last meaningful sanitized line from a log file, truncated to max_cols. */
bool wex_last_meaningful_line(const char *path, char *out, size_t out_size, size_t max_cols);

/* How the installed system starts, from the log of install-vintner.sh. vintner install ends with 0 also when the firmware
 * does not start it in UEFI mode: another system's start file was left alone and no boot entry could be written. Only the
 * log's last installation counts. */
typedef enum {
    WEX_START_NORMAL,
    WEX_START_BIOS_ONLY,   /* the BIOS boot code was written, UEFI does not start it */
    WEX_START_NOT_YET      /* installed for UEFI only, and nothing starts it */
} WexStartMode;
WexStartMode wex_start_mode_from_log(const char *path);

#endif /* WEX_SECUREBOOT_H */
