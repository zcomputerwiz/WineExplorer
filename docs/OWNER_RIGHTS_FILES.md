# Owner rights on files: design note (B300)

Status: accepted by the Session 0 review (2026-12-16) with four required changes, R1 to R4, which are in this version. Owner's decision,
2026-12-16: "yes, a file's owner should always be able to read and reset its permissions, as on Windows".

Related: B274 (`advapi32:security` 3805 and 3883 as a non-root user), B292 and `docs/STORED_FILE_DESCRIPTORS.md` (stored
descriptors). Line numbers are those of Wine a0f94e3b.

## Summary

- On Windows the owner of a file gets `READ_CONTROL` and `WRITE_DAC` whatever the DACL says, unless the DACL has an
  OWNER RIGHTS ACE.
- The server's access check already has that rule (`token_access_check`). Files never reach it, because Linux refuses the
  `open` first.
- Proposal: when that `open` fails and only those two rights are asked for, open the file with `O_PATH`, which needs no
  permission on the file itself, and let the access check decide.
- No mode bit is lent for the open, so a killed server leaves nothing behind, and the descriptor cannot read or write data.

## What Windows does

`scripts/probe-owner-rights.c`, not elevated, NTFS. Rows: `docs/probe-results/host-win11-owner-rights-20261216.txt`
(Windows 11
host) and `docs/probe-results/vm-win10-owner-rights-20261216.txt` (Windows 10 22H2, the lab VM). All rows are the same on both
systems, 64- and 32-bit.

| DACL | Owner's `READ_CONTROL` | Owner's `WRITE_DAC` |
|---|---|---|
| empty; deny all to the owner or Everyone; full to SYSTEM only | yes | yes |
| OWNER RIGHTS allow `READ_CONTROL` | yes | no |
| OWNER RIGHTS allow `WRITE_DAC` | no | yes |
| OWNER RIGHTS allow both | yes | yes |
| OWNER RIGHTS allow `FILE_READ_DATA`, or an empty mask | no | no |
| OWNER RIGHTS deny `WRITE_DAC`, both, or only `FILE_READ_DATA` | no | no |
| OWNER RIGHTS deny both, then full to the owner | no | no |
| full to the owner, then OWNER RIGHTS deny both | yes | yes |
| OWNER RIGHTS, inherit-only | yes | yes |

Any OWNER RIGHTS ACE that is not inherit-only removes the implicit grant, even one about another right. After that it is
an ordinary ACE for the owner, in DACL order. Directories give the same rows.

Other results the design depends on:

- **An opener that is not the owner** (the same user with its own SID for deny only) gets neither right.
- **A low integrity owner** gets `READ_CONTROL` but not `WRITE_DAC`.
- **`SYNCHRONIZE` is not included.** `READ_CONTROL|SYNCHRONIZE` is refused, and so is `CreateFile(READ_CONTROL)`, which adds it.
- **`GetNamedSecurityInfo`, `SetNamedSecurityInfo`, `GetFileSecurity` and `SetFileSecurity` work** on a locked file, so they
  do not ask for `SYNCHRONIZE`. Wine's do.
- **`MAXIMUM_ALLOWED`** gives both rights, plus `FILE_READ_ATTRIBUTES` and `DELETE`, which come from the parent directory.

## What Wine does now

1. `open_fd` (`server/fd.c`) opens the file with `O_RDONLY` when no data right is asked for. A mode without the owner's read
   bit fails with `EACCES`.
2. A file object has no descriptor when its handle is made (`create_file_obj`), and `check_object_access` grants everything to
   an object without one. **So the Unix `open` is the only check a file open gets.** Any route around it must check for
   itself, and must not pass `MAXIMUM_ALLOWED` on: the handle would get every right.
3. `token_access_check` already gives the implicit owner rights, honours OWNER RIGHTS ACEs as in the table, and gives
   nothing implicit to a restricted token.

## Proposal

### The open

In `open_fd`, after the open has failed with `EACCES`, a second route is tried only when all of these hold:

- the disposition is `FILE_OPEN` or `FILE_OPEN_IF`;
- the mapped access asks for nothing beyond `READ_CONTROL`, `WRITE_DAC` and `MAXIMUM_ALLOWED`;
- opening the name with `O_PATH` succeeds. It goes through `sysrun_open`, like the first open, and Linux still checks the search right
  on every parent directory. If it fails, the caller gets the first open's `EACCES`;
- `fstat` on that descriptor shows a regular file or directory that belongs to the server's own account;
- the file is on ext4, btrfs, XFS, F2FS, tmpfs, overlayfs, ZFS or bcachefs (below);
- `stat` on `/proc/self/fd/N` gives the same device and inode as that `fstat`, so the path the later calls use works (below).

Then the access check runs. It goes through `check_object_access` on a temporary object, the pattern of `e1s_profile_check_fd`, so it
uses the thread's effective token and refuses an identification-level one (R3).

- **Which descriptor is checked:** in session 0 the stored one, if its MAC and binding are valid, so that its owner and its OWNER
  RIGHTS ACEs count. Otherwise the one made from the mode. This is the only place where a stored descriptor takes part in a
  decision.
- **Result:** what the check grants, limited to `READ_CONTROL|WRITE_DAC`. Every right asked for by name must be in it, or the open
  fails with access denied as today.
- **Low integrity:** `WRITE_DAC` is refused below Medium. Wine's file descriptors carry no label, so the check alone would allow it.
- **AppContainer tokens:** refused, as today. Windows was not measured for them.
- **Identification-level tokens:** refused whether or not elevation is enforced. `check_object_access` alone refuses them only when it is.
- These rules look at the same effective token.

The rest of `open_fd` (directory options, sharing, the name) runs unchanged.

### The limit stays with the object (R1)

The object is limited to the rights asked for, or to what the check granted for `MAXIMUM_ALLOWED`. Not to everything the owner could
get: on Windows 11 (both widths, `test_file_owner_rights`) a duplicate of the owner's `READ_CONTROL` handle asking for `WRITE_DAC` gives
error 5, before and after a query, while opening the file again for it succeeds.

The mask is kept with the opened file, and `check_object_access` applies it before it looks at the object's descriptor:
`MAXIMUM_ALLOWED` becomes the mask, and anything outside it is denied. That covers every way to a handle at once: `NtCreateFile`, reopening
a handle with an empty name, and `DuplicateHandle` with more rights, before and after a query has given the object a descriptor.

### Requests that need no right on the handle (R2)

Some server requests accept a handle with any access, so neither the mask nor the kernel stops them. On a limited object:

| Request | |
|---|---|
| rename and hard link (`set_fd_name_info`) | refused: they work by name. Windows asks for `DELETE` to rename |
| every ioctl, so also setting and deleting a reparse point | refused: `is_dir_empty` would take a directory it cannot read for an empty one |
| `set_file_info`, `flush` | refused |
| `lock_file`, `unlock_file` | refused: a lock kept by the server would block other programs |
| `read_directory_changes`, `read_change`, `get_directory_cache_entry` | refused: Windows asks for `FILE_LIST_DIRECTORY` |
| `create_mapping` with no file access asked for | refused: it can reuse another open descriptor of the same file |
| a duplicate for another server (`session0_xproc.c`) | refused: the file object made there would not carry the limit |
| `get_handle_fd` | allowed: the descriptor can neither read nor write |
| `get_file_info`, `get_volume_info`, `get_handle_unix_name` | allowed: they only report |
| `set_completion_info`, `add_fd_completion` | allowed: they touch the handle's own completion port only |
| as the root directory of another open, create or rename | allowed: Linux checks that directory's search and write rights |

Requests that name a right (`read`, `write`, `register_async`, the disposition, registry and console files) are stopped by the mask.

### Reading and changing the descriptor through that handle

`fstat` works on an `O_PATH` descriptor. `fchmod`, `fgetxattr`, `fsetxattr`, `fremovexattr` and `flistxattr` give `EBADF`, so the
server repeats them by the path `/proc/self/fd/N`, which leads to the opened inode, not to the name.

This is so for every `O_PATH` descriptor, also the ones `session0_xproc.c` sends to session 0 for a handle without data rights. Setting
the DACL through such a duplicate failed with `EBADF` and now works when the file belongs to session 0's account. A duplicate with read
access could already do it, so this is no new class of access.

| Right | What it needs | Through `O_PATH` |
|---|---|---|
| `READ_CONTROL`, a user's server | the mode and owner | `fstat` |
| `READ_CONTROL`, session 0 | also the stored descriptor | `listxattr` and `getxattr` on `/proc/self/fd/N`, with B292's read bit lent by `chmod` on the same path |
| `WRITE_DAC`, a user's server | the new mode | `chmod` on `/proc/self/fd/N` |
| `WRITE_DAC`, session 0 | the mode, then the stored descriptor, then the final mode (B292's order) | `chmod` and `setxattr` or `removexattr` on `/proc/self/fd/N` |

- **Where:** in `sysrun_fchmod` and in helpers that only `stored_sd.c` uses, and only for an `O_PATH` descriptor. The shared `xattr_f*`
  functions are unchanged, because the reparse point code uses them too.
- **Permissions are the same as through a normal descriptor:** Linux checks the owner for `chmod`, and the owner's read or write
  bit for `user.*` attributes.
- **If `/proc` is not mounted in the server's namespace,** the open fails closed: the `stat` in the list above fails, the
  descriptor is closed and the caller gets access denied, the same result as today. No handle is made that could not read or
  change the descriptor later. If `/proc` goes away after the open, the query or change fails. Nothing ever falls back to the
  file's name.

**Why not the `*at` calls with `AT_EMPTY_PATH`:** `fchmodat2` needs Linux 6.6 and `setxattrat`/`getxattrat` need 6.13, while Debian 13
ships 6.12. They would be a second path to test, with `/proc` still needed on the kernel we ship.

**Kernel minimum: Linux 3.12** (`O_PATH` is from 2.6.39, `fstat` on it from 3.6, `fstatfs` from 3.12), from the manual pages. Measured on 6.18
only; the suite's VMs cover the shipped 6.12. The server already uses `O_PATH` (`session0_xproc.c`) and `/proc/self/fd`. Where
`O_PATH` is not defined, opens fail as today.

### File systems

Measured on `/mnt/c` (WSL 2, 9p, mounted without the `metadata` option) as a plain user:

- A mode never stops an open there: the file reads as 0777, or 0555 when read-only, and `O_RDONLY` succeeds. **The new route is
  therefore never reached,** and `READ_CONTROL` works as today.
- `chmod` gives `EPERM` through any kind of descriptor, because the files belong to the mount's uid. Setting a DACL fails as
  today. This is what gave B274's wrong counts, so every test below runs in a Linux folder.
- **`/proc/self/fd/N` does not stay on the opened file.** After a rename and a new file under the old name, `getxattr` no longer
  found the opened file's attribute. On ext4 it did. A `chmod` could then change the wrong file.

Because of the last point the route is taken only on a short list of local file systems, named above. Everything else (9p, FUSE, CIFS,
vboxsf, NFS) keeps today's behaviour: those can work by name too, and being wrong would mean a `chmod` on another file. Only ext4 was
measured; the others on the list keep the inode by the kernel's design.

### The client libraries: no `SYNCHRONIZE`

This changes every program's calls, not only those on locked files. Four functions open the file by name, through two helpers:

| Function | Helper that adds `SYNCHRONIZE` today |
|---|---|
| `GetFileSecurityW`, `SetFileSecurityW` | `open_file`, `dlls/kernelbase/security.c:152` |
| `GetNamedSecurityInfoW`, `SetNamedSecurityInfoW` | `get_security_file`, `dlls/advapi32/security.c:181` |

**The Windows measurement.** On a file with an empty DACL, as its owner:

- `NtOpenFile` with `READ_CONTROL` succeeds, and with `READ_CONTROL|SYNCHRONIZE` gives `c0000022` (rows `RC` and `RC|SYNC`);
- `GetNamedSecurityInfo` and `SetNamedSecurityInfo` succeed on the same file (same rows file);
- `GetFileSecurityW` and `SetFileSecurityW` succeed too (Windows 11 host, 64-bit, one run).

A call that asked for `SYNCHRONIZE` would have been refused, so Windows does not ask for it.

**Effect on other files:** none expected. The helpers open without a synchronous I/O option, and the handle is only used for the
security query or change and then closed, so nothing waits on it. An open that succeeds with `SYNCHRONIZE` also succeeds without.
If the helpers kept it, the server would have to grant a right that Windows refuses.

**With no information bits at all** (Windows 11 host, 64-bit, ordinary and locked file): `GetFileSecurityW`, `SetFileSecurityW` and
`SetNamedSecurityInfoW` give error 5, and `GetNamedSecurityInfoW` succeeds. Wine's first three give the same once `SYNCHRONIZE` is gone,
because an open for access 0 is refused. `GetNamedSecurityInfoW` then asks for `READ_CONTROL`, so that it still succeeds.

`SetSecurityInfo` opens the parent directory with `READ_CONTROL|SYNCHRONIZE` (`dlls/advapi32/security.c:3502`). Windows' request there was
not measured, so it stays as it is.

### Why not lend a mode bit, as B292 does

| | Lend the read bit for the open | `O_PATH` (proposed) |
|---|---|---|
| Other programs during the open | can open the file for reading | see no change |
| Server killed in between | leaves the bit. A user's own files have no stored descriptor, so nothing could tell it from a real mode | leaves nothing |
| What the descriptor can do | read the file's data; only the handle's mask stops it | neither read nor write data |
| Cost | two `fchmod` and their change notifications per open | one more `open` after a failed one |

Setting a handle up without any Unix descriptor was also considered. It would need the path again for each query, and the
path may lead to another file by then.

## Crashes and B292

- **The open changes no mode**, so it adds no state that a killed server can leave behind.
- **A user's server** lends nothing at all: a query needs only `fstat`, a change one `chmod`.
- **In session 0**, reading the stored descriptor for the check lends the read bit for the read, exactly as a query does today.
  B292's recovery rule stays as it is: only a single lent bit is taken back.
- **B292's open case closes** (Q2, a file left with mode 0200 by a kill during a write). The file can be opened by name for
  `READ_CONTROL`, and reading its descriptor takes the bit back. If the request comes through this route, that happens
  during the open.
- A file left with the read bit (0400) opens the normal way, so it is still recovered on read-back and not on open.

## Where it could be less restrictive than Windows

| Risk | Answer |
|---|---|
| Data access through the handle | the kernel refuses it on an `O_PATH` descriptor |
| More rights through `DuplicateHandle` or a reopened handle | the limit on the object (R1) |
| Changes by requests that need no right | refused on a limited object (R2) |
| `MAXIMUM_ALLOWED` gives everything (no descriptor on the object) | it becomes the limit (R1) |
| A service in session 0 that is not the owner (all share one Unix account) | the check uses the stored owner, or SYSTEM when there is none |
| Another account's file | `st_uid` must be the server's own; Linux refuses the `chmod` as well |
| The client receives the `O_PATH` descriptor | it runs under the same account, which could `chmod` the file itself; another account gains nothing from it |

### OWNER RIGHTS on a user's own files (closed by B369 step 3)

Before B369 step 3 a user's own files had no stored descriptor, so an OWNER RIGHTS ACE set on one was lost when it was set: the owner
got `READ_CONTROL` and `WRITE_DAC` where Windows refuses them. Step 3 gives users' servers stored descriptors (with the user key,
`docs/STORED_FILE_DESCRIPTORS.md`), and the check above finds the ACE as it does in session 0, with no further change to the open:
`WRITE_DAC` is refused as on Windows. advapi32:security's `test_file_owner_rights` expects this in every server (measured on the
installed 1274 image as an ordinary user, 2026-12-26).

What remains: the account owns the file in Linux, and can still `chmod` it or remove the attribute from any native program; the
descriptor is then missing and the owner's implicit rights come back.

### Files made by an elevated program (R4): as on Windows since step 3

On Windows such a file belongs to Administrators (B134), so the same user's limited program is not its owner. Until step 3 of stored
descriptors the Unix owner, the user, was the owner, because the descriptor was made from the mode: if an elevated program locked the
file (full to SYSTEM only, or a deny for the user), the user's limited program got `READ_CONTROL` and `WRITE_DAC` where Windows refuses
them. The review accepted that difference, because that account can already `chmod` the file.

**The difference is gone since step 3** (`docs/STORED_FILE_DESCRIPTORS.md`): the user's server keeps the descriptor the elevated program
gave, whose owner is the elevated token's, Administrators. The limited token has Administrators for deny only, which never makes it the
owner (`token_access_check`), so it gets nothing, as on Windows. The way out is also Windows' one: the user's elevated program is the
owner and may read and change the descriptor. The suite row (`s0_owner_rights`) checks both. The Unix owner is still the user, so a native
program of that account can still `chmod` the file or remove the attribute, as above.

## Still more restrictive than Windows

- **Opening a locked directory again through its own handle** (an empty name with the handle as the root) is refused, because Linux
  looks nothing up in a directory without the search permission. By its name the directory opens. For a file both work.

Not part of this change, and the same as today:

- `FILE_READ_ATTRIBUTES` and `DELETE` on a locked file, which Windows derives from the parent directory;
- `READ_CONTROL` combined with a data right that the mode does allow, on a file without the read bit (for example
  `READ_CONTROL|FILE_WRITE_DATA` works on 0200, `READ_CONTROL|FILE_READ_ATTRIBUTES` does not).

An OWNER RIGHTS ACE is also not enforced when the mode lets the file be opened the normal way. That follows from "read-back
only, no enforcement" (2026-12-12).

## Tests

1. `advapi32:security` as a linked user and in session 0, 64- and 32-bit: 3805 and 3883 pass, no new failures.
2. `kernel32:file`, `ntdll:file` and `ntdll:directory` as a non-root user, before and after, 64- and 32-bit.
3. The probe as a user and in session 0, compared with the Windows rows. Expected differences: the parent's two rights, and
   OWNER RIGHTS on a user's files.
4. Suite section `s0_owner_rights` (both widths, a user and session 0): an empty DACL can be read and reset by name; data,
   `SYNCHRONIZE` and `WRITE_OWNER` are refused; `MAXIMUM_ALLOWED` gives exactly 0x60000; the mode is the same before and
   after; an OWNER RIGHTS deny holds in session 0; an opener that is not the owner is refused.
5. `SYNCHRONIZE`: new tests in `advapi32:security`, which also run on Windows. On a file with an empty DACL, `NtOpenFile` for
   `READ_CONTROL` succeeds and for `READ_CONTROL|SYNCHRONIZE` is refused, and all four functions succeed. On an ordinary file all four
   still work, also for a directory.
6. B292's write-only retest: kill the server during the write (strace injection, as in B292's lab run), then query by name.
   The descriptor is right and the mode is back.
7. The server killed right after the `O_PATH` open: the mode is unchanged.
8. The limit (R1): `DuplicateHandle` from `READ_CONTROL` to `WRITE_DAC` and to `FILE_READ_DATA`, all refused as on Windows, before and after a query, with and without an
   OWNER RIGHTS ACE; reopening the handle by an empty name with `MAXIMUM_ALLOWED`.
9. Requests without a right (R2): rename, hard link and setting a reparse point through a `READ_CONTROL` handle, all refused.
10. Impersonation (R3): a thread at identification level is refused, one at impersonation level is judged by its own token.
11. A file that an elevated program locked, opened by the limited program (R4): nothing since step 3, as on Windows; the
    elevated program gets `READ_CONTROL` and `WRITE_DAC`.
12. A server in a mount namespace without `/proc`: the open gives access denied as today, and the mode is unchanged.

## The review's answers (2026-12-16)

1. **The stored descriptor in the check:** yes, for this route only, and only when its MAC and binding are valid. The header comment of
   `stored_sd.c` and `docs/STORED_FILE_DESCRIPTORS.md` name it as the one exception to "the open path never reads it".
2. **OWNER RIGHTS on a user's own files:** accepted until users' files have stored descriptors, together with R4. The owner accepted this, question 1 and R4 on 2026-12-16.
3. **`MAXIMUM_ALLOWED`:** included, on condition of R1. It gives the two rights, where Windows gives 0x70080.
