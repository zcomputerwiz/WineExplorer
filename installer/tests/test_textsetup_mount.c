/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Text Setup's copy stage with partitions that cannot be mounted, without root, a disk or a screen: screens.c with stand-ins for what
 * it calls. test_copydirs.py builds and runs it. */
#include "textsetup.h"
#include <setjmp.h>
#include <stdarg.h>
#include <sys/stat.h>

static const char *refused;   /* the folder at which nothing can be mounted, */
static int refusals;          /* and how many times */
static bool mounted;          /* the folder of the last mount */
static char message[512];
static jmp_buf copying;

static bool home_deleted, setup_deleted;   /* /home/wineuser and /setup of the partition */

static int fake_system(const char *cmd)
{
    if (strstr(cmd, "userdel -r") || (strstr(cmd, "rm -rf") && strstr(cmd, "/target/home/wineuser"))) home_deleted = true;
    if (strstr(cmd, "rm -rf") && strstr(cmd, "/target/setup")) setup_deleted = true;
    if (!strncmp(cmd, "mount ", 6)) {
        size_t len = strlen(refused);
        const char *dir = strstr(cmd, " /target");

        mounted = !(dir && !strncmp(dir + 1, refused, len) && dir[1 + len] == ' ' && refusals > 0 && refusals--);
        return mounted ? 0 : 32;
    }
    if (!strncmp(cmd, "mountpoint ", 11)) return mounted ? 0 : 32;
    return 0;
}
static int fake_mkdir(const char *path, mode_t mode) { (void)path; (void)mode; return 0; }
static unsigned int fake_sleep(unsigned int seconds) { (void)seconds; return 0; }
static void fake_print(int y, int x, const char *format, ...)
{
    size_t len = strlen(message);
    va_list args;

    (void)y; (void)x;
    va_start(args, format);
    vsnprintf(message + len, sizeof(message) - len, format, args);
    va_end(args);
}
static void fake_status(const char *text)
{
    if (!strncmp(text, "Reading installation layout", 27) || strstr(text, "installing the start-up files")) longjmp(copying, 1);
}
static int fake_getch(void) { return KEY_F(3); }

#define system fake_system
#define mkdir fake_mkdir
#define sleep fake_sleep
#define usleep(us) ((void)(us))
#undef mvprintw
#define mvprintw fake_print
#undef attron
#undef attroff
#define attron(attributes) ((void)0)
#define attroff(attributes) ((void)0)
#define ui_clear_screen() ((void)0)
#define ui_draw_header(text) ((void)0)
#define ui_draw_centered_progressbar(percent, pair) ((void)0)
#define ui_draw_status fake_status
#define ui_getch fake_getch
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "screens.c"

/* what: NULL when Setup has to go on */
static int check(const char *name, bool uefi, const char *dir, int times, const char *what)
{
    static SetupState state;
    volatile bool copies = false;
    volatile SetupStage stage = STAGE_COPY;
    bool ok;

    memset(&state, 0, sizeof(state));
    strcpy(state.target_part, "/dev/null");
    if (uefi) strcpy(state.efi_part, "/dev/zero");
    state.is_uefi = uefi;
    message[0] = 0;
    mounted = false;
    refused = dir;
    refusals = times;
    if (setjmp(copying)) copies = true;
    else stage = screen_copy(&state);
    ok = what ? !copies && stage == STAGE_QUIT && strstr(message, what) : copies;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return !ok;
}

/* what Setup deletes after the copy: the live system's user and files, but nobody's on a partition that was not formatted */
static int check_deleted(const char *name, int format_choice, bool deleted)
{
    static SetupState state;
    bool ok;

    memset(&state, 0, sizeof(state));
    strcpy(state.target_part, "/dev/null");
    state.format_choice = format_choice;
    home_deleted = setup_deleted = false;
    if (!access("/target", F_OK)) {   /* screen_init writes there by itself, too */
        printf("SKIP %s: this computer has a /target\n", name);
        return 0;
    }
    if (!setjmp(copying)) screen_init(&state);
    ok = home_deleted == deleted && setup_deleted == deleted;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return !ok;
}

int main(void)
{
    int failed = 0;

    failed |= check("both are mounted", true, "/none", 0, NULL);
    failed |= check("BIOS, no EFI partition", false, "/target/boot/efi", 9, NULL);
    failed |= check("the second try", true, "/target/boot/efi", 1, NULL);
    failed |= check("the EFI partition cannot be mounted", true, "/target/boot/efi", 9, "EFI system partition: /dev/zero");
    failed |= check("the target cannot be mounted", true, "/target", 9, "target partition: /dev/null");
    failed |= check_deleted("a formatted partition loses the live user's home", 0, true);
    failed |= check_deleted("a kept partition keeps /home/wineuser and /setup", 2, false);
    return failed;
}
