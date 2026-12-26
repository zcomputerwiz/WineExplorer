<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Sandbox step b: the server's file check for restricted tokens (B369)

Work order `work-orders/sandbox-step-b.md`. Study: `docs/SANDBOX_CONTAINMENT_RESEARCH.md`, part 2 and part 7 step b. Wine branch
`claude/sandbox-files`, WineExplorer branch `claude/sandbox-files-we`.

## What changes

The server decides what a **confined** token may do to a file or directory, before it creates, truncates, renames, links or hands
out anything. A token is confined when it has restricting SIDs or its user is deny-only (`token_is_confined`), whether or not it
also belongs to a container (Edge's renderers are both). The token is the effective one: the thread's, else the process's
(`current_is_confined`). A UAC-filtered token (deny-only groups, not the user) is not confined.

Every other program takes the same path as before:
- one predicate in `open_fd`, `set_fd_name`, the rename request and `check_object_access`;
- no new system call, lookup or request (the one exception is in Sockets below);
- a client-side fallback that only runs when `fgetxattr` fails with `EBADF`.

The decision is `token_access_check`'s, unchanged, called through `check_object_access`. The descriptor is chosen in the same
order as `file_get_sd` and `dir_get_sd`:
1. the managed profile's (E1, files);
2. else a stored descriptor (session 0);
3. else `mode_to_sd` from the inode's mode and owner.

Names are never authority: there is no list of folders and no `RESOLVE_BENEATH`.

The file check is one part; it is not called a boundary before the other parts are in.

### Handles (`check_object_access`)

A file object has no descriptor until somebody asks for one, and no descriptor grants everything. That covered:
- the first handle;
- `MAXIMUM_ALLOWED`;
- `NtDuplicateObject` with more rights than the source (for example `DELETE`, after which a disposition deletes the file).

For a confined token, a file or folder on disk is now judged against `get_sd()`, as registry keys are while elevation is
enforced. If there is no descriptor, the token gets nothing.

A handle that `open_fd` gave a confined token gets what `open_fd` granted (below). That is:
- what the descriptor grants;
- what the folder adds;
- on an entry this very request made, all that was asked for, as on Windows.

Without that last rule the GPU process could not write what it creates in a 0700 folder.

### Open and create (`open_fd`)

1. Pin what the name leads to with `O_PATH` (`sysrun_open`). Links are followed, as by the open itself. There is no `O_CREAT` and
   no truncation. Measured on the WSL2 6.18 kernel:
   - a FIFO gets no reader (a writer afterwards still gets `ENXIO`);
   - a lease holder gets no break;
   - a device's driver is not reached (`ioctl` on the descriptor fails with `EBADF`).
2. **The object exists.** The check covers:
   - the rights asked for;
   - `FILE_WRITE_DATA` for overwrite;
   - `FILE_WRITE_DATA` and `DELETE` for supersede;
   - `DELETE` for delete-on-close and `NtDeleteFile`.

   As on Windows, the folder that holds the name also grants rights to its entries:
   - `DELETE` when it grants `FILE_DELETE_CHILD`;
   - `FILE_READ_ATTRIBUTES` when it grants `FILE_LIST_DIRECTORY`.

   Only the folder that really holds the pinned object is asked. The name's last component must not be empty, `.` or `..`,
   and that entry of the pinned folder (not following a link) must be the pinned inode. A client that talks to the server
   directly chooses the text of the name: without this rule, `W/..` would ask a folder W it may write in about W's parent,
   and a link in W would let W grant rights to a file elsewhere.

   `MAXIMUM_ALLOWED` becomes the granted mask. The open then uses a disposition that never creates: `OPEN_IF` becomes `OPEN`,
   and `OVERWRITE_IF`/`SUPERSEDE` become `OVERWRITE`. The descriptor must be the pinned inode (device and inode compared), else
   the lookup starts again, at most four times. Truncation stays where it was: after the sharing check, on that descriptor.
3. **A handle with neither data nor attribute-writing rights** (for example `FILE_READ_ATTRIBUTES` only) gets an `O_PATH`
   descriptor, not a readable one, because `get_handle_fd` hands a descriptor out whatever the handle's rights are. ntdll reads
   the extended attributes of such a descriptor through its `/proc/self/fd` name.
4. **The object is missing and the disposition creates.** The folder is pinned (`O_PATH | O_DIRECTORY`) and must grant
   `FILE_ADD_FILE` (or `FILE_ADD_SUBDIRECTORY`). The new entry gets all rights that were asked for, but
   `ACCESS_SYSTEM_SECURITY` only with `SeSecurityPrivilege`, as `check_object_access` asks it also without a descriptor. Its
   descriptor is noted as 0 (`sysrun_note_fd`), so it never inherits an earlier descriptor's mark. The entry is made with `openat(O_CREAT | O_EXCL | O_NOFOLLOW)` or `mkdirat`
   below that very folder. If somebody else made it meanwhile, the lookup starts again with the original disposition.
   `FILE_CREATE` reports the collision. In session 0 the entry is made by name, as its own rules require, and is then compared
   with the pinned folder's entry.
5. Without a checked folder nothing is created: the open without `O_CREAT` fails as the pin did, and an entry that appeared
   meanwhile is refused.
6. A refusal is `STATUS_ACCESS_DENIED`, before any change. Errors of the lookup and of sharing are left to the open, as before.
7. A confined token gets none of the second chances after a failed Unix open:
   - replacing a link to an unwritable file;
   - `sysrun_open_link()`;
   - the owner rights (B300, `open_for_owner()`).

   Session 0's rules (`sysrun_*`, managed profiles, BXSRV-34) still run after this check, so the result can only get narrower.

### Reparse points

`FSCTL_SET_REPARSE_POINT` and `FSCTL_DELETE_REPARSE_POINT` carry no access bits in their codes, but Wine's server renames the
file to `name?` and back. For a confined token they need `FILE_WRITE_DATA` or `FILE_WRITE_ATTRIBUTES` on the handle, before any
change (Windows 11 refuses both with error 5 to a handle that may only read; measured with the request test, both widths). Their
renames never replace an entry that is there (`RENAME_NOREPLACE`), and the name must still lead to the handle's file: if another
program has put a new file under it, the rename is refused. For everybody else this can follow with B372, once Windows
has been measured for which right it wants.

### Rename and hard link (`set_fd_name`, request `set_fd_name_info`)

- **A rename needs `DELETE` on the handle**, as on Windows. For everybody else the request still takes the handle with access 0:
  that is B372, a later change of its own.
- **A hard link needs nothing of its source handle.** Measured on Windows 11: `FileLinkInformation` succeeds through a handle
  opened with access 0.
- **The new name's folder** must grant `FILE_ADD_FILE`, or `FILE_ADD_SUBDIRECTORY` for a folder.
- **An entry that would be replaced** must grant `DELETE`, or its folder `FILE_DELETE_CHILD`. The other rules of `set_fd_name`
  apply unchanged: no replacing of directories, read-only or open files, or the hive in use.
- **Pinning.** Both folders are pinned. Directly before `renameat`/`linkat` (which do not follow the leaf), the source leaf and
  the destination leaf are compared again (device and inode, or absent).
- **No surprise replacing.** A new name that is expected absent is never replaced: `RENAME_NOREPLACE`, with a plain `renameat` on
  file systems without it.
- **Session 0.** The change itself is made by name, through `set_fd_name`'s own path.
- **The remaining window.** Linux has no rename or unlink by inode. Between the last comparison and the system call, another writer
  to one of these folders could swap the leaf. The server handles requests one at a time, so only a writer outside it can do that.
  Before step c that may be the restricted child itself, through a direct Linux call. After step c it needs an independent way to
  change the folder. Refusing every rename because of this window would be wrong.

### Stored descriptors: one answer

The check and the handle both use the same descriptor, in the same order (managed profile, stored, mode). Two pieces make the
second and third entries visible through the `O_PATH` pin:
- `stored_sd_get` reads the attribute by the descriptor's `/proc` name (`path_fd_name`), as it already did for B300's descriptors;
- `e1s_profile.c` now does the same for its attributes.

So no path with a stored descriptor is checked twice with different answers. Two more facts back this up:
- **B300** (`open_for_owner`) is never reached by a confined token.
- **No service has restricting SIDs today.** `services.exe` keeps `SERVICE_SID_TYPE_RESTRICTED` without write restriction until
  B370, and `svchost` makes no restricted tokens. Once B370 gives such services restricting SIDs, they take this path with the
  same descriptors that `file_get_sd` returns.

### What is not checked anew

- **Handles that are already open keep their rights**, as on Windows. A page's first thread opens its DLLs with a stronger token,
  and the storage service works on handles it was given. Duplicating a handle without asking for more rights is not checked
  either, which is how the broker passes handles.
- **Disposition (`FileDispositionInformation`) and delete on close** need `DELETE` on the handle, which the open now checks.
  `unlink_closed_fd` already compares the inode. A folder opened with `DELETE` alone holds an `O_PATH` descriptor; the check that
  it is empty opens it again through that descriptor (only after `fdopendir` fails with `EBADF`).

### Starting a process

On Windows the kernel maps a new process's image and `ntdll.dll` for its creator, before any of the program's code runs. Wine's
loader does that in the new process itself, under its own token, before `init_process_done`: the image (`load_main_exe`), ntdll,
the WoW64 ntdll and the apiset DLL. A child restricted to the null SID, as a renderer is, could therefore not start at all.

- `new_process` keeps the creator's token (the thread's, else the process's) until the process has started.
- Until then, the process's own opens for reading or running only (`FILE_GENERIC_READ`, `FILE_GENERIC_EXECUTE`, `FILE_OPEN`) are
  judged as that token's. A creator that is not confined is not checked, as for its own opens; a confined creator adds nothing,
  and the new process's token decides.
- No program code runs in that window: the first thread is still in Wine's loader, and a thread another process creates there
  acts for the creator anyway. Whatever file the name leads to by then, the creator may read it.
- Once the first thread runs, the program loads its other DLLs under its own token, or, like a browser's page, under the stronger
  token its creator gave the first thread.
- **Another process that holds the starting process ends it.** A program of the same user may open the starting process, for
  example with `PROCESS_VM_WRITE`, and change the name the loader opens next. As soon as any process other than the new one
  itself gets a handle to it with more than query, synchronize and `READ_CONTROL` rights, the creator's token is dropped. Such
  handles come from `OpenProcess`, the process enumeration (`NtGetNextProcess`), a duplicate or inheritance (a process started
  with inheritance while the other one's loader runs); a global duplicate counts as given to another process. From then on, the new process's opens are checked under its own token. **The creator's handles do not
  end it**, neither the one from `CreateProcess` nor further ones it opens or duplicates for itself: it holds a full handle
  anyway and could read those files itself. A debugger, launcher or broker that starts a program and opens it again (Visual
  Studio, Steam, Chromium's broker) keeps the rule; a handle it gives to another process ends it.
  `test_restricted_token_startup` starts such children (plainly, suspended with the creator's further handles, and with
  `DEBUG_PROCESS`); they start on Windows 11 and in Wine. In Wine the debug events and a suspension take effect at
  `init_process_done`, after the loader's opens, so the creator usually gets its further handles only after them.
- Handles to the starting process's **threads** (`THREAD_SET_CONTEXT`, an APC) are not part of the rule: they act only once the
  thread runs program code, after `init_process_done`, when the rule has ended anyway.

## Not in step b

- **Attributes by name** (`NtQueryAttributesFile`) stay with the client's `stat`: native code can call `stat` anyway.
- **The client's own I/O**: the case-insensitive lookup's directory listing, native libraries, NLS, fonts, DNS (`getaddrinfo`). That
  is step c. On a descriptor it has, native code of the same Unix user can also call `fchmod`, `fchown`, `futimens` and
  `fsetxattr`; Landlock does not cover those calls, so step c needs seccomp for them. Step b's part for c is that every refusal already happens in the server before any change, so c only has to take away
  the client's direct path. It needs nothing else prepared here.
- **What a container's token alone may do.** That needs the container-side check for all objects. That is step d1.
- **Low integrity, and folders that a program grants its sandbox.** A Low program may still write what its user may, since a
  file without a label counts as Medium only on Windows. And a program that grants its sandbox a folder with an ACE (a package
  SID, ALL APPLICATION PACKAGES, a restricting SID) is refused there, because the made descriptor knows nothing of that ACE.
  Both need the descriptor a program set: per-user stored descriptors (`docs/STORED_FILE_DESCRIPTORS.md`, step 3), which are
  then also checked for confined tokens. Until then this is a known limit. Other objects for Low: B395.
- **Everyone-readable files.** `mode_to_sd` gives Everyone read on a file of mode 0644. The GPU process, which has Everyone among its
  restricting SIDs, can therefore read the user's ordinary files under umask 022. Under umask 077 the result is as on Windows.
  - Windows refuses this because a user's own files name only the user, SYSTEM and Administrators. The made descriptor is what is
    wrong, not the check.
  - The fix belongs to the later labels step. It would take a descriptor for the profile's files that has no Everyone entry: made
    from the mode, but with the Everyone entry left out below the user's profile (and in other folders closed to others, such as a
    0700 home outside the prefix drive and the installation), never inside the prefix where programs share files.
  - Everybody who reads such a descriptor would see the change, so it needs its own measurement against the probe.
- **Write-restricted tokens** count as confined (`is_restricted`, also with the flag and no SIDs), so they take this path. Until
  `WRITE_RESTRICTED` is honoured (B370, X0's part), such a program could not read its own files. B370 must ship before or with
  this. With B370, `token_access_check` checks the restricting SIDs only for writing; `DELETE` counts as writing.
  `FILE_DELETE_CHILD` is in no generic mapping, so such a program may still delete in a folder whatever its user may, as on Windows.

- **A handle's Unix descriptor is the whole descriptor.** `get_handle_fd` hands out the descriptor behind a handle whatever the
  handle may do. Step b's `O_PATH` descriptor covers a handle with neither data nor attribute rights, but not:
  - a handle with `FILE_WRITE_ATTRIBUTES` or `FILE_READ_EA` alone, whose descriptor is readable;
  - **a duplicate with fewer rights**. A browser gives its pages a read-only duplicate of a shared section, and a page can ask
    the server for the descriptor behind it, which can be written. This matters for Chromium's design: before anything is
    called a boundary, the server must hand out a descriptor no stronger than the handle (a reopened one, or none).

## Sockets

Measured on Windows 11 (26300) with own probes:
- A renderer-like process gets a socket after `RevertToSelf` if it made one before. Such a process has:
  - a primary token restricted to the null SID, with a deny-only user, at Low;
  - a first thread with a token restricted to the user.
- If it made none before, `socket()` fails with 10106 (`WSAEPROVIDERFAILEDINIT`). Windows 10 22H2 gives 5 there (the probe
  `tests/sandbox`, kind b); Wine gives Windows 11's 10106 at both widths.
- A thread impersonating a null-SID token likewise gets a socket once the provider was loaded.

Windows refuses no socket in the network driver. A renderer has none only because it cannot load the Winsock provider
(`mswsock.dll`) under its token.

Wine does the same in ws2_32:
- At a process's first `socket()`/`WSASocket()` (not at `WSAStartup`), it opens `system32\mswsock.dll` for reading and execution
  under the effective token.
- Success is kept for the process. A failure is not kept, so a later socket under a stronger token works.
- Only access denied counts as failure. Any other result (a prefix without the file) counts as loaded, so ordinary programs and
  services, impersonating or not, keep their sockets.
- For ordinary programs this one open is the only difference in system calls.

**This does not close the network.** Until the container step, a hijacked process restricted to the null SID that talks to the
server directly gets a socket, here as on Windows. What closes the network is an AppContainer without the network capability:
step d.

## Tests

- **`advapi32:security` `test_restricted_token_files`.** Under a null-SID token (deny-only user, no privileges), each of these is
  refused with error 5 and changes nothing:
  - read and `MAXIMUM_ALLOWED`;
  - another spelling of a name;
  - overwrite and truncate;
  - create (new or open-always), delete on close, delete;
  - move, hard link, folder;
  - a duplicate with `DELETE`, from an own handle and from an inherited one;
  - `MAXIMUM_ALLOWED` on a file that grants only reading gives only reading.

  A handle opened before still reads, but cannot rename into a folder the token may not add to. Under a token restricted to the
  user, all of it works. Windows 11 passes all checks at 64 and 32 bits.
- **`advapi32:security` `test_restricted_token_dup`.** A child whose primary token is restricted to the null SID (deny-only user),
  started suspended with a first-thread token restricted to the user and its groups, starts, reads an inherited handle, and is
  refused a duplicate with more rights (error 5), as on Windows 11 at 64 and 32 bits. Under an impersonation token restricted to
  the user, `MAXIMUM_ALLOWED` on a file that grants the user only reading gives reading and not writing.
- **`advapi32:security` `test_restricted_token_requests`** (review C1 to C3), under a token restricted to Everyone or to the user:
  - requests sent to the server directly, with Unix names a client chooses (Wine only): `W/..` gets no `DELETE` on W's parent,
    and neither do `P/.` and `/`; `W` itself, which grants it, does;
  - a handle that may only read sets and removes no reparse point (error 5), and the file keeps its name;
  - a new file with `ACCESS_SYSTEM_SECURITY` is refused (1314) and not made;
  - `WRITE_DAC` alone changes the descriptor (`NtSetSecurityObject` through the `O_PATH` descriptor), after which writing is
    refused.

  Windows 11 passes the parts that are not Wine only at 64 and 32 bits. The server without the review's changes fails `W/..`, the
  reparse point and the SACL. `test_restricted_token_files` also removes a folder under the token restricted to the user.
- **`ws2_32:sock` `test_restricted_token_socket`.** In a process that has made sockets, the null-SID and Everyone tokens get one.
  In a child that has made none, the null-SID token gets 10106 twice, then a socket after one under its own token.
- **The probe `tests/sandbox`** (WineExplorer `claude/sandbox-probe`), before and after, against Windows 10's column, at 64 and
  32 bits, together with B368 and B370:
  - the renderer's kinds (b, g), the GPU process's (h) and the write-restricted one (w) are refused every file action that
    Windows 10 refuses them, except the GPU process reading Everyone-readable files (above), and nothing that Windows allows;
  - the ordinary program's (a) answers are all unchanged.
- **Module tests** `ntdll:file`, `ntdll:directory`, `kernel32:file`, `advapi32:security`, `ws2_32:sock` at 64 and 32 bits:
  no failure that was not there before.
- **System calls of an ordinary program's open** (strace of the client between two marker lookups, and of the server): the same
  calls before and after.
