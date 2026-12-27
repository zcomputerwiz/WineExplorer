/*
 * WineExplorer Desktop Environment - test_secureboot_c.c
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

/* Standalone host test for installer/textsetup/secureboot.c (no curses/fdisk/blkid). */
#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secureboot.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_bytes(const char *path, const unsigned char *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        assert(n > 0);
        off += (size_t)n;
    }
    assert(close(fd) == 0);
}

static void test_detection(const char *dir)
{
    char path[512];
    unsigned char buf[6];

    snprintf(path, sizeof(path), "%s/missing", dir);
    assert(!wex_secureboot_enabled_from_path(path));
    assert(!wex_secureboot_enabled_from_path(dir));
    assert(!wex_secureboot_enabled_from_path(NULL));
    assert(!wex_secureboot_enabled_from_path(""));

    snprintf(path, sizeof(path), "%s/empty", dir);
    write_bytes(path, buf, 0);
    assert(!wex_secureboot_enabled_from_path(path));

    snprintf(path, sizeof(path), "%s/short", dir);
    buf[0] = 0x06; buf[1] = 0; buf[2] = 0; buf[3] = 0;
    write_bytes(path, buf, 4);
    assert(!wex_secureboot_enabled_from_path(path));

    snprintf(path, sizeof(path), "%s/off", dir);
    buf[4] = 0x00;
    write_bytes(path, buf, 5);
    assert(!wex_secureboot_enabled_from_path(path));

    snprintf(path, sizeof(path), "%s/on", dir);
    buf[4] = 0x01;
    write_bytes(path, buf, 5);
    assert(wex_secureboot_enabled_from_path(path));

    snprintf(path, sizeof(path), "%s/badval", dir);
    buf[4] = 0x02;
    write_bytes(path, buf, 5);
    assert(!wex_secureboot_enabled_from_path(path));

    snprintf(path, sizeof(path), "%s/long", dir);
    buf[4] = 0x01; buf[5] = 0x00;
    write_bytes(path, buf, 6);
    assert(!wex_secureboot_enabled_from_path(path));
}

static void test_password_generation(const char *dir)
{
    char path[512];
    char pw[32];

    /* Bytes 253..255 must be rejected (256 % 23 == 3) so there is no modulo bias. */
    unsigned char stream[] = {
        253, 254, 255,
        0, 1, 2, 3, 4, 5, 6, 252
    };
    snprintf(path, sizeof(path), "%s/bias_stream", dir);
    write_bytes(path, stream, sizeof(stream));

    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    assert(wex_mok_password_generate_from_fd(fd, pw, sizeof(pw)));
    close(fd);
    assert(strlen(pw) == WEX_MOK_PASSWORD_LEN);
    assert(strcmp(pw, "bcdefgh9") == 0);

    /* Short stream (only rejected bytes) must fail cleanly. */
    unsigned char short_stream[] = { 253, 254, 255, 255 };
    snprintf(path, sizeof(path), "%s/short_stream", dir);
    write_bytes(path, short_stream, sizeof(short_stream));
    fd = open(path, O_RDONLY);
    assert(fd >= 0);
    assert(!wex_mok_password_generate_from_fd(fd, pw, sizeof(pw)));
    close(fd);

    /* Too-small output buffer must fail. */
    assert(!wex_mok_password_generate(pw, WEX_MOK_PASSWORD_LEN));

    /* Live /dev/urandom samples: check length and alphabet. */
    for (int s = 0; s < 50; ++s) {
        assert(wex_mok_password_generate(pw, sizeof(pw)));
        assert(strlen(pw) == WEX_MOK_PASSWORD_LEN);
        for (size_t i = 0; i < WEX_MOK_PASSWORD_LEN; ++i) {
            assert(strchr(WEX_MOK_PASSWORD_ALPHABET, pw[i]) != NULL);
            assert(pw[i] != 'l' && pw[i] != 'o' && pw[i] != 'i' && pw[i] != '0' && pw[i] != '1');
            assert(!strchr("amqwyzuv", pw[i]));   /* elsewhere on a German or French keyboard; u and v look alike */
        }
    }
}

static void test_password_validation_and_temp(const char *dir)
{
    char long_ok[WEX_MOK_PASSWORD_MAX_LEN + 1];
    char long_bad[WEX_MOK_PASSWORD_MAX_LEN + 2];
    memset(long_ok, 'a', WEX_MOK_PASSWORD_MAX_LEN);
    long_ok[WEX_MOK_PASSWORD_MAX_LEN] = '\0';
    memset(long_bad, 'a', WEX_MOK_PASSWORD_MAX_LEN + 1);
    long_bad[WEX_MOK_PASSWORD_MAX_LEN + 1] = '\0';

    assert(!wex_mok_password_valid(NULL));
    assert(!wex_mok_password_valid(""));
    assert(wex_mok_password_valid("x"));
    assert(wex_mok_password_valid("aB3!~"));
    assert(wex_mok_password_valid(long_ok));
    assert(!wex_mok_password_valid(long_bad));
    assert(!wex_mok_password_valid("has space"));
    assert(!wex_mok_password_valid("has\ttab"));
    assert(!wex_mok_password_valid("has\nnewline"));
    assert(!wex_mok_password_valid("has\x7f" "del"));
    assert(!wex_mok_password_valid("non\xc3\xa9"));

    char pw_path[512];
    assert(wex_mok_password_create_temp(dir, pw_path, sizeof(pw_path), "abc23456"));
    struct stat st;
    assert(stat(pw_path, &st) == 0);
    assert((st.st_mode & 0777) == 0600);
    char content[32] = "";
    int fd = open(pw_path, O_RDONLY);
    assert(fd >= 0);
    ssize_t n = read(fd, content, sizeof(content) - 1);
    close(fd);
    assert(n == 8);
    assert(strcmp(content, "abc23456") == 0);
    assert(unlink(pw_path) == 0);

    assert(!wex_mok_password_create_temp(dir, pw_path, sizeof(pw_path), "bad pw"));
    assert(pw_path[0] == '\0');
    assert(!wex_mok_password_create_temp("/nonexistent-wex-dir-xyz", pw_path, sizeof(pw_path), "abc23456"));
    assert(pw_path[0] == '\0');
}

static void test_last_meaningful_lines(const char *dir)
{
    char path[512];
    char out[3][WEX_LOG_LINE];

    snprintf(path, sizeof(path), "%s/missing.log", dir);
    assert(wex_last_meaningful_lines(path, out, 3, 60) == 0);

    snprintf(path, sizeof(path), "%s/empty.log", dir);
    write_bytes(path, (const unsigned char *)"\n   \t\n", 6);
    assert(wex_last_meaningful_lines(path, out, 3, 60) == 0);

    snprintf(path, sizeof(path), "%s/banner_only.log", dir);
    const char *banner = "=== 2026-12-22 Vintner Boot\n=== FAILED (exit 1)\n\n";
    write_bytes(path, (const unsigned char *)banner, strlen(banner));
    assert(wex_last_meaningful_lines(path, out, 3, 60) == 1);
    assert(strcmp(out[0], "=== FAILED (exit 1)") == 0);

    snprintf(path, sizeof(path), "%s/normal.log", dir);
    const char *log =
        "=== 2026-12-22 Vintner Boot\n"
        "--- vintner install --disk /dev/sda\n"
        "\x1b[31merror:\x1b[0m\tsbsign\x07 missing\r\n"
        "   \n"
        "=== FAILED (exit 1)\n";
    write_bytes(path, (const unsigned char *)log, strlen(log));
    assert(wex_last_meaningful_lines(path, out, 3, 60) == 2);
    assert(strcmp(out[0], "--- vintner install --disk /dev/sda") == 0);
    assert(strcmp(out[1], "error: sbsign missing") == 0);
    assert(wex_last_meaningful_lines(path, out, 1, 10) == 1);
    assert(strcmp(out[0], "error: ...") == 0);

    snprintf(path, sizeof(path), "%s/long.log", dir);
    log = "one\ntwo\nthree\nfour\nfive\n=== FAILED (exit 1)\n";
    write_bytes(path, (const unsigned char *)log, strlen(log));
    assert(wex_last_meaningful_lines(path, out, 3, 60) == 3);
    assert(!strcmp(out[0], "three") && !strcmp(out[1], "four") && !strcmp(out[2], "five"));
}

static void test_uefi_start_missing(const char *dir)
{
#define LEFT "  " WEX_VINTNER_LEFT WEX_VINTNER_NO_UEFI ": EFI/BOOT/BOOTX64.EFI was left alone\n"
#define RUN "--- vintner install --disk /dev/sda --firmware both --recovery-title x\n"
    static const struct { const char *log; bool missing; } cases[] = {
        { RUN "installed: 9 changes\n=== done\n", false },
        { RUN LEFT "installed: 9 changes\n=== done\n", true },
        { RUN LEFT "=== FAILED (exit 1)\n" RUN "installed: 9 changes\n=== done\n", false },   /* a second run */
        { RUN "  " WEX_VINTNER_LEFT "the BIOS boot code was not written\n", false },
        { "", false },
    };
    char path[512];
    snprintf(path, sizeof(path), "%s/start.log", dir);
    assert(!wex_uefi_start_missing(path));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        write_bytes(path, (const unsigned char *)cases[i].log, strlen(cases[i].log));
        assert(wex_uefi_start_missing(path) == cases[i].missing);
    }
    unlink(path);
}

int main(void)
{
    char tmpl[] = "/tmp/wex-sb-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    test_detection(dir);
    test_password_generation(dir);
    test_password_validation_and_temp(dir);
    test_last_meaningful_lines(dir);
    test_uefi_start_missing(dir);

    /* Remove temp fixtures. */
    const char *files[] = {
        "empty", "short", "off", "on", "badval", "long",
        "bias_stream", "short_stream",
        "empty.log", "banner_only.log", "normal.log",
        NULL
    };
    for (int i = 0; files[i]; ++i) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
        unlink(path);
    }
    rmdir(dir);

    puts("PASS: secureboot C tests");
    return 0;
}
