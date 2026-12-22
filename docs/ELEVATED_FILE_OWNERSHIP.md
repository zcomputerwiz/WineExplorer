<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Files that an elevated program makes belong to Administrators (BXSRV-25)

Status: design draft 1, 2026-12-22, for the Session 0 reviewer, then the Orchestrator. Nothing is built. A prototype of
the mechanism ran on wexgpo2 (section 4).

## 1. The problem

**Measured** (wexgpo2, Wine d696d2bb plus BXSRV-24's second change, `c7_msi`). An elevated per-machine MSI put `hello.txt`
into `C:\Program Files (x86)`. A program of the same administrator that was not elevated (medium integrity) then:

| Try | Result |
|---|---|
| open for writing, open for DELETE, change the DACL | allowed |
| rename another file over it | done |
| the same writes on files that setup made (owner root) | refused (5) |

The file is `wexadm wexsysc2 0664`: the elevated program's server has the user's uid, so Linux makes the user the owner,
and for a file open the Linux mode decides. On Windows the owner is Administrators and a limited program is refused.

**It gives SYSTEM, measured in two ways** (the reviewer's cases; harmless stand-ins that write down who they run as):

1. **A service's program, without any approval.** An elevated command put `svc.exe` into `C:\Program Files\WexB25` and made a
   service of it. A limited program of the same administrator copied another EXE over it. Session 0 then started the
   service: the other program ran, as `S-1-5-18` in session 0. A service that starts at boot needs nobody to start it.
2. **The cached package.** msi keeps an installed product's package in `C:\windows\Installer`, and nobody holds it open after the
   install. A limited program copied a changed package over it. At the next uninstall, which the administrator approves as
   usual, the added custom action ran as `S-1-5-18` in session 0. That is with the MSI host of B108; without it the
   action runs as the elevated user. `is_cached_package` lets a package in that folder pass without a hash.

Case 1 goes from the user's uid to session 0's, so the same-UID boundary that `ELEVATION.md` accepts does not cover it. By
reasoning, the same holds for a program that a second user or the user elevated runs later.

**The registry and services do not have the gap** (measured the same way). An elevated program made keys below
`HKLM\Software`, `CLSID`, `Uninstall`, `Wow6432Node`, a value in `Run`, and a service. Their owner is
Administrators; a limited program of the same user and a standard user get 5 for setting values, adding subkeys, deleting
and changing the DACL, and for changing, starting and deleting the service.

**The token is right already.** An elevated program's default owner (`TokenOwner`) is `S-1-5-32-544`, Administrators (B134). A
limited program's is the user. Only file creation ignores it.

## 2. The rule

As on Windows: **what a program creates belongs to its token's default owner.** For files that means:

- when the creating thread's effective token has Administrators as its default owner, **and**
- the new name is in the machine root,

the file or folder is made with the Linux account `wexadmins` as its owner. In every other case the user stays the owner.

- **Why only in the machine root.** A file that an elevated Notepad saves in the user's Documents belongs to Administrators
  on Windows too, but the folder's inherited entries still give the user full control. Here the Linux owner is what gives
  the user control, so a foreign owner would take the file away from them.
- **What counts as the machine root:** the folder that the name goes into has the system group (`wexsys`) as its group and
  the setgid bit. `setup-machine-root.sh` gives every folder of the tree both, and Linux passes them on. A user cannot
  make such a folder: they are not in that group. The test is on the opened parent folder, not on the path's text.
- **SYSTEM in a user's session** (a session service of the system role) has Administrators as default owner too, and follows
  the same rule. Session 0's own files belong to its account already; nothing changes there.

`security_unix_uid_to_sid` maps `wexadmins` to Administrators, so programs see the owner they would see on Windows. (Root, the
owner of setup's files, reads as Anonymous today; it should read as Administrators as well. A separate line in the same
function.)

## 3. How: the server switches its file system uid, as it switches its group

Today the launcher `wex-sysrun` is setgid `wexsys`. The user's server starts with that group, drops it at once and keeps it as
its **saved** gid; around each file operation for an elevated program it raises the effective gid (`sysrun_raise`). All
creation of files and folders in the server goes through two of these functions, `sysrun_open` and `sysrun_mkdir`.

The same with a uid:
1. A system account **`wexadmins`**: no login, no home, no process ever runs as it, and it owns nothing but what elevated
   programs create. **Not** session 0's account: that one owns the machine's secrets and hives, and a server that could
   become it could read and signal them.
2. The launcher becomes setuid `wexadmins` as well as setgid `wexsys`. Not setuid root: the launcher never has more than
   these two.
3. The server drops both at its start (`sysrun_init`) and keeps `wexadmins` as its **saved** uid.
4. For a creation that section 2 names, it raises the group and sets its **file system uid** (`setfsuid`) to `wexadmins`, creates, and
   drops both. The file is never the user's, not for a moment.

`setfsuid` and not `seteuid`: only file access changes; who may signal the server does not.

**Who else sees the saved uid:**
- A program the server or the launcher starts: `exec` copies the effective uid into the saved one, so it is gone (measured).
- `wex_sysrun_peer.h` (session 0, wexhost, the bridges) requires all four uids of a server to be the user's. It must require the
  saved uid to be `wexadmins` instead, for servers. That is one more thing an impostor cannot have.
- The server stays non-dumpable through each change (B106's `set_egid` holds the signals and sets the flag again; the new
  function does the same).

**What the server could do that it cannot today:** write and chmod the files `wexadmins` owns. It can write them already
through the group, like the rest of the machine root. So the trust in the user's server does not grow.

## 4. The prototype

`proto.c` on wexgpo2 (ext4): a launcher with both bits, a "server" that keeps both ids saved, throwaway accounts.

| | Group only (today) | Group and owner |
|---|---|---|
| The file's owner | the user | `wexadmins` |
| A Linux program of the user writes it | **written** | refused |
| It renames another file over it | refused (the folder is setup's) | refused |
| 20,000 files, three rounds | 246, 258, 251 ms | 278, 271, 352 ms |

So 13 to 100 ms more for 20,000 files, against a real installer's many seconds. That is system calls only, not a Wine
program's whole creation; step 1 measures that.

Through a descriptor of such a file, as the user (what `ntdll` does in the program itself):
- writing works;
- **setting the times and the mode fails** (`EPERM`), and an extended attribute too (`EACCES`). Raised in the server, times and
  mode work; the attribute was not tried raised.

## 5. What has to change with it

- **C1. Times, the read-only attribute, extended attributes.** `ntdll` calls `futimens`, `fchmod` and `fsetxattr` itself
  (`unix/file.c`), and every installer sets file times. On `EPERM` or `EACCES` it asks the server, which does it raised, for
  a handle that has `FILE_WRITE_ATTRIBUTES`. The server's own `fchmod` calls (`sysrun_fchmod`, `fd.c:3256`) raise the uid when the
  file is `wexadmins`'. How files of setup's (root) behave there today is to be measured in step 1: they cannot be chmodded
  by the user's server either.
- **C2. Opening a locked file.** An elevated program that gave a file "Administrators only" gets mode 0600 or 0660. The group
  opens the second; for the first the open is tried again as `wexadmins` when `EACCES` comes back (next to `open_for_owner`).
- **C3. Files that native code makes in an elevated program** (a Unix library that calls `open` itself) stay the user's. Step 1
  lists those that write into the machine root. Each goes through the server or gets a reason why not.
- **C4. `setup-machine-root.sh` and the packages:** the account (`sysusers`), the launcher's owner and mode, and the ownership pass:
  it sets `root:wexsys` on the whole tree at every run and may go on doing so, since root is as good an owner.

## 6. What is not solved by it

- **N1. A file moved into the machine root keeps its owner.** An installer that unpacks into the user's Temp and then renames the
  result into Program Files leaves the user's file there. The same for a hard link. As far as I know Windows has a weaker
  form of this: a file moved within a volume keeps its descriptor, with the user's full control from Temp. To be measured on
  Windows before deciding. Choices:
  (a) as Windows, whatever the measurement says; (b) for an elevated program, `ntdll` copies instead of renaming when the source is the
  user's and the target is in the machine root, so that the new file is `wexadmins`'. I lean to (b) for files; for whole folders
  it is a tree copy, and I would log those first to see whether any installer does it.
- **N2. An elevated installer that runs programs from the user's Temp** is open while it runs, as on Windows. For msi it is closed
  (BXSRV-24).
- **N3. A program of the same user that attacks the elevated program itself** (one uid, `ELEVATION.md`). This design does not
  separate the processes, only the files they leave.

## 7. What may break

| Case | Windows | Here afterwards |
|---|---|---|
| A program rewrites its own files in Program Files without elevation | refused (UAC virtualisation is a separate question) | refused; works today for whoever installed it |
| An installed program writes to its folder in `C:\ProgramData` without elevation | Users may add files to such folders, and own what they add | **refused, where it works today for the installer's user: question Q1** |
| Uninstall, repair, update by any administrator, elevated | works | works, through the group, and as `wexadmins` for locked files |
| Per-user installs, the user's own folders | the user's | the user's: outside the machine root |
| A second administrator | the same owner, Administrators | the same: one account for all |
| `C:\windows\temp` | an elevated program's files are Administrators' | the same; the user's programs can no longer swap them |
| An account is deleted | nothing | better: installed files are no longer left with a dead uid |
| Disk quotas, backups by user | n/a | installed programs no longer count for, or are found under, the user who installed them |
| Paths that look at the Linux owner: `e1s_profile.c`, B300 (`file_owner_rights`), `stored_sd.c`, wexhost | n/a | to be read in step 1, each with its answer |

**Q1, `C:\ProgramData`.** Proposal: folders made there with Administrators as owner get mode 1777, unless the program sets a DACL. The
sticky bit gives what Windows' defaults give: everyone may add files, and only the owner changes or removes them. The
folder `ProgramData` itself gets `2775` from `setup-machine-root.sh` (read, not measured), so a limited program cannot add to it at all, which is stricter than Windows. Both
together, or only the first?

## 8. Files already installed

Fresh installs are enough, by the owner's decision of 2026-12-21. A repair is easy all the same: running
`setup-machine-root.sh` again gives the whole tree to `root:wexsys`. It cannot tell whether a file was changed before.

## 9. Steps

1. Measure and list, no product change: a Wine program's creation of 20,000 files; what elevated programs do today with
   root's files (times, read-only, attributes); native code that creates files in the machine root (C3); every place that
   compares a file's uid. On Windows, with own files only: a file and a folder moved from Temp, a hard link, the default
   entries below `ProgramData`.
2. The account, the launcher, the server's drop, the peer test. No file changes its owner yet.
3. Creation (section 2), the SID mapping, C1 and C2.
4. N1 and Q1 as decided.
5. The full suite, an image, and real installers: Edge, Office, an NSIS, an Inno and a WiX one, each installed, updated, repaired and
   removed.

Each step goes to the reviewer on a branch of its own. It touches every elevated program, so it gets a batch of its own.

## 10. Tests

- **T1, the measurement of section 1:** a limited program against an installed file: write, delete, DACL change, rename over it; the
  same for a folder, and for a new file in an installed folder. All refused.
- **T2,** the same by a Linux program of the user.
- **T3, who runs it afterwards:** the limited program tries to change a service's program, a cached package, and a program that
  then runs elevated and for a second user: the original runs each time. The first two run changed today (section 1).
- **T4,** what must go on working for an elevated program on such a file: write, times, read-only, attributes, rename, delete,
  "Administrators only" and opening that again; the same as another administrator.
- **T5,** the user's own files from an elevated program (Documents, a per-user install): still the user's.
- **T6,** no moment as the user: the folder is watched while an elevated program creates 1,000 files, and no file is ever seen with the
  user's uid.
- **T7,** the owner as programs see it: Administrators.
- **T8,** session 0 refuses a server without the saved uid; a program started by the server has none.
- **T9,** the time for 20,000 files, before and after.
- **T10,** plain Wine and `WEX_ELEVATION=0`: unchanged.
- **T11,** `C:\ProgramData` as Q1 is decided.

## 11. Rejected

- **`chown` after creation** by root or session 0: the file is the user's for a moment, and a descriptor opened then stays good.
- **Session 0 creates the file and passes the descriptor** (the reviewer's first suggestion): right owner from the start, but a
  round trip for each file, no installs while session 0 is down, and session 0's own account would own the files, next to
  its secrets. If a saved uid in the user's server is not acceptable, this is the next best.
- **setup's ownership pass after each elevated install:** a window of the whole install, and nothing says when one ends.
- **The server refuses a limited token** and leaves the owner as it is: a Linux program of the user still can. It would also need a
  descriptor for every file that says who made it.
- **A server for elevated programs under another uid:** it would separate the processes as well (N3), but such a program could no
  longer reach the user's own files, windows and session. That is another design.
