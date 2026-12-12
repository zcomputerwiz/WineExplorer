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
- the binding: `st_dev`, `st_ino`, `st_uid`, `st_gid`, and the permission bits (`st_mode & 07777`) the server set or
  checked when it wrote the attribute, plus a SHA-256 of the self-relative descriptor `mode_to_sd` gives for them (the
  "underlying" descriptor, Samba's v3 hash);
- a MAC over the header and the descriptor (below);
- the self-relative descriptor (owner, group, DACL, control; no SACL in the first step).

Only the server writes it: at creation (`create_file` with a supplied or inherited descriptor) and in
`set_file_security` / `set_fd_security`. ntdll never writes it, and no Windows API exposes it, like the existing
internal attributes `user.DOSATTRIB` (ntdll) and `user.WINEREPARSE` (ntdll and server). If extended attributes are ever
exposed as NT EAs, `user.WINESD` must be excluded from that listing.

The server writes it only when the descriptor differs from what `mode_to_sd` would give: a file created with no
descriptor in a directory with no stored descriptor gets no attribute, so the common path is unchanged. When the server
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
| Staleness check | v3: SHA-256 of the SD mapped from the underlying file; v4 adds a hash of the POSIX ACL blob; on mismatch the underlying SD is returned and the blob is not rewritten | the same idea: the binding (inode, owner, group, mode) and the SHA-256 of `mode_to_sd`; on mismatch `mode_to_sd` is returned, the attribute is left alone, the event is counted |
| Missing attribute, read error, no xattr support | falls back to the underlying SD | the same |
| Unparseable blob | the read fails | falls back (an attribute anyone with write access can set must never make a query fail) |
| Namespace and writer | `security.`, written as root (`become_root`) | `user.` (the server is not root), so a MAC is needed (below) |
| Integrity | none beyond the hashes; the namespace is the protection | HMAC with a machine key (session 0) |
| Use | enforcement and read-back (smbd checks access against the stored ACL) | read-back only; enforcement stays by mode (owner, 2026-12-12) |
| Setting an ACL | maps to POSIX first, then re-reads and stores with new hashes | the same order: `sd_to_mode`, `fchmod`, then the attribute bound to the new mode |
| Rename | nothing; the xattr moves with the inode | the same |
| Size | reads grow to 64 KiB; no write check | stored only if it fits; otherwise not stored, logged once |
| Inheritance at create | smbd computes the child's SD from the parent's stored one and stores it | the same, from a valid stored parent only (step 2) |

### Meeting "no generic xattr trust" (E1_S18_REVIEW, hive/profile files row)

`E1_S18_REVIEW.md` accepts registered inode descriptors and rejects arbitrary user xattrs (`e1s_profile.c`'s
`user.WEX_E1S13_SD` is trusted only for inodes the server registered). The stored descriptor follows the same line:

1. **Namespace and name.** Only `user.WINESD`, version 1. Any other name, or another version, is ignored.
2. **Who can write it.** On Linux any process with write access to the inode can set a `user.` attribute (for a
   directory with the sticky bit, only its owner). So a native process of the same Unix user can forge one. The server
   therefore trusts an attribute only when all of these hold, and otherwise ignores it:
   - the binding matches the inode now (`st_dev`, `st_ino`, `st_uid`, `st_gid`, permission bits): a copy (`cp -a`
     keeps xattrs on a new inode), `chown`, `chmod` or a restore from backup invalidates it;
   - `sd_to_mode` of the stored DACL gives the current permission bits for that owner and group: the stored descriptor
     can never claim access the mode does not give, nor deny access the mode gives;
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
   caller. The server counts fallbacks for an invalid attribute (not for a missing one) and logs the first per inode at
   `WARN` (server debug channel `security`), so stale attributes can be found. The warnings are also rate-limited
   across inodes (a fixed number per minute, then one summary line with the count), so restoring many files cannot
   flood the log.

### Enforcement stays by mode

`check_access` and the open path keep using the mode and the Unix owner and group, as now. The stored descriptor is used
for `get_file_security` / `NtQuerySecurityObject`, `GetEffectiveRightsFromAcl` on what is read back, and inheritance at
creation (below). It never grants or denies an open. A descriptor that cannot be expressed in mode bits (a service SID
with 0x1301bf) is stored for read-back and approximated by `sd_to_mode` for enforcement, as now; the approximation is
documented per case (the service runs as wexsys and so gets the owner bits).

This means the Windows result "the caller with no ACE gets 5 for a child" is still not reproduced: Wine lets the owner in.
Closing that needs enforcement from the stored DACL, which is a separate decision (it would make an unprotected xattr
security-relevant, and the trust rules above would then have to be strict for user files too).

### Inheritance at creation

When a directory has a valid stored descriptor, a child created without a descriptor gets the parent's inheritable ACEs
(container-inherit for directories, object-inherit for files; `INHERITED_ACE` set; inherit-only handled as Windows does)
through the existing `RtlNewSecurityObject`-style code the server uses for other objects, and that result is stored on
the child if it differs from `mode_to_sd`. The child's mode is `sd_to_mode` of the result, as for a supplied descriptor.

### What goes stale, and how it is detected

| Event | Effect | Detection |
|---|---|---|
| `cp` without `--preserve=xattr` | no attribute on the copy | fallback (missing) |
| `cp -a`, `rsync -X`, `tar --xattrs` restore | attribute on a new inode | `st_ino`/`st_dev` mismatch, fallback, counted |
| rename or move within the file system | same inode, attribute kept; inherited ACEs from the old parent stay | none needed: Windows keeps the descriptor on a same-volume move too |
| move across file systems | copy + delete: as `cp` | as `cp` |
| `chmod`, `chown`, `chgrp` (Unix side) | binding no longer matches | fallback, counted |
| an editor that saves by writing a new file and renaming it | new inode, no attribute | fallback (missing) |
| `setfattr` by the same user | MAC fails (or, with the user's key, a forgery limited by the mode check) | fallback, counted |
| hard link | same inode, same attribute | correct |
| file system without `user.` xattrs (some tmpfs, vfat, NFS without xattr) | `fsetxattr` fails with `ENOTSUP` | not stored; today's behaviour |
| descriptor larger than the file system allows (ext4: one block) | `E2BIG`/`ENOSPC` | not stored, logged once |

### Cost

- Open: none. The open path does not read the attribute.
- Create without a descriptor: one `fgetxattr` on the parent (usually `ENODATA`, a few hundred ns); nothing written.
- Create with a descriptor, or under a parent with a stored one: the parent read, one `fsetxattr`, one MAC (HMAC-SHA256
  over a few hundred bytes, about 1 µs).
- Query: one `fstat` (already done) and one `fgetxattr` + MAC check per `NtQuerySecurityObject` on a file. Results are
  not cached in the first step.
- `SetSecurity`: one `fsetxattr` + MAC, after the `fchmod` the server already does.

### Steps if approved

1. Server: write and read `user.WINESD` for directories and files with the trust checks above; machine key in session 0
   only (user files fall back) — this covers SPP's and installers' machine-owned stores.
2. Inheritance from a stored parent at creation.
3. Per-user keys for user-owned files.
4. Tests: the WO-B rows (exact DACL, 0x9004, children 0x13/0x10), a `chmod` from Unix (fallback), a forged attribute
   (fallback), at both widths, in session 0 and as a user.

### Owner's answers (2026-12-12)

- Enforcement from the stored DACL (the child-create 5 above): no. Enforcement stays by mode.
- Per-user keys: later, as step 3. Until then user-owned files fall back to `mode_to_sd`.
- Caching verified results: not in step 1; one `fgetxattr` and MAC check per query.
