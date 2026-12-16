# Inheriting from a folder its owner cannot read (BXSRV-3)

Design, 2026-12-16, for the Session 0 review. The server part exists as a prototype (Wine `claude/bxsrv3-inherit-unreadable`, on
B300); the client part is not proposed for now.

## What happens

In session 0 a new file or folder takes its access entries from the parent's stored descriptor (`docs/STORED_FILE_DESCRIPTORS.md`,
step 2). If the parent's owner may add to it but not list it (mode 0330, 0300), the server cannot read the parent's `user.WINESD`
attribute or open the parent `O_RDONLY`. It takes both refusals for "no stored descriptor", and the new entry gets the default mode.
That can give more access than the parent's entries do: Everyone gets read and execute where the parent passes on one user only.

**Who can get there.** Not an ordinary name. ntdll's `find_file_in_dir` lists the folder to look for another spelling of the name,
and returns `STATUS_ACCESS_DENIED` when it cannot, before the server is asked. The bug is reached with a name under `\??\unix\`
(`\\?\unix\` in Win32), which skips that search, or by a program that sends the request itself. The file owner must be session 0's account.

## Measured

`scripts/probe-inherit-unreadable.c`: ten parents, a file and a folder in each. Windows 11 as a standard user; Wine as LocalSystem
in session 0 with Unix names, in the machine root and in a plain folder. 64 and 32 bit agree everywhere.

| | Rows equal to Windows (of 20) |
|---|---|
| B300 build (4d8726fb with B292 and B293) | 3 |
| The same with the server change | 14 |

Windows inherits the same whether the creator can list the parent or not, also when listing is denied by an entry or the creator
has no `READ_CONTROL`. The six rows that still differ:

| Parent | Windows | Wine | Why |
|---|---|---|---|
| nothing to inherit (2 rows) | the token's default DACL | made from the mode | the stored descriptors' design, also under a readable parent |
| no traverse (2 rows) | created (bypass traverse checking) | refused | Linux needs the search bit to create; stricter, not wider |
| entries for files only: the new folder (2 rows) | created, nobody has access by its DACL | refused, **and the folder stays behind** | BXSRV-4, also under a readable parent |

With the change, the first of the files-only rows goes from "created with the default mode" to "refused", the same as under a
readable parent.

With ordinary names both builds print the same: nothing can be created in a folder that cannot be listed. After the creates every
parent has the mode and setgid bit it had before, and nothing about stored descriptors was logged.

## The server change

`server/stored_sd.c` only:

- `parent_may_have_sd`: a refusal to read the attribute (`EACCES`), or a root handle that is an `O_PATH` descriptor (`EBADF`), means
  "maybe" instead of "no". The trusted read decides.
- `parent_stored_sd`: when `O_RDONLY` gives `EACCES`, the parent is opened with `O_PATH`. `stored_sd_get` then does what B292 does
  for a file: only if the owner is session 0's account and the attribute is listed, it lends the owner's read bit, reads, checks the
  binding and the MAC, and sets the mode back. `path_fd_name` (B300) makes these calls work on the `O_PATH` descriptor.

An ordinary create costs nothing more. A create in such a folder costs two opens, the listing of attribute names and two `chmod`.

It needs `path_fd_name`, so it goes on top of B300. If B300 is not taken, that helper has to come with this change.

### Limits

- While the bit is lent, other processes of the same Unix account can list the folder. They own it and could lend themselves the bit.
- A server killed in between leaves the owner's read bit on the folder. `interrupted_mode` recognizes that and repairs it at the next
  read, as for files. Not tested for a folder.
- If the read still fails (no `/proc`, a bad MAC), the new entry gets the default mode, as everywhere in this design.
- The `EBADF` case could not be reached with ntdll: names relative to a handle are searched for too. It is there for a program that
  sends the request itself, and is untested.

## The client: leave it

Creating with an ordinary name in a folder that cannot be listed works on Windows and not in Wine, for every account, in stock Wine
too (BXSRV-5). ntdll could treat the refused listing as "no such name". But then `file` could be created beside an existing `File`,
where Windows reports a collision or opens the existing one. Refusing is the safer difference, and no program is known to need this.

**Order matters.** If the client is ever changed, the server change must be in first. Today the refusal in ntdll keeps every
ordinary program away from the wider mode.

## Test to add after the review

In suite section `s0_stored_sd`: the probe with Unix names at both widths, checking that the parents that cannot be listed pass on
their entries and nothing for Everyone, and that the parents' modes are unchanged.

## Questions for the review

1. Is the server change right as it is, on top of B300?
2. Is leaving the client alone right?
3. BXSRV-4 (a refused create leaves an entry nobody can open) also happens with ordinary names. Fix it next, before BXSRV-1?
