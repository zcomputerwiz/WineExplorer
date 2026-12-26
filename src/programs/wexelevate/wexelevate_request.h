/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Elevation Broker Request Structure definition.
 * Shared between main.c and the standard-user units (broker_internal.h).
 */
#ifndef WEXELEVATE_REQUEST_H
#define WEXELEVATE_REQUEST_H

#ifdef _WIN32
#include <windows.h>
#include "wexelevate.h"
#else
#include <stdint.h>
#ifndef WINAPI
#define WINAPI
#endif
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
typedef int BOOL;
typedef uint32_t DWORD;
typedef uint64_t ULONGLONG;
typedef uint64_t UINT64;
typedef uint8_t  BYTE;
typedef uint16_t WCHAR;
typedef void *HANDLE;

typedef union _LARGE_INTEGER {
    struct {
        uint32_t LowPart;
        int32_t  HighPart;
    };
    int64_t QuadPart;
} LARGE_INTEGER;

typedef struct _LUID {
    uint32_t LowPart;
    int32_t  HighPart;
} LUID;

typedef struct _TOKEN_STATISTICS {
    LUID TokenId;
    LUID AuthenticationId;
    int64_t ExpirationTime;
    uint32_t TokenType;
    uint32_t ImpersonationLevel;
    uint32_t DynamicCharged;
    uint32_t DynamicAvailable;
    uint32_t GroupCount;
    uint32_t PrivilegeCount;
    LUID ModifiedId;
} TOKEN_STATISTICS;

typedef struct _BY_HANDLE_FILE_INFORMATION {
    uint32_t dwFileAttributes;
    uint64_t ftCreationTime;
    uint64_t ftLastAccessTime;
    uint64_t ftLastWriteTime;
    uint32_t dwVolumeSerialNumber;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
    uint32_t nNumberOfLinks;
    uint32_t nFileIndexHigh;
    uint32_t nFileIndexLow;
} BY_HANDLE_FILE_INFORMATION;
#endif

#ifndef SECURITY_MAX_SID_SIZE
#define SECURITY_MAX_SID_SIZE 68
#endif

/* the programs that install a package file, which the broker freezes and the consent window describes */
enum installer { INSTALLER_NONE, INSTALLER_MSIEXEC, INSTALLER_WEXAPPX };

struct request
{
    ULONGLONG id;
    HANDLE pipe;
    DWORD caller_pid;
    HANDLE caller;        /* process handle of the caller */
    HANDLE caller_token;  /* its primary token */
    TOKEN_STATISTICS caller_stats; /* frozen H2/S3 security version and caller logon */
    LARGE_INTEGER caller_start;
    DWORD caller_session, caller_sid_len;
    BYTE caller_sid[SECURITY_MAX_SID_SIZE];
    DWORD flags, show;
    WCHAR *image, *cmdline, *cwd, *env;
    DWORD env_len;
    HANDLE image_file;    /* held open with FILE_SHARE_READ from the freeze to the launch */
    UINT64 lease;         /* read lease on the image (0: none needed), see lease_* below */
    HANDLE lease_event;   /* set when the lease broke */
    BY_HANDLE_FILE_INFORMATION info;
    BYTE hash[32];
    WCHAR *doc;           /* the package of an installer's request, frozen like the image (NULL: none) */
    HANDLE doc_file;      /* NULL when there is none */
    UINT64 doc_lease;
    HANDLE doc_event;
    BY_HANDLE_FILE_INFORMATION doc_info;
    BYTE doc_hash[32];
    enum installer installer;   /* the image is one of these, by name or by its bytes (B63); set at the freeze */
    int live;            /* in the table: the id can be used once */
    DWORD admitted_pid;   /* R12 per-caller admission, client PID of the pipe at accept */
#ifdef WEXELEVATE_E1S18
    /* WO-16: absolute deadline (CLOCK_MONOTONIC ns), set once at admission. Lab-only like the
     * rest of this block, so the shipping broker's request layout stays unchanged. */
    ULONGLONG deadline;
    BOOL is_standard_user;
    HANDLE s10_context;
    HANDLE issued_token;
    BYTE alice_sid[SECURITY_MAX_SID_SIZE];
    DWORD alice_sid_len;
    char account_name[64];
    BYTE account_key[16];
    ULONGLONG map_generation;
    ULONGLONG storage_generation;
#endif
};

#endif /* WEXELEVATE_REQUEST_H */
