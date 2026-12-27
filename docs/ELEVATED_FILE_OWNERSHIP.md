<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Files that an elevated program makes belong to Administrators (BXSRV-25)

Status, 2026-12-22: steps 1 and 2 are done (step 2 has the Session 0 reviewer's final GO). Step 3 is built on
`claude/bxsrv25-step3`, with Q1 (`C:\ProgramData` as on Windows) as commits of its own; the whole suite, an installed disk with three updates and
the logons pass (section 12), and it has the Session 0 reviewer's final GO (Wine e7ab74a1, WE 79c3ae09). Not tested: real packages, a BIOS machine. Steps 4 and 5 are not built. The MSI host's batch (B108) waits for this.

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

As on Windows: **what a program creates belongs to its token's default owner.** A file or folder is made with the Linux
account `wexadmins` as its owner when all of this holds:

1. the creating process came over the launcher's privileged connection (`sysrun_process_privileged`);
2. (not looked at) the owner that the descriptor or the thread's token names: such a process's default owner is Administrators, and
   where a descriptor names somebody else the file is still Administrators', the safer side;
3. the folder that the name goes into is **in the machine root**: its group is the system group (`wexsys`) and its owner is `root`,
   `wexadmins` or session 0's account. The opened folder is tested, not the path.

In every other case the user stays the owner.

- **Why the folder's owner and not its setgid bit** (R2). The shared folders are 1777 without setgid, so a test for the bit would
  leave files there the user's. And a folder that a user makes inside a shared one inherits group and bit, and can be
  moved home: a test of those two would take it for the machine's. A user cannot give a folder to root or `wexadmins`.
- **Why only there.** A file that an elevated Notepad saves in the user's Documents belongs to Administrators on Windows too,
  but the folder's inherited entries still give the user full control. Here the Linux owner is what gives the user
  control, so a foreign owner would take the file away from them.
- **SYSTEM in a user's session** has Administrators as default owner too, and follows the same rule. Session 0's own files belong
  to its account already.
- **If the switch of the uid fails, the creation fails.** `setfsuid` reports nothing, so it is asked again what it is now. A
  file is never made as the user instead.

`security_unix_uid_to_sid` maps `wexadmins` to Administrators, so programs see the owner they would see on Windows. Root still reads
as Anonymous; below `drive_c` nothing is root's any more (C7).

## 3. How: the server switches its file system uid, as it switches its group

Today the launcher `wex-sysrun` is `root:wexsys`, setgid. The user's server starts with that group, drops it at once and keeps it
as its **saved** gid; around each file operation for an elevated program it raises the effective gid (`sysrun_raise`). All
creation of files and folders in the server goes through `sysrun_open` and `sysrun_mkdir`.

The same with a uid:
1. A system account **`wexadmins`**: no login, no home, no process ever runs as it. **Not** session 0's account: that one owns the
   machine's secrets and hives, and a server that could become it could read and signal them.
2. The launcher gives the server `wexadmins` as its effective and saved uid (R1, below).
3. The server drops the effective uid at its start (`sysrun_init`), as the gid, and keeps the **saved** one.
4. For an operation that needs it, the server raises the group and sets its **file system uid** (`setfsuid`) to `wexadmins`, works, and
   drops both. The file is never the user's, not for a moment. `setfsuid` and not `seteuid`: only file access changes;
   who may signal the server does not.

**The launcher (R1).** A program gets another uid by being setuid (it must then belong to that uid), by being root, or by a
capability:

| | Setuid `wexadmins` (draft 1) | Setuid root | **`cap_setuid` on a setgid file of root's** |
|---|---|---|---|
| Who owns the file | `wexadmins`: every user's server could change the program that all users start | root | root |
| A bug before the drop | worth `wexadmins` | worth root | worth root (it can become uid 0) |
| Afterwards | nothing left | nothing left | nothing left (measured) |
| Packaging | mode bits | mode bits | an extended attribute: survives tar and squashfs, **not a plain `cp`** (measured) |
| `sysrun_launcher_usable` (`st_uid == 0`) | must change | as it is | as it is |

**Chosen: the capability.** Against setuid root it has one advantage: the program never runs with euid 0, so what happens before the
drop (the dynamic loader, reading the configuration) does not write or open files as root. The launcher's first
statements in `main` set the uids and clear all capabilities; everything else comes after. If the attribute got lost, the
launcher fails with a clear message, and the server is not started: never one without the saved uid. The package's
`postinst` sets it, and the image build checks it.

Only the mode that starts a **server** passes the uid on. The loader modes (`wineboot-init`, the safe shell) drop it before
their `exec`.

**Who else sees the saved uid:**
- A program the server or the launcher starts: `exec` copies the effective uid into the saved one, so it is gone (measured).
- `wex_sysrun_peer.h` (session 0, wexhost, the bridges) requires all four uids of a server to be the user's. For servers it must
  require the saved uid to be `wexadmins`, and take either one as the file system uid, which changes during an operation. That
  is one more thing an impostor cannot have. Servers that the old launcher started are refused then: step 2 needs a
  restart after the update.
- The server stays non-dumpable through each change (B106's `set_egid` holds the signals and sets the flag again; the new
  function does the same).

**What the server could do that it cannot today:** chmod the files `wexadmins` owns, and set their times. It can write them already
through the group, like the rest of the machine root. With the launcher root's, the trust in the user's server does not
grow beyond that.

## 4. Prototypes and measurements

**The mechanism.** `proto.c` on wexgpo2 (ext4): a launcher with both bits, a "server" that keeps both ids saved, throwaway accounts.

| | Group only (today) | Group and owner |
|---|---|---|
| The file's owner | the user | `wexadmins` |
| A Linux program of the user writes it | **written** | refused |
| It renames another file over it | refused (the folder is setup's) | refused |
| 20,000 files, three rounds | 246, 258, 251 ms | 278, 271, 352 ms |

So 13 to 100 ms more for 20,000 files. That is system calls only; a Wine program's whole creation is below.

Through a descriptor of such a file, as the user (what `ntdll` does in the program itself):
- writing works;
- **setting the times and the mode fails** (`EPERM`), and an extended attribute too (`EACCES`). Raised in the server, times and
  mode work; the attribute was not tried raised.

**The launcher with `cap_setuid`:** the server has the ids `user user wexadmins user`, no capabilities, and cannot become root; the user
cannot chmod the launcher.

**Sticky folders** (1777, owned by `wexadmins`, with another user's file in it):

| | Group only | Group and `wexadmins` |
|---|---|---|
| remove the other user's file | refused (`EPERM`) | done |
| open it with `O_CREAT`, to read (`fs.protected_regular` on) | | **refused (`EACCES`)** |
| open it without `O_CREAT` | | opens |

**Today's behaviour in Wine** (step 1, `c7_msi`'s fixture, before any change; error codes, 0 is done):

| | Its own file | A file of setup's (root, 0664) |
|---|---|---|
| Elevated: set the times | 0 | **5** |
| Elevated: read-only, hidden, normal | 0 | **5** |
| Elevated: set the DACL | 0 | **5** |
| Limited: open with `FILE_WRITE_ATTRIBUTES` | | **0** |
| Limited: set times, attributes, DACL through it | | 5 |

- So an elevated program already cannot do to setup's files what Windows lets it do. C1 and C7 repair that as well.
- And R6 is right: a limited program gets such a handle on a file it may only read.

**A folder that an elevated program lets Users write** (`0x1301bf` for Users, in Program Files): mode 2770, owner the user. The user who made it
can add a file; another user gets 5. A folder with the default descriptor: 2775, the same results. So R3 is a fault today
too: such grants reach only the installer's user.

**The Linux ids of an elevated program** (started through the broker): uids all the user's; gids real the user's, **effective, saved and
file system the system group**. So its own Linux code can write to the machine root (see C6).

**A Wine program's creation:** 20,000 files with their times, in 200 folders: 4.8, 4.6 and 4.8 s (plain prefix). The switch of the uid
adds 0.3 to 2 percent. (20,000 files in *one* folder took 81 s, and 238 s for the next 20,000: each creation looks through the
folder for a name in another case. That is not this design's, but worth a row of its own.)

`fs.protected_regular` is 2 and `fs.protected_hardlinks` 1 in Debian's defaults.


**Windows** (Windows 10 19045 in the lab, 2026-12-22, a probe of our own; administrator with UAC on, elevated at high integrity, then limited
at medium):

| Made by the elevated program | Owner | The user's limited program afterwards |
|---|---|---|
| A file or folder made in Program Files, or copied there from Temp | Administrators | 5 for writing, times, DACL, rename, delete, and for adding files |
| A file **moved** there from the user's Temp, made by the user | the user | **may write it, set times, change the DACL, delete it** |
| The same, made in the user's Temp by the elevated program | Administrators | **the same**: the DACL came along and names the user |
| A folder moved there, and what is in it | as before the move | the same, and may add files |
| A hard link there to the user's file | the user | may write it, set times, change the DACL |
| A folder in `C:\ProgramData`, and a file in it | Administrators | may add files and folders, and owns them; 5 for the elevated program's file |

A limited program may also make files and folders in `C:\ProgramData` itself. Everyone may read all of it. So N1 is Windows' behaviour, and
Q1's proposal (anyone adds, only the owner removes) is what Windows does.

## 5. What has to change with it

- **C1. Times, the read-only attribute, extended attributes.** `ntdll` calls `futimens`, `fchmod` and `fsetxattr` itself
  (`unix/file.c`), and every installer sets file times. On `EPERM` or `EACCES` it asks the server. **The request checks the caller,
  not only the handle** (R6): it is done raised only when the current process is privileged. A handle with
  `FILE_WRITE_ATTRIBUTES` proves nothing: such an open is read-only for Linux, so a limited program should get one on any
  file it can read. The client names attributes and times; **the server works out the mode** from the file's own mode and the
  read-only attribute, and never takes mode bits from the client. Setuid and setgid on a file are never set.
- **C2. Opening a locked file.** An elevated program that gave a file "Administrators only" gets mode 0600 or 0660. The group
  opens the second; for the first the open is tried again as `wexadmins` when `EACCES` comes back (next to `open_for_owner`).
- **C3. Grants to Users (R3).** Installers often make a folder that Users may write. `sd_to_mode` turns an entry for Users or
  Authenticated Users into the owner's and the group's bits, never into the others'. It works today only because whoever
  installed the program is the owner; afterwards it would work for nobody. In the machine root these two SIDs (and
  Everyone, as today) give the **others'** bits. An entry for one named user has no place in a mode: it becomes a POSIX ACL
  entry when the SID is an account of the accounts map, else it is dropped with a warning in the log.
  **Files made inside such a folder (C3a):** the machine root's default ACL gives a new file "others: read", so a second user
  could add a file but not change the first one's. When the entry for Users is inheritable (as installers write it), the
  folder's **default ACL** gets the same bits for others. Files and folders made below then have them from the start.
  **Users may add but not remove (C3b, the review of step 3).** Linux' write bit on a folder also allows to remove and rename what others
  have in it. On Windows that takes `FILE_DELETE_CHILD` on the folder or `DELETE` on the file, and an installer often gives Users only the
  right to add, as `ProgramData`'s own entry does. Without more, every user could have put another EXE in the installer's place. So
  such a folder is **sticky** (`sd_machine_folder_bits`), unless the Users' entries give `FILE_DELETE_CHILD`, or `DELETE` to the files in it
  ("modify" does). A descriptor set later sets the bit or takes it away. When folders inherit the right to add, the folder has no
  setgid bit, which tells the server to open the folders made in it as well (Q1); else it has both bits, and they stay closed.
  Not covered: a folder that a *user's* program makes where files inherit write access without `DELETE`: other users can remove
  its files.
- **C4. Sticky folders (R4).** Removing or renaming another user's file there takes the folder's owner: `sysrun_unlink`, `sysrun_rename` and
  `sysrun_rmdir` raise the uid as well, under condition 1 and 3 of section 2. A disposition that may create (`OPEN_ALWAYS` and the like) first
  opens **without** `O_CREAT`, and creates with `O_CREAT | O_EXCL` only when there is no such file.
- **C5. The server's own `chmod` calls** (`sysrun_fchmod`, `fd.c:3256`) raise the uid under the same conditions.
- **C6. Native code in elevated programs** that creates files itself. An elevated program's Linux process has the system group
  (section 4), so such code can create in the machine root, and the file is the user's. (Draft 1's review expected the
  opposite.) The places in Wine, by reading: `ntdll`'s copy-on-write (`check_cow_break_symlink`, `unix/file.c:4409, 4429`), `unix/file.c:7712`,
  the two CUPS outputs and `mountmgr`'s folders. The translation cache in `unix/virtual.c` is in the user's home. The
  others are checked in step 3, whether they can point into the machine root at all. **The copy-on-write matters most
  (C6a):** it replaces Wine's own DLLs, and a DLL in `system32` that a user owns is loaded by every user's programs. It asks the
  server to make the file, and T1 tests it.
- **C7. `setup-machine-root.sh` (R5).** Its pass gives the tree to `root:wexsys` at every run and sets every other folder to 2775. Then an
  elevated program could not set times on an installed file, nor clean a sticky folder, and folders that Users may write would
  be closed. New: what is below the machine root's own folder, `drive_c` included, belongs to `wexadmins`, except the private files;
  the hives and the machine root's folder itself stay root's (the launcher and `wex-components.py` insist on that).
  **Modes that somebody chose stay**: the pass sets modes only on what it makes itself and removes setuid and setgid from files.
  - **Users' own files (C7a).** The pass runs at every package update. It takes a desktop user's file only when the folder it is in
    is not writable by others. In the shared folders, and in folders open to Users, a file stays its maker's.
    **Today it takes them (measured, BXSRV-27):** a user's letter in Shared Documents became `root:wexsys` 0664; the user could then
    neither change nor delete it. This is repaired here, in the same pass.
  - The pass's last check (nothing but root's may remain) becomes: root, `wexadmins`, session 0's account, or a user's file in a folder
    that others may write.
- **C7b. Other places that expect root as the owner**, all read:

  | Place | Looks at | Answer |
  |---|---|---|
  | launcher, `check_node` | `wineboot.exe`, `services.exe`, `explorer.exe` and their folders | **changed in step 2**: `wexadmins` too, only below the machine root |
  | `wexgpstore/native.c`, `gps_open` | `system32`: root's or session 0's account's | **must accept `wexadmins`** before C7, or session 0 refuses the local policy store. The stores themselves stay session 0's |
  | `wex-components.py`, `machine_open_dir` (3181) | folders of the machine root in which root publishes UWP packages | **must accept `wexadmins`** below the machine root |
  | the same file, 3198, 3436, 3449, 3694, 4575, 4974 | the machine root's folder itself | stays root's: no change |
  | the same file, 2438, 2809, 3251, 3259, 3638, 3715, 4024, 4329, 4414, 4503, 4511, 4539, 4698 | receipts, run folders and staging **beside** the machine root | no change |
  | the same file, 3401, 3411, 3856 and the caches and licence texts | `/usr/local`, `/var/cache`, `/etc` | no change |
  | `wex-session0-switch.sh` | the machine root's folder, `/run`, `/etc` | no change |
  | `wex-s0-run.c`, `check_binary` | Wine's loader and programs in `/usr/local` | no change |
  | `wexhost/lease.c:315` | the image an administrator approves: another's file that the user cannot write needs no lease | right as it is, and now true for installed programs too |
- **C8. The packages and Setup.** The setup script makes the account and sets the capability; `libcap2-bin` is a dependency. The launcher
  is not in the image: Setup's graphical phase installs it on the disk (`wex-setup-machine.sh`), and a package update does it
  again. The text phase has its own copy routine (`textsetup/screens.c`), which lost file capabilities; it now keeps them.
  `session0-guest.sh` checks the launcher's rights and the user's server on the installed machine.
- **C9. Texts that become untrue** when this ships: the comment at `is_cached_package` (`dlls/msi/package.c`), point 15 of
  `MSI_NOIMPERSONATE_SYSTEM.md` and the known limit in the MSI host's STOCK_CHANGES entry.
- `OWNER_RIGHTS_FILES.md` R4 (a limited program may read and change the permissions of a file that an elevated one locked) is closed by
  this for new files in the machine root; said there when it ships.

## 6. What is not solved by it

- **N1. A file moved into the machine root keeps its owner.** An installer that unpacks into the user's Temp and then renames the
  result into Program Files leaves the user's file there. The same for a hard link. On Windows, too, a move within a volume
  keeps the file's owner and descriptor, and the user can then change the file in Program Files (measured, section 4).
  - **Changing the owner is not enough:** the user may hold the file open for writing or have a hard link to it. Only a fresh
    copy is safe.
  - The Orchestrator prefers to take ownership here, as a deliberate difference from Windows. The reviewer prefers Windows' behaviour
    until the log shows that common installers do this, because a copy changes the file id, open handles and
    atomicity. **Proposal:** step 3 logs each such rename and link, for files and folders. Step 4 makes a **file** a fresh copy when
    its owner is a user: copied in the program's own process, under a temporary name in the target folder, then renamed
    there. For **folders** the log decides. If the log stays empty with the installers of step 5, only the log ships.
- **N2. An elevated installer that runs programs from the user's Temp** is open while it runs, as on Windows. For msi it is closed
  (BXSRV-24).
- **N3. A program of the same user that attacks the elevated program itself** (one uid, `ELEVATION.md`). This design does not
  separate the processes, only the files they leave.

- **N4. Session 0's own programs are neither the owner nor `wexadmins`.** A program that runs as SYSTEM there can write and replace an elevated
  program's files, through the group, but not set their times, attributes or permissions. The other way round it is
  the same: what SYSTEM makes belongs to session 0's account. Today it is so for files of root and of a user. For B108's host it
  means: an action that runs as SYSTEM and dates or locks a file which msi itself has just installed gets "access denied"
  there. Most actions do not. If step 5's installers show one, session 0's server can get the same saved uid.

## 7. What may break

| Case | Windows | Here afterwards |
|---|---|---|
| A program rewrites its own files in Program Files without elevation | refused (UAC virtualisation is a separate question) | refused; works today for whoever installed it |
| An installed program writes to its folder in `C:\ProgramData` without elevation | Users may add files to such folders, and own what they add | the same: every user adds and owns what they add (Q1). In a folder that a limited program made there, only its maker |
| A folder that the installer lets Users write | every user may | every user may (C3); today only the user who installed it. Not when a service made the folder (BXSRV-32) |
| A folder where Users may add but not remove | nobody replaces another's file | the same (C3b) |
| An elevated program's descriptor for one named user | works | a POSIX ACL entry, or dropped with a warning (C3) |
| Uninstall, repair, update by any administrator, elevated | works | works, through the group, and as `wexadmins` for locked files |
| Per-user installs, the user's own folders | the user's | the user's: outside the machine root |
| A second administrator | the same owner, Administrators | the same: one account for all |
| `C:\windows\temp` | an elevated program's files are Administrators' | the same; the user's programs can no longer swap them |
| An account is deleted | nothing | better: installed files are no longer left with a dead uid |
| Disk quotas, backups by user | n/a | installed programs no longer count for, or are found under, the user who installed them |
| Places in the server that look at a file's Linux owner | n/a | `open_for_owner` (`fd.c:2041`) and `file_owner_rights`: the user is no longer the owner, as wanted; C2 adds the elevated case. `stored_sd.c` acts in session 0 only. `e1s_profile.c` and `wex_profile_storage.c` are about profiles, which stay the user's. Outside the server: C7b |

**Q1, `C:\ProgramData`, and BWO-2: as on Windows** (the owner, 2026-12-22). By the rule, what an elevated program makes there is
`wexadmins`', and what a user's program makes is the user's. Who may add files:
- `ProgramData` itself is mode 1777, set by `setup-machine-root.sh`: every user adds files and folders, and only their maker or an
  elevated program (C4) removes them. It was 2775, so a limited program could not add to it at all (BWO-2).
- **A folder that an elevated program makes there** without a descriptor of its own becomes 1777 too, by the server
  (`create_file`). The rule: the folder it goes into is the machine's, sticky without the setgid bit (C3b), and every user may write it. So
  it reaches folders inside such a folder, and the shared document folders. A folder in a closed one stays closed, as an inherited descriptor
  would have it: a program's folder in the common Start Menu never opens.
- With a descriptor, the descriptor decides (C3, C3b).
- **A service's folder there stays closed**, and a service's grants to Users have no effect (C3): session 0's server is not started by the
  launcher and has none of this (BXSRV-32). On Windows both work.
- **A folder that a user's program makes there stays closed to other users**; on Windows they may add to it. The reason: only the
  folder's owner may remove others' files in a sticky folder, and that would be the user. An elevated program, which here is no
  root, could then not clean up. As it is, it removes everything through the group.
- **Opening another user's file there with `OPEN_ALWAYS`, to read:** Linux refuses it in a sticky folder (`fs.protected_regular`). The
  server opens it again without `O_CREAT`; for reading only.

- **Planting** (the Orchestrator's note): whoever makes a name in an open folder first owns it, as on Windows. So everything of ours has
  to lie in a folder that setup makes in advance and keeps closed. That is `ProgramData\Microsoft` and `ProgramData\WineExplorer`; setup
  makes both today (`ensure_common_shell_dirs`), 2775, and they stay so. By reading (a search for the folder's name and its CSIDL in
  both trees):

  | Who | Folder below `ProgramData` | Covered |
  |---|---|---|
  | Wine's server, `kernelbase`, the app service broker (trust it), `wexappx`, `wex-components.py` (write it) | `WineExplorer\appx-catalog` | made by setup |
  | The shell: common Start Menu, Startup, Templates | `Microsoft\Windows\...` | made by setup |
  | The start menu reads the user's picture | `Microsoft\User Account Pictures` | not made, but in a closed folder |
  | Session 0's service manager and wexhost | none of their own. `services.exe` starts a service's program from anywhere in `ProgramData` when its registration names it, and compares the file with the one that session 0 named | the registration is an administrator's |
  | Office (ClickToRun, its licensing store), Edge's updater | `Microsoft\...`, made by their own installers | in a closed folder |

  An installer or service of somebody else that makes its folder directly in `ProgramData` is exposed, as on Windows.
- `wex-components.py` (`machine_open_dir`) refused a folder that others may write; it accepts a sticky one, which `ProgramData` is.

## 8. Files already installed

Fresh installs are enough, by the owner's decision of 2026-12-21. A repair is easy all the same: running
`setup-machine-root.sh` again takes what users own in the tree (C7). It cannot tell whether a file was changed before.

## 9. Steps

1. **Measure:** done on wexgpo2 (section 4), T3 without the change included (section 1). Windows too (section 4, the last table).
2. The account, the launcher, the server's drop, the peer test, and the launcher's own check of the machine root's programs: without
   it nobody could log on once one of them is `wexadmins`'. No file changes its owner yet. Needs a restart after the update.
   The conditions S2-1 to S2-4 of the review are in: the account's number comes from `/etc/passwd` itself, the capability is out
   of the effective set first thing and gone before any name service, the effective uid is raised only for the server's
   exec, and a server with the system group but without the account ends with a message.
3. Creation (section 2), the SID mapping, C1 to C5, C7, the log of N1. These belong together: creation alone would break
   installers.
4. N1 as decided. (Q1 is built with step 3, as a commit of its own.)
5. The full suite, an image, and real installers: Edge, Office, an NSIS, an Inno and a WiX one, each installed, updated, repaired and
   removed.

Each step goes to the reviewer on a branch of its own. It touches every elevated program. It ships before the MSI host of B108, or
in one batch with it.

## 10. Tests

- **T1, the measurement of section 1:** a limited program against an installed file: write, delete, DACL change, rename over it; the
  same for a folder, for a new file in an installed folder, and for a DLL of Wine's in `system32` after an elevated program's
  write replaced it (C6a). All refused.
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
- **T9,** the time for 20,000 files in 200 folders with their times, by an elevated program: 5.0 s on step 2, 6.0 s on step 3 (six rounds
  each, 4.97 to 5.08 and 5.90 to 6.05 s, on a quiet machine): 0.05 ms more for each file. A part of it is the request to the server
  for the times (C1), which the program can no longer set itself.
- **T10,** plain Wine and `WEX_ELEVATION=0`: unchanged.
- **T11,** `C:\ProgramData`: a standard user makes files and folders in it and in an elevated program's folder; a limited program
  of another user reads them and can neither change nor remove them, nor what the elevated program made; it cannot make anything in
  `Microsoft` and `WineExplorer`; an elevated program removes all of it. After setup's next pass the modes and owners are the same.
- **T12,** a folder where an installer gives Users write access: the user who installed it and a second user add files and change each other's.
- **T13,** a limited program with a `FILE_WRITE_ATTRIBUTES` handle on an installed file: times and read-only refused.
- **T14,** an elevated uninstall removes a user's file from a sticky folder; an elevated `OPEN_ALWAYS` on a user's file there.
- **T15,** a user's own folder made inside a shared one and moved home, then used by an elevated program: its files stay the
  user's.
- **T16,** the setup pass run again: T1, T4 and T12 still pass; a user's file in Shared Documents and in a folder open to
  Users is still theirs; local policy is still written.
- **T17,** the launcher: neither a user nor a user's server can change it; without its capability no server **of the system role** starts.
  Wine then starts an ordinary one, as after every refusal of the launcher; the reason is in the session's log and in the journal.
- **T18,** no request sets a setuid or setgid bit on a file.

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

## 12. Review log

- Draft 1 (0aeebe5e), Session 0 reviewer, 2026-12-22: direction GO, step 1 GO, draft 2 before step 2. R1 the launcher must stay root's
  (section 3); R2 the machine-root test (section 2); R3 grants to Users (C3); R4 sticky folders (C4); R5 the setup pass (C7);
  R6 C1's request checks the caller (C1); R7 the rule in full (section 2, the peer test in section 3). A saved uid in the
  user's server is acceptable. N1 as Windows for now, with a log; Q1 yes in principle, to the owner with BWO-2.
- Draft 2 (62f851f6), Session 0 reviewer, 2026-12-22: step 2 GO with S2-1 to S2-4 (section 9). Before step 3: C3a, C6a, C7a, C7b and N4,
  now in the text. N1 as proposed; one hit from a common installer is enough to ship the copy. Hint: `kernelbase` already copies when a
  rename answers `STATUS_NOT_SAME_DEVICE`; callers without `MOVEFILE_COPY_ALLOWED` have to be looked at.
- Step 2 (Wine edd0c8e9, WE ee3bae9e), Session 0 reviewer, 2026-12-22: S2-1 to S2-4 met, nothing that blocks. Four small points, taken up:
  the launcher's refusal is logged, session 0 says when `admins_user` names no account, setup refuses a person's account
  of that name, this status. Step 3 may be written on top, and is not merged before step 2's final GO.
- Orchestrator, 2026-12-22: to be built first of all, and the MSI host's batch waits. After the measurement on Windows: N1 as the
  reviewer has it (log first). Q1 goes to the owner with BWO-2, with the recommendation "as on Windows"; steps 2 and 3 do not wait for it.
  Two notes: planting in `ProgramData` (Q1), and whether Setup's copy keeps the capability (C8).
- The owner, 2026-12-22, through the Orchestrator: Q1 and BWO-2 as on Windows; behaviour that matches Windows needs no further question.
  Writing T11 showed a gap in step 3: a descriptor set on a folder **after** it was made did not reach what is made in it later
  (`sd_set_inherited_users` was called for files only). Repaired; `c7_owner` now has two users change each other's files there.
- Step 3, tested on wexgpo2, 2026-12-22: 105 suite sections, 838 checks, no failure. On batch 1258's installed UEFI disk with step 3's server,
  `ntdll`, launcher, setup, `wexgpstore` and `wex-components`: three updates with restarts (session 0's files, the user's settings and
  files, a shared document, a folder and a file that an elevated program locked, a user's file in `ProgramData`), the check of the
  installed machine (18 checks), and the logons (14 phases, X11 and Wayland).
- Step 3 (Wine 3878815b, WE 135f5a83), Session 0 reviewer, 2026-12-22: changes. F1 (security) a folder where Users may only add let them
  replace what is in it: C3b. F2 an elevated program could not make a junction in the machine root: the server set its data
  without the group. F3 the parent of a new file was looked at with the user's rights, so below a locked folder a descriptor's
  group and others' bits were lost. F4 the setup pass closed a service's open folder, took users' links in open folders, and
  removed a user's file there that has a second name elsewhere. F5 services: BXSRV-32. Setup now refuses a planted `Microsoft` or
  `WineExplorer` in `ProgramData`; the log of N1 names every owner that is not the machine's; an elevated program can link its own
  read-only file. T10: Wine's file, directory, change and security tests give the same counts on steps 2 and 3, both widths.
  T15 is in `c7_owner`. `c7_installers` passes with 7-Zip 26.06 and Notepad++ 8.9.9.1, both widths.
- After those changes, on wexgpo2, 2026-12-22: 112 suite sections, 850 checks, no failure (`c3` and `c7_installers` included); as a control
  `c7_owner` fails on the reviewed version in F1's case (the folder was 2777); it stops there, so F2 and F3 were not shown failing. With the MSI host (B108) merged on top, `c7_msi` passes, 34 checks. Beside
  the findings, a fault of setup's older than this: of several names inside of a file that also has one outside, only the first was
  removed, and setup then took the file.
- Second round (Wine e7ab74a1, WE 79c3ae09), Session 0 reviewer, 2026-12-22: **final GO**. The MSI host merged on top has its GO as code. Owed on
  the batch's image: an installation with the text phase (the launcher's capability), a BIOS machine, two package updates with
  logons, and Edge, Office, an NSIS, an Inno and a WiX installer, each installed, repaired and removed. Then N1's log is
  read: one hit from a common installer decides step 4.
- 2026-12-23, after batch 1262 (B313): the template's `ProgramData` was copied with its owner `wexsetup`, the installation's account, which is
  deleted afterwards. It is root's at the copy now; `take_back_setup_files` in `setup-machine-root.sh` repairs systems installed from 1262,
  before the trusted folders of ProgramData are checked: what belongs to a system number without an account, neither private nor open.
- 2026-12-26 (B411): `wex-components.py` still wrote its DLLs, folders and packages below `drive_c` as root's. An elevated installer
  that updated such a DLL failed at its times, and its rollback removed the set. They belong to `wexadmins` now (`machine_file_owner()`),
  packages with the access lists that setup's pass gives (it no longer adds them to what is `wexadmins`' already). Links stay root's.
