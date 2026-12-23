/*
 * WineExplorer Desktop Environment - main.c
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

#include "textsetup.h"
#include "secureboot.h"
#include <ctype.h>

static void parse_unattend_sif(SetupState *state)
{
    FILE *f = fopen(state->unattend_path, "r");
    if (!f) return;

    char line[512];
    bool in_unattended_sec = false;

    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (isspace((unsigned char)*p)) p++;
        if (*p == ';' || *p == '#' || *p == '\0') continue;

        if (*p == '[') {
            char sec[64];
            if (sscanf(p, "[%63[^]]", sec) == 1) {
                in_unattended_sec = (strcasecmp(sec, "Unattended") == 0);
            }
            continue;
        }

        if (in_unattended_sec) {
            char key[64], val[300];
            if (sscanf(p, "%63[^=]=%299[^\r\n]", key, val) == 2) {
                char *k = key;
                while (*k && isspace((unsigned char)*k)) k++;
                char *kend = k + strlen(k) - 1;
                while (kend > k && isspace((unsigned char)*kend)) *kend-- = '\0';

                char *v = val;
                while (*v && isspace((unsigned char)*v)) v++;
                char *vend = v + strlen(v) - 1;
                while (vend > v && isspace((unsigned char)*vend)) *vend-- = '\0';
                if (*v == '"' && *vend == '"' && vend > v) {
                    *vend = '\0';
                    v++;
                }

                if (strcasecmp(k, "TargetDisk") == 0) {
                    snprintf(state->target_disk, sizeof(state->target_disk), "%s", v);
                } else if (strcasecmp(k, "Repartition") == 0) {
                    state->repartition = (strcasecmp(v, "Yes") == 0);
                } else if (strcasecmp(k, "MokPassword") == 0) {
                    if (v[0] == '\0') {
                        state->mok_password[0] = '\0';
                        state->mok_password_from_unattend = false;
                        state->mok_password_invalid = false;
                    } else if (wex_mok_password_valid(v)) {
                        snprintf(state->mok_password, sizeof(state->mok_password), "%s", v);
                        state->mok_password_from_unattend = true;
                        state->mok_password_invalid = false;
                    } else {
                        state->mok_password[0] = '\0';
                        state->mok_password_from_unattend = false;
                        state->mok_password_invalid = true;
                    }
                }
            }
        }
    }
    fclose(f);
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);

    SetupState state;
    memset(&state, 0, sizeof(state));

    /* Check unattended mode ONLY from kernel command line: wexunattend=<path> */
    FILE *fcmd = fopen("/proc/cmdline", "r");
    if (fcmd) {
        char cmdline[1024];
        if (fgets(cmdline, sizeof(cmdline), fcmd)) {
            char *p = strstr(cmdline, "wexunattend=");
            if (p) {
                sscanf(p + 12, "%255s", state.unattend_path);
                /* a CD built without an answer file still has the menu entry: install interactively then */
                state.unattended = access(state.unattend_path, R_OK) == 0;
            }
        }
        fclose(fcmd);
    }

    /* Parse answer file if unattended */
    if (state.unattended && state.unattend_path[0]) {
        parse_unattend_sif(&state);
    }

    /* Check UEFI firmware and Secure Boot state */
    if (access("/sys/firmware/efi", F_OK) == 0) {
        state.is_uefi = true;
        state.secure_boot = wex_secureboot_enabled();
    }

    ui_init();

    if (state.secure_boot && state.unattended && state.mok_password_invalid) {
        ui_clear_screen();
        ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(6, 6, "Setup cannot use the MokPassword value in the answer file.");
        mvprintw(8, 6, "Use 1 to 256 printable ASCII characters with no spaces, or leave it");
        mvprintw(9, 6, "empty so Setup creates a one-time password.");
        mvprintw(11, 6, "No disk has been changed. Press F3 to quit.");
        attroff(COLOR_PAIR(PAIR_NORMAL));
        ui_draw_status("F3=Quit");
        while (1) {
            int ch = ui_getch();
            if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') break;
        }
        wex_secure_zero(state.mok_password, sizeof(state.mok_password));
        ui_shutdown();
        return 1;
    }

    SetupStage current_stage = STAGE_WELCOME;
    while (current_stage != STAGE_QUIT) {
        switch (current_stage) {
            case STAGE_WELCOME:
                current_stage = screen_welcome(&state);
                break;
            case STAGE_SECUREBOOT:
                current_stage = screen_secureboot(&state);
                break;
            case STAGE_LICENSE:
                current_stage = screen_license(&state);
                break;
            case STAGE_PARTITION:
                current_stage = screen_partition(&state);
                break;
            case STAGE_FORMAT:
                current_stage = screen_format(&state);
                break;
            case STAGE_COPY:
                current_stage = screen_copy(&state);
                break;
            case STAGE_INIT:
                current_stage = screen_init(&state);
                break;
            case STAGE_REBOOT:
                current_stage = screen_reboot(&state);
                break;
            default:
                current_stage = STAGE_QUIT;
                break;
        }
    }

    wex_secure_zero(state.mok_password, sizeof(state.mok_password));
    ui_shutdown();
    return 0;
}
