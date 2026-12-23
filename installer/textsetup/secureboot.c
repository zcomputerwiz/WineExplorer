/*
 * WineExplorer Desktop Environment - secureboot.c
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

#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secureboot.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void wex_secure_zero(void *buf, size_t len)
{
    volatile unsigned char *p = (volatile unsigned char *)buf;
    while (len-- > 0) {
        *p++ = 0;
    }
}

bool wex_secureboot_enabled_from_path(const char *path)
{
    if (!path || !path[0]) {
        return false;
    }

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }

    unsigned char buf[6];
    size_t total = 0;
    while (total < sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    close(fd);

    return total == 5 && buf[4] == 1;
}

bool wex_secureboot_enabled(void)
{
    return wex_secureboot_enabled_from_path(WEX_SECUREBOOT_EFIVAR);
}

bool wex_secureboot_unknown(void)
{
    return access(WEX_SECUREBOOT_EFIVAR, R_OK) != 0;
}

bool wex_mok_password_generate_from_fd(int fd, char *out, size_t out_size)
{
    if (fd < 0 || !out || out_size < WEX_MOK_PASSWORD_LEN + 1) {
        return false;
    }

    const char *alphabet = WEX_MOK_PASSWORD_ALPHABET;
    const size_t alpha_len = sizeof(WEX_MOK_PASSWORD_ALPHABET) - 1;
    const unsigned int limit = 256U - (256U % (unsigned int)alpha_len);

    unsigned char buf[32];
    size_t pos = 0;

    while (pos < WEX_MOK_PASSWORD_LEN) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            wex_secure_zero(buf, sizeof(buf));
            wex_secure_zero(out, out_size);
            return false;
        }
        if (n == 0) {
            wex_secure_zero(buf, sizeof(buf));
            wex_secure_zero(out, out_size);
            return false;
        }
        for (ssize_t i = 0; i < n && pos < WEX_MOK_PASSWORD_LEN; ++i) {
            if ((unsigned int)buf[i] < limit) {
                out[pos++] = alphabet[buf[i] % alpha_len];
            }
        }
    }

    out[pos] = '\0';
    wex_secure_zero(buf, sizeof(buf));
    return true;
}

bool wex_mok_password_generate(char *out, size_t out_size)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    bool ok = wex_mok_password_generate_from_fd(fd, out, out_size);
    close(fd);
    return ok;
}

bool wex_mok_password_valid(const char *pw)
{
    if (!pw) {
        return false;
    }

    size_t len = 0;
    for (; pw[len] != '\0'; ++len) {
        unsigned char c = (unsigned char)pw[len];
        if (c < 0x21 || c > 0x7e) {
            return false;
        }
        if (len >= WEX_MOK_PASSWORD_MAX_LEN) {
            return false;
        }
    }
    return len >= 1 && len <= WEX_MOK_PASSWORD_MAX_LEN;
}

bool wex_mok_password_create_temp(const char *dir, char *out_path, size_t out_path_size, const char *pw)
{
    if (!dir || !dir[0] || !out_path || out_path_size == 0 || !wex_mok_password_valid(pw)) {
        if (out_path && out_path_size > 0) {
            out_path[0] = '\0';
        }
        return false;
    }

    int written = snprintf(out_path, out_path_size, "%s/wex-mok-XXXXXX", dir);
    if (written < 0 || (size_t)written >= out_path_size) {
        out_path[0] = '\0';
        return false;
    }

    mode_t old_umask = umask(0077);
    int fd = mkstemp(out_path);
    int saved_errno = errno;
    umask(old_umask);
    if (fd < 0) {
        out_path[0] = '\0';
        errno = saved_errno;
        return false;
    }

    if (fchmod(fd, 0600) != 0) {
        close(fd);
        unlink(out_path);
        out_path[0] = '\0';
        return false;
    }

    size_t len = strlen(pw);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, pw + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            unlink(out_path);
            out_path[0] = '\0';
            return false;
        }
        off += (size_t)n;
    }

    if (close(fd) != 0) {
        unlink(out_path);
        out_path[0] = '\0';
        return false;
    }

    return true;
}

static void sanitize_log_line(const char *src, char *dst, size_t dst_size)
{
    size_t o = 0;
    if (dst_size == 0) {
        return;
    }

    for (size_t i = 0; src[i] != '\0' && o + 1 < dst_size; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0x1b && src[i + 1] == '[') {
            i += 2;
            while (src[i] != '\0') {
                unsigned char ec = (unsigned char)src[i];
                if (ec >= 0x40 && ec <= 0x7e) {
                    break;
                }
                ++i;
            }
            if (src[i] == '\0') {
                break;
            }
            continue;
        }
        if (c == '\t') {
            dst[o++] = ' ';
        } else if (c >= 0x20 && c <= 0x7e) {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';

    while (o > 0 && dst[o - 1] == ' ') {
        dst[--o] = '\0';
    }

    size_t start = 0;
    while (dst[start] == ' ') {
        ++start;
    }
    if (start > 0) {
        memmove(dst, dst + start, o - start + 1);
    }
}

static bool is_banner_line(const char *s)
{
    return strncmp(s, "=== ", 4) == 0 || strcmp(s, "===") == 0;
}

bool wex_last_meaningful_line(const char *path, char *out, size_t out_size, size_t max_cols)
{
    if (!out || out_size == 0) {
        return false;
    }
    out[0] = '\0';
    if (!path || !path[0]) {
        return false;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }

    char raw[1024];
    char clean[512];
    char last_meaningful[512] = "";
    char last_nonblank[512] = "";

    while (fgets(raw, sizeof(raw), f)) {
        size_t rlen = strlen(raw);
        if (rlen > 0 && raw[rlen - 1] != '\n' && !feof(f)) {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {
            }
        }
        sanitize_log_line(raw, clean, sizeof(clean));
        if (clean[0] != '\0') {
            snprintf(last_nonblank, sizeof(last_nonblank), "%s", clean);
            if (!is_banner_line(clean)) {
                snprintf(last_meaningful, sizeof(last_meaningful), "%s", clean);
            }
        }
    }
    fclose(f);

    const char *chosen = last_meaningful[0] ? last_meaningful : last_nonblank;
    if (!chosen[0]) {
        return false;
    }

    size_t limit = max_cols;
    if (limit == 0 || limit >= out_size) {
        limit = out_size - 1;
    }
    size_t clen = strlen(chosen);
    if (clen > limit) {
        memcpy(out, chosen, limit);
        out[limit] = '\0';
        if (limit >= 3) {
            out[limit - 3] = '.';
            out[limit - 2] = '.';
            out[limit - 1] = '.';
        }
    } else {
        memcpy(out, chosen, clen + 1);
    }
    return true;
}

WexStartMode wex_start_mode_from_log(const char *path)
{
    WexStartMode mode = WEX_START_NORMAL;
    bool uefi_only = false;
    char line[1024];
    FILE *f = path ? fopen(path, "r") : NULL;

    if (!f) return WEX_START_NORMAL;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "--- vintner install ", 20)) {
            mode = WEX_START_NORMAL;
            uefi_only = strstr(line, "--firmware uefi") != NULL;
        } else if (strstr(line, "the stock loaders were left in place: the firmware does not start vintner on UEFI")) {
            mode = uefi_only ? WEX_START_NOT_YET : WEX_START_BIOS_ONLY;
        }
    }
    fclose(f);
    return mode;
}
