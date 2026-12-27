/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The link between session 0's wineserver and the accounts helper wex-accountsd (docs/LOCAL_USERS_DESIGN.md,
 * "Draft 3: the helper wex-accountsd and its link"): one SEQPACKET connection, one request datagram, one reply
 * datagram. Shared by the helper, the server's side of the link and the tests.
 *
 * A request: struct wexa_request, then body_len bytes. A reply: struct wexa_reply, then body_len bytes. A body is a
 * sequence of fields: a string is a u16 length (at most WEXA_MAX_STR) and that many bytes of UTF-8 without a NUL; a
 * number is a u32. All integers are little-endian as laid out here (the machine is one host).
 *
 * Operations and their body (request -> reply):
 *   WEXA_LIST_USERS     ([u32 start])                    -> u32 total, u32 first, u32 count, count x record
 *   WEXA_GET_USER       (name)                           -> record
 *   WEXA_ADMIN_MEMBERS  ([u32 start])                    -> u32 total, u32 first, u32 count, count x name
 *                       from the group file, so it can still name an account that is being deleted
 * The two lists come in pages: a page holds what fits in one frame (it stops before a record that does not), `first` is
 * the start index asked for (0 when there is none), `total` the number of entries; ask again with start = first + count
 * until that reaches total. A page may hold fewer than the frame could, never a partial record.
 *   WEXA_CREATE_USER    (name, full name, u32 type, hash[, u32 locked]) -> record
 *                       hash: a crypt(3) $6$ hash, or the empty string for a blank password (docs/BLANK_PASSWORDS.md);
 *                       locked: 1 makes the account disabled in the same operation (absent: enabled)
 *   WEXA_DELETE_USER    (name[, u32 remove_files])     -> ()
 *                       remove_files: 1 deletes the home folder too (absent: keep files). With remove_files=1, the
 *                       helper sends DeleteUser asynchronously and waits about 8 s; if it has not answered yet, it
 *                       replies WEXA_DELETE_PENDING and keeps serving requests while awaiting the reply, logging any
 *                       error and starting the account map sync when it completes. A second delete of the same account
 *                       while it is pending returns WEXA_BUSY.
 *   WEXA_RENAME_USER    (name, new name)                 -> ()
 *                       the account keeps its SID: the helper leaves wex-accounts a note first (tools/wex-accounts/rename_note.h)
 *   WEXA_SET_FULLNAME   (name, full name)                -> ()
 *   WEXA_SET_LOCKED     (name, u32 locked)               -> ()
 *   WEXA_SET_TYPE       (name, u32 type)                 -> ()
 *   WEXA_SET_PASSWORD   (name, hash[, u32 locked])       -> ()
 *                       locked: the account is disabled (1) or enabled (0) with it (absent: as it is). A refusal comes before
 *                       anything is changed; WEXA_PASSWORD_ONLY says that the password is changed and the state is not
 *   WEXA_START_SYNC     ()                               -> ()
 * A record: name, full name, u32 uid, u32 type (0 standard, 1 administrator), u32 locked (0 or 1).
 * The password is only ever a crypt(3) SHA-512 hash made by the client (the helper checks its form).
 */
#ifndef WEX_ACCOUNTSD_PROTO_H
#define WEX_ACCOUNTSD_PROTO_H

#include <stdint.h>

/* the constants and the two structures: in the Wine tree, since its server and netapi32 speak this too. This file is in
 * src/include, or, in an assembled Wine tree, beside the folder wine/ */
#if __has_include("wine/wex_accounts_wire.h")
#include "wine/wex_accounts_wire.h"
#else
#include "../../wine/include/wine/wex_accounts_wire.h"
#endif

#endif
