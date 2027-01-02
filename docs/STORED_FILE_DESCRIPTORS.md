# Stored file descriptors: design note (WO-B, BWO-1)

Status: approved by the owner as proposed (2026-12-12); steps 1 and 2 to be implemented. Work order:
`docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md` WO-B. Rows: `docs/probe-results/host-win11-dir-sd-20261212.txt`
(host) and `docs/probe-results/wine-b1214b-dir-sd-{s0,user}-{64,32}.txt` (fresh image b1214b, Wine 3d083d95).

## The difference

A directory created with an explicit descriptor reads back on Windows with exactly the supplied DACL, `SE_DACL_PROTECTED`
set (control 0x9004), and none of the parent's ACEs. Its children inherit the supplied ACEs (flags 0x13 for
directories, 0x10 for files).

Wine has no stored descriptor for files. The server synthesises one from the Unix mode on every query (`server/file.c`
`mode_to_sd`; `sd_to_mode` maps a supplied DACL to mode bits at creation and on `SetSecurity`; B41 adds group bits for
SY/LS/NS/BA/WD in setgid system-group directories). In session 0, as SYSTEM, the same request gives:

| | Windows | Wine (b1214b, both widths) |
|---|---|---|
| owner | the caller | the caller (S-1-5-18) |
| control | 0x9004 (protected) | 0x8004 (not protected) |
| DACL | the four supplied ACEs, flags as given | SYSTEM twice (owner and group bits, flags 0x03), none of the supplied SIDs |
| child directory, no descriptor | 5 for a caller with no ACE | succeeds: SY, SY, WD (flags 0x03, not marked inherited) |
| file in the directory | 5 for a caller with no ACE | succeeds: SY, SY, WD (flags 0x00) |
| effective rights of the service SID | 0x1301bf | 0x1fffff (the `GetEffectiveRightsFromAclW` stub; fixed separately, BWO-3) |
| second `CreateDirectoryW` | 183 | 183 |

Access itself is decided by the mode, and stays so (below). Programs that only create and then use the directory work
today. What is wrong is the read-back: an installer or service that reads its descriptor back (SPP checks its store's
ACL; MSI `LockPermissions`; `icacls`; the Security tab) sees a different ACL from the one it wrote.

## Proposal: an xattr the server writes, used for read-back only

### Where it is kept

One extended attribute per file or directory, `user.WINESD` (the `user.` namespace: `trusted.` and `security.` need
`CAP_SYS_ADMIN`, which neither the session-0 server (wexsys) nor a user's server has). The value is a small header and
the self-relative descriptor:

- version (1), hash type (1 = HMAC-SHA256), flags; an unknown version or hash type is ignored (fallback), as Samba
  discards a blob with an unknown version or hash type;
- the binding: `st_dev`, `st_ino`, `st_uid`, `st_gid`, and the permission bits (`st_mode & 07777`) of the file right
  after the server wrote the mode, read back with `fstat`. These fields are Samba's "hash of the underlying
  permissions": they are compared field by field, so no separate hash is kept. (A SHA-256 of `mode_to_sd`, as first
  proposed, would not work: `mode_to_sd` takes the group from the caller's token, so the same file would hash
  differently for different callers.)
- a MAC over the header and the descriptor (below);
- the self-relative descriptor (owner, group, DACL, control; no SACL in the first step).

As built (Wine `server/stored_sd.c`): a 72-byte header (`WXSD`, version 1, hash type 1, flags, the binding, descriptor
length, HMAC-SHA256) followed by the descriptor, at most 64 KiB.

Only the server writes it: at creation (`create_file` with a supplied descriptor, or one inherited from a parent with
a stored descriptor) and on every `SetSecurity` (`file_set_sd` / `dir_set_sd`) of a file session 0 owns. ntdll never writes it, and no Windows API exposes it, like the existing
internal attributes `user.DOSATTRIB` (ntdll) and `user.WINEREPARSE` (ntdll and server). If extended attributes are ever
exposed as NT EAs, `user.WINESD` must be excluded from that listing.

A file created with no descriptor in a directory with no stored descriptor gets no attribute, so the common path is
unchanged (see Cost for the measurement). When the server
itself changes the mode or owner by another path than `SetSecurity` (none today besides creation), it removes the
attribute, as Samba removes `security.NTACL` when a POSIX ACL is set outside an NT-ACL set.

The xattr helpers and their error handling come from Wine's own `user.DOSATTRIB` / `user.WINEREPARSE` code
(`xattr_fget`/`xattr_fset`/`xattr_fremove` in `server/fd.c`, the same in `dlls/ntdll/unix/file.c`): `ENOTSUP`,
`ENODATA` and `ERANGE` are not errors for the caller; they mean "no stored descriptor".

### Prior art

The design follows Samba's `vfs_acl_xattr` / `vfs_acl_common` (design and behaviour only: Samba is GPL-3.0-or-later,
and copying its code into `server/` would make the wineserver GPL-3.0; no Samba code is used).

| | Samba (`security.NTACL`) | WineExplorer (`user.WINESD`) |
|---|---|---|
| Versioned blob | v1-v4, NDR; unknown version or hash type discarded | version 1, own fixed layout; unknown version or hash type ignored |
| Staleness check | v3: SHA-256 of the SD mapped from the underlying file; v4 adds a hash of the POSIX ACL blob; on mismatch the underlying SD is returned and the blob is not rewritten | the same idea: the binding (device, inode, owner, group, permission bits) compared field by field; on mismatch `mode_to_sd` is returned, the attribute is left alone, the event is logged |
| Missing attribute, read error, no xattr support | falls back to the underlying SD | the same |
| Unparseable blob | the read fails | falls back (an attribute anyone with write access can set must never make a query fail) |
| Namespace and writer | `security.`, written as root (`become_root`) | `user.` (the server is not root), so a MAC is needed (below) |
| Integrity | none beyond the hashes; the namespace is the protection | HMAC with a machine key (session 0) |
| Use | enforcement and read-back (smbd checks access against the stored ACL) | read-back only; enforcement stays by mode (owner, 2026-12-12) |
| Setting an ACL | maps to POSIX first, then re-reads and stores with new hashes | the same order, except that the owner's write bit goes last (B292, below) |
| Rename | nothing; the xattr moves with the inode | the same |
| Size | reads grow to 64 KiB; no write check | at most 64 KiB; a larger one is not stored and is logged |
| Inheritance at create | smbd computes the child's SD from the parent's stored one and stores it | the same, from a valid stored parent only (step 2) |
| Reading the parent at create | smbd reads the parent's ACL for every create | one `getxattr` probe on the parent; the full trusted read only when the attribute exists |

### Meeting "no generic xattr trust" (E1_S18_REVIEW, hive/profile files row)

`E1_S18_REVIEW.md` accepts registered inode descriptors and rejects arbitrary user xattrs (`e1s_profile.c`'s
`user.WEX_E1S13_SD` is trusted only for inodes the server registered). The stored descriptor follows the same line:

1. **Namespace and name.** Only `user.WINESD`, version 1. Any other name, or another version, is ignored.
2. **Who can write it.** On Linux any process with write access to the inode can set a `user.` attribute (for a
   directory with the sticky bit, only its owner). So a native process of the same Unix user can forge one. The server
   therefore trusts an attribute only when all of these hold, and otherwise ignores it:
   - the binding matches the inode now (`st_dev`, `st_ino`, `st_uid`, `st_gid`, permission bits): a copy (`cp -a`
     keeps xattrs on a new inode), `chown`, `chmod` or a restore from backup invalidates it;
   - the server wrote it: the descriptor is stored only by the server, right after it made the mode from that
     descriptor (`sd_to_mode` at creation or in `SetSecurity`), and the binding records the mode the file then had.
     The first proposal also required `sd_to_mode` of the stored DACL to equal the current mode. That rule is dropped,
     because it contradicts the purpose: the read-back must show the DACL as set even where the mode cannot express
     it (a service SID with 0x1301bf, `Everyone` full control clipped by the umask or by the B41 system-group
     handling). Enforcement stays by mode, so such a difference only ever shows in the read-back; it never grants or
     denies an open.
   - the MAC verifies. For files owned by the machine account (wexsys, session 0) the key is a machine key kept in
     `/var/lib/wineexplorer/machine/` (wexsys, 0600), created at first boot. A user's server cannot produce it, so a
     user cannot plant a descriptor on a machine-owned file it can write (ProgramData's group-writable directories).
     It does not stop session 0's own services: they run as wexsys, the Unix user that owns that directory, so any of
     them can read the key (through the Unix file system, Wine's `Z:` drive or native code) or call `setxattr` itself.
     The MAC therefore stops users' servers, not a compromised session-0 service; this is the same limit as the
     per-user key below, at machine scope. Since enforcement stays by mode, a forged descriptor still changes nothing
     the mode does not already allow. To resist services too, the key would have to be readable only by a helper
     outside wexsys (for example the native helper that trusts only session 0's wineserver); that is an option, not
     step 1.
     For files owned by a user the key is a per-user key in the user's prefix (0600). It stops other Unix users and
     guards against accidental damage; it does not stop that user's own native code, which can read the key. That is
     the accepted native-storage limit of `E1_S18_REVIEW.md` ("Native Bob access"), and it changes nothing that mode
     enforcement does not already allow that user.
   - A file owned by another Unix user than the server's (and not wexsys): read-only verification is not possible with a
     per-user key, so the server ignores the attribute and falls back. (Session 0 can verify both: it holds the machine
     key and reads user keys through the profile broker only if the owner later asks for it; not in the first step.)
3. **Missing, invalid or disagreeing.** Fall back to `mode_to_sd`, exactly today's behaviour. No error is returned to the
   caller. The server logs a fallback for an invalid attribute (not for a missing one) on its standard error, which
   for session 0 goes to the journal (`journalctl -u wex-session0`): "stored descriptor of inode N ignored: the file
   changed since it was written" or "... not a valid stored descriptor". The server has no debug channel that is on
   by default, so a `WARN` on a channel would not be seen. The lines are rate-limited across inodes (10 a minute, then
   one line with the count dropped), so restoring many files cannot flood the log.

### Enforcement stays by mode

`check_access` and the open path keep using the mode and the Unix owner and group, as now (one exception, B300: an open for
`READ_CONTROL` or `WRITE_DAC` alone that the mode has already refused, `docs/OWNER_RIGHTS_FILES.md`). The stored descriptor is used
for `get_file_security` / `NtQuerySecurityObject`, `GetEffectiveRightsFromAcl` on what is read back, and inheritance at
creation (below). It never grants or denies an open. A descriptor that cannot be expressed in mode bits (a service SID
with 0x1301bf) is stored for read-back and approximated by `sd_to_mode` for enforcement, as now; the approximation is
documented per case (the service runs as wexsys and so gets the owner bits).

**The read-back is not the access check.** Enforcement is by mode only. A stored descriptor that reads back can show
rights the mode does not give (an ACE for Everyone with full control where the umask or the system-group handling left
the other bits read-only; a service SID with 0x1301bf, which the mode cannot name), and the reverse: rights the mode
gives that the read-back does not show (the owner's bits when the DACL has no ACE for the owner, as in the
child-create 5 below). Opens are granted and refused by the mode in every such case; the stored descriptor only answers
queries. (The first proposal required the stored DACL to map to the current mode; that rule was dropped when steps 1
and 2 were built, because it would refuse exactly the descriptors the read-back exists for. The Orchestrator accepted
the change on 2026-12-12 and told the owner.)

This means the Windows result "the caller with no ACE gets 5 for a child" is still not reproduced: Wine lets the owner in.
Closing that needs enforcement from the stored DACL, which is a separate decision (it would make an unprotected xattr
security-relevant, and the trust rules above would then have to be strict for user files too).

### Inheritance at creation

When a directory has a valid stored descriptor, a child created without a descriptor gets the parent's inheritable ACEs
(container-inherit for directories, object-inherit for files; `INHERITED_ACE` set; inherit-only handled as Windows does)
and that result is stored on the child. The child's mode is `sd_to_mode` of the result, as for a supplied descriptor.
The server has no `RtlNewSecurityObject` equivalent for other objects, so `stored_sd.c` carries its own ACE rules,
measured against Windows 11 (rows below):

- a file gets the object-inherit ACEs, flags `INHERITED_ACE` (0x10);
- a directory gets the container-inherit ACEs with their inherit flags kept (0x13 for `OICI`), and object-inherit-only
  ACEs as inherit-only (0x19);
- `CREATOR OWNER` / `CREATOR GROUP` become an ACE for the new owner or group (0x10) plus, on a directory, an
  inherit-only `CREATOR OWNER` copy (0x1b);
- `NO_PROPAGATE_INHERIT` ACEs reach the child without inherit flags (0x10) and go no further;
- generic rights are mapped to file rights.

When the parent's stored DACL has nothing inheritable for the new entry, nothing is stored and the entry reads back as
made from the mode (Windows takes the token's default DACL there).

A supplied descriptor is stored with `SE_DACL_PROTECTED`, as Windows reports it (0x9004) for `CreateDirectory` with a
descriptor.

Windows' `SetNamedSecurityInfo` adds the parent's inherited ACEs back after the new explicit ones and sets
`SE_DACL_AUTO_INHERITED` (0x8404), also on an object that was protected, unless the caller passes
`PROTECTED_DACL_SECURITY_INFORMATION` (then 0x9404: only the given ACEs, protected and auto-inherited);
`UNPROTECTED_DACL_SECURITY_INFORMATION` acts as no flag. That merge belongs to advapi32, not the server: Wine
`claude/wo-autoinherit` d1ef15ca does it with the rules above (BWO-1).

### What goes stale, and how it is detected

| Event | Effect | Detection |
|---|---|---|
| `cp` without `--preserve=xattr` | no attribute on the copy | fallback (missing) |
| `cp -a`, `rsync -X`, `tar --xattrs` restore | attribute on a new inode | `st_ino`/`st_dev` mismatch, fallback, counted |
| rename or move within the file system | same inode, attribute kept; inherited ACEs from the old parent stay | none needed: Windows keeps the descriptor on a same-volume move too |
| move across file systems | copy + delete: as `cp` | as `cp` |
| `chmod`, `chown`, `chgrp` (Unix side) | binding no longer matches | fallback, logged; a chmod back to the same bits makes it valid again (as Samba's hash would) |
| the readonly attribute (`attrib +r`: ntdll removes the write bits) | from step 3 the write bits are not compared: the descriptor stays, as on Windows, where the attribute leaves the DACL alone (steps 1 and 2: fallback until `attrib -r`) | none |
| an editor that saves by writing a new file and renaming it | new inode, no attribute | fallback (missing) |
| `setfattr` by the same user | MAC fails | fallback, logged |
| hard link | same inode, same attribute | correct |
| file system without `user.` xattrs (some tmpfs, vfat, NFS without xattr) | `fsetxattr` fails with `ENOTSUP` | not stored; today's behaviour |
| descriptor larger than the file system allows (ext4: one block) | `E2BIG`/`ENOSPC` | not stored (any older one removed), logged |

### Cost

- Open of an existing file: none. `FILE_OPEN` / `FILE_OVERWRITE` return before any check; the other dispositions on
  an existing entry stop at the parent probe or at one `fstatat`. `check_object_access` uses `obj->sd`, which stays
  the descriptor made from the mode; the attribute is read only by `get_security_object` (the query), by `SetSecurity`
  (the before-image) and at creation (the parent).
- Outside session 0 (users' servers): a flag test; nothing else.
- Create without a descriptor in session 0: one `getxattr` on the parent (`ENODATA`); nothing written.
- Create with a descriptor, or under a parent with a stored one: `fstatat` of the new name, the parent's trusted read,
  one `fsetxattr`, one HMAC-SHA256 over a few hundred bytes.
- Query: one `fgetxattr` for the size (usually `ENODATA`) and, when present, one read + MAC check. Not cached (owner,
  2026-12-12).
- `SetSecurity`: the before-image read, then one `fsetxattr` + MAC after the `fchmod` the server already does.

Measured in the lab VM (batch 1214 overlay, session 0): see "Results, steps 1 and 2" below.

### Steps (1 and 2 built 2026-12-12: Wine `claude/wo-stored-sd`)

1. Server: write and read `user.WINESD` for directories and files with the trust checks above; machine key in session 0
   only (user files fall back) — this covers SPP's and installers' machine-owned stores.
2. Inheritance from a stored parent at creation.
3. Per-user keys for user-owned files, checked for confined tokens only (design below, 2026-12-26).
4. Tests: the WO-B rows (exact DACL, 0x9004, children 0x13/0x10), a `chmod` from Unix (fallback), a forged attribute
   (fallback), at both widths, in session 0 and as a user.

### Step 3: per-user keys, checked for confined tokens (design 2026-12-26; built the same day, Wine `claude/sandbox-sd-step3`, in `claude/trial-1280-wine`; results at the end)

Why: a sandboxed program on Windows is checked against the descriptor that was set, not one made from the mode. A program grants
its sandbox a folder with an ACE (a package SID, ALL APPLICATION PACKAGES, a restricting SID), and Low programs may write only
where a Low label is. B369's file check, which judges confined tokens against the made descriptor, refuses the first and cannot
do the second. The owner (2026-12-26): stored descriptors are "intended where needed".

**What is checked against what: one place.** `confined_granted()` and `check_object_access()` for a disk file ask one function,
`file_sd_for_check( token, ... )`:
- a token that is not confined gets the descriptor made from the mode, exactly as today. A stored descriptor never refuses or
  grants anything to an ordinary program; the decision of 2026-12-12 stands for them;
- a confined token (restricting SIDs, a deny-only user, below Medium, a container) gets the valid stored descriptor; for an
  entry with no attribute at all, what it would inherit from the nearest folder with a valid one (below); else, and always
  for an attribute that is there but not valid, the one made from the mode.

What is missing, broken, copied, forged, from another user or under another key counts as not there: the mode's descriptor,
Medium, no extra grants. It can never make an ordinary program's check fail, because ordinary programs never read it.

**Where the key lies.** `wexsd.key` in the user's prefix, next to `system.reg` (outside `drive_c`, so not among the files that
programs see as theirs): 32 random bytes, 0600, made once by the user's server at the first store (`O_CREAT | O_EXCL`, so two
servers of one prefix cannot race). Session 0 keeps its machine key as now. Root's server never has a key, whatever its
prefix, and no other server whose prefix is the machine root makes or uses one: setup's first `wineboot -i` runs as root
there before sysrun.conf exists, and its server once made `wexsd.key` as root's, which session 0 then refused, storing
nothing (found by the 1276 suite in B292 and B300). Setup also checks the key after its Wine steps, on a first installation
too, before session 0 first starts: root's private key is handed to session 0, anybody else's goes. The template prefix
(`/etc/skel/.wine`) keeps no key: `personalize-prefix.sh --strip` removes `wexsd.key` and the DPAPI folder `wex` that its
Wine steps leave, and every copy of a prefix (`wex_copy_prefix`: an account's first logon, the logon screen's prefix,
OOBE's) leaves both out, so no two accounts share a key and a copy never fails at the template's unreadable one. Accounts
that already have a copied key (lab machines with an early 1276 build) are not repaired; no such machine was shipped. A key is chosen by the file's owner: the machine
account's files take the machine key in session 0 and trust by ownership in a user's server (below), the server's own
user's files take the user key. Anything else falls back.
- A key that is lost or made anew makes every stored descriptor of that user count as missing: all grants are gone,
  sandboxed programs are judged by the mode, nothing fails for ordinary programs. A key file that is not a plain file of
  the user with mode 0600 and 32 bytes is not used, and nothing is stored or trusted; the server says so once in its log.
- The server refuses the key's inode to every confined token, whatever the mode says, also `DELETE` through its folder and
  being replaced by a rename or a link onto its name (a token restricted to the user could otherwise put a key of its own
  there). Wine's `Z:` drive reaches every path, so the location alone does not hide it.
- The key belongs to one prefix. A file outside the prefix (a USB disk, a share) stored from one prefix is unknown to
  another prefix of the same user: there it counts as missing.
- **Native code of the same user can read the key** and forge or copy attributes. Until the kernel part of the containment
  (step c: Landlock, seccomp), this protects against programs that go through the server, not against native code in a
  sandbox. Ordinary programs of the same user gain nothing by forging, since a stored descriptor gives them nothing.

**Format.** The header keeps its layout: binding (file system, inode, owner, group, permission bits) and HMAC-SHA256.
- **The file system is named by `f_fsid` of `fstatfs()`, not `st_dev`.** `st_dev` is not stable: disks change order, and
  btrfs and device-mapper give numbers at mount. For read-back that cost nothing; here every grant would be gone after such a
  start, and Edge would break. Before it is built, check on ext4 and btrfs that `f_fsid` survives a remount and a restart;
  if it does not on one, that file system uses `st_dev` and the result says so. An `f_fsid` of 0 means `st_dev`. ext4 and
  btrfs make it from the file system's UUID; XFS and FAT, as far as known, from the device number, so there it is no better
  than `st_dev` (named in the results).
- Version 2 means: the device field holds `f_fsid`, and the descriptor may carry a SACL with mandatory-label ACEs only (other
  SACL parts are not stored).
- A server of the previous version ignores a version-2 attribute and uses the mode, so going back never reads a
  half-understood label. It is not without effect: session 0's read-back is what the licensing service's store check and MSI
  look at, and after going back they see the mode's descriptor, as before step 1.
- Version 2 is written always (agreed with the reviewer, 2026-12-26): version 1 would tie those files to `st_dev`. The rule
  of `docs/UPDATES_DESIGN.md` section 8 (on the updates branch), "a new format may be written only if the stable release
  before can read it", counts from the first stable release, and there is none yet. If step 3 comes after it, one release
  earlier must read version 2 (the `f_fsid` binding; a label it does not understand means "not valid"), and only the next one
  writes it; then the reader goes in early.
- A user's server that trusts machine files by ownership also reads version 1 (with `st_dev`): Edge's folders on images made
  until then carry it.
- Version-1 attributes (session 0) stay valid where they are, and are rewritten as version 2 at their next store. There is
  no in-place upgrade of real installations yet (no real users).

**Labels.** `SetSecurity` with `LABEL_SECURITY_INFORMATION` stores the label as part of the SACL, under Windows' rules measured
for B369 (`lowprobe`, Windows 11): only at or below the caller's own level (`ERROR_INVALID_LABEL` above it), with `WRITE_OWNER`.
A Low program therefore can never set or remove a label on a file it may not change. For a token below Medium, a file or folder
with no label counts as Medium with no write up: reading as the DACL says, but no writing, deleting, attribute or descriptor
change, adding to a folder, or hard link (measured: Windows refuses all of these, and `MAXIMUM_ALLOWED` gives the reading
rights only).

Accepted: a `chmod` from Linux breaks the binding, so a label with "no read up" is lost with it and the file is open to Low
programs for reading as the mode allows.

**Order with d1.** An ACE for a package SID or a capability decides nothing until the container side of the check exists
(step d1): a container token is today judged by its user and groups only. Step 3 comes first and stores and checks such ACEs
for restricted and Low tokens; d1 then adds the package and capability SIDs to the same check.

**Inheritance at creation** follows step 2's rule, now also in users' servers: one `getxattr` probe of the parent at each create
(usually `ENODATA`), and the full read and a store only when the parent has a valid attribute. The label's OI/CI/NP inheritance
goes with the DACL's (measured on Windows: a Medium program's file in a Low folder reads back an inherited Low label; a folder
made there gets Low with OI CI).
- **In a user's server the mode is made as today**, not from the inherited ACEs as step 2 does in session 0: only the
  attribute is stored, bound to that mode. Otherwise a folder whose DACL names SYSTEM, Administrators and a package but not the
  user would give an ordinary program's new file a mode that locks the user out. What changes for ordinary programs is the
  read-back only; a test sets a DACL as an ordinary program, reads it back and compares, and opens the file again.
- **Moves and links.** As on Windows the result is kept on the entry. When the server renames an entry without an attribute
  into a folder that has a valid one or would hand one down (the same walk as `stored_sd_inherited`, `stored_sd_above`, so the
  two cannot differ), or makes a hard link of it there, it first stores what the entry had (the mode's descriptor, Medium); for
  a link this matters once the old name is deleted and `st_nlink` is 1 again, so a document the user moves into `LocalLow`, or
  into a folder below it that has no attribute of its own (made before step 3, or by a Linux program), does not become
  writable for Low programs through the folder. A `mv` from Linux cannot be seen: such a
  file has no attribute and is judged by the folder; that is a known limit.
- The cost for ordinary programs, the parent probe, is to be measured: 10000 creates before and after, with the numbers in
  the results.

**Files that got no descriptor of their own** (made by Linux programs, saved by an editor's rename): only in a confined
token's check, an entry with **no attribute** below a folder with a valid one is judged by what it would inherit from the
nearest such folder. An attribute that is there but not valid (after `attrib +r` or a `chmod`, a copy, a forgery) gives the
mode's descriptor and nothing more: otherwise a file a folder's grant was taken away from (protected, the user only) would
become writable for the sandbox again once its binding broke. The same for a file with `st_nlink > 1`: it lives in more than
one folder, and none of them decides. The walk goes up from the server's opened folder (`..` of an `O_PATH` descriptor), only through
folders of the same owner that nobody else may write, and stops at the mount point. It is never done for ordinary programs.

**Known folders.** The server gives (one request from wineboot at each logon: these folders of this profile; the server
does the whole walk itself, since only it holds the key and so there is no gap between check and change) `AppData\LocalLow`, `Local\Temp\Low`, `Local\Microsoft\Windows\INetCache\Low` and each package's
`AC` and `AC\Temp` the descriptor measured on Windows (their DACL and the Low OI CI label) when they have no valid one, at every
logon, so profiles made before get them too. `CreateAppContainerProfile` does the same for a new package. Each path is
opened component by component without following links or reparse points (`openat` with `O_NOFOLLOW | O_DIRECTORY` from the
profile folder; an entry with `user.WINEREPARSE` or a `?` name is refused), each component must be owned by the user, and the
descriptor is set on that open descriptor (`fsetxattr`), never again by name. wineboot's process is unconfined, and `AC\Temp` lies
inside `AC`, which the package may write: it could replace `Temp` by a link or a junction to Documents, and at the next logon
Documents would get the label. Tests: `LocalLow` as a link to another folder, and `AC\Temp` as a junction to Documents;
neither target gets a label or an ACE.

**Reading back changes for ordinary programs.** From step 3 on, an ordinary program reads back the DACL that was set on
a user's file, where today it gets the one made from the mode. That is a visible change (Windows' behaviour). The module
tests that read descriptors (advapi32:security, shell32, msi) are run as an ordinary user, not only as root.

**At an update from today's version.** User files carry no attribute today (stores happen only in session 0), so there is
nothing to convert. A user's server starts to store at the first creation with a descriptor or `SetSecurity` after the update.

**Backup and copying a profile.** `cp -a`, `rsync -X` and a restore make new inodes, so the binding no longer matches and every
descriptor falls back to the mode, as in session 0 today. A profile copied to another machine takes its key along but not its
inodes, with the same result. Sandboxed programs then lose the grants they had set and must set them again.

**Machine files in a user's server: trust by ownership, no key.** Edge's installer grants its sandboxes the program
folders (`Edge\Application`, `EdgeWebView\Application`, `EdgeCore`: ALL APPLICATION PACKAGES and two capabilities, read and
execute, inherited; about 30 DLLs a further capability; measured by the Office session on an installed 1274 and on the
host). Those descriptors are session 0's, under the machine key, which a user's server cannot verify. Without them, Edge's
network service and its LPAC processes are refused their own program folder. A user's server therefore takes a machine
file's descriptor without the MAC when the user cannot have written it:
- Linux lets a process set a `user.` attribute only with write permission on the inode (or as its owner, or with
  `CAP_FOWNER`). The machine root has a default ACL (`setup-machine-root.sh`: `g:<system group>:rwx`, mode 2775), so files
  below it get an access ACL whose group bits are the mask. The test therefore reads the ACL: the inode belongs to root,
  `admins_user` or session 0's account on a volume of this system (the owners and the volume rule of `sysrun.c`'s paths:
  `sysrun_owner_says_system`; measured, see the results); the user's server runs as another Unix user that is not root, and **the user's account** is not a member
  of the system group (the group database and the account's supplementary groups, not the server's own group ids: the setgid
  launcher starts the user's server with the system group as its effective or saved group, and `wex-session0-switch.sh`
  finds the servers by that); the entries
  are owner, owning group, named groups and mask, where any entry that may write is the owner's or names the system group;
  no named user; others without write. Members of the system group are elevated programs and session 0, so an ordinary
  user's program cannot have written the attribute. Put the other way, as the test reads it: the owner is not this user,
  and neither the mode nor the ACL gives this user's uid or any of the account's groups write (group write is accepted only
  for the system group, of which the account is not a member). Narrower than that answer in one place: a group-writable
  file of a group the user is not in is refused too.
- The binding does not help against a forgery: without the MAC the forger chooses what it says. A user who owns or may
  write a file today can write an attribute that names wexsys and a later mode; once something gives the file to the machine
  account or takes the write away, it is believed. So everything that does that removes `user.WINESD` (or session 0 writes
  it anew):
  - `setup-machine-root.sh`'s permission pass and its Group Policy stores, wherever they change the owner, the group, the
    mode or the access ACL (an ACL that alone let somebody else write counts as a mode does);
  - session 0's `SetSecurity` that changes the owner or takes write away (it rewrites the attribute);
  - `scripts/wex-components.py`: the fonts pass removes it where it changes group or mode. Its other owner changes act on
    entries root has just made itself, where nobody else could have written an attribute: directories it creates (`mkdir`
    0700, then owner and mode), files written under an `O_EXCL` temporary name (0600), a staged tree in a staging area only
    root can enter (0700), and the copies handed to session 0's account in a `mkdtemp` directory (the other shipped scripts
    with `chown` work on user prefixes or the greeter, not the machine root);
  - an installer's files: session 0 creates them itself, so they carry its own attribute or none. None when neither the
    program nor a folder above gives a descriptor: measured on batch 1275's image (b1275g) after WebView2 and Edge, 126 of
    3649 entries below `Program Files (x86)\Microsoft` have none. All 126 are wexsys's and were made through Wine by the
    installers in session 0: the folders `Edge`, `EdgeUpdate`, `EdgeWebView` and `Temp` themselves, and everything
    below `EdgeUpdate` (122 entries: the updater's files, downloads and installer copies; folders 2775, files 664 or 775).
    `Microsoft` and `Program Files (x86)` have no descriptor either, so there is nothing to inherit. `Edge\Application`,
    `EdgeWebView\Application` and `EdgeCore` get one from the installer, and all 3522 entries below `Edge`, `EdgeWebView` and `EdgeCore` have one. A
    user's server judges the 126 by the mode, as before step 3; Windows would give them the inherited DACL of
    `Program Files`.
- A copy is a new inode owned by whoever copied it, which fails the ownership test.
- The folder needs no such condition for the file's own descriptor: replacing the file makes an inode of the user, which
  fails the ownership test, and a hard link of it (where `fs.protected_hardlinks` allows one at all) carries that inode's
  own, correct descriptor. For inheritance, a folder's descriptor is trusted by the same test. An entry the user made in a
  machine folder it may write (ProgramData) is judged by what it would inherit from it, as on Windows.
- Not covered: machine files that the user may write (group-writable ProgramData stores). They fall back to the mode. If
  a sandbox needs one, the user's server can ask session 0 to verify the attribute (one request per file, cached by
  inode and binding). That waits for a case.
- The same limit as the machine key: any session-0 service runs as wexsys and could set the attribute itself.
- **Accepted hole: a machine file that was group-writable for a time.** While it was, a user of the group could plant an
  attribute whose binding already names the later mode (0644); a `chmod` from outside session 0 (dpkg, a setup script)
  then makes it valid. Session 0's own `SetSecurity` rewrites or removes the attribute, so only such outside changes
  remain, and what can be won is reading for the user's own sandboxes. To close it where it is cheap,
  `setup-machine-root` removes `user.WINESD` where it takes a group's write bit away.

**More rights in the descriptor than in the mode.** A folder or file whose stored DACL gives a confined token more than
the Unix mode gives the user is still limited by the mode: the descriptor check passes, the Unix open fails, and the
program sees `STATUS_ACCESS_DENIED` (error 5), as for any open the mode refuses.

User data has the same need: on the host, Edge grants `Default\Network` a capability, modify (0x1301bf), not inherited.
That is a user file, verified with the user key.

**Session 0 and a user's file.** Session 0 holds no user key. It never verifies or writes a user's attribute: queries get the
mode's descriptor, and a mode change by session 0 makes the user's attribute invalid by its binding.

**File systems without extended attributes.** Nothing is stored: everything there is judged by the mode, and counts as Medium
without a label, so a Low program can write nothing there.

**Until this is built** (B369 ships before it): a Low program may write what its user may, and a program that grants its
sandbox a folder with an ACE is refused there. Both are named in B369's row as known limits.

### Owner's answers (2026-12-12)

- Enforcement from the stored DACL (the child-create 5 above): no. Enforcement stays by mode.
- Per-user keys: later, as step 3. Until then user-owned files fall back to `mode_to_sd`.
- Caching verified results: not in step 1; one `fgetxattr` and MAC check per query.
- 2026-12-25, on checking stored descriptors for sandboxed programs: "it isn't enforced at the moment but it is intended
  where needed - this sounds like a good reason to do it?" That became step 3: checked for confined tokens only.
  Enforcement for ordinary programs stays "no".

## Results, steps 1 and 2 (2026-12-12)

Wine branch `claude/wo-stored-sd` 148e0319 (off development 3d083d95): `server/stored_sd.c` (new), hooks in
`server/file.c` (`create_file`, `file_get_sd`, `file_set_sd`) and `server/change.c` (`dir_get_sd`, `dir_set_sd`), the
xattr helpers in `server/fd.c` exported plus a by-path `xattr_get`. Run in the lab VM (batch 1214 overlay, the
wineserver swapped in, never an image; the shipped server put back afterwards), with `scripts/probe-stored-sd.c`
(`sdprobe64.exe`/`sdprobe32.exe`) and the existing `probe-dir-sd`. Rows in `docs/probe-results/`:

| File | What |
|---|---|
| `host-win11-stored-sd-{64,32}-20261212.txt` | Windows 11 26300: the same scenarios (the oracle) |
| `wine-wosd-s0-{64,32}.txt` | session 0: WO-B rows, inheritance, CREATOR OWNER, set, cp -a, forged attribute |
| `wine-wosd-user-{64,32}.txt` | as `wineuser`: no key, falls back |
| `wine-wosd-fallback-timing.txt` | Unix chmod and the readonly attribute fall back; burst timings |
| `wine-wosd-inherit-timing.txt` | inheritance with the final build; burst timings |
| `wine-wosd-syscalls.txt` | system calls of session 0's server during 1000 creates, shipped and new |

64- and 32-bit rows are identical apart from timings.

**WO-B rows (session 0).** `CreateDirectoryW` with SYSTEM, Administrators, the service SID (0x1301bf), Backup Operators
(`SD` = 0x10000) and Everyone, `OICI`: reads back exactly that DACL with control 0x9004, as Windows. A child directory
gets the five ACEs with flags 0x13, a file 0x10; a grandchild the same: equal to the host rows. With the shipped server
the same calls read back SYSTEM twice and Everyone 0x1200a9, control 0x8004 (`sd-shipped-*` in round 3, unchanged).

**CREATOR OWNER, object-inherit only, no-propagate.** Parent `(A;OICI;FA;;;SY)(A;OICIIO;FA;;;CO)(A;OI;FR;;;WD)
(A;CINP;FR;;;BU)`: child directory SY 0x13, owner 0x10, CO 0x1b, WD 0x19, BU 0x10; file SY 0x10, owner 0x10, WD 0x10.
Equal to Windows (the host's extra Everyone ACE in its variant aside), with Administrators as the owner in session 0
where the host has the signed-in user.

**SetSecurity.** A DACL set on a child is stored and reads back with the inherited ACEs kept after it, as on Windows;
the control is 0x8004 where Windows gives 0x8404 (auto-inherited, set by advapi32's `SetNamedSecurityInfo`). With
advapi32 d1ef15ca (`claude/wo-autoinherit`) the rows equal the host's at both widths, for a protected directory, an
inheriting one and a file below it: 0x8404, explicit ACEs first, then the parent's (`host-win11-setnamed-inherit-20261212.txt`,
`wine-woai-s0-20261212.txt`). An earlier build of that branch kept the combined ACL's unused space; three levels deep the
file fell back to the mode, most likely because its value (about 6 KB by the sizes) outgrew ext4's one-block attribute
limit (the row "larger than the file system allows" below; the journal was not collected in that round). The trimmed
ACL avoids it.

**Fallbacks.** Each reads back the descriptor made from the mode, as the shipped server does, and logs one line to the
journal:

- Unix `chmod o-x` on the directory and `chmod g-w` on the file: fallback; `chmod` back: the stored descriptor again;
- `attrib +r` (ntdll removes the write bits): fallback; `attrib -r`: the stored descriptor again;
- `cp -a` of a directory with a stored descriptor: the copy (new inode) falls back, the original is unchanged;
- one byte of the stored value changed (a forged attribute): fallback ("not a valid stored descriptor");
- as `wineuser` (the user's server has no key): `CreateDirectoryW` with a descriptor reads back as made from the mode,
  and no attribute is written.

**Enforcement unchanged.** `check_object_access` uses `obj->sd`, which `file_get_sd`/`dir_get_sd` keep as the
descriptor made from the mode; the stored one is only returned to `get_security_object`. The other callers of the
attribute are `SetSecurity` (the before-image) and `create_file` (the parent, at creation of a new name only). Wine's
own tests with the base server and the new one, same tree and root prefix (stored descriptors off there, since it is
not session 0): `advapi32:security` 4 failures, `ntdll:file` 8, `kernel32:file` 7, at both widths, the same failing
lines with either server.

**Cost of creating files without a descriptor.** System calls of session 0's server during a burst of 1000
`CreateFileW(CREATE_NEW)` + `CloseHandle` + `DeleteFileW` (strace -c), in a directory without a stored descriptor:

| | 64-bit | 32-bit |
|---|---|---|
| shipped | 45985 (openat 2019, newfstatat 3025, fstat 2037, close 2032) | 50835 (2064, 3068, 2116, 2092) |
| new | 46967: the same, plus `getxattr` 1000 | 51849: the same, plus `getxattr` 1000 |

So a create without a descriptor costs one `getxattr` on the parent (answered `ENODATA`) in session 0, and nothing in a
user's server; nothing is written. Under a parent with a stored descriptor the same burst adds per create the
`fstatat` of the new name, the parent's trusted read (`openat`, `fstat`, two `fgetxattr`, `close`) and one `fsetxattr`.

Timings (µs per create, median of 5 runs of 3000 creates, session 0; shipped before, new, shipped after):

| Round | 64-bit | 32-bit |
|---|---|---|
| 4 (first build) | 917 / 782 / 768 | 863 / 704 / 748 |
| 5 (final build) | 857 / 782 / 698 | 752 / 732 / 707 |

The run-to-run spread (600-1000 µs within one series) is larger than any difference; the new server lies between the
two shipped series. Under a stored parent, 1000 creates took 320 µs (64-bit) and 396 µs (32-bit) per create against
293-331 µs for the same burst without one.

## Directories created component by component (2026-12-13)

A directory path created one component at a time, the intermediate parents with NULL security and only the last
component with a protected descriptor whose ACEs are all OI/CI (SYSTEM and Administrators full, a service-style SID
0x1301bf, Backup Operators `GENERIC_READ`), then created again over existing directories (SPP reviewer's WO-B check: only
the leaf gets the descriptor, an existing directory is left alone). LocalService (`LS`) stands in for the service SID.

Scenarios (`sdprobe` `mkdir`/`mkfile`/`setdacl`/`show`), on the host as the signed-in user and in session 0 in the lab:

1. `wosd-lf`, `a`, `a\b` with NULL security, then `a\b\leaf` with
   `D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;LS)(A;OICI;GR;;;BO)`; `a` and `a\b` read back afterwards;
   `leaf` created again with `D:(A;OICI;FA;;;WD)` and `a` created again with the store descriptor; in the lab also a
   file and a directory in `leaf`.
2. Generic rights: a directory created with `D:P(A;OICI;GR;;;BO)(A;CIIO;GA;;;BU)(A;;GW;;;AU)(A;OICI;FA;;;SY)`; the
   same DACL set with `SetNamedSecurityInfo` and `PROTECTED_`; a DACL with generic rights and an `OINP` ACE set without
   a flag on a directory and on a file under a parent with `(A;OICI;FA;;;WD)`.
3. Children of a protected parent (`P`, `PAI`, no flag, `AI` only; and five parents mixing generic and plain ACEs).

| Check | Windows 11 | Wine 1219 | Wine `claude/wo-store-generic` |
|---|---|---|---|
| `leaf` | 0x9004 (the `AI` of `PAI` is not kept), the four ACEs 0x03 | same | same |
| Backup Operators `GR` in `leaf` | mapped: 0x120089 | **0x80000000** | 0x120089 |
| Parents created with NULL security | inherited from `C:\ProgramData` (0x8404, 0x13/0x10) | made from the mode (0x8004, 0x03) | same as 1219 |
| `leaf` or `a` created again | 183, descriptor unchanged | same | same |
| File / directory in `leaf` | | 0x8004, the four ACEs 0x10 / 0x13 | same, Backup Operators 0x120089 |
| Created with generic rights | mapped in place; inherit-only ACEs keep them (`CIIO GA` stays 0x10000000) | not mapped | equal to Windows |
| `SetNamedSecurityInfo` with generic rights | an inheritable ACE is split: mapped, flags 0, then an inherit-only copy with the generic right (0x0b; `OINP` gives 0x0d); a plain ACE is mapped; on a file only the mapped ACE | kept as given | equal to Windows, with and without `PROTECTED_` |
| Children of a protected parent | 0x8004, inherited ACEs 0x10 / 0x13 | same | same |

The intermediate parents are the one row that still differs, and it is step 1's design: a directory created without a
descriptor under a parent without a stored one (here `C:\ProgramData`) reads back from its mode.

One host row is not explained and not reproduced: when the parent's inheritable ACEs grant the (non-elevated) creating
user nothing, the new file came back protected (0x9004) with the inherited ACEs as explicit ones (flags 0), in two of
the five mixed parents (`host-win11-store-inh2-20261213.txt`). In session 0 the creator is SYSTEM, whom these DACLs grant full
access, so the lab rows do not meet this case.

Fix (Wine `claude/wo-store-generic` 5f74215a, off development d23375ac): `server/stored_sd.c` maps generic rights in a
supplied DACL's ACEs that are not inherit-only; `dlls/advapi32/security.c` (`add_explicit_aces`, `explicit_dacl`) splits
or maps the new ACEs on both `SetSecurityInfo` paths. 64- and 32-bit rows are identical, and every row but the
intermediate parents equals the host's. `advapi32:security` (root prefix, both widths): the same 4 failures (B274).

Rows: `docs/probe-results/host-win11-store-{leaf,gen,gen2,inh,inh2}-20261213.txt`;
`wine-store-round12-s0-20261213.txt` (the 1219 server), `wine-store-round13-s0-20261213.txt` (the server fix, 1219
advapi32), `wine-store-round14-s0-20261213.txt` (both fixes).

## Modes without the owner's read or write bit (B292, 2026-12-16)

Linux checks the inode's mode for `user.*` attributes, also for the owner and through an open descriptor: without the
owner's write bit `fsetxattr` and `fremovexattr` give `EACCES`, without the read bit `fgetxattr` does. So the descriptor of
a file with an empty or deny-all DACL was never stored (6 of 16 writes in the `advapi32:security` trace), could not have
been read, and an older one for the same mode could not be removed.

- **Set:** the first `fchmod` keeps the owner's write bit, the descriptor is written bound to the final mode, and the last
  `fchmod` sets that mode. A file without the bit already, and a new file, get it for the write only.
- **Read:** a file without the owner's read bit whose attribute list has `user.WINESD` gets the bit for the read only.
- **A failed write** is logged and the mode's descriptor is read back. If an older descriptor can then not be removed and
  would still be taken for the file's, `SetSecurity` fails (access denied).

What is lent: the owner's read or write bit, never a group or other bit, on files and directories session 0's account owns.

Who can see or use the window:

- Session 0's programs: their opens go through the one server, which handles a request at a time. Native code of that
  account that opens the path itself can get in, and could as well `chmod` the file.
- Users' servers on the shared machine root run under other accounts. They can see the owner's bit in `stat` for a moment
  and gain no access from it.
- A directory watch sees two attribute events for each query of a locked file, reported as ATTRIBUTES and SECURITY changes.
  A session 0 program that watches for those and queries the file in response would loop; none is known.

**A server killed in the window** leaves that one bit behind. The next read-back finishes the change when everything else
of the binding and the MAC are right and the file has more than the descriptor was written for either exactly the owner's
read bit, or exactly the owner's write bit on a mode without the read bit. Clearing the read-only attribute adds both bits,
or the write bit to a file that has the read bit, so it is never taken for a leftover. A native `chmod u+r` is, and is undone.

Accepted limits (Session 0 review, 2026-12-16):

- Recovery is on read-back, not on open: until then session 0's programs can open the file by its mode. Checking at open
  would cost every open of session 0 an attribute probe, and the file is already open in Linux when the server can check.
- A file left with the write bit only (0200, killed during a write) cannot be opened for READ_CONTROL by name, so a read-back
  by name does not reach it (measured: error 5). To be tried again if owners get READ_CONTROL and WRITE_DAC on their files.
- The write bit left on a file whose final mode has the owner's read bit (0444 left at 0644), or both bits left by two kills:
  not recognized, the descriptor is ignored and the mode's one read back.
- A server killed during a create before the attribute is written: there is no descriptor to recover from.

Test: suite section `s0_stored_sd` (`scripts/probe-stored-sd.c` mode `locked`; its rows are the same on Windows 11 at both
widths). The kill was run in the lab with strace's `inject=fchmod:signal=SIGKILL`, at a create's and at a read-back's last
`fchmod`.


## Results, step 3 (2026-12-26)

Wine branch `claude/sandbox-sd-step3` (from `claude/sandbox-files` d41523f8), six commits: dc00d02c (version 2, users'
servers store), b28e75bc (the one place: `stored_sd_inherited`), 51f98497 (trust by ownership), f3d6d509 (labels, Low is
confined), ac1f1de1 (moves and links, the key), a4d82943 (known folders). Lab: wexcopilot, a prefix of root, both widths.

**Unchanged for ordinary programs.** advapi32:security keeps its 4 old failures (the `CreateFile error 0` rows at 4433, 4442,
4452, 4485), ntdll:file 8, kernel32:file 7, userenv 0. 23 `todo_wine` rows of advapi32:security now pass (a DACL set by an
ordinary program reads back as set) and lost their `todo_wine`.

**Confined tokens.** `test_stored_sd_confined` (a folder granting Everyone modify, a restricted token) passes in Wine and on
Windows 11 (19 of 19 at both widths). `test_low_integrity_files` (the parked commit's rows, measured on Windows 11) passes with
the labels in the stored descriptor. Its new rows (a file moved and a file hard-linked into a Low folder stay Medium) and
`test_stored_sd_key` (a token restricted to the user may not read, delete or replace the key) fail without the server change and
pass with it. Without the change the key was deleted and replaced in the test prefix.

**Files without an attribute** (`scripts/lab/stored-sd/walk.sh` with `walkprobe.c`, a token restricted to Everyone, a folder granting Everyone
modify, inherited): a file Linux made in the folder, and one two levels down, may be written (the folder's grant); a file with
a forged attribute, a file with a second link, and a file outside the folder may not (the mode's descriptor, mode 644).

**Known folders** (`scripts/lab/stored-sd/known-folders.sh`). After `wineboot -u`, LocalLow, Temp\Low and INetCache\Low carry the stored descriptor, Temp and Documents
none. Then LocalLow replaced by a link to another folder, a package's `AC\Temp` as a junction (`mklink /J`) and another's as a
link to Documents, and another logon: the link's target and Documents have no attribute (Documents' attributes unchanged), both
`AC` folders are labelled, neither `Temp` entry is followed. `test_low_known_folders` (LocalLow Low OI CI, Documents without a
label) and the AC label after `CreateAppContainerProfile` pass at both widths. The folders keep their DACL (their valid stored
one, else the mode's) and get only the label: no DACL of them was measured.

**Differences from the design text.**
- Trust by ownership accepts session 0's account as the owner only. The machine root's permission pass gives standard files
  root or `admins_user` as owner, so what the installed Edge shows decides whether those owners count too: the getfacl/stat of
  `Edge\Application`, `id` and `/proc/PID/status` of a user's server on an installed 1274 are still owed (Edge check slot).
- A descriptor whose label is all it has (a folder that passes on a label and no DACL ACE) takes its DACL from the mode wherever
  it is stored or judged; a descriptor without a DACL is never judged as it is.
- Found in passing: Wine's `GetFileSecurityW` asks for no right for `LABEL_SECURITY_INFORMATION` (Windows needs `READ_CONTROL`),
  so it fails on files; the tests read labels with `GetKernelObjectSecurity`. Not changed here.

**Rework after the measurement (2026-12-26, 2aff2f09).**
- Measured on an installed 1274 (overlay of `b1274a-base-uefi`): the machine root `/var/lib/wineexplorer/machine` is
  `root:wexsys` 2775 with the default ACL; `drive_c`, `Program Files`, `windows` and their files are `admins_user`'s
  (`wexadmins`, uid 996) with group `wexsys`, 2775 and 664, access ACL `group:wexsys:rwx`; the builtin modules are links
  to root's files in `/usr/local/lib/wine`. The user's server runs as the user with the system group and `admins_user` as
  its saved ids (`Uid: 1001 1001 996 1001`, `Gid: 1001 1001 985 1001`); the account `wineuser` is in `sudo` and `users`, not
  in `wexsys`. So the first rule (owner wexsys only) would have trusted none of them: the owner rule is now root,
  `admins_user` or session 0's account, the one in `sysrun.c` (`sysrun_is_trusted_owner`), on a volume of this system
  (`is_owner_known`). The ACL rule held as written.
- Read-only: the write bits are no longer part of the binding (ntdll sets the attribute with `fchmod` in the client, which
  the server does not see). Any other mode change, also a Linux program's, still ends the descriptor, and the file is then
  judged by the mode, never by what the folder would give. Row added to `test_stored_sd_confined`.
- One implementation each: `sd_get_label()` reads labels and `label_policy_denied()` says what a label refuses, for every
  object and for files (token.c); `sd_check_new_object` and the file check share `token_may_label`; the walk up the folders
  (`stored_sd_inherited`) and the reading of the attribute (`read_stored_sd`) were single already.
- Tests unchanged at both widths: advapi32:security the 4 old failures and the lab-only 4412, ntdll:file 8, kernel32:file 7.

`scripts/test_b3_machine_root.sh`: 24 rows pass, `b3_stored_descriptor_removed` among them.

**Review of step 3 (2026-12-26).**
- C1: a move or hard link into a folder that has no attribute but inherits from one above (a folder in `LocalLow` made before
  step 3) stored nothing, and the document was then judged by `LocalLow`. `stored_sd_before_move` now asks the walk itself
  (`stored_sd_above`), the one `stored_sd_inherited` uses. Test rows in `test_low_integrity_files`: a folder made below the Low
  one before it got its label; a file moved there and one hard-linked there (the old name deleted) stay unwritable for Low.
- S1: `stored_sd_inherited` takes only the first folder from the text of `/proc/self/fd`, believes it when its entry of that
  name is this inode, and goes up from there by `..` (no rename under the walk can swap a folder).
- S2: one question of the group database, `account_in_group()` (accounts.c), used by the account map, the administrator check
  (`user_is_administrator`) and trust by ownership; its list grows as needed.
- S3: `setup-machine-root.sh` also removes the attribute where the access ACL changed (permission pass and Group Policy
  stores).
- Lab (wexcopilot, root's prefix, both widths): the two new rows fail on the server before the change ("moved below write",
  "linked below write") and pass with it; advapi32:security otherwise the same 4 old failures and the lab-only 4412,
  ntdll:file 8, kernel32:file 7, the known folders as before. `test_b3_machine_root.sh`: 25 rows pass, the new
  `b3_stored_descriptor_removed_on_acl_change` among them (owner, group and mode stay; only the named user's ACL entry goes).
- C2: the access ACL was read with `fgetxattr`, which fails with `EBADF` on the O_PATH descriptor a confined open pins: trust
  by ownership refused every machine file at an open (Edge\Application included), and the walk took the error for "no ACL".
  `get_access_acl()` is now the one reader (`path_fd_name`, else `fgetxattr`, as `get_attr`), with three answers: there, none
  (`ENODATA`, `ENOTSUP`), not known; not known is not trusted and ends the walk. Root's lab prefix cannot show it (a root
  server never trusts by ownership): owed on the installed 1275, as an ordinary user under the launcher, before the Edge start:
  a file of session 0's account, 664, group wexsys, access ACL `group:wexsys:rwx`, with a stored descriptor that grants a
  restricted token reading, opened for reading by a restricted token (accepted); the same with a named user in the ACL (not
  trusted).

**Still owed.** advapi32, shell32 and msi as an ordinary user (not root) on an installed system; the create cost (the
bench waits for the timing lock).
