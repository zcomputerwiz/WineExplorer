/*
 * OOBE Optional Components Catalog Parser and Types
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef OOBE_CATALOG_H
#define OOBE_CATALOG_H

#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifndef WEX_PASSWORD_UTF8_MAX   /* wexhost.h; scripts/test_oobe_native.c has this file alone */
#define WEX_PASSWORD_UTF8_MAX 512
#endif

/* Largest review payload the catalog grammar will accept (16 GiB). */
#define OOBE_REVIEW_MAX_BYTES 17179869184ULL

typedef struct {
    char verb[32];
    char title[128];
    char publisher[128];
    char description[256];
    char size[32];
    bool reboot;
    bool installed;
    bool disabled;
    char disabled_reason[128];
    bool review_available;
    unsigned long long review_bytes;
    bool review_cached;
    bool checked;
    bool accepted;
    char sha256[65];
    char accepted_sha256[65];
    char needs[128];     /* verbs of the components it needs, with a comma between them */
} OobeComponentItem;

typedef struct {
    char name[64];
    char real_name[128];
    char password[WEX_PASSWORD_UTF8_MAX];   /* UTF-8, as the logon screen sends it */
    bool is_admin;
} UserAccount;

typedef struct {
    UserAccount users[5];
    int user_count;
    bool automatic_updates;
    bool unattended;
    char unattend_path[MAX_PATH];
    OobeComponentItem components[16];
    int component_count;
    int installed_count;
    int skipped_count;
    int declined_count;
    int failed_count;
    bool provisioned;
} OobeContext;

static inline void Utf8ToAnsi(const char *utf8_in, char *ansi_out, size_t out_max)
{
    WCHAR wbuf[1024];
    int wlen, alen;
    if (!ansi_out || out_max == 0) return;
    memset(ansi_out, 0, out_max);
    if (!utf8_in || !utf8_in[0]) return;

    wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_in, -1, wbuf, (int)(sizeof(wbuf)/sizeof(wbuf[0])));
    if (wlen <= 0) {
        /* Win32 conversion failed; fail closed: zero buffer so no corrupted text is presented */
        ansi_out[0] = '\0';
        return;
    }
    alen = WideCharToMultiByte(CP_ACP, 0, wbuf, -1, ansi_out, (int)out_max, NULL, NULL);
    if (alen <= 0) {
        ansi_out[0] = '\0';
        return;
    }
    ansi_out[out_max - 1] = '\0';
}

static inline void ParseCatalogBuffer(const char *buf, OobeContext *ctx)
{
    const char *p;
    if (!buf || !ctx) return;
    p = buf;
    while (*p && ctx->component_count < 16) {
        const char *line_end = strchr(p, '\n');
        size_t line_len = line_end ? (size_t)(line_end - p) : strlen(p);
        if (line_len > 0) {
            char line[1024];
            size_t copy_len = (line_len < sizeof(line) - 1) ? line_len : sizeof(line) - 1;
            memcpy(line, p, copy_len);
            line[copy_len] = '\0';
            if (copy_len > 0 && line[copy_len - 1] == '\r') {
                line[copy_len - 1] = '\0';
            }
            if (line[0] != '\0') {
                char *cols[11];
                int col_count = 0;
                char *cursor = line;
                cols[col_count++] = cursor;
                /* a later backend's further columns end the last known one, too */
                while (*cursor) {
                    if (*cursor == '\t') {
                        *cursor = '\0';
                        if (col_count < 11) cols[col_count++] = cursor + 1;
                    }
                    cursor++;
                }
                if (col_count >= 7 && cols[0][0] != '\0') {
                    OobeComponentItem *item = &ctx->components[ctx->component_count];
                    memset(item, 0, sizeof(*item));
                    Utf8ToAnsi(cols[0], item->verb, sizeof(item->verb));
                    Utf8ToAnsi(cols[1], item->title, sizeof(item->title));
                    Utf8ToAnsi(cols[2], item->publisher, sizeof(item->publisher));
                    Utf8ToAnsi(cols[3], item->description, sizeof(item->description));
                    Utf8ToAnsi(cols[4], item->size, sizeof(item->size));
                    item->reboot = (strcmp(cols[5], "1") == 0);
                    item->installed = (strcmp(cols[6], "1") == 0);
                    if (col_count >= 8) {
                        item->disabled = (strcmp(cols[7], "1") == 0);
                    }
                    if (col_count >= 9) {
                        Utf8ToAnsi(cols[8], item->disabled_reason, sizeof(item->disabled_reason));
                    }
                    if (col_count >= 10 && strncmp(cols[9], "R:", 2) == 0) {
                        /* Strict grammar: R:<digits>:<0|1> and nothing else. No leading
                         * zeros, value capped at OOBE_REVIEW_MAX_BYTES (inclusive: exactly
                         * the cap is accepted). The digit guard only prevents unsigned
                         * overflow; the byte cap is enforced by the accumulation check below,
                         * which breaks as soon as adding the next digit would exceed the cap.
                         * Overflow, negative numbers, trailing junk, or unknown flags
                         * leave the row without review capability. */
                        const char *start = cols[9] + 2;
                        const char *digits = start;
                        unsigned long long r_bytes = 0;
                        size_t digit_count = 0;
                        while (*digits >= '0' && *digits <= '9') {
                            if (digit_count >= 20 ||
                                r_bytes > (OOBE_REVIEW_MAX_BYTES - (unsigned long long)(*digits - '0')) / 10)
                                break;
                            r_bytes = r_bytes * 10 + (*digits - '0');
                            digits++;
                            digit_count++;
                        }
                        if (digit_count && !(digit_count > 1 && start[0] == '0') &&
                            *digits == ':' && (digits[1] == '0' || digits[1] == '1') && digits[2] == '\0') {
                            item->review_available = true;
                            item->review_bytes = r_bytes;
                            item->review_cached = (digits[1] == '1');
                        }
                    }
                    if (col_count >= 11 && strncmp(cols[10], "N:", 2) == 0)
                        Utf8ToAnsi(cols[10] + 2, item->needs, sizeof(item->needs));
                    item->checked = false;
                    item->accepted = false;
                    ctx->component_count++;
                }
            }
        }
        if (!line_end) break;
        p = line_end + 1;
    }
}

/* The component at idx needs the one at other. A verb that the catalog does not have counts as no need: the backend refuses
 * the install then, with its reason. */
static inline bool OobeNeeds(const OobeContext *ctx, int idx, int other)
{
    const char *p = ctx->components[idx].needs;
    size_t len = strlen(ctx->components[other].verb);

    while (*p) {
        size_t n = strcspn(p, ",");
        if (n == len && !memcmp(p, ctx->components[other].verb, n)) return true;
        p += n;
        if (*p) p++;
    }
    return false;
}

/* A component that the one at idx needs and that is neither installed nor selected; -1 when there is none. */
static inline int OobeOpenNeed(const OobeContext *ctx, int idx)
{
    int i;
    for (i = 0; i < ctx->component_count; ++i)
        if (i != idx && !ctx->components[i].installed && !ctx->components[i].checked && OobeNeeds(ctx, idx, i)) return i;
    return -1;
}

/* A selected component, not installed yet, that needs the one at idx; -1 when there is none. */
static inline int OobeSelectedDependent(const OobeContext *ctx, int idx)
{
    int i;
    for (i = 0; i < ctx->component_count; ++i)
        if (i != idx && ctx->components[i].checked && !ctx->components[i].installed && OobeNeeds(ctx, i, idx)) return i;
    return -1;
}

/* The size line: the component's own size, and what it comes to with the components it needs that are not installed. */
static inline void OobeSizeText(const OobeContext *ctx, int idx, char *out, size_t out_size)
{
    const OobeComponentItem *comp = &ctx->components[idx];
    int i, n = 0, size, total = 0, end = 0;

    snprintf(out, out_size, "Size: %s", comp->size);
    if (sscanf(comp->size, "~%d MiB%n", &total, &end) != 1 || !end) return;
    for (i = 0; i < ctx->component_count; ++i) {
        if (i == idx || ctx->components[i].installed || !OobeNeeds(ctx, idx, i)) continue;
        end = 0;
        if (sscanf(ctx->components[i].size, "~%d MiB%n", &size, &end) != 1 || !end) return;
        total += size;
        n++;
    }
    if (n) snprintf(out, out_size, "Size: %s\nWith what it needs: ~%d MiB", comp->size, total);
}

/* The text of an install error. *retry is false for one that the backend marks as beyond a retry. */
static inline const char *OobeInstallError(const char *text, bool *retry)
{
    *retry = strncmp(text, "NORETRY ", 8) != 0;
    if (!*retry) text += 8;
    return *text ? text : "Installation error";
}

#endif /* OOBE_CATALOG_H */
