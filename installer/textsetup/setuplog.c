/*
 * WineExplorer Desktop Environment - setuplog.c
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "setuplog.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int run_log = -1;      /* the first file, open to the end */

static void write_all(int fd, const char *text, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, text, len);

        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        text += n;
        len -= (size_t)n;
    }
}

static void use(int fd)
{
    dup2(fd, STDOUT_FILENO);
    dup2(fd, STDERR_FILENO);
}

/* the descriptor where no program finds it; the standard one itself when that fails */
static FILE *take(int fd, const char *mode, FILE *standard)
{
    int copy = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    FILE *file = copy < 0 ? NULL : fdopen(copy, mode);

    return file ? file : standard;
}

void setup_log_begin(const char *run_path, FILE **screen, FILE **keys)
{
    int nothing;

    *screen = take(STDOUT_FILENO, "w", stdout);
    *keys = take(STDIN_FILENO, "r", stdin);
    if (*screen == stdout || *keys == stdin) return;
    if ((nothing = open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0) dup2(nothing, STDIN_FILENO);
    if (nothing >= 0) close(nothing);
    run_log = open(run_path, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    /* without a log the output is lost, but it still does not run over the screen */
    if (run_log < 0) run_log = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (run_log >= 0) use(run_log);
}

void setup_log_continue_in(const char *path)
{
    int fd;
    char buffer[4096];
    ssize_t n;
    off_t at = 0;

    if (run_log < 0) return;
    if (!path) {
        use(run_log);
        return;
    }
    if ((fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0640)) < 0) {
        setup_log("%s: %s", path, strerror(errno));
        return;
    }
    while ((n = pread(run_log, buffer, sizeof(buffer), at)) > 0) {
        write_all(fd, buffer, (size_t)n);
        at += n;
    }
    use(fd);
    close(fd);
}

void setup_log(const char *format, ...)
{
    char line[1024];
    time_t now = time(NULL);
    struct tm tm;
    size_t len;
    va_list args;

    if (run_log < 0) return;   /* standard output is still the screen */
    gmtime_r(&now, &tm);
    len = strftime(line, sizeof(line), "%Y-%m-%d %H:%M:%S ", &tm);
    va_start(args, format);
    vsnprintf(line + len, sizeof(line) - len - 1, format, args);
    va_end(args);
    strcat(line, "\n");
    write_all(STDOUT_FILENO, line, strlen(line));
}

int setup_run(const char *what, const char *cmd)
{
    char line[1024];
    int status;

    setup_log("%s", what);
    status = system(cmd);
    if (status == 0) return 0;
    if (status != -1 && WIFEXITED(status)) status = WEXITSTATUS(status);
    snprintf(line, sizeof(line), SETUP_WARNING "%s failed (status %d)\n", what, status);
    write_all(STDOUT_FILENO, line, strlen(line));
    return status;
}
