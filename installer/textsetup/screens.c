/*
 * WineExplorer Desktop Environment - screens.c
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
#include "copydirs.h"
#include "previous.h"
#include "secureboot.h"
#include "setuplog.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/mount.h>
#include <sys/sendfile.h>
#include <sys/xattr.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <dirent.h>
#include <libgen.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <time.h>

#define MAX_DISKS 8
#define MAX_PARTS 32

/* GPT partition types. Every disk Setup prepares is GPT with the system partitions Vintner Boot needs, on BIOS and
 * UEFI machines alike (docs/VINTNER_BOOT.md section 4.1): BIOS boot, EFI system and boot storage (XBOOTLDR). */
#define GUID_BIOS_BOOT    "21686148-6449-6E6F-744E-656564454649"
#define GUID_ESP          "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
#define GUID_BOOT_STORAGE "BC13C2FF-59E6-4262-A352-B275FD6F7172"
#define GUID_LINUX        "0FC63DAF-8483-4772-8E79-3D69D8477DE4"

/* Setup's start-up step with Vintner Boot; build-iso.sh puts it and the packages on the ISO. */
#ifndef VINTNER_STEP   /* a test has its own */
#define VINTNER_STEP "/setup/install-vintner.sh"
#endif

static bool install_vintner(SetupState *state);
static SetupStage screen_start_files_failed(SetupState *state);
static void screen_uefi_start_missing(const SetupState *state);

#define ROOT_MIN_MB 8      /* smallest new partition, as on the Create partition screen */

/* GPT attribute bit 63 (no-auto): systemd-gpt-auto-generator never mounts the partition. Boot storage carries it,
 * because Vintner Boot mounts boot storage itself, by PARTUUID, only when it needs it. */
#define GPT_ATTR_NO_AUTO (1ULL << 63)

static const struct {
    SystemPartKind kind;
    const char *guid;
    const char *gpt_name;  /* GPT partition name */
    const char *display;   /* name in the partition list */
    uint64_t size_mb;
    uint64_t gpt_attrs;    /* GPT attribute bits set when Setup creates the partition */
} system_parts[] = {
    { SYS_BIOS_BOOT,    GUID_BIOS_BOOT,    "BIOS boot partition",  "BIOS boot",    2,    0 },
    { SYS_ESP,          GUID_ESP,          "EFI system partition", "EFI System",   512,  0 },
    { SYS_BOOT_STORAGE, GUID_BOOT_STORAGE, "Boot storage",         "Boot storage", 2048, GPT_ATTR_NO_AUTO },
};
#define NUM_SYSTEM_PARTS (sizeof(system_parts) / sizeof(system_parts[0]))

static void safe_mkdir_p(const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    for (size_t i = 1; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            mkdir(tmp, 0755);
            tmp[i] = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void find_live_medium_dev(char *out_dev, size_t out_len)
{
    out_dev[0] = '\0';
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char dev[128], mnt[128];
        if (sscanf(line, "%127s %127s", dev, mnt) == 2) {
            if (strcmp(mnt, "/run/live/medium") == 0 || strcmp(mnt, "/lib/live/mount/medium") == 0) {
                char resolved[PATH_MAX];
                if (realpath(dev, resolved)) {
                    char *b = basename(resolved);
                    /* Strip partition numbers to get disk device name */
                    size_t blen = strlen(b);
                    while (blen > 0 && isdigit((unsigned char)b[blen - 1])) {
                        b[blen - 1] = '\0';
                        blen--;
                    }
                    if (blen > 0 && b[blen - 1] == 'p') {
                        b[blen - 1] = '\0';
                    }
                    snprintf(out_dev, out_len, "%s", b);
                }
                break;
            }
        }
    }
    fclose(f);
}

/* libfdisk opens a disk for writing with O_EXCL, and as long as it has it so the kernel mounts none of the disk's partitions (EBUSY). Setup looks into them while
 * the list is up: whose disk it is, whether Setup has been here before. So the file is opened here, without that. */
static void open_disk(DiskDevice *disk)
{
    disk->fd = open(disk->device, O_RDWR | O_CLOEXEC);
    if (disk->fd < 0) return;
    if (!(disk->cxt = fdisk_new_context()) || fdisk_assign_device_by_fd(disk->cxt, disk->fd, disk->device, 0) != 0) {
        /* write-protected, or unreadable: listed without partitions, and no context without a device (libfdisk ends the program over one) */
        if (disk->cxt) fdisk_unref_context(disk->cxt);
        disk->cxt = NULL;
        close(disk->fd);
        disk->fd = -1;
        return;
    }
    disk->sector_size = fdisk_get_sector_size(disk->cxt);
    disk->nsectors = fdisk_get_nsectors(disk->cxt);
    disk->size_mb = (disk->nsectors * disk->sector_size) / (1024ULL * 1024ULL);
    disk->is_gpt = fdisk_is_label(disk->cxt, GPT);
}

static int scan_disks(DiskDevice *disks, int max_disks)
{
    char live_dev[64];
    find_live_medium_dev(live_dev, sizeof(live_dev));

    DIR *d = opendir("/sys/block");
    if (!d) return 0;

    struct dirent *de;
    int count = 0;

    while ((de = readdir(d)) != NULL && count < max_disks) {
        const char *name = de->d_name;
        if (name[0] == '.') continue;
        if (strncmp(name, "loop", 4) == 0 ||
            strncmp(name, "ram", 3) == 0 ||
            strncmp(name, "zram", 4) == 0 ||
            strncmp(name, "sr", 2) == 0 ||
            strncmp(name, "dm-", 3) == 0) {
            continue;
        }

        if (live_dev[0] && strcmp(name, live_dev) == 0) {
            continue;
        }

        char sizepath[128];
        snprintf(sizepath, sizeof(sizepath), "/sys/block/%s/size", name);
        FILE *sf = fopen(sizepath, "r");
        if (!sf) continue;
        uint64_t sectors = 0;
        if (fscanf(sf, "%lu", &sectors) != 1 || sectors == 0) {
            fclose(sf);
            continue;
        }
        fclose(sf);

        DiskDevice *disk = &disks[count];
        memset(disk, 0, sizeof(*disk));
        snprintf(disk->name, sizeof(disk->name), "%s", name);
        snprintf(disk->device, sizeof(disk->device), "/dev/%s", name);
        disk->nsectors = sectors;
        disk->sector_size = 512;
        disk->size_mb = (sectors * 512ULL) / (1024ULL * 1024ULL);

        /* Read model */
        char modelpath[128];
        snprintf(modelpath, sizeof(modelpath), "/sys/block/%s/device/model", name);
        FILE *mf = fopen(modelpath, "r");
        if (mf) {
            if (fgets(disk->model, sizeof(disk->model), mf)) {
                disk->model[strcspn(disk->model, "\r\n")] = '\0';
                /* Trim trailing spaces */
                size_t mlen = strlen(disk->model);
                while (mlen > 0 && isspace((unsigned char)disk->model[mlen - 1])) {
                    disk->model[--mlen] = '\0';
                }
            }
            fclose(mf);
        }
        if (!disk->model[0]) {
            snprintf(disk->model, sizeof(disk->model), "Harddisk");
        }

        /* Bus */
        if (strstr(name, "nvme")) {
            snprintf(disk->bus, sizeof(disk->bus), "nvme");
        } else if (strstr(name, "vd")) {
            snprintf(disk->bus, sizeof(disk->bus), "virtio");
        } else if (strstr(name, "md")) {
            snprintf(disk->bus, sizeof(disk->bus), "raid");
        } else {
            snprintf(disk->bus, sizeof(disk->bus), "scsi");
        }

        open_disk(disk);

        count++;
    }
    closedir(d);
    return count;
}

static void format_partition_device(char *out, size_t outlen, const char *disk_dev, size_t partno)
{
    if (disk_dev && disk_dev[0]) {
        char last = disk_dev[strlen(disk_dev) - 1];
        if (isdigit((unsigned char)last)) {
            snprintf(out, outlen, "%sp%zu", disk_dev, partno);
            return;
        }
    }
    snprintf(out, outlen, "%s%zu", disk_dev, partno);
}

/* True when the kernel has this partition at this place, that is it is on disk and not only in Setup's unwritten
 * table. Otherwise the device node can still show the file system of a deleted partition that started there. */
static bool partition_on_disk(const char *dev, uint64_t start, uint64_t nsec, uint64_t sector_size)
{
    const char *name = strrchr(dev, '/');
    name = name ? name + 1 : dev;
    unsigned long long k_start = 0, k_size = 0;
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/block/%s/start", name);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    int ok = fscanf(f, "%llu", &k_start);
    fclose(f);
    snprintf(path, sizeof(path), "/sys/class/block/%s/size", name);
    f = fopen(path, "r");
    if (!f) return false;
    ok += fscanf(f, "%llu", &k_size);
    fclose(f);
    uint64_t per = sector_size / 512;   /* sysfs counts 512-byte sectors */
    return ok == 2 && k_start == start * per && k_size == nsec * per;
}

static int scan_partitions(DiskDevice *disk, int disk_idx, PartitionEntry *entries, int max_entries)
{
    if (!disk || !disk->cxt) return 0;

    int count = 0;
    struct fdisk_table *tb = NULL;

    /* A blank disk has no partition table, so libfdisk reports no free space and the disk would not be listed.
     * Give it a GPT one in memory; it is only written when a partition is created. An MBR disk whose partitions
     * were all deleted is prepared the same way, so deleting every partition is how a user frees an MBR disk. */
    if (!fdisk_has_label(disk->cxt)) {
        if (fdisk_create_disklabel(disk->cxt, "gpt") == 0) disk->is_gpt = true;
    } else if (!fdisk_is_label(disk->cxt, GPT)) {
        struct fdisk_table *used = NULL;
        size_t nused = 0;
        if (fdisk_get_partitions(disk->cxt, &used) == 0 && used) {
            nused = fdisk_table_get_nents(used);
            fdisk_unref_table(used);
        }
        if (nused == 0 && fdisk_create_disklabel(disk->cxt, "gpt") == 0) disk->is_gpt = true;
    }
    fdisk_get_partitions(disk->cxt, &tb);

    if (tb) {
        size_t n = fdisk_table_get_nents(tb);
        for (size_t i = 0; i < n && count < max_entries; ++i) {
            struct fdisk_partition *pa = fdisk_table_get_partition(tb, i);
            if (!pa) continue;

            PartitionEntry *pe = &entries[count++];
            memset(pe, 0, sizeof(*pe));
            pe->disk_index = disk_idx;
            pe->partno = fdisk_partition_get_partno(pa) + 1;
            pe->start_sector = fdisk_partition_get_start(pa);
            pe->num_sectors = fdisk_partition_get_size(pa);
            pe->size_mb = (pe->num_sectors * disk->sector_size) / (1024ULL * 1024ULL);
            pe->is_free_space = false;

            format_partition_device(pe->device, sizeof(pe->device), disk->device, pe->partno);

            /* Probe filesystem: only a partition that is on disk has one; a new one shows New (Raw) */
            pe->on_disk = partition_on_disk(pe->device, pe->start_sector, pe->num_sectors, disk->sector_size);
            blkid_probe pr = pe->on_disk ? blkid_new_probe_from_filename(pe->device) : NULL;
            if (pr) {
                blkid_do_probe(pr);
                const char *val = NULL;
                if (blkid_probe_lookup_value(pr, "TYPE", &val, NULL) == 0 && val) {
                    snprintf(pe->fstype, sizeof(pe->fstype), "%s", val);
                } else {
                    snprintf(pe->fstype, sizeof(pe->fstype), "Unformatted");
                }
                if (blkid_probe_lookup_value(pr, "LABEL", &val, NULL) == 0 && val) {
                    snprintf(pe->label, sizeof(pe->label), "%s", val);
                }
                blkid_free_probe(pr);
            } else {
                snprintf(pe->fstype, sizeof(pe->fstype), "Unformatted");
            }

            /* System partitions are known by their partition type, never by a label or position. */
            struct fdisk_parttype *pt = fdisk_partition_get_type(pa);
            if (pt && disk->is_gpt) {
                const char *guid = fdisk_parttype_get_string(pt);
                for (size_t k = 0; guid && k < NUM_SYSTEM_PARTS; ++k) {
                    if (strcasecmp(guid, system_parts[k].guid) == 0) pe->sys_kind = system_parts[k].kind;
                }
            } else if (pt && fdisk_parttype_get_code(pt) == 0xEF) {
                pe->sys_kind = SYS_ESP;
            }
            pe->is_esp = (pe->sys_kind == SYS_ESP);
        }
        fdisk_unref_table(tb);
    }

    /* Freespaces */
    struct fdisk_table *fsp = NULL;
    fdisk_get_freespaces(disk->cxt, &fsp);
    if (fsp) {
        size_t n = fdisk_table_get_nents(fsp);
        for (size_t i = 0; i < n && count < max_entries; ++i) {
            struct fdisk_partition *pa = fdisk_table_get_partition(fsp, i);
            if (!pa) continue;

            uint64_t nsec = fdisk_partition_get_size(pa);
            uint64_t mb = (nsec * disk->sector_size) / (1024ULL * 1024ULL);
            if (mb < 1) continue; /* ignore alignment padding */

            PartitionEntry *pe = &entries[count++];
            memset(pe, 0, sizeof(*pe));
            pe->disk_index = disk_idx;
            pe->start_sector = fdisk_partition_get_start(pa);
            pe->num_sectors = nsec;
            pe->size_mb = mb;
            pe->is_free_space = true;
            snprintf(pe->fstype, sizeof(pe->fstype), "Unpartitioned");
        }
        fdisk_unref_table(fsp);
    }

    /* Sort entries by start sector */
    for (int i = 0; i < count - 1; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (entries[i].start_sector > entries[j].start_sector) {
                PartitionEntry tmp = entries[i];
                entries[i] = entries[j];
                entries[j] = tmp;
            }
        }
    }

    return count;
}

SetupStage screen_welcome(SetupState *state)
{
    if (state->unattended) {
        return STAGE_LICENSE;
    }

    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "Welcome to Setup.");
    mvprintw(base_y + 2, margin_x, "This portion of the Setup program prepares Debian GNU/Linux with");
    mvprintw(base_y + 3, margin_x, "WineExplorer to run on your computer.");

    mvprintw(base_y + 6, margin_x + 2, "- To set up Debian GNU/Linux with WineExplorer now, press ENTER.");
    mvprintw(base_y + 8, margin_x + 2, "- To quit Setup without installing Debian GNU/Linux with WineExplorer,");
    mvprintw(base_y + 9, margin_x + 4, "press F3.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    ui_draw_status("ENTER=Continue  F3=Quit");

    while (1) {
        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            return STAGE_SECUREBOOT;
        } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
            return STAGE_QUIT;
        }
    }
}

SetupStage screen_secureboot(SetupState *state)
{
    if (!state->secure_boot || state->unattended) {
        return STAGE_LICENSE;
    }

    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "This computer has Secure Boot turned on.");
    mvprintw(base_y + 2, margin_x, "Setup supports Secure Boot. At the first restart after Setup finishes,");
    mvprintw(base_y + 3, margin_x, "a blue screen (MokManager) will ask you once to confirm a signing key");
    mvprintw(base_y + 4, margin_x, "for WineExplorer.");
    mvprintw(base_y + 6, margin_x, "Setup will show a one-time password at the end of this phase. Write it");
    mvprintw(base_y + 7, margin_x, "down so you can enter it on that blue screen.");

    mvprintw(base_y + 9, margin_x + 2, "- To continue Setup, press ENTER.");
    mvprintw(base_y + 11, margin_x + 2, "- To quit Setup without installing Debian GNU/Linux with WineExplorer,");
    mvprintw(base_y + 12, margin_x + 4, "press F3.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    ui_draw_status("ENTER=Continue  F3=Quit");

    while (1) {
        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            return STAGE_LICENSE;
        } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
            return STAGE_QUIT;
        }
    }
}

SetupStage screen_license(SetupState *state)
{
    if (state->unattended) {
        return STAGE_PARTITION;
    }

    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 4 + 3 : 3;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL) | A_BOLD);
    mvprintw(base_y, margin_x, "Licensing Agreement");
    attroff(COLOR_PAIR(PAIR_NORMAL) | A_BOLD);

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y + 2, margin_x, "Please read the following license agreement. Press PAGE DOWN to view");
    mvprintw(base_y + 3, margin_x, "the rest of the agreement.");

    /* Read license lines */
    FILE *f = fopen("/run/live/medium/setup/eula.txt", "r");
    if (!f) f = fopen("/setup/eula.txt", "r");
    if (!f) f = fopen("setupinfs/eula.txt", "r");

    char lines[400][80];
    int line_count = 0;
    int width = COLS - 2 * margin_x;
    if (width > 76) width = 76;
    if (width < 20) width = 20;
    if (f) {
        char buf[1024];
        while (fgets(buf, sizeof(buf), f) && line_count < 400) {
            char *p = buf;
            buf[strcspn(buf, "\r\n")] = '\0';
            /* word-wrap to the text column */
            do {
                int len = strlen(p), cut = len;
                if (len > width) {
                    for (cut = width; cut > 0 && p[cut] != ' '; --cut) ;
                    if (!cut) cut = width;
                }
                snprintf(lines[line_count++], 80, "%.*s", cut, p);
                p += cut;
                while (*p == ' ') ++p;
            } while (*p && line_count < 400);
        }
        fclose(f);
    } else {
        snprintf(lines[line_count++], 80, "Debian GNU/Linux with WineExplorer");
        snprintf(lines[line_count++], 80, "Licensed under GNU General Public License (GPL) and Wine LGPL.");
        snprintf(lines[line_count++], 80, "This software comes with ABSOLUTELY NO WARRANTY.");
    }

    int top_line = 0;
    int display_lines = (LINES > 25) ? (LINES - base_y - 8) : 13;
    if (display_lines < 6) display_lines = 6;

    while (1) {
        for (int i = 0; i < display_lines; ++i) {
            int idx = top_line + i;
            move(base_y + 5 + i, margin_x);
            clrtoeol();
            if (idx < line_count) {
                mvprintw(base_y + 5 + i, margin_x, "%s", lines[idx]);
            }
        }

        ui_draw_status("F8=I Agree  ESC=I Do Not Agree  PAGE DOWN=Next Page");

        int ch = ui_getch();
        if (ch == KEY_F(8) || ch == 'y' || ch == 'Y' || ch == 10 || ch == 13 || ch == KEY_ENTER) {
            return STAGE_PARTITION;
        } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q' || ch == 27) {
            return STAGE_QUIT;
        } else if (ch == KEY_NPAGE || ch == ' ' || ch == KEY_DOWN) {
            if (top_line + display_lines < line_count) {
                top_line += display_lines;
            }
        } else if (ch == KEY_PPAGE || ch == KEY_UP) {
            top_line -= display_lines;
            if (top_line < 0) top_line = 0;
        }
    }
}

/* Adds a partition in memory. gpt_type and gpt_name may be NULL: a Linux file system partition with no name. */
static int add_partition_to_disk(DiskDevice *disk, uint64_t start_sec, uint64_t num_sec,
                                 const char *gpt_type, const char *gpt_name, size_t *out_pno)
{
    if (!disk || !disk->cxt) return -1;

    struct fdisk_partition *npa = fdisk_new_partition();
    fdisk_partition_set_start(npa, start_sec);
    fdisk_partition_set_size(npa, num_sec);
    fdisk_partition_size_explicit(npa, 1);
    if (disk->is_gpt && gpt_name) fdisk_partition_set_name(npa, gpt_name);

    /* Find first free partition slot */
    size_t slot = 0;
    size_t max_slots = disk->is_gpt ? 128 : 4;
    for (size_t s = 0; s < max_slots; ++s) {
        struct fdisk_partition *chk = NULL;
        if (fdisk_get_partition(disk->cxt, s, &chk) != 0) {
            slot = s;
            break;
        }
        if (chk) fdisk_unref_partition(chk);
    }
    fdisk_partition_set_partno(npa, slot);

    struct fdisk_parttype *t = fdisk_new_parttype();
    if (disk->is_gpt) {
        fdisk_parttype_set_typestr(t, gpt_type ? gpt_type : GUID_LINUX);
    } else {
        fdisk_parttype_set_code(t, 0x83);
        fdisk_parttype_set_typestr(t, "83");
    }
    fdisk_partition_set_type(npa, t);

    size_t res_pno = slot;
    int rc = fdisk_add_partition(disk->cxt, npa, &res_pno);
    fdisk_unref_partition(npa);
    if (rc == 0) {
        if (out_pno) *out_pno = res_pno;
        return 0;
    }
    return rc;
}

static uint64_t mb_to_sectors(const DiskDevice *disk, uint64_t mb)
{
    return mb * 1024ULL * 1024ULL / disk->sector_size;
}

/* Partitions start on a 1 MB boundary, as fdisk and Windows place them. */
static uint64_t align_mb(const DiskDevice *disk, uint64_t sector)
{
    uint64_t a = mb_to_sectors(disk, 1);
    return a ? (sector + a - 1) / a * a : sector;
}

/* Whole megabytes usable in a free region once its start is aligned. */
static uint64_t region_usable_mb(const DiskDevice *disk, const PartitionEntry *region)
{
    uint64_t start = align_mb(disk, region->start_sector);
    uint64_t end = region->start_sector + region->num_sectors;
    if (end <= start) return 0;
    return (end - start) * disk->sector_size / (1024ULL * 1024ULL);
}

static bool disk_has_system_part(const PartitionEntry *entries, int n, SystemPartKind kind)
{
    for (int i = 0; i < n; ++i) {
        if (!entries[i].is_free_space && entries[i].sys_kind == kind) return true;
    }
    return false;
}

/* Size of the system partitions this disk still lacks. */
static uint64_t missing_system_mb(const PartitionEntry *entries, int n)
{
    uint64_t mb = 0;
    for (size_t k = 0; k < NUM_SYSTEM_PARTS; ++k) {
        if (!disk_has_system_part(entries, n, system_parts[k].kind)) mb += system_parts[k].size_mb;
    }
    return mb;
}

/* Creates, in memory, every system partition the disk lacks, one after another from *start, and moves *start past
 * them. The caller has checked that they fit before end (exclusive). */
static int create_missing_system_partitions(DiskDevice *disk, const PartitionEntry *entries, int n,
                                            uint64_t *start, uint64_t end)
{
    for (size_t k = 0; k < NUM_SYSTEM_PARTS; ++k) {
        if (disk_has_system_part(entries, n, system_parts[k].kind)) continue;
        uint64_t s = align_mb(disk, *start);
        uint64_t len = mb_to_sectors(disk, system_parts[k].size_mb);
        if (s + len > end) return -1;
        size_t pno = 0;
        if (add_partition_to_disk(disk, s, len, system_parts[k].guid, system_parts[k].gpt_name, &pno) != 0) return -1;
        if (system_parts[k].gpt_attrs && fdisk_gpt_set_partition_attrs(disk->cxt, pno, system_parts[k].gpt_attrs) != 0)
            return -1;
        *start = s + len;
    }
    return 0;
}

static const PartitionEntry *largest_free_region(const PartitionEntry *entries, int n)
{
    const PartitionEntry *best = NULL;
    for (int i = 0; i < n; ++i) {
        if (entries[i].is_free_space && (!best || entries[i].num_sectors > best->num_sectors)) best = &entries[i];
    }
    return best;
}

static const char *system_part_display(SystemPartKind kind)
{
    for (size_t k = 0; k < NUM_SYSTEM_PARTS; ++k) {
        if (system_parts[k].kind == kind) return system_parts[k].display;
    }
    return "System";
}

/* Drive letters as XP shows them: C: for the first partition on the disk that is not a system partition. */
static char partition_letter(const PartitionEntry *entries, int n, int idx)
{
    if (entries[idx].is_free_space || entries[idx].sys_kind != SYS_NONE) return 0;
    char letter = 'C';
    for (int i = 0; i < idx && i < n; ++i) {
        if (!entries[i].is_free_space && entries[i].sys_kind == SYS_NONE) letter++;
    }
    return letter > 'Z' ? 'Z' : letter;
}

/* Records the target partition's number, size and letter, and the disk's system partitions, from a fresh scan. */
static void record_target_layout(SetupState *state, const PartitionEntry *entries, int n)
{
    state->efi_part[0] = '\0';
    state->boot_storage_part[0] = '\0';
    state->bios_boot_part[0] = '\0';
    state->target_letter = 'C';
    for (int i = 0; i < n; ++i) {
        const PartitionEntry *pe = &entries[i];
        if (pe->is_free_space) continue;
        if (pe->sys_kind == SYS_ESP && !state->efi_part[0])
            snprintf(state->efi_part, sizeof(state->efi_part), "%s", pe->device);
        else if (pe->sys_kind == SYS_BOOT_STORAGE && !state->boot_storage_part[0])
            snprintf(state->boot_storage_part, sizeof(state->boot_storage_part), "%s", pe->device);
        else if (pe->sys_kind == SYS_BIOS_BOOT && !state->bios_boot_part[0])
            snprintf(state->bios_boot_part, sizeof(state->bios_boot_part), "%s", pe->device);
        else if (strcmp(pe->device, state->target_part) == 0) {
            state->target_partno = pe->partno;
            state->target_size_mb = pe->size_mb;
            char letter = partition_letter(entries, n, i);
            if (letter) state->target_letter = letter;
        }
    }
}

/* A message screen with a list of lines; ENTER or ESC returns. */
static void screen_setup_message(const char *const *lines, int nlines)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;
    attron(COLOR_PAIR(PAIR_NORMAL));
    for (int i = 0; i < nlines; ++i) mvprintw(base_y + i, margin_x, "%s", lines[i]);
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("ENTER=Continue");
    while (1) {
        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER || ch == 27) return;
    }
}

/* Whether a partition has this file (a path from its root). Read only, ext4 without its journal; the partition is left as
 * it is. blocked: set when the partition could not be looked into although nothing says that it is empty or damaged. */
static bool file_on_partition(const char *dev, const char *fstype, const char *file, bool *blocked)
{
    char dir[] = "/run/wexsetup-XXXXXX", path[128];
    bool found = false;

    if (!mkdtemp(dir)) {
        if (blocked) *blocked = true;
        return false;
    }
    if (mount(dev, dir, fstype, MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, strcmp(fstype, "ext4") ? NULL : "noload") == 0) {
        snprintf(path, sizeof(path), "%s%s", dir, file);
        found = access(path, F_OK) == 0;
        umount(dir);
    } else if (errno == EBUSY && blocked) *blocked = true;
    rmdir(dir);
    return found;
}

/* TRUE when the text phase has already installed on this partition and the graphical phase has not finished: the mark
 * that the CD's menu looks for as well. */
static bool setup_unfinished_on(const char *dev, bool *blocked)
{
    return file_on_partition(dev, "ext4", "/etc/wineexplorer/setup/stage", blocked);
}

/* A disk that starts through Vintner Boot: its boot storage has the state's manifest, twice in case one is damaged. The
 * partition type alone says nothing, other systems use it too. */
static bool disk_starts_through_vintner(const PartitionEntry *entries, int n)
{
    for (int i = 0; i < n; ++i) {
        if (!entries[i].on_disk || entries[i].sys_kind != SYS_BOOT_STORAGE) continue;
        if (file_on_partition(entries[i].device, "vfat", "/vintner/state/manifest-a", NULL) ||
            file_on_partition(entries[i].device, "vfat", "/vintner/state/manifest-b", NULL))
            return true;
    }
    return false;
}

static void screen_mbr_disk(void)
{
    static const char *const lines[] = {
        "Setup cannot install Debian GNU/Linux with WineExplorer on this disk,",
        "because the disk uses the MBR partition style. WineExplorer needs a disk",
        "with the GPT partition style.",
        "",
        "To use this disk, delete all of its partitions. Setup then prepares the",
        "disk with the GPT partition style.",
        "",
        "CAUTION: Deleting a partition deletes all data on it.",
        "",
        "Press ENTER to return to the list of partitions.",
    };
    screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
}

static void screen_system_partition_selected(void)
{
    static const char *const lines[] = {
        "The selected partition holds system files that this computer needs",
        "to start. Setup cannot install Debian GNU/Linux with WineExplorer on it.",
        "",
        "Select another partition or unpartitioned space.",
        "",
        "Press ENTER to return to the list of partitions.",
    };
    screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
}

static void screen_no_room_for_system(uint64_t need_mb)
{
    char need[96];
    snprintf(need, sizeof(need), "unpartitioned space on this disk. They need %lu MB.", (unsigned long)need_mb);
    const char *const lines[] = {
        "Setup cannot create the partitions for system files that this computer",
        "needs to start Debian GNU/Linux with WineExplorer: there is not enough",
        need,
        "",
        "To make room, delete a partition, or select another disk.",
        "",
        "Press ENTER to return to the list of partitions.",
    };
    screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
}

/* Windows tells the user before it adds its system partitions to a disk; so does Setup. */
static bool screen_system_partitions_notice(const PartitionEntry *entries, int n)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "To make sure that all features of WineExplorer work correctly, Setup");
    mvprintw(base_y + 1, margin_x, "will also create these partitions for system files on this disk:");
    int row = base_y + 3;
    for (size_t k = 0; k < NUM_SYSTEM_PARTS; ++k) {
        if (disk_has_system_part(entries, n, system_parts[k].kind)) continue;
        mvprintw(row++, margin_x + 4, "%-24s %5lu MB", system_parts[k].gpt_name, (unsigned long)system_parts[k].size_mb);
    }
    mvprintw(row + 1, margin_x + 2, "- To continue, press ENTER.");
    mvprintw(row + 2, margin_x + 2, "- To return to the previous screen without changing the disk, press ESC.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("ENTER=Continue  ESC=Cancel");

    while (1) {
        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER) return true;
        if (ch == 27) return false;
    }
}

/* B326: a BIOS computer starts one loader from a disk: the one its boot sector names, which lies in the BIOS boot
 * partition. When that partition holds something and the disk does not start through Vintner Boot, it is another
 * system's GRUB. A partition that cannot be read counts as used. (Not seen: another system that took the disk's start back
 * after Vintner was installed.) */
static bool partition_holds_data(const char *dev)
{
    unsigned char buf[4096];
    bool data = true;
    int fd = open(dev, O_RDONLY | O_CLOEXEC);

    if (fd < 0) return true;
    if (read(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf)) {
        size_t i = 0;
        while (i < sizeof(buf) && !buf[i]) ++i;
        data = i < sizeof(buf);
    }
    close(fd);
    return data;
}

/* An EFI system partition with a folder of a system other than ours: \EFI\BOOT is the fallback of whoever came first. One that
 * cannot be mounted counts as none: only the hint about the BIOS mode is lost with it. */
static bool esp_has_other_system(const char *dev)
{
    char dir[] = "/run/wexsetup-XXXXXX", path[64];
    bool other = false;

    if (!mkdtemp(dir)) return false;
    if (mount(dev, dir, "vfat", MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) == 0) {
        snprintf(path, sizeof(path), "%s/EFI", dir);
        DIR *efi = opendir(path);
        struct dirent *de;
        while (efi && (de = readdir(efi)))
            if (de->d_name[0] != '.' && strcasecmp(de->d_name, "BOOT") && strcasecmp(de->d_name, "vintner")) other = true;
        if (efi) closedir(efi);
        umount(dir);
    }
    rmdir(dir);
    return other;
}

/* What a disk held before Setup changed anything, in memory or on it: partitions that were created or deleted in the list
 * since then say nothing about the systems that start from the disk. created: the system partitions Setup made since (bits
 * of SystemPartKind); they are formatted whatever an old partition at the same place left there. */
typedef struct {
    bool bios_boot_used;   /* a loader in the BIOS boot partition */
    bool vintner;          /* the disk starts through Vintner Boot */
    bool esp_other;        /* another system is set up for UEFI */
    unsigned created;
} DiskFacts;

static DiskFacts read_disk_facts(const PartitionEntry *entries, int n)
{
    DiskFacts facts = { .vintner = disk_starts_through_vintner(entries, n) };
    for (int i = 0; i < n; ++i) {
        if (!entries[i].on_disk) continue;
        if (entries[i].sys_kind == SYS_BIOS_BOOT && partition_holds_data(entries[i].device)) facts.bios_boot_used = true;
        if (entries[i].sys_kind == SYS_ESP && esp_has_other_system(entries[i].device)) facts.esp_other = true;
    }
    return facts;
}

/* The system set up for UEFI is still there: its EFI partition was not deleted in the list, nor made anew by Setup. */
static bool uefi_system_left(const DiskFacts *facts, const PartitionEntry *entries, int n)
{
    if (!facts->esp_other || (facts->created & (1u << SYS_ESP))) return false;
    for (int i = 0; i < n; ++i)
        if (entries[i].on_disk && entries[i].sys_kind == SYS_ESP) return true;
    return false;
}

static unsigned missing_system_kinds(const PartitionEntry *entries, int n)
{
    unsigned kinds = 0;
    for (size_t k = 0; k < NUM_SYSTEM_PARTS; ++k)
        if (!disk_has_system_part(entries, n, system_parts[k].kind)) kinds |= 1u << system_parts[k].kind;
    return kinds;
}

typedef enum { OTHER_NONE, OTHER_MAYBE, OTHER_YES } OtherSystem;

/* Whether another system starts from this disk that is still there afterwards; target is the partition WineExplorer goes to
 * (-1: free space). On a disk of ours another Linux may have taken the start back since (its GRUB installs itself again with
 * its updates): any other partition with a Linux file system counts as a possible one. */
static OtherSystem other_system_on_disk(const DiskFacts *facts, const PartitionEntry *entries, int n, int target)
{
    static const char *const linux_types[] = { "ext2", "ext3", "ext4", "btrfs", "xfs", "LVM2_member", "crypto_LUKS" };
    bool other = false, other_linux = false;

    for (int i = 0; i < n; ++i) {
        if (i == target || !entries[i].on_disk || entries[i].sys_kind != SYS_NONE) continue;
        other = true;
        for (size_t k = 0; k < sizeof(linux_types) / sizeof(linux_types[0]); ++k)
            if (!strcmp(entries[i].fstype, linux_types[k])) other_linux = true;
    }
    if (facts->vintner) return other_linux ? OTHER_MAYBE : OTHER_NONE;
    return facts->bios_boot_used && other ? OTHER_YES : OTHER_NONE;
}

/* Vintner Boot needs one BIOS boot partition of at least 1 MB (its rule L6); shown before the disk is changed. */
static bool bios_boot_usable(const PartitionEntry *entries, int n)
{
    int count = 0;
    bool large_enough = true;
    for (int i = 0; i < n; ++i) {
        if (entries[i].is_free_space || entries[i].sys_kind != SYS_BIOS_BOOT) continue;
        count++;
        if (entries[i].size_mb < 1) large_enough = false;
    }
    return count <= 1 && large_enough;
}

static void screen_bios_boot_unusable(void)
{
    static const char *const lines[] = {
        "Setup cannot install on this disk as it is: this computer starts through",
        "its BIOS, and the disk's BIOS boot partition is too small, or there is",
        "more than one.",
        "",
        "Choose another disk, or delete the partitions of this one.",
        "No disk has been changed.",
        "",
        "Press ENTER to return to the list of partitions.",
    };
    screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
}

/* true: go on all the same. The only protection there is: vintner install does not refuse (their decision, 2026-12-23). */
static bool screen_other_system_stops(OtherSystem other)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    if (other == OTHER_YES) {
        mvprintw(base_y, margin_x, "Another operating system starts from this disk. This computer can start only");
        mvprintw(base_y + 1, margin_x, "one system from a disk, so if you continue, THE OTHER SYSTEM WILL NO LONGER");
        mvprintw(base_y + 2, margin_x, "START. Its files are not deleted.");
    } else {
        mvprintw(base_y, margin_x, "Another operating system may start from this disk. This computer can start");
        mvprintw(base_y + 1, margin_x, "only one system from a disk, so if you continue, such a system will no longer");
        mvprintw(base_y + 2, margin_x, "start. Its files are not deleted.");
    }
    mvprintw(base_y + 4, margin_x, "To keep both, install WineExplorer on another hard disk.");
    mvprintw(base_y + 6, margin_x + 2, "- To return to the previous screen without changing the disk, press ESC.");
    mvprintw(base_y + 7, margin_x + 2, "- To continue, press C.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("C=Continue  ESC=Cancel");

    while (1) {
        int ch = ui_getch();
        if (ch == 'c' || ch == 'C') return true;
        if (ch == 27) return false;
    }
}

/* Setup was started through the BIOS, and the disk has a system set up for UEFI: ours then starts in BIOS mode only, the
 * other one in UEFI mode, and one has to know the firmware's switch to change between them. true: go on */
static bool screen_bios_mode_only(void)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "The operating system on this disk starts in UEFI mode, but Setup was started");
    mvprintw(base_y + 1, margin_x, "in BIOS mode. WineExplorer would then start in BIOS mode only.");
    mvprintw(base_y + 3, margin_x, "It is better to start again from the CD or USB stick in UEFI mode. The");
    mvprintw(base_y + 4, margin_x, "firmware's boot menu usually lists the stick twice; choose the entry with");
    mvprintw(base_y + 5, margin_x, "\"UEFI\" in its name.");
    mvprintw(base_y + 7, margin_x + 2, "- To return to the previous screen without changing the disk, press ESC.");
    mvprintw(base_y + 8, margin_x + 2, "- To continue in BIOS mode, press C.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("C=Continue  ESC=Cancel");

    while (1) {
        int ch = ui_getch();
        if (ch == 'c' || ch == 'C') return true;
        if (ch == 27) return false;
    }
}

/* max_mb is the free space left once any missing system partitions are taken out of it. */
static bool screen_create_partition(DiskDevice *disk, uint64_t max_mb, uint64_t *out_size_mb)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 4 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "You asked Setup to create a new partition on");
    mvprintw(base_y + 1, margin_x, "%lu MB Disk (%s) on %s.", (unsigned long)disk->size_mb, disk->model, disk->bus);
    mvprintw(base_y + 3, margin_x + 2, "- To create the new partition, enter a size below and press ENTER.");
    mvprintw(base_y + 4, margin_x + 2, "- To return to the previous screen without creating the partition,");
    mvprintw(base_y + 5, margin_x + 4, "press ESC.");

    uint64_t min_mb = ROOT_MIN_MB;
    mvprintw(base_y + 8, margin_x, "The minimum size for the new partition is %lu megabytes (MB).", (unsigned long)min_mb);
    mvprintw(base_y + 9, margin_x, "The maximum size for the new partition is %lu megabytes (MB).", (unsigned long)max_mb);

    mvprintw(base_y + 12, margin_x, "Create partition of size (in MB):  [ %-8lu ]", (unsigned long)max_mb);
    attroff(COLOR_PAIR(PAIR_NORMAL));

    ui_draw_status("ENTER=Create  ESC=Cancel");

    char input_buf[16];
    snprintf(input_buf, sizeof(input_buf), "%lu", (unsigned long)max_mb);
    int pos = strlen(input_buf);

    curs_set(1);
    while (1) {
        attron(COLOR_PAIR(PAIR_NORMAL) | A_REVERSE);
        mvprintw(base_y + 12, margin_x + 37, "%-8s", input_buf);
        attroff(COLOR_PAIR(PAIR_NORMAL) | A_REVERSE);
        move(base_y + 12, margin_x + 37 + pos);
        refresh();

        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            uint64_t val = strtoull(input_buf, NULL, 10);
            if (val >= min_mb && val <= max_mb) {
                *out_size_mb = val;
                curs_set(0);
                return true;
            }
        } else if (ch == 27) {
            curs_set(0);
            return false;
        } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            if (pos > 0) {
                input_buf[--pos] = '\0';
            }
        } else if (isdigit(ch) && pos < 8) {
            input_buf[pos++] = (char)ch;
            input_buf[pos] = '\0';
        }
    }
}

static bool screen_delete_partition(DiskDevice *disk, PartitionEntry *pe)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 4 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "You asked Setup to delete the partition:");
    attron(COLOR_PAIR(PAIR_HIGHLIGHT) | A_BOLD);
    mvprintw(base_y + 2, margin_x + 2, "%s  [%s]  %lu MB", pe->device, pe->fstype, (unsigned long)pe->size_mb);
    attroff(COLOR_PAIR(PAIR_HIGHLIGHT) | A_BOLD);
    mvprintw(base_y + 4, margin_x, "on %lu MB Disk (%s) on %s.", (unsigned long)disk->size_mb, disk->model, disk->bus);

    mvprintw(base_y + 7, margin_x + 2, "- To delete this partition, press L.");
    attron(COLOR_PAIR(PAIR_REBOOT) | A_BOLD);
    mvprintw(base_y + 8, margin_x + 4, "CAUTION: All data on this partition will be lost.");
    attroff(COLOR_PAIR(PAIR_REBOOT) | A_BOLD);
    mvprintw(base_y + 10, margin_x + 2, "- To return to the previous screen without deleting the partition,");
    mvprintw(base_y + 11, margin_x + 4, "press ESC.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    ui_draw_status("L=Delete  ESC=Cancel");

    while (1) {
        int ch = ui_getch();
        if (ch == 'l' || ch == 'L') {
            return true;
        } else if (ch == 27 || ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
            return false;
        }
    }
}

static void close_all_disks(DiskDevice *disks, int num_disks)
{
    char cmd[256];

    for (int d = 0; d < num_disks; ++d) {
        if (disks[d].cxt) {
            fdisk_deassign_device(disks[d].cxt, 0);
            fdisk_unref_context(disks[d].cxt);
            disks[d].cxt = NULL;
        }
        if (disks[d].fd >= 0) close(disks[d].fd);
        disks[d].fd = -1;
    }
    system("udevadm settle >/dev/null 2>&1 || sleep 1");
    /* every disk, not only sda (NVMe, virtio); the names come from libblkid */
    for (int d = 0; d < num_disks; ++d) {
        snprintf(cmd, sizeof(cmd), "blockdev --rereadpt %s 2>/dev/null || partx -u %s 2>/dev/null || true",
                 disks[d].device, disks[d].device);
        system(cmd);
    }
}

SetupStage screen_partition(SetupState *state)
{
    DiskDevice disks[MAX_DISKS];
    int num_disks = scan_disks(disks, MAX_DISKS);

    if (num_disks == 0) {
        ui_clear_screen();
        ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
        int err_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 8;
        int err_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;
        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(err_y, err_x, "Setup did not find any hard disk drives installed in your computer.");
        mvprintw(err_y + 2, err_x, "Setup cannot continue. Press F3 to quit.");
        attroff(COLOR_PAIR(PAIR_NORMAL));
        ui_draw_status("F3=Quit");
        while (1) {
            int ch = ui_getch();
            if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
        }
    }

    PartitionEntry entries[MAX_DISKS][MAX_PARTS];
    int num_entries[MAX_DISKS];
    DiskFacts facts[MAX_DISKS];
    for (int d = 0; d < num_disks; ++d) {
        num_entries[d] = scan_partitions(&disks[d], d, entries[d], MAX_PARTS);
        facts[d] = read_disk_facts(entries[d], num_entries[d]);
    }

    /* Unattended execution */
    if (state->unattended) {
        int target_d = 0;   /* no TargetDisk: the first disk, as XP's unattended Setup */
        bool disk_named = state->target_disk[0] != '\0';
        if (state->target_disk[0]) {
            target_d = -1;
            for (int d = 0; d < num_disks; ++d) {
                if (strcmp(disks[d].device, state->target_disk) == 0 ||
                    strcmp(disks[d].name, state->target_disk) == 0) {
                    target_d = d;
                    break;
                }
            }
        }
        if (target_d < 0) {
            /* never fall back to another disk: with Repartition = Yes it would be erased */
            ui_clear_screen();
            ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
            int err_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 8;
            int err_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;
            attron(COLOR_PAIR(PAIR_NORMAL));
            mvprintw(err_y, err_x, "Setup cannot find the disk %s named by TargetDisk in the answer file.",
                     state->target_disk);
            mvprintw(err_y + 1, err_x, "No disk has been changed.");
            mvprintw(err_y + 4, err_x, "Press F3 to quit Setup.");
            attroff(COLOR_PAIR(PAIR_NORMAL));
            ui_draw_status("F3=Quit");
            while (1) {
                int ch = ui_getch();
                if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
            }
        }
        DiskDevice *disk = &disks[target_d];
        snprintf(state->target_disk, sizeof(state->target_disk), "%s", disk->device);

        /* Check existing partitions */
        int existing_parts = 0;
        for (int i = 0; i < num_entries[target_d]; ++i) {
            if (!entries[target_d][i].is_free_space) existing_parts++;
        }

        /* B323: the computer has started from the CD or USB stick again instead of the disk. Going on would erase what
         * the round before has installed, without end. Without TargetDisk every disk counts: the first disk of this
         * start need not be the first of the one before. */
        bool unfinished = false, blocked = false;
        char blocked_dev[sizeof(entries[0][0].device)] = "";
        for (int d = 0; d < num_disks; ++d) {
            if (disk_named && d != target_d) continue;
            for (int i = 0; i < num_entries[d] && !unfinished; ++i) {
                const PartitionEntry *pe = &entries[d][i];
                unfinished = !pe->is_free_space && strcmp(pe->fstype, "ext4") == 0 && setup_unfinished_on(pe->device, &blocked);
                if (blocked && !blocked_dev[0]) snprintf(blocked_dev, sizeof(blocked_dev), "%s", pe->device);
            }
        }
        /* nobody is asked here before a disk is erased: what cannot be checked stops Setup */
        if (!unfinished && (blocked || !disk->cxt)) {
            char what[160];
            snprintf(what, sizeof(what), blocked ? "Setup cannot look into the partition %s." : "Setup cannot open the disk %s for writing.",
                     blocked ? blocked_dev : disk->device);
            close_all_disks(disks, num_disks);
            const char *const lines[] = {
                what,
                "No disk has been changed.",
                "",
                "Setup cannot continue. Press ENTER to quit.",
            };
            screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
            return STAGE_QUIT;
        }
        if (unfinished) {
            close_all_disks(disks, num_disks);
            static const char *const lines[] = {
                "Setup has already copied its files to a hard disk of this computer, but",
                "the computer has started from the CD or USB stick again. No disk has been",
                "changed.",
                "",
                "To continue Setup, take out the CD or USB stick and press ENTER to restart",
                "your computer.",
                "",
                "To install again from the beginning, restart from the CD or USB stick and",
                "choose \"Install Debian with WineExplorer\".",
            };
            screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
            sync();
            system("reboot || systemctl reboot || true");
            return STAGE_QUIT;
        }

        if (existing_parts > 0 && !state->repartition) {
            ui_clear_screen();
            ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
            int err_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 8;
            int err_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;
            attron(COLOR_PAIR(PAIR_NORMAL));
            mvprintw(err_y, err_x, "Setup cannot continue because the target disk contains existing partitions");
            mvprintw(err_y + 1, err_x, "and Repartition = Yes was not specified in the answer file.");
            mvprintw(err_y + 4, err_x, "Press F3 to quit Setup.");
            attroff(COLOR_PAIR(PAIR_NORMAL));
            ui_draw_status("F3=Quit");
            while (1) {
                int ch = ui_getch();
                if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
            }
        }

        /* Auto-partition: a new GPT table on BIOS and UEFI machines alike, the system partitions first (BIOS boot,
         * EFI system, boot storage) and the root in the rest of the disk. */
        fdisk_create_disklabel(disk->cxt, "gpt");
        disk->is_gpt = true;

        uint64_t start = fdisk_get_first_lba(disk->cxt);
        uint64_t end = fdisk_get_last_lba(disk->cxt) + 1;
        size_t pno_root = 0;
        if (create_missing_system_partitions(disk, NULL, 0, &start, end) != 0 ||
            align_mb(disk, start) >= end ||
            add_partition_to_disk(disk, align_mb(disk, start), end - align_mb(disk, start), NULL, NULL, &pno_root) != 0) {
            close_all_disks(disks, num_disks);
            static const char *const lines[] = {
                "Setup cannot partition the target disk: it is too small for the",
                "system partitions and Debian GNU/Linux with WineExplorer.",
                "No disk has been changed.",
                "",
                "Press ENTER to quit Setup.",
            };
            screen_setup_message(lines, sizeof(lines) / sizeof(lines[0]));
            return STAGE_QUIT;
        }
        format_partition_device(state->target_part, sizeof(state->target_part), disk->device, pno_root + 1);
        snprintf(state->target_fstype, sizeof(state->target_fstype), "Unformatted");
        num_entries[target_d] = scan_partitions(disk, target_d, entries[target_d], MAX_PARTS);
        record_target_layout(state, entries[target_d], num_entries[target_d]);
        state->format_esp = true;
        state->format_boot_storage = true;
        state->wipe_bios_boot = true;

        state->target_disk_idx = target_d;
        state->target_disk_size_mb = disk->size_mb;
        snprintf(state->target_disk_bus, sizeof(state->target_disk_bus), "%s", disk->bus);
        state->target_disk_is_gpt = disk->is_gpt;
        fdisk_write_disklabel(disk->cxt);
        close_all_disks(disks, num_disks);
        char probe_cmd[256];
        snprintf(probe_cmd, sizeof(probe_cmd), "partprobe %s >/dev/null 2>&1 || blockdev --rereadpt %s >/dev/null 2>&1 || true", disk->device, disk->device);
        system(probe_cmd);
        system("udevadm settle >/dev/null 2>&1 || sleep 1");
        state->format_choice = 0; /* Quick ext4 */
        return STAGE_FORMAT;
    }

    /* Flatten items for display list */
    typedef struct {
        int disk_idx;
        int entry_idx;
    } ListItem;

    ListItem items[MAX_DISKS * MAX_PARTS];
    int total_items = 0;
    for (int d = 0; d < num_disks; ++d) {
        for (int e = 0; e < num_entries[d]; ++e) {
            items[total_items].disk_idx = d;
            items[total_items].entry_idx = e;
            total_items++;
        }
    }

    int selected_idx = 0;

    while (1) {
        ui_clear_screen();
        ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

        int base_y = (LINES > 25) ? (LINES - 25) / 4 + 3 : 3;
        int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 4 : 4;
        int box_w = (COLS > 80) ? (COLS - margin_x * 2) : (COLS - 8);
        if (box_w < 50) box_w = 50;
        int max_row = (LINES > 25) ? (LINES - 3) : 22;

        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(base_y, margin_x, "The following list shows the existing partitions and unpartitioned space");
        mvprintw(base_y + 1, margin_x, "on this computer.");
        mvprintw(base_y + 3, margin_x, "Use the UP and DOWN ARROW keys to select an item in the list.");
        mvprintw(base_y + 4, margin_x + 2, "- To set up Debian GNU/Linux with WineExplorer on the selected item,");
        mvprintw(base_y + 5, margin_x + 4, "press ENTER.");
        mvprintw(base_y + 6, margin_x + 2, "- To create a partition in the unpartitioned space, press C.");
        mvprintw(base_y + 7, margin_x + 2, "- To delete the selected partition, press D.");

        mvhline(base_y + 8, margin_x, ACS_HLINE, box_w);

        /* Render items */
        int cur_row = base_y + 9;
        int cur_disk = -1;

        for (int i = 0; i < total_items && cur_row < max_row; ++i) {
            int d = items[i].disk_idx;
            int e = items[i].entry_idx;
            DiskDevice *disk = &disks[d];
            PartitionEntry *pe = &entries[d][e];

            if (d != cur_disk) {
                cur_disk = d;
                attron(COLOR_PAIR(PAIR_NORMAL) | A_BOLD);
                mvprintw(cur_row++, margin_x + 2, "%5lu MB Disk %d at Id %d on bus 0 on %s [%s]",
                         (unsigned long)disk->size_mb, d, d, disk->bus,
                         disk->is_gpt ? "GPT" : "MBR");
                attroff(COLOR_PAIR(PAIR_NORMAL) | A_BOLD);
            }

            bool is_sel = (i == selected_idx);
            if (is_sel) {
                attron(COLOR_PAIR(PAIR_HIGHLIGHT) | A_REVERSE);
            } else {
                attron(COLOR_PAIR(PAIR_NORMAL));
            }

            if (pe->is_free_space) {
                mvprintw(cur_row++, margin_x + 4, "   Unpartitioned space                        %5lu MB        ",
                         (unsigned long)pe->size_mb);
            } else {
                const char *fs_display = pe->fstype;
                if (!fs_display[0] || strcmp(fs_display, "Unformatted") == 0) fs_display = "New (Raw)";

                /* System partitions get no drive letter, as XP shows a partition it does not mount. */
                char desc[80];
                if (pe->sys_kind != SYS_NONE) {
                    snprintf(desc, sizeof(desc), "   Partition%zu (%s) [%s]", pe->partno,
                             system_part_display(pe->sys_kind), fs_display);
                } else {
                    snprintf(desc, sizeof(desc), "%c: Partition%zu [%s]",
                             partition_letter(entries[d], num_entries[d], e), pe->partno, fs_display);
                }
                mvprintw(cur_row++, margin_x + 4, "%-44s %5lu MB (%5lu MB free)",
                         desc, (unsigned long)pe->size_mb, (unsigned long)pe->size_mb);
            }

            if (is_sel) {
                attroff(COLOR_PAIR(PAIR_HIGHLIGHT) | A_REVERSE);
            } else {
                attroff(COLOR_PAIR(PAIR_NORMAL));
            }
        }

        mvhline(cur_row, margin_x, ACS_HLINE, box_w);
        attroff(COLOR_PAIR(PAIR_NORMAL));

        ui_draw_status("ENTER=Install  C=Create Partition  D=Delete  F3=Quit");

        int ch = ui_getch();
        if (ch == KEY_UP) {
            if (selected_idx > 0) selected_idx--;
        } else if (ch == KEY_DOWN) {
            if (selected_idx < total_items - 1) selected_idx++;
        } else if (ch == 'c' || ch == 'C') {
            if (total_items > 0) {
                int d = items[selected_idx].disk_idx;
                int e = items[selected_idx].entry_idx;
                PartitionEntry *pe = &entries[d][e];
                if (pe->is_free_space) {
                    if (!disks[d].is_gpt) {
                        screen_mbr_disk();
                        continue;
                    }
                    /* The first partition on a disk without system partitions makes room for them first, at the
                     * start of the free space, as Windows does. */
                    uint64_t sys_mb = missing_system_mb(entries[d], num_entries[d]);
                    uint64_t usable_mb = region_usable_mb(&disks[d], pe);
                    if (usable_mb < sys_mb + ROOT_MIN_MB) {
                        screen_no_room_for_system(sys_mb);
                        continue;
                    }
                    uint64_t new_mb = 0;
                    if (screen_create_partition(&disks[d], usable_mb - sys_mb, &new_mb) &&
                        (sys_mb == 0 || screen_system_partitions_notice(entries[d], num_entries[d]))) {
                        uint64_t start = pe->start_sector;
                        uint64_t end = pe->start_sector + pe->num_sectors;
                        size_t new_pno = 0;
                        bool created = false;
                        facts[d].created |= missing_system_kinds(entries[d], num_entries[d]);
                        if (create_missing_system_partitions(&disks[d], entries[d], num_entries[d], &start, end) == 0) {
                            start = align_mb(&disks[d], start);
                            uint64_t num_sec = mb_to_sectors(&disks[d], new_mb);
                            if (start + num_sec > end) num_sec = end - start;
                            created = (add_partition_to_disk(&disks[d], start, num_sec, NULL, NULL, &new_pno) == 0);
                        }
                        /* Re-scan */
                        num_entries[d] = scan_partitions(&disks[d], d, entries[d], MAX_PARTS);
                        total_items = 0;
                        for (int td = 0; td < num_disks; ++td) {
                            for (int te = 0; te < num_entries[td]; ++te) {
                                items[total_items].disk_idx = td;
                                items[total_items].entry_idx = te;
                                /* The new partition is selected, as in Windows Setup, so ENTER installs on it. */
                                if (created && td == d && !entries[td][te].is_free_space &&
                                    entries[td][te].partno == new_pno + 1)
                                    selected_idx = total_items;
                                total_items++;
                            }
                        }
                        if (selected_idx >= total_items && total_items > 0) selected_idx = total_items - 1;
                    }
                }
            }
        } else if (ch == 'd' || ch == 'D') {
            if (total_items > 0) {
                int d = items[selected_idx].disk_idx;
                int e = items[selected_idx].entry_idx;
                PartitionEntry *pe = &entries[d][e];
                if (!pe->is_free_space) {
                    if (screen_delete_partition(&disks[d], pe)) {
                        fdisk_delete_partition(disks[d].cxt, pe->partno - 1);
                        /* Re-scan */
                        num_entries[d] = scan_partitions(&disks[d], d, entries[d], MAX_PARTS);
                        total_items = 0;
                        for (int td = 0; td < num_disks; ++td) {
                            for (int te = 0; te < num_entries[td]; ++te) {
                                items[total_items].disk_idx = td;
                                items[total_items].entry_idx = te;
                                total_items++;
                            }
                        }
                        if (selected_idx >= total_items && total_items > 0) {
                            selected_idx = total_items - 1;
                        }
                    }
                }
            }
        } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            if (total_items > 0) {
                int d = items[selected_idx].disk_idx;
                int e = items[selected_idx].entry_idx;
                const PartitionEntry *pe = &entries[d][e];
                DiskDevice *disk = &disks[d];

                if (!disk->is_gpt) {
                    screen_mbr_disk();
                    continue;
                }
                if (!pe->is_free_space && pe->sys_kind != SYS_NONE) {
                    screen_system_partition_selected();
                    continue;
                }

                /* On a UEFI computer the other system's partition is left alone and only UEFI is set up (below). */
                OtherSystem other_system = other_system_on_disk(&facts[d], entries[d], num_entries[d], pe->is_free_space ? -1 : e);
                if (!state->is_uefi) {
                    if (!bios_boot_usable(entries[d], num_entries[d])) {
                        screen_bios_boot_unusable();
                        continue;
                    }
                    if (uefi_system_left(&facts[d], entries[d], num_entries[d]) && !screen_bios_mode_only()) continue;
                    if (other_system != OTHER_NONE && !screen_other_system_stops(other_system)) continue;
                }

                /* Missing system partitions go at the start of the chosen free space, or, when an existing
                 * partition is chosen, into the largest free space on the disk. */
                uint64_t sys_mb = missing_system_mb(entries[d], num_entries[d]);
                const PartitionEntry *region = pe->is_free_space ? pe : largest_free_region(entries[d], num_entries[d]);
                if (sys_mb > 0) {
                    uint64_t need_mb = sys_mb + (pe->is_free_space ? ROOT_MIN_MB : 0);
                    if (!region || region_usable_mb(disk, region) < need_mb) {
                        screen_no_room_for_system(sys_mb);
                        continue;
                    }
                    if (!screen_system_partitions_notice(entries[d], num_entries[d])) continue;
                }

                /* Copy what is needed from the entries: creating partitions and re-scanning replaces them. */
                bool target_is_free = pe->is_free_space;
                uint64_t start = region ? region->start_sector : 0;
                uint64_t end = region ? region->start_sector + region->num_sectors : 0;
                if (!target_is_free) {
                    snprintf(state->target_part, sizeof(state->target_part), "%s", pe->device);
                    snprintf(state->target_fstype, sizeof(state->target_fstype), "%s", pe->fstype);
                }

                facts[d].created |= missing_system_kinds(entries[d], num_entries[d]);
                bool ok = (sys_mb == 0 ||
                           create_missing_system_partitions(disk, entries[d], num_entries[d], &start, end) == 0);
                if (ok && target_is_free) {
                    size_t new_pno = 0;
                    start = align_mb(disk, start);
                    ok = (start < end && add_partition_to_disk(disk, start, end - start, NULL, NULL, &new_pno) == 0);
                    if (ok) {
                        format_partition_device(state->target_part, sizeof(state->target_part), disk->device, new_pno + 1);
                        snprintf(state->target_fstype, sizeof(state->target_fstype), "Unformatted");
                    }
                }
                num_entries[d] = scan_partitions(disk, d, entries[d], MAX_PARTS);
                if (!ok) {
                    /* Nothing is written yet; show the disk as libfdisk now has it. */
                    screen_no_room_for_system(sys_mb);
                    total_items = 0;
                    for (int td = 0; td < num_disks; ++td) {
                        for (int te = 0; te < num_entries[td]; ++te) {
                            items[total_items].disk_idx = td;
                            items[total_items].entry_idx = te;
                            total_items++;
                        }
                    }
                    if (selected_idx >= total_items && total_items > 0) selected_idx = total_items - 1;
                    continue;
                }

                snprintf(state->target_disk, sizeof(state->target_disk), "%s", disk->device);
                record_target_layout(state, entries[d], num_entries[d]);
                if (state->is_uefi && (other_system != OTHER_NONE || !bios_boot_usable(entries[d], num_entries[d])))
                    state->bios_boot_part[0] = '\0';   /* install-vintner.sh then takes --firmware uefi */
                state->format_esp = facts[d].created & (1u << SYS_ESP);
                state->format_boot_storage = facts[d].created & (1u << SYS_BOOT_STORAGE);
                state->wipe_bios_boot = (facts[d].created & (1u << SYS_BIOS_BOOT)) && state->bios_boot_part[0];
                state->target_disk_idx = d;
                state->target_disk_size_mb = disk->size_mb;
                snprintf(state->target_disk_bus, sizeof(state->target_disk_bus), "%s", disk->bus);
                state->target_disk_is_gpt = disk->is_gpt;

                /* Commit partition table upon exiting partition screen */
                fdisk_write_disklabel(disk->cxt);
                close_all_disks(disks, num_disks);
                char probe_cmd[256];
                snprintf(probe_cmd, sizeof(probe_cmd), "partprobe %s >/dev/null 2>&1 || blockdev --rereadpt %s >/dev/null 2>&1 || true", disk->device, disk->device);
                system(probe_cmd);
                system("udevadm settle >/dev/null 2>&1 || sleep 1");
                return STAGE_FORMAT;
            }
        } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
            close_all_disks(disks, num_disks);
            return STAGE_QUIT;
        }
    }
}

static void wait_for_device(const char *dev)
{
    for (int retry = 0; dev[0] && retry < 10; ++retry) {
        if (access(dev, F_OK) == 0) return;
        usleep(500000);
        system("udevadm settle >/dev/null 2>&1 || true");
    }
}

/* Removes old file system and RAID signatures, so that a new partition placed over old data shows nothing that was
 * there before (blkid would otherwise still find, for example, the ext4 of a deleted partition that started there). */
static void wipe_signatures(const char *dev)
{
    if (!dev[0]) return;
    wait_for_device(dev);
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "wipefs -a -q %s >/dev/null 2>&1", dev);
    system(cmd);
}

/* FAT32 on a system partition: always when force is set (Setup created it), else only if it has no FAT yet. */
static void format_fat_partition(const char *dev, bool force, const char *label)
{
    if (!dev[0]) return;
    wait_for_device(dev);
    bool has_vfat = false;
    blkid_probe pr = blkid_new_probe_from_filename(dev);
    if (pr) {
        blkid_do_probe(pr);
        const char *val = NULL;
        if (blkid_probe_lookup_value(pr, "TYPE", &val, NULL) == 0 && val) has_vfat = (strcmp(val, "vfat") == 0);
        blkid_free_probe(pr);
    }
    if (has_vfat && !force) return;
    wipe_signatures(dev);
    char cmd[256];
    if (label) snprintf(cmd, sizeof(cmd), "mkfs.vfat -F32 -n %s %s >/dev/null 2>&1", label, dev);
    else snprintf(cmd, sizeof(cmd), "mkfs.vfat -F32 %s >/dev/null 2>&1", dev);
    if (system(cmd) != 0) {
        sleep(1);
        system(cmd);
    }
}

static bool mount_target(const char *dev, const char *dir);

#define EFI_TRY "/run/wex-setup-efi"
#define COPY_TO "/target/" NEW_SYSTEM_PART   /* until all of it is there: publish_new_system */

static const char *find_layout(void)
{
    static const char *const candidates[] = { "/run/live/medium/setup/layout.inf", "/setup/layout.inf", "setupinfs/layout.inf" };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i)
        if (!access(candidates[i], R_OK)) return candidates[i];
    return NULL;
}

/* A message that ends Setup, or (with a way back) one that leads to the list of partitions. */
static SetupStage screen_cannot(const char *line1, const char *line2, bool back)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(6, 6, "%s", line1);
    if (line2) mvprintw(7, 6, "%s", line2);
    mvprintw(9, 6, back ? "To choose another partition or to format this one, press ENTER." : "Setup cannot continue. Press F3 to quit Setup.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status(back ? "ENTER=Continue  F3=Quit" : "F3=Quit");
    while (1) {
        int ch = ui_getch();
        if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
        if (back && (ch == 10 || ch == 13 || ch == KEY_ENTER)) return STAGE_PARTITION;
    }
}

/* Whether to delete the folder of a system that an earlier Setup has put aside. It can hold somebody's own files, so to keep it is the
 * default. */
static bool screen_delete_previous(const PreviousSystem *system, const char *made)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(6, 6, "You asked Setup to delete the folder /%s", system->name);
    mvprintw(7, 6, "(%lu MB, made on %s).", (unsigned long)system->mb, made);
    mvprintw(9, 6, "All files in it will be lost for good, also files of your own that");
    mvprintw(10, 6, "were outside of /home. The files in /home are kept.");
    mvprintw(12, 8, "- To keep this folder, press ENTER.");
    mvprintw(14, 8, "- To delete this folder, press L.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("ENTER=Keep  L=Delete");
    while (1) {
        int ch = ui_getch();
        if (ch == 'l' || ch == 'L') return true;
        if (ch == 10 || ch == 13 || ch == KEY_ENTER || ch == 27) return false;
    }
}

/* An old system stays on the partition beside the new one: STAGE_COPY when there is room for both, else what there is, and the folders
 * of earlier systems, which can be deleted one at a time (OS-146). The partition is not mounted before and after. An unattended Setup
 * deletes nothing: the room is an error then. */
static SetupStage screen_room_for_two_systems(const SetupState *state)
{
    int selection = 0;
    PreviousSystem systems[8];
    size_t count = 0;

    while (1) {
        uint64_t free_mb = 0, need_mb = 0;
        char line1[128], line2[128], made[8][16];
        DeleteResult result = DELETE_INCOMPLETE;
        bool known;
        int ch = 0;

        /* nothing is written before the choice is made, not even what a cut has left in the journal */
        mkdir("/target", 0755);
        system("umount -R /target >/dev/null 2>&1");
        snprintf(line2, sizeof(line2), "mount -o ro,noload %s /target >/dev/null 2>&1", state->target_part);
        if (system(line2) != 0) {
            snprintf(line1, sizeof(line1), "Setup was unable to mount the target partition: %s", state->target_part);
            return screen_cannot(line1, NULL, !state->unattended);
        }
        /* both can take minutes on a slow disk: this one adds up what an interrupted copy has left */
        ui_draw_status("Looking at the free space of the partition...");
        known = room_beside_previous_system("/target", find_layout(), &free_mb, &need_mb);
        if (known && free_mb < need_mb && !state->unattended) {
            ui_draw_status("Looking at the folders of earlier systems...");
            count = list_previous_systems("/target", systems, count, sizeof(systems) / sizeof(systems[0]));
        }
        system("umount /target >/dev/null 2>&1");
        if (!known) return screen_cannot("Setup could not find out how much free space the partition has.", NULL, !state->unattended);
        if (free_mb >= need_mb) return STAGE_COPY;
        snprintf(line1, sizeof(line1), "The partition has %lu MB of free space. To keep the old system,", (unsigned long)free_mb);
        snprintf(line2, sizeof(line2), "Setup needs %lu MB. The old system has not been changed.", (unsigned long)need_mb);
        if (!count) return screen_cannot(line1, line2, !state->unattended);

        if (selection >= (int)count) selection = 0;
        for (size_t i = 0; i < count; ++i) {
            struct tm tm;
            if (!localtime_r(&systems[i].made, &tm) || !strftime(made[i], sizeof(made[i]), "%Y-%m-%d", &tm)) strcpy(made[i], "?");
        }
        ui_clear_screen();
        ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(4, 6, "%s", line1);
        mvprintw(5, 6, "%s", line2);
        mvprintw(7, 6, "Systems that an earlier Setup has put aside:");
        mvprintw(18, 6, "To delete the selected folder, press D.");
        mvprintw(19, 6, "To choose another partition or to format this one, press ENTER.");
        attroff(COLOR_PAIR(PAIR_NORMAL));
        ui_draw_status("D=Delete  ENTER=Continue  F3=Quit");
        while (ch != 'd' && ch != 'D') {
            for (int i = 0; i < (int)count; ++i) {
                attron(COLOR_PAIR(i == selection ? PAIR_HIGHLIGHT : PAIR_NORMAL) | (i == selection ? A_REVERSE : 0));
                mvprintw(9 + i, 8, " %-22s %8lu MB   %s ", systems[i].name, (unsigned long)systems[i].mb, made[i]);
                attroff(COLOR_PAIR(i == selection ? PAIR_HIGHLIGHT : PAIR_NORMAL) | (i == selection ? A_REVERSE : 0));
            }
            ch = ui_getch();
            if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
            if (ch == 10 || ch == 13 || ch == KEY_ENTER) return STAGE_PARTITION;
            if (ch == KEY_UP && selection > 0) --selection;
            if (ch == KEY_DOWN && selection + 1 < (int)count) ++selection;
        }
        if (!screen_delete_previous(&systems[selection], made[selection])) continue;
        ui_draw_status("Deleting the folder...");
        if (mount_target(state->target_part, "/target")) result = delete_previous_system("/target", &systems[selection]);
        system("umount /target >/dev/null 2>&1");
        if (result == DELETE_OTHER_FOLDER) {
            snprintf(line1, sizeof(line1), "The folder /%s is not the one that was listed.", systems[selection].name);
            return screen_cannot(line1, "Setup has deleted nothing.", true);
        }
        if (result != DELETE_DONE) {
            snprintf(line1, sizeof(line1), "Setup could not delete all files in the folder /%s.", systems[selection].name);
            return screen_cannot(line1, NULL, true);
        }
    }
}

SetupStage screen_format(SetupState *state)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    char drive_letter = state->target_letter ? state->target_letter : 'C';

    const char *fs_display = state->target_fstype[0] ? state->target_fstype : "New (Raw)";
    if (strcmp(fs_display, "Unformatted") == 0) fs_display = "New (Raw)";

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "Setup will install Debian GNU/Linux with WineExplorer on partition");
    attron(COLOR_PAIR(PAIR_HIGHLIGHT) | A_BOLD);
    mvprintw(base_y + 2, margin_x + 4, "%c: Partition%zu [%s]   %lu MB ( %lu MB free)",
             drive_letter, state->target_partno, fs_display,
             (unsigned long)state->target_size_mb, (unsigned long)state->target_size_mb);
    mvprintw(base_y + 3, margin_x + 4, "on %lu MB Disk %d at Id %d on bus 0 on %s [%s].",
             (unsigned long)state->target_disk_size_mb, state->target_disk_idx, state->target_disk_idx,
             state->target_disk_bus[0] ? state->target_disk_bus : "virtio",
             state->target_disk_is_gpt ? "GPT" : "MBR");
    attroff(COLOR_PAIR(PAIR_HIGHLIGHT) | A_BOLD);
    mvprintw(base_y + 5, margin_x, "The partition must now be formatted.");
    mvprintw(base_y + 7, margin_x, "Use the UP and DOWN ARROW keys to select the file system you want,");
    mvprintw(base_y + 8, margin_x, "and then press ENTER.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    static const char *const kept_text[] = {
        "The files in /home are kept. The old system is moved to the folder",
        "previous-system, and its programs have to be installed again.",
    };
    bool has_ext4 = (strcmp(state->target_fstype, "ext4") == 0);
    const char *options[3];
    int opt_count = 0;

    options[opt_count++] = "Format the partition using the ext4 file system (Quick)";
    options[opt_count++] = "Format the partition using the ext4 file system";
    if (has_ext4) {
        options[opt_count++] = "Leave the current file system intact";
    }

    int selection = 0;

    if (!state->unattended) {
        while (1) {
            for (int i = 0; i < opt_count; ++i) {
                if (i == selection) {
                    attron(COLOR_PAIR(PAIR_HIGHLIGHT) | A_REVERSE);
                    mvprintw(base_y + 9 + (i * 2), margin_x + 2, " %-60s ", options[i]);
                    attroff(COLOR_PAIR(PAIR_HIGHLIGHT) | A_REVERSE);
                } else {
                    attron(COLOR_PAIR(PAIR_NORMAL));
                    mvprintw(base_y + 9 + (i * 2), margin_x + 2, " %-60s ", options[i]);
                    attroff(COLOR_PAIR(PAIR_NORMAL));
                }
            }

            /* what the third choice does (OS-146) */
            attron(COLOR_PAIR(PAIR_NORMAL));
            for (size_t i = 0; i < sizeof(kept_text) / sizeof(kept_text[0]); ++i)
                mvprintw(base_y + 15 + (int)i, margin_x + 2, "%-64s", selection == 2 ? kept_text[i] : "");
            attroff(COLOR_PAIR(PAIR_NORMAL));

            ui_draw_status("ENTER=Continue  ESC=Cancel  F3=Quit");

            int ch = ui_getch();
            if (ch == KEY_UP) {
                if (selection > 0) selection--;
            } else if (ch == KEY_DOWN) {
                if (selection < opt_count - 1) selection++;
            } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
                if (selection == 2) {
                    SetupStage stage = screen_room_for_two_systems(state);
                    if (stage != STAGE_COPY) return stage;
                }
                state->format_choice = selection;
                break;
            } else if (ch == 27) {
                return STAGE_PARTITION;
            } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
                return STAGE_QUIT;
            }
        }
    }

    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y + 2, margin_x, "Please wait while Setup formats the partition.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("Formatting drive...");

    char probe_cmd[256];
    if (state->target_disk[0]) {
        snprintf(probe_cmd, sizeof(probe_cmd), "partprobe %s >/dev/null 2>&1 || blockdev --rereadpt %s >/dev/null 2>&1 || true", state->target_disk, state->target_disk);
        system(probe_cmd);
    }
    system("udevadm settle >/dev/null 2>&1 || sleep 1");

    for (int retry = 0; retry < 10; ++retry) {
        if (access(state->target_part, F_OK) == 0) break;
        usleep(500000);
        system("udevadm settle >/dev/null 2>&1 || true");
    }

    for (int p = 0; p <= 40; p += 10) {
        ui_draw_centered_progressbar(p, PAIR_PROGRESS);
        usleep(60000);
    }

    /* Format according to choice */
    if (state->format_choice == 0) {
        /* Quick ext4 */
        char fmt_root[256];
        snprintf(fmt_root, sizeof(fmt_root), "mkfs.ext4 -F -q %s >/dev/null 2>&1", state->target_part);
        if (system(fmt_root) != 0) {
            sleep(1);
            system(fmt_root);
        }
    } else if (state->format_choice == 1) {
        /* Full ext4 */
        char fmt_root[256];
        snprintf(fmt_root, sizeof(fmt_root), "mkfs.ext4 -F %s >/dev/null 2>&1", state->target_part);
        if (system(fmt_root) != 0) {
            sleep(1);
            system(fmt_root);
        }
    }
    /* choice == 2: Leave intact, do NOT format */

    /* The ESP and boot storage get FAT32 when Setup created them, or when they hold no FAT file system yet, on BIOS
     * and UEFI machines alike. An existing ESP with a file system (for example one Windows uses) is never
     * formatted. The BIOS boot partition stays raw: Vintner Boot writes its GRUB core image there. */
    if (state->wipe_bios_boot) wipe_signatures(state->bios_boot_part);
    format_fat_partition(state->efi_part, state->format_esp, "EFI");
    format_fat_partition(state->boot_storage_part, state->format_boot_storage, "BOOTSTORAGE");

    for (int p = 50; p <= 100; p += 10) {
        ui_draw_centered_progressbar(p, PAIR_PROGRESS);
        usleep(60000);
    }

    return STAGE_COPY;
}

static bool copy_file_in_process(const char *src, const char *dst)
{
    struct stat st;
    if (lstat(src, &st) < 0) return false;

    if (S_ISLNK(st.st_mode)) {
        char link_target[1024];
        ssize_t len = readlink(src, link_target, sizeof(link_target) - 1);
        if (len < 0) return false;
        link_target[len] = '\0';
        unlink(dst);
        if (symlink(link_target, dst) < 0) return false;
        lchown(dst, st.st_uid, st.st_gid);
        return true;
    }

    if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode) || S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) {
        unlink(dst);
        if (mknod(dst, st.st_mode, st.st_rdev) < 0) return false;
        chown(dst, st.st_uid, st.st_gid);
        return true;
    }

    int sfd = open(src, O_RDONLY);
    if (sfd < 0) return false;

    int dfd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, st.st_mode & 07777);
    if (dfd < 0) {
        close(sfd);
        return false;
    }

    bool ok = true;
    off_t total_written = 0;
    off_t file_size = st.st_size;

    while (total_written < file_size) {
        loff_t off_in = total_written;
        loff_t off_out = total_written;
        size_t chunk = (file_size - total_written > 1048576) ? 1048576 : (size_t)(file_size - total_written);
        ssize_t ret = copy_file_range(sfd, &off_in, dfd, &off_out, chunk, 0);
        if (ret > 0) {
            total_written += ret;
        } else {
            /* Fallback to read/write */
            if (lseek(sfd, total_written, SEEK_SET) < 0 || lseek(dfd, total_written, SEEK_SET) < 0) {
                ok = false;
                break;
            }
            char buf[65536];
            ssize_t r;
            while ((r = read(sfd, buf, sizeof(buf))) > 0) {
                ssize_t w = 0;
                while (w < r) {
                    ssize_t res = write(dfd, buf + w, r - w);
                    if (res < 0) { ok = false; break; }
                    w += res;
                }
                if (!ok) break;
            }
            if (r < 0) ok = false;
            break;
        }
    }

    fchown(dfd, st.st_uid, st.st_gid);
    fchmod(dfd, st.st_mode);
    /* a program's file capabilities, after the owner: a chown takes them away. Lost, the program would run without
     * them on the installed machine and nothing would say so. */
    {
        char caps[64];   /* struct vfs_ns_cap_data is 24 bytes */
        ssize_t len = fgetxattr(sfd, "security.capability", caps, sizeof(caps));

        if (len > 0 && fsetxattr(dfd, "security.capability", caps, len, 0)) ok = false;
    }

    struct timespec times[2];
    times[0] = st.st_atim;
    times[1] = st.st_mtim;
    futimens(dfd, times);

    close(sfd);
    close(dfd);
    return ok;
}

/* Mounts DEV at DIR, with a second try. A slow disk's partition may still be on its way. */
static bool mount_target(const char *dev, const char *dir)
{
    char cmd[256];

    wait_for_device(dev);
    snprintf(cmd, sizeof(cmd), "mount %s %s >/dev/null 2>&1", dev, dir);
    if (system(cmd) != 0) {
        sleep(1);
        system(cmd);
    }
    snprintf(cmd, sizeof(cmd), "mountpoint -q %s", dir);
    return system(cmd) == 0;
}

static SetupStage screen_mount_failed(const char *what, const char *dev)
{
    char line[256];

    snprintf(line, sizeof(line), "Setup was unable to mount the %s: %s", what, dev);
    return screen_cannot(line, NULL, false);
}

SetupStage screen_copy(SetupState *state)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y, margin_x, "Please wait while Setup copies files to the installation folder.");
    mvprintw(base_y + 1, margin_x, "This might take several minutes to complete.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    if (state->format_choice == 2) {
        SetupStage stage = screen_room_for_two_systems(state);
        if (stage != STAGE_COPY) return stage;
    }
    mkdir("/target", 0755);
    system("umount -R /target >/dev/null 2>&1");   /* of an earlier try: what is mounted in there would move along */
    if (!mount_target(state->target_part, "/target")) return screen_mount_failed("target partition", state->target_part);

    /* The EFI partition is mounted in the new system when that is at its place. Whether it can be is known before anything changes. */
    if (state->is_uefi && state->efi_part[0]) {
        mkdir(EFI_TRY, 0700);
        if (!mount_target(state->efi_part, EFI_TRY)) {
            system("umount /target >/dev/null 2>&1");
            return screen_mount_failed("EFI system partition", state->efi_part);
        }
        system("umount " EFI_TRY " >/dev/null 2>&1");
    }

    if (state->format_choice == 2) {
        SetupStage stage = STAGE_COPY;
        uint64_t free_mb = 0, need_mb = 0;

        /* again: the journal has been read now */
        if (!room_beside_previous_system("/target", find_layout(), &free_mb, &need_mb) || free_mb < need_mb)
            stage = screen_cannot("The partition has too little free space to keep the old system.",
                                  "The old system has not been changed.", !state->unattended);
        /* their room is counted as free. What cannot be removed goes along with the old system. */
        if (stage == STAGE_COPY) {
            remove_old_swapfile("/target");
            remove_new_system_part("/target");
        }
        if (stage == STAGE_COPY && !put_previous_system_aside("/target"))
            stage = screen_cannot("Setup was unable to move the old system to the folder previous-system.",
                                  "No file is lost. Setup goes on from here when it is started again.", false);
        if (stage != STAGE_COPY) {
            system("umount /target >/dev/null 2>&1");
            return stage;
        }
    }
    if (!start_new_system("/target")) {
        system("umount /target >/dev/null 2>&1");
        return screen_cannot("Setup was unable to write to the target partition.", NULL, false);
    }

    ui_draw_centered_progressbar(0, PAIR_PROGRESS);
    ui_draw_status("Reading installation layout...");

    /* Read layout.inf */
    const char *layout_path = find_layout();

    uint64_t total_bytes = 0;
    uint64_t copied_bytes = 0;

    /* Parse layout.inf file list */
    typedef struct {
        char rel_path[256];
        uint64_t size;
    } FileCopyItem;

    FileCopyItem *files = NULL;
    size_t file_count = 0;
    size_t file_cap = 0;

    if (layout_path) {
        FILE *lf = fopen(layout_path, "r");
        if (lf) {
            if (!copy_layout_directories(lf, "", COPY_TO)) {
                fclose(lf);
                ui_draw_status("Setup could not preserve installation directory ownership and permissions.");
                sleep(5);
                return STAGE_QUIT;
            }
            rewind(lf);
            char line[512];
            bool in_files = false;
            while (fgets(line, sizeof(line), lf)) {
                char *p = line;
                while (isspace((unsigned char)*p)) p++;
                if (*p == ';' || *p == '#' || *p == '\0') continue;
                if (*p == '[') {
                    char sec[64];
                    if (sscanf(p, "[%63[^]]", sec) == 1) {
                        in_files = (strcasecmp(sec, "SourceDisksFiles") == 0);
                    }
                    continue;
                }
                if (in_files) {
                    char path[256], val[256];
                    if (sscanf(p, "%255[^=]=%255[^\r\n]", path, val) == 2) {
                        char *pk = path;
                        while (*pk && isspace((unsigned char)*pk)) pk++;
                        char *pk_end = pk + strlen(pk) - 1;
                        while (pk_end > pk && isspace((unsigned char)*pk_end)) *pk_end-- = '\0';

                        uint64_t fsz = 0;
                        sscanf(val, "%*d,,%lu", &fsz);

                        if (file_count >= file_cap) {
                            file_cap = file_cap ? (file_cap * 2) : 16384;
                            files = realloc(files, file_cap * sizeof(FileCopyItem));
                        }
                        snprintf(files[file_count].rel_path, sizeof(files[file_count].rel_path), "%s", pk);
                        files[file_count].size = fsz;
                        total_bytes += fsz;
                        file_count++;
                    }
                }
            }
            fclose(lf);
        }
    }

    if (total_bytes == 0) total_bytes = 1024ULL * 1024ULL * 1024ULL; /* Fallback */

    struct timespec last_ui_time;
    clock_gettime(CLOCK_MONOTONIC, &last_ui_time);

    if (file_count > 0 && files) {
        for (size_t i = 0; i < file_count; ++i) {
            char src_path[512], dst_path[512];
            snprintf(src_path, sizeof(src_path), "/%s", files[i].rel_path);
            snprintf(dst_path, sizeof(dst_path), COPY_TO "/%s", files[i].rel_path);

            char *tmp_dname = strdup(dst_path);
            if (tmp_dname) {
                safe_mkdir_p(dirname(tmp_dname));
                free(tmp_dname);
            }

            /* In-process copy with retry prompt on error */
            while (!copy_file_in_process(src_path, dst_path)) {
                if (access(src_path, R_OK) != 0) {
                    /* Source does not exist, skip */
                    break;
                }
                /* Show XP copy error screen */
                ui_clear_screen();
                ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
                attron(COLOR_PAIR(PAIR_NORMAL));
                mvprintw(6, 6, "Setup cannot copy the file: %s", files[i].rel_path);
                mvprintw(9, 8, "- To retry, press ENTER.");
                mvprintw(11, 8, "- To skip this file, press ESC.");
                mvprintw(13, 8, "- To quit Setup, press F3.");
                attroff(COLOR_PAIR(PAIR_NORMAL));
                ui_draw_status("ENTER=Retry  ESC=Skip  F3=Quit");

                int ch = ui_getch();
                if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
                    continue; /* retry */
                } else if (ch == 27) {
                    break; /* skip */
                } else if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') {
                    free(files);
                    return STAGE_QUIT;
                }
            }

            copied_bytes += files[i].size;

            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed_ms = (now.tv_sec - last_ui_time.tv_sec) * 1000 +
                              (now.tv_nsec - last_ui_time.tv_nsec) / 1000000;

            if (elapsed_ms >= 250 || i == file_count - 1) {
                last_ui_time = now;
                int pct = (int)((copied_bytes * 100ULL) / total_bytes);
                if (pct > 100) pct = 100;
                ui_draw_centered_progressbar(pct, PAIR_PROGRESS);
                char status_msg[128];
                snprintf(status_msg, sizeof(status_msg), "Copying: %s", basename(files[i].rel_path));
                ui_draw_status(status_msg);
            }
        }
        free(files);

        /* Recreate symlinks from [Links] */
        if (layout_path) {
            FILE *lf = fopen(layout_path, "r");
            if (lf) {
                char line[512];
                bool in_links = false;
                while (fgets(line, sizeof(line), lf)) {
                    char *p = line;
                    while (isspace((unsigned char)*p)) p++;
                    if (*p == ';' || *p == '#' || *p == '\0') continue;
                    if (*p == '[') {
                        char sec[64];
                        if (sscanf(p, "[%63[^]]", sec) == 1) {
                            in_links = (strcasecmp(sec, "Links") == 0);
                        }
                        continue;
                    }
                    if (in_links) {
                        char path[256], target[256];
                        if (sscanf(p, "%255[^=]=%255[^\r\n]", path, target) == 2) {
                            char *pk = path;
                            while (*pk && isspace((unsigned char)*pk)) pk++;
                            char *pk_end = pk + strlen(pk) - 1;
                            while (pk_end > pk && isspace((unsigned char)*pk_end)) *pk_end-- = '\0';

                            char *pt = target;
                            while (*pt && isspace((unsigned char)*pt)) pt++;
                            char *pt_end = pt + strlen(pt) - 1;
                            while (pt_end > pt && isspace((unsigned char)*pt_end)) *pt_end-- = '\0';
                            if (*pt == '"' && *pt_end == '"' && pt_end > pt) {
                                *pt_end = '\0';
                                pt++;
                            }

                            char dst_link[512];
                            snprintf(dst_link, sizeof(dst_link), COPY_TO "/%s", pk);
                            char *tmp_dname = strdup(dst_link);
                            if (tmp_dname) {
                                safe_mkdir_p(dirname(tmp_dname));
                                free(tmp_dname);
                            }
                            unlink(dst_link);
                            symlink(pt, dst_link);
                        }
                    }
                }
                fclose(lf);
            }
        }
    } else {
        /* Fallback if layout.inf was not found */
        const char *dirs[] = {"bin", "boot", "etc", "lib", "lib64", "opt", "root", "sbin", "usr", "var", NULL};
        for (int i = 0; dirs[i]; ++i) {
            char status_msg[128];
            snprintf(status_msg, sizeof(status_msg), "Copying: /%s/...", dirs[i]);
            ui_draw_status(status_msg);
            int pct = (i * 100) / 10;
            ui_draw_centered_progressbar(pct, PAIR_PROGRESS);
            char cp_cmd[256];
            snprintf(cp_cmd, sizeof(cp_cmd), "cp -a /%s " COPY_TO "/ 2>/dev/null || true", dirs[i]);
            system(cp_cmd);
        }
    }

    ui_draw_centered_progressbar(100, PAIR_PROGRESS);
    ui_draw_status("Copying files... (100%)");
    usleep(250000);

    if (!publish_new_system("/target")) {
        system("umount /target >/dev/null 2>&1");
        return screen_cannot("Setup was unable to put the new files in their place.",
                             "The files in /home are kept. Start Setup again to repeat the copy.", false);
    }
    if (state->is_uefi && state->efi_part[0]) {
        safe_mkdir_p("/target/boot/efi");
        /* Without it the start files would go into a folder of the system partition, and the computer would not start. */
        if (!mount_target(state->efi_part, "/target/boot/efi")) {
            system("umount /target >/dev/null 2>&1");
            return screen_mount_failed("EFI system partition", state->efi_part);
        }
    }

    return STAGE_INIT;
}

SetupStage screen_init(SetupState *state)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(8, 6, "Please wait while Setup initializes your Debian GNU/Linux with");
    mvprintw(9, 6, "WineExplorer configuration.");
    attroff(COLOR_PAIR(PAIR_NORMAL));

    ui_draw_status("Saving configuration...");
    setup_log_continue_in(SETUP_LOG_TARGET);

    /* Essential dirs */
    mkdir("/target/proc", 0755);
    mkdir("/target/sys", 0755);
    mkdir("/target/dev", 0755);
    mkdir("/target/run", 0755);
    mkdir("/target/tmp", 01777);
    mkdir("/target/home", 0755);

    /* 1. Calculate and create swapfile: 1.5x RAM capped at 8 GB, only shrinking it to keep 8960 MB free on
     * /target (each WoW64 Wine prefix takes about 1.7 GB: the template, the first users and LightDM). */
    uint64_t ram_kb = 2097152; /* default 2GB */
    FILE *mf = fopen("/proc/meminfo", "r");
    if (mf) {
        char line[256];
        while (fgets(line, sizeof(line), mf)) {
            if (sscanf(line, "MemTotal: %lu kB", &ram_kb) == 1) break;
        }
        fclose(mf);
    }
    uint64_t ram_mb = ram_kb / 1024;
    uint64_t swap_mb = (ram_mb * 3) / 2;
    if (swap_mb > 8192) swap_mb = 8192;

    struct statvfs sv;
    if (statvfs("/target", &sv) == 0) {
        uint64_t free_mb = (sv.f_bavail * sv.f_frsize) / (1024 * 1024);
        const uint64_t min_free_mb = 8960;
        if (free_mb <= min_free_mb) {
            swap_mb = 0;
        } else if (swap_mb > free_mb - min_free_mb) {
            swap_mb = free_mb - min_free_mb;
        }
    }

    if (swap_mb > 0) {
        char swap_cmd[256];
        snprintf(swap_cmd, sizeof(swap_cmd),
                 "fallocate -l %luM /target/swapfile 2>/dev/null || dd if=/dev/zero of=/target/swapfile bs=1M count=%lu 2>/dev/null",
                 (unsigned long)swap_mb, (unsigned long)swap_mb);
        system(swap_cmd);
        system("chmod 600 /target/swapfile && mkswap /target/swapfile >/dev/null 2>&1 || true");
    }

    /* 2. Generate /target/etc/fstab */
    char root_uuid[128] = "";
    blkid_probe pr = blkid_new_probe_from_filename(state->target_part);
    if (pr) {
        blkid_do_probe(pr);
        const char *val = NULL;
        if (blkid_probe_lookup_value(pr, "UUID", &val, NULL) == 0 && val) {
            snprintf(root_uuid, sizeof(root_uuid), "%s", val);
        }
        blkid_free_probe(pr);
    }

    FILE *fstab = fopen("/target/etc/fstab", "w");
    if (fstab) {
        fprintf(fstab, "# /etc/fstab: static file system information.\n");
        if (root_uuid[0]) {
            fprintf(fstab, "UUID=%s  /  ext4  errors=remount-ro  0  1\n", root_uuid);
        } else {
            fprintf(fstab, "%s  /  ext4  errors=remount-ro  0  1\n", state->target_part);
        }

        if (state->is_uefi && state->efi_part[0]) {
            char efi_uuid[128] = "";
            blkid_probe epr = blkid_new_probe_from_filename(state->efi_part);
            if (epr) {
                blkid_do_probe(epr);
                const char *val = NULL;
                if (blkid_probe_lookup_value(epr, "UUID", &val, NULL) == 0 && val) {
                    snprintf(efi_uuid, sizeof(efi_uuid), "%s", val);
                }
                blkid_free_probe(epr);
            }
            if (efi_uuid[0]) {
                fprintf(fstab, "UUID=%s  /boot/efi  vfat  umask=0077  0  1\n", efi_uuid);
            } else {
                fprintf(fstab, "%s  /boot/efi  vfat  umask=0077  0  1\n", state->efi_part);
            }
        }

        if (swap_mb > 0) {
            fprintf(fstab, "/swapfile  none  swap  sw  0  0\n");
        }
        fprintf(fstab, "tmpfs  /tmp  tmpfs  defaults,nosuid,nodev  0  0\n");
        fclose(fstab);
    }

    /* 3. Purge live artifacts from target */
    system("rm -f /target/etc/sudoers.d/live /target/etc/sudoers.d/wineuser /target/etc/sudoers.d/wexsetup");
    system("rm -rf /target/etc/live /target/var/lib/AccountsService/users/wineuser");
    /* (on a partition that was not formatted these are somebody's; the layout has neither) */
    if (state->format_choice != 2) system("rm -rf /target/setup /target/home/wineuser");
    system("rm -f /target/usr/lib/systemd/system/wex-textsetup.service /target/etc/systemd/system/multi-user.target.wants/wex-textsetup.service");

    /* Remove the live desktop's automatic logon before installed setup. */
    /* live-config also edits the main file, which takes precedence over conf.d. */
    FILE *fmainlogin = fopen("/target/etc/lightdm/lightdm.conf", "w");
    if (fmainlogin) {
        fprintf(fmainlogin, "[Seat:*]\n");
        fclose(fmainlogin);
    }
    FILE *flogin = fopen("/target/etc/lightdm/lightdm.conf.d/60-wineexplorer-autologin.conf", "w");
    if (flogin) {
        fprintf(flogin, "[Seat:*]\nautologin-user=\n");
        fclose(flogin);
    }

    /* 4. Setup state and answer file */
    safe_mkdir_p("/target/etc/wineexplorer/setup");
    system("chmod 750 /target/etc/wineexplorer /target/etc/wineexplorer/setup");
    FILE *f_stage = fopen("/target/etc/wineexplorer/setup/stage", "w");
    if (f_stage) {
        fprintf(f_stage, "gui\n");
        fclose(f_stage);
    }

    if (state->unattended && state->unattend_path[0]) {
        char cp_unattend[512];
        snprintf(cp_unattend, sizeof(cp_unattend),
                 "cp -f '%s' /target/etc/wineexplorer/setup/unattend.sif 2>/dev/null || true",
                 state->unattend_path);
        system(cp_unattend);
        system("chmod 640 /target/etc/wineexplorer/setup/unattend.sif 2>/dev/null || true");
    }

    /* 5. Set up machine-id */
    system("systemd-machine-id-setup --root=/target >/dev/null 2>&1 || true");
    system("mkdir -p /target/var/lib/dbus 2>/dev/null || true");
    system("ln -sf /etc/machine-id /target/var/lib/dbus/machine-id 2>/dev/null || true");

    /* 6. Ensure root UsrMerge symlinks exist on target */
    unlink("/target/bin"); symlink("usr/bin", "/target/bin");
    unlink("/target/sbin"); symlink("usr/sbin", "/target/sbin");
    unlink("/target/lib"); symlink("usr/lib", "/target/lib");
    unlink("/target/lib64"); symlink("usr/lib64", "/target/lib64");

    /* Chroot mounts for the live package purge and the start-up files */
    system("mount --bind /dev /target/dev 2>/dev/null || true");
    system("mount --bind /dev/pts /target/dev/pts 2>/dev/null || true");
    system("mount --bind /proc /target/proc 2>/dev/null || true");
    system("mount --bind /sys /target/sys 2>/dev/null || true");
    system("mount --bind /run /target/run 2>/dev/null || true");

    /* Purge live packages and live user in chroot */
    ui_draw_status("Setup is removing the files that only the installation needs...");
    system("chroot /target /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/sbin/userdel -f wineuser 2>/dev/null || true");
    system("chroot /target /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/sbin/groupdel wineuser 2>/dev/null || true");
    setup_run("Removing the live system's packages",
              "chroot /target /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C DEBIAN_FRONTEND=noninteractive "
              "dpkg --purge live-boot live-config live-config-systemd live-tools live-boot-doc live-config-doc live-boot-initramfs-tools");

    /* The install tests (scripts/vmtest.py) mark their QEMU machines with an fw_cfg entry; only then does the
     * installed system get a serial login, which they use to run programs.  Real machines never have it. */
    int has_serial_console = 0;
    system("modprobe qemu_fw_cfg 2>/dev/null");
    if (access("/sys/firmware/qemu_fw_cfg/by_name/opt/org.wineexplorer/serial-login/raw", R_OK) == 0)
        has_serial_console = 1;

    if (!state->target_disk[0]) {
        if (state->target_part[0]) {
            snprintf(state->target_disk, sizeof(state->target_disk), "%s", state->target_part);
            char *p = state->target_disk + strlen(state->target_disk) - 1;
            while (p > state->target_disk && isdigit((unsigned char)*p)) *p-- = '\0';
            if (p > state->target_disk && *p == 'p' && isdigit((unsigned char)*(p - 1))) *p = '\0';
        } else {
            snprintf(state->target_disk, sizeof(state->target_disk), "/dev/sda");
        }
    }

    /* 7. Start-up files: Vintner Boot (docs/VINTNER_BOOT.md section 4.2) */
    ui_draw_status("Setup is installing the start-up files...");
    setup_log("Installing the start-up files (vintner-install.log)");
    if (!install_vintner(state)) {
        setup_log("The start-up files could not be installed");
        system("umount /target/run /target/sys /target/proc /target/dev/pts /target/dev 2>/dev/null || true");
        sync();   /* the page names the log, and many will turn the computer off there */
        return screen_start_files_failed(state);
    }
    system("chroot /target /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /bin/systemctl mask plymouth-quit-wait.service 2>/dev/null || true");
    if (has_serial_console) {
        system("chroot /target /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /bin/systemctl enable serial-getty@ttyS0.service 2>/dev/null || true");
    }

    system("umount /target/run /target/sys /target/proc /target/dev/pts /target/dev 2>/dev/null || true");

    if (wex_uefi_start_missing("/target/var/log/vintner-install.log")) {
        setup_log("Text phase: %s; the reason is in vintner-install.log",
                  state->is_uefi ? "the firmware has no entry for the installed system" : "the installed system starts in BIOS mode only");
        if (!state->unattended) screen_uefi_start_missing(state);
    }
    ui_draw_status("Saving configuration...");
    finish_copy("/target");

    sleep(1);
    return STAGE_REBOOT;
}

static char active_mok_pw_file[64];
static bool mok_cleanup_registered = false;

static void cleanup_mok_pw_file(void)
{
    if (active_mok_pw_file[0]) {
        unlink(active_mok_pw_file);
        active_mok_pw_file[0] = '\0';
    }
}

static void append_vintner_log(const char *msg)
{
    safe_mkdir_p("/target/var/log");
    FILE *f = fopen("/target/var/log/vintner-install.log", "a");
    if (f) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
}

/* Waits for the start-up step and shows what it says it is doing: a line for each part, through the pipe. */
static bool wait_for_step(pid_t pid, int from)
{
    char line[80];
    size_t len = 0;
    int status = 0;

    for (;;) {
        struct pollfd ready = { .fd = from, .events = POLLIN };   /* -1 after the end: poll only waits */

        if (poll(&ready, 1, 200) > 0) {
            char buffer[256];
            ssize_t n = read(from, buffer, sizeof(buffer));

            if (n == 0 || (n < 0 && errno != EINTR)) from = -1;
            for (ssize_t i = 0; i < n; ++i) {
                if (buffer[i] == '\n') {
                    line[len] = '\0';
                    if (len) ui_draw_status(line);
                    len = 0;
                } else if (isprint((unsigned char)buffer[i]) && len + 1 < sizeof(line)) {
                    line[len++] = buffer[i];
                }
            }
        }
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (r < 0 && errno != EINTR) return false;
    }
}

/* Vintner Boot (install-vintner.sh). True when the disk now starts through it. */
static bool install_vintner(SetupState *state)
{
    if (access(VINTNER_STEP, X_OK) != 0) {
        append_vintner_log("install-vintner.sh is missing or not executable");
        return false;
    }
    if (!state->boot_storage_part[0]) {
        append_vintner_log("boot storage partition is missing");
        return false;
    }

    if (state->is_uefi && state->efi_part[0] && wex_secureboot_unknown()) {
        append_vintner_log("Secure Boot: its state cannot be read; installed as if it were off (if the computer does not start, turn it off)");
    }

    char pw_path[64] = "";
    if (state->secure_boot && state->efi_part[0]) {
        if (!mok_cleanup_registered) {
            atexit(cleanup_mok_pw_file);
            mok_cleanup_registered = true;
        }
        if (!state->mok_password[0] &&
            !wex_mok_password_generate(state->mok_password, sizeof(state->mok_password))) {
            append_vintner_log("failed to generate MOK password from /dev/urandom");
            return false;
        }
        if (!wex_mok_password_create_temp("/run", pw_path, sizeof(pw_path), state->mok_password)) {
            append_vintner_log("failed to create temporary MOK password file on /run");
            return false;
        }
        snprintf(active_mok_pw_file, sizeof(active_mok_pw_file), "%s", pw_path);
    }

    char *argv[] = {
        (char *)VINTNER_STEP,
        (char *)"/target",
        state->target_disk,
        state->target_part,
        state->boot_storage_part,
        state->efi_part,
        state->bios_boot_part,
        pw_path[0] ? pw_path : NULL,
        NULL
    };

    int said[2];
    if (pipe2(said, O_CLOEXEC) != 0) said[0] = said[1] = -1;   /* then the status line stays as it is */
    pid_t pid = fork();
    if (pid < 0) {
        if (said[0] >= 0) { close(said[0]); close(said[1]); }
        cleanup_mok_pw_file();
        append_vintner_log("failed to start install-vintner.sh");
        return false;
    }
    if (pid == 0) {
        int nothing = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (nothing >= 0) dup2(nothing, STDIN_FILENO);
        if (said[1] == 3) fcntl(3, F_SETFD, 0);
        else if (said[1] >= 0) dup2(said[1], 3);
        if (said[1] >= 0) setenv("WEX_SETUP_STATUS_FD", "3", 1);
        execv(VINTNER_STEP, argv);
        _exit(127);
    }

    if (said[1] >= 0) close(said[1]);
    bool done = wait_for_step(pid, said[0]);
    if (said[0] >= 0) close(said[0]);
    cleanup_mok_pw_file();
    return done;
}

/* The start-up files could not be installed (decision D5 in docs/VINTNER_BOOT.md): no fallback to another loader;
 * running Setup again starts over. */
static SetupStage screen_start_files_failed(SetupState *state)
{
    char last[5][WEX_LOG_LINE];
    int cols = (COLS > 0) ? COLS : VGA_COLS;
    size_t lines = wex_last_meaningful_lines("/target/var/log/vintner-install.log", last, 5, (cols > 16) ? (size_t)(cols - 12) : 40);

    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(6, 6, "Setup could not install the start-up files on %s.", state->target_disk);
    mvprintw(8, 6, "Your computer cannot start from this disk. The details are in");
    mvprintw(9, 6, "/var/log/vintner-install.log on the partition Setup installed to.");
    int y = 11;
    if (lines) {
        mvprintw(y++, 6, "Last log messages:");
        attron(COLOR_PAIR(PAIR_HIGHLIGHT));
        for (size_t i = 0; i < lines; ++i) mvprintw(y++, 6, "%s", last[i]);
        attron(COLOR_PAIR(PAIR_NORMAL));   /* attroff would leave pair 0 */
        ++y;
    }
    mvprintw(y, 6, "Setup cannot continue. Press F3 to quit.");
    if (state->secure_boot) {
        /* the request to confirm the key may already be written: MokManager then asks for a password that nobody has seen */
        mvprintw(y + 2, 6, "If a blue screen (MokManager) appears when the computer starts again,");
        mvprintw(y + 3, 6, "choose \"Continue boot\".");
    }
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("F3=Quit");
    while (1) {
        int ch = ui_getch();
        if (ch == KEY_F(3) || ch == 'q' || ch == 'Q') return STAGE_QUIT;
    }
}

/* The installation is complete, but the firmware does not start it in UEFI mode. Setup's own start decides what to say: a
 * computer that started it through UEFI may have no BIOS mode at all. An unattended Setup does not ask. */
static void screen_uefi_start_missing(const SetupState *state)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    if (!state->is_uefi) {
        mvprintw(base_y, margin_x, "WineExplorer is installed, but this computer starts it in BIOS mode only.");
        mvprintw(base_y + 2, margin_x, "The disk also has the start file of another system for UEFI mode, and Setup");
        mvprintw(base_y + 3, margin_x, "left it alone. If WineExplorer does not start, choose BIOS mode (often called");
        mvprintw(base_y + 4, margin_x, "\"Legacy\" or \"CSM\") in the computer's firmware settings.");
    } else {
        mvprintw(base_y, margin_x, "WineExplorer is installed, but this computer does not start it yet.");
        mvprintw(base_y + 2, margin_x, "The disk also has the start file of another system, and Setup left it alone.");
        mvprintw(base_y + 3, margin_x, "Setup could not add an entry for WineExplorer to the firmware. Add one in the");
        mvprintw(base_y + 4, margin_x, "computer's firmware settings, for this file on the EFI partition:");
        attron(COLOR_PAIR(PAIR_HIGHLIGHT));
        mvprintw(base_y + 6, margin_x + 4, "%s", state->secure_boot ? "\\EFI\\vintner\\shimx64.efi" : "\\EFI\\vintner\\systemd-bootx64.efi");
        attron(COLOR_PAIR(PAIR_NORMAL));
    }
    mvprintw(base_y + 9, margin_x, "To continue, press ENTER.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("ENTER=Continue");

    while (1) {
        int ch = ui_getch();
        if (ch == 10 || ch == 13 || ch == KEY_ENTER) return;
    }
}

/* MokManager asks for the key once: it deletes the request before it shows its menu. The way back, as walked through in a
 * virtual machine. A partition that Setup made is called EFI, the other one BOOTSTORAGE (format_fat_partition's callers). */
static void screen_mok_missed(void)
{
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");
    int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 4;
    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    attron(COLOR_PAIR(PAIR_NORMAL));
    mvprintw(base_y + 0, margin_x, "If you missed the blue screen, the computer stops with the message");
    mvprintw(base_y + 1, margin_x, "\"Verification failed: Security Violation\". Write this down:");
    mvprintw(base_y + 3, margin_x + 2, "1. Press ENTER, and then any key within 10 seconds.");
    mvprintw(base_y + 4, margin_x + 2, "2. Choose \"Enroll key from disk\".");
    mvprintw(base_y + 5, margin_x + 2, "3. Choose the disk EFI, not BOOTSTORAGE. (Without such names, the right");
    mvprintw(base_y + 6, margin_x + 5, "one is where step 4 finds the file. ESC goes back.)");
    mvprintw(base_y + 7, margin_x + 2, "4. Choose EFI/, then vintner/, then machine-cert.cer.");
    mvprintw(base_y + 8, margin_x + 2, "5. Choose Continue, Yes and Reboot. There is no password this time.");
    mvprintw(base_y + 10, margin_x, "If the message comes again, no key was pressed in time: begin again.");
    mvprintw(base_y + 12, margin_x, "Or turn Secure Boot off in your firmware settings; WineExplorer starts");
    mvprintw(base_y + 13, margin_x, "without the key then. Nothing has been lost either way.");
    mvprintw(base_y + 15, margin_x, "To return to the password, press ESC.");
    attroff(COLOR_PAIR(PAIR_NORMAL));
    ui_draw_status("ESC=Return");

    while (1) {
        int ch = ui_getch();
        if (ch == 27 || ch == 10 || ch == 13 || ch == KEY_ENTER) return;
    }
}

SetupStage screen_reboot(SetupState *state)
{
show_password:
    ui_clear_screen();
    ui_draw_header("Debian GNU/Linux with WineExplorer Setup");

    int margin_x = (COLS > 80) ? (COLS - 80) / 4 + 6 : 6;

    if (state->secure_boot && !state->mok_password_from_unattend && state->mok_password[0]) {
        char spaced[WEX_MOK_PASSWORD_LEN * 3 + 1];
        size_t o = 0;
        for (size_t i = 0; state->mok_password[i] != '\0' && o + 3 < sizeof(spaced); ++i) {
            if (i > 0) {
                spaced[o++] = ' ';
                spaced[o++] = ' ';
            }
            spaced[o++] = state->mok_password[i];
        }
        spaced[o] = '\0';

        int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 4;
        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(base_y, margin_x, "This portion of Setup has completed successfully.");
        mvprintw(base_y + 2, margin_x, "At the first restart, a blue screen (MokManager) will ask you to");
        mvprintw(base_y + 3, margin_x, "confirm the signing key for WineExplorer. Write down this password:");

        attron(COLOR_PAIR(PAIR_HIGHLIGHT) | A_BOLD);
        mvprintw(base_y + 5, margin_x + 8, "[  %s  ]", spaced);
        attroff(A_BOLD);
        attron(COLOR_PAIR(PAIR_NORMAL));   /* attroff of a pair would leave pair 0, not the page's colour */
        mvprintw(base_y + 6, margin_x + 8, "(%d characters, lowercase, no spaces; US keyboard layout)", WEX_MOK_PASSWORD_LEN);

        mvprintw(base_y + 8, margin_x, "Follow these steps on the blue screen:");
        mvprintw(base_y + 9, margin_x + 2, "1. Enroll MOK");
        mvprintw(base_y + 10, margin_x + 2, "2. Continue");
        mvprintw(base_y + 11, margin_x + 2, "3. Yes");
        mvprintw(base_y + 12, margin_x + 2, "4. Type the password above and press ENTER");
        mvprintw(base_y + 13, margin_x + 2, "5. Reboot");

        mvprintw(base_y + 15, margin_x, "The blue screen asks only once: do not turn the computer off there, and");
        mvprintw(base_y + 16, margin_x, "do not choose \"Continue boot\". If you miss it, turn Secure Boot off in");
        mvprintw(base_y + 17, margin_x, "your firmware settings, or press F1 now for a way that leaves it on.");
        mvprintw(base_y + 19, margin_x, "Remove any CD and press ENTER to restart your computer.");
        attroff(COLOR_PAIR(PAIR_NORMAL));
        ui_draw_status("ENTER=Restart Computer  F1=If you miss the blue screen");

        while (1) {
            int ch = ui_getch();
            if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
                break;
            } else if (ch == KEY_F(1)) {
                wex_secure_zero(spaced, sizeof(spaced));
                screen_mok_missed();
                goto show_password;
            }
        }
        wex_secure_zero(spaced, sizeof(spaced));
        wex_secure_zero(state->mok_password, sizeof(state->mok_password));
    } else {
        int base_y = (LINES > 25) ? (LINES - 25) / 3 + 3 : 5;
        attron(COLOR_PAIR(PAIR_NORMAL));
        mvprintw(base_y, margin_x, "This portion of Setup has completed successfully.");
        mvprintw(base_y + 2, margin_x, "If there is a CD in the drive, remove it.");
        mvprintw(base_y + 4, margin_x, "To restart your computer, press ENTER.");
        mvprintw(base_y + 5, margin_x, "Your computer will restart in 15 seconds.");
        attroff(COLOR_PAIR(PAIR_NORMAL));

        /* Red countdown bar */
        nodelay(stdscr, TRUE);
        for (int sec = 15; sec >= 0; --sec) {
            int pct = ((15 - sec) * 100) / 15;
            ui_draw_centered_progressbar(pct, PAIR_REBOOT);

            char msg[128];
            snprintf(msg, sizeof(msg), "ENTER=Restart Computer   Rebooting in %d seconds...", sec);
            ui_draw_status(msg);

            for (int ms = 0; ms < 10; ++ms) {
                int ch = getch();
                if (ch == 10 || ch == KEY_ENTER) {
                    sec = 0;
                    break;
                }
                usleep(100000);
            }
        }
        nodelay(stdscr, FALSE);
        wex_secure_zero(state->mok_password, sizeof(state->mok_password));
    }

    setup_log_continue_in(NULL);   /* the open log would keep the partition busy */
    sync();
    system("umount -R /target 2>/dev/null || true");
    system("eject /dev/cdrom 2>/dev/null || true");
    system("reboot || systemctl reboot || true");

    return STAGE_QUIT;
}
