/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Text Setup's copy stage with partitions that cannot be mounted, without root, a disk or a screen: screens.c with stand-ins for what
 * it calls. test_copydirs.py builds and runs it. With the argument "copy" the stage really copies, to /target of a root of its own, over
 * what lies there; only the mounts and the screen are stand-ins then. */
#include "textsetup.h"
#include "liveuser.h"
#include "previous.h"
#include <setjmp.h>
#include <stdarg.h>
#include <sys/stat.h>

static const char *refused;   /* the folder at which nothing can be mounted, */
static int refusals;          /* and how many times */
static bool mounted;          /* the folder of the last mount */
static bool efi_first;        /* the EFI partition was mounted */
static char message[8192];
static bool read_only;        /* the last mount of /target */
static bool wrong_mount;      /* a look at a partition that is mounted for writing, or the other way round */
static jmp_buf copying;

static bool really;           /* "copy" */

static bool home_deleted, setup_deleted;   /* /home/wineuser and /setup of the partition */

static int fake_system(const char *command)
{
    char cmd[1024];

    snprintf(cmd, sizeof(cmd), "%s ", command);   /* a folder ends with a space, the last one too */
    if (strstr(cmd, "userdel -r") || (strstr(cmd, "rm -rf") && strstr(cmd, "/target/home/wineuser"))) home_deleted = true;
    if (strstr(cmd, "rm -rf") && strstr(cmd, "/target/setup")) setup_deleted = true;
    if (!strncmp(cmd, "mount ", 6)) {
        size_t len = strlen(refused);
        const char *dir = strstr(cmd, " /target");

        if (!dir) dir = strstr(cmd, " /run/");
        if (dir && !strncmp(dir, " /target ", 9)) read_only = strstr(cmd, "-o ro,") != NULL;
        /* the renames are over, and nothing of the EFI partition was in their way */
        if (really && dir && !strncmp(dir, " /target/boot/efi ", 18) && access("/target/usr", F_OK)) wrong_mount = true;
        if (really && dir && !strncmp(dir, " /target/boot/efi ", 18) && !access("/target/" NEW_SYSTEM_PART, F_OK)) wrong_mount = true;

        if (dir && !strncmp(dir, " /target/boot/efi ", 18)) efi_first = true;
        mounted = !(dir && !strncmp(dir + 1, refused, len) && dir[1 + len] == ' ' && refusals > 0 && refusals--);
        return mounted ? 0 : 32;
    }
    if (!strncmp(cmd, "mountpoint ", 11)) return mounted ? 0 : 32;
    return 0;
}
static int fake_mkdir(const char *path, mode_t mode) { return really ? mkdir(path, mode) : 0; }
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
static const char *last_status = "";
static void fake_status(const char *text)
{
    last_status = text;
    if (really) return;
    if (!strncmp(text, "Reading installation layout", 27) || strstr(text, "installing the start-up files")) longjmp(copying, 1);
}
static const int *keys;      /* what is pressed, 0 at the end, and then F3 */
static int fake_getch(void) { return keys && *keys ? *keys++ : KEY_F(3); }

/* the old system on a partition that was not formatted (previous.c, with a test of its own) */
static bool room, movable, moved_before_efi;
static PreviousSystem folders[3];      /* the folders of earlier systems */
static size_t folder_count, room_after;   /* there is room when so few are left */
static int listed;
static size_t known_before;             /* what the second list was given */
static bool other_folder;
static bool fake_room(uint64_t *free_mb, uint64_t *need_mb)
{
    if (!mounted) wrong_mount = true;
    *free_mb = room || (folder_count && folder_count <= room_after) ? 20000 : 7000;
    *need_mb = 15000;
    return true;
}
static bool fake_aside(void) { moved_before_efi = !efi_first; return really ? put_previous_system_aside("/target") : movable; }
static size_t fake_list(PreviousSystem *systems, size_t known)
{
    if (!strstr(last_status, "folders of earlier systems")) wrong_mount = true;
    if (listed) known_before = known;
    ++listed;
    if (!read_only) wrong_mount = true;
    memcpy(systems, folders, folder_count * sizeof(*folders));
    return folder_count;
}
static DeleteResult fake_delete(const char *name)
{
    if (other_folder) return DELETE_OTHER_FOLDER;
    if (read_only || !mounted) wrong_mount = true;
    for (size_t i = 0; i < folder_count; ++i)
        if (!strcmp(folders[i].name, name)) {
            memmove(folders + i, folders + i + 1, (--folder_count - i) * sizeof(*folders));
            return DELETE_DONE;
        }
    return DELETE_INCOMPLETE;
}
#define room_beside_previous_system(root, layout, have, need) fake_room(have, need)
#define put_previous_system_aside(root) fake_aside()
#define remove_old_swapfile(root) ((void)0)
#define list_previous_systems(root, systems, known, max) fake_list(systems, known)
#define delete_previous_system(root, system) fake_delete((system)->name)
#define remove_new_system_part(root) (!really || remove_new_system_part(root))
#define start_new_system(root) (!really || start_new_system(root))

/* what the live system leaves (liveuser.c, whose test is test-live-account.sh): both parts have to be asked for */
static int live_parts;
static void fake_live(const char *root) { live_parts += !strcmp(root, "/target"); }
#define remove_live_files(root) fake_live(root)
#define remove_live_account(root) fake_live(root)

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

/* an old system that stays: the stage that follows, STAGE_COPY when Setup copies */
static int check_old(const char *name, bool has_room, bool can_move, SetupStage next, bool moved, const char *what)
{
    static SetupState state;
    volatile SetupStage stage = STAGE_COPY;
    bool ok;

    memset(&state, 0, sizeof(state));
    strcpy(state.target_part, "/dev/null");
    strcpy(state.efi_part, "/dev/zero");
    state.is_uefi = true;
    state.format_choice = 2;
    message[0] = 0;
    refused = "/none";
    mounted = efi_first = moved_before_efi = false;
    room = has_room;
    movable = can_move;
    if (!setjmp(copying)) stage = screen_copy(&state);
    ok = stage == next && moved_before_efi == moved && (!what || strstr(message, what));
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return !ok;
}

/* what Setup deletes after the copy: the live system's account and files, and no home folder; screens.c itself deletes neither */
static int check_deleted(const char *name, int format_choice)
{
    static SetupState state;
    bool ok;

    memset(&state, 0, sizeof(state));
    strcpy(state.target_part, "/dev/null");
    state.format_choice = format_choice;
    home_deleted = setup_deleted = false;
    live_parts = 0;
    if (!access("/target", F_OK)) {   /* screen_init writes there by itself, too */
        printf("SKIP %s: this computer has a /target\n", name);
        return 0;
    }
    if (!setjmp(copying)) screen_init(&state);
    ok = !home_deleted && !setup_deleted && live_parts == 2;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return !ok;
}

/* too little room beside two folders of earlier systems: the keys, the stage that follows, and which folders are left */
static int check_folders(const char *name, const int *pressed, bool unattended, size_t enough, SetupStage next, const char *left, const char *what)
{
    static SetupState state;
    char names[128] = "";
    SetupStage stage;
    bool ok;

    memset(&state, 0, sizeof(state));
    strcpy(state.target_part, "/dev/null");
    state.unattended = unattended;
    message[0] = 0;
    refused = "/none";
    room = wrong_mount = false;
    listed = 0;
    folder_count = 2;
    room_after = enough;
    folders[0] = (PreviousSystem){ "previous-system", 1234, 1767268800, 1 };      /* 2026-01-01, noon */
    folders[1] = (PreviousSystem){ "previous-system.3", 777, 1798804800, 2 };     /* 2027-01-01 */
    keys = pressed;
    stage = screen_room_for_two_systems(&state);
    keys = NULL;
    for (size_t i = 0; i < folder_count; ++i) strcat(strcat(names, folders[i].name), " ");
    folder_count = 0;
    ok = stage == next && !strcmp(names, left) && strstr(message, what) && !wrong_mount && !(unattended && listed);
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return !ok;
}

static int copy(int format_choice)
{
    static SetupState state;
    SetupStage stage;

    strcpy(state.target_part, "/dev/null");
    strcpy(state.efi_part, "/dev/zero");
    state.is_uefi = true;
    state.format_choice = format_choice;
    refused = "/none";
    really = room = true;
    stage = screen_copy(&state);
    if (wrong_mount) puts("a wrong mount");
    return stage != STAGE_INIT || wrong_mount;
}

int main(int argc, char **argv)
{
    static const int keep[] = { 'd', 10, 0 }, escape[] = { 'd', 27, 0 }, second[] = { KEY_DOWN, 'd', 'l', 0 }, first[] = { 'd', 'l', 0 },
                     back[] = { 10, 0 }, other[] = { 'l', KEY_UP, 'x', 0 };
    int failed = 0;

    if (argc > 1 && !strcmp(argv[1], "copy")) return copy(argc > 2 ? atoi(argv[2]) : 2);

    failed |= check_folders("two folders are offered, and nothing happens by itself", other, false, 0, STAGE_QUIT, "previous-system previous-system.3 ",
                            "777 MB   2027-01-01");
    failed |= check_folders("ENTER keeps the folder", keep, false, 1, STAGE_QUIT, "previous-system previous-system.3 ", "lost for good");
    failed |= check_folders("ESC keeps it, too", escape, false, 1, STAGE_QUIT, "previous-system previous-system.3 ", "1234 MB, made on 2026-01-01");
    failed |= check_folders("the second one, and the room is still too small", second, false, 0, STAGE_QUIT, "previous-system ",
                            "delete the folder /previous-system.3");
    if (known_before != 2) failed |= !!puts("FAIL the second list does not get the sizes of the first");
    other_folder = true;
    failed |= check_folders("another folder has the name", first, false, 1, STAGE_QUIT, "previous-system previous-system.3 ", "is not the one that was listed");
    other_folder = false;
    failed |= check_folders("the first one, and there is room", first, false, 1, STAGE_COPY, "previous-system.3 ", "lost for good");
    failed |= check_folders("ENTER leads to the partitions", back, false, 0, STAGE_PARTITION, "previous-system previous-system.3 ", "7000 MB");
    failed |= check_folders("an unattended Setup ends", back, true, 1, STAGE_QUIT, "previous-system previous-system.3 ", "Setup cannot continue");
    failed |= check("both are mounted", true, "/none", 0, NULL);
    failed |= check("BIOS, no EFI partition", false, EFI_TRY, 9, NULL);
    failed |= check("the second try", true, EFI_TRY, 1, NULL);
    failed |= check("the EFI partition cannot be mounted", true, EFI_TRY, 9, "EFI system partition: /dev/zero");
    failed |= check("the target cannot be mounted", true, "/target", 9, "target partition: /dev/null");
    failed |= check_old("an old system goes before the EFI partition is mounted", true, true, STAGE_COPY, true, NULL);
    failed |= check_old("no room for two: said, and nothing is moved", false, true, STAGE_QUIT, false, "has 7000 MB of free space");
    failed |= check_old("it cannot be moved", true, false, STAGE_QUIT, true, "unable to move the old system");
    failed |= check_deleted("a formatted partition loses what the live system left", 0);
    failed |= check_deleted("a kept partition too, and keeps /home/wineuser", 2);
    return failed;
}
