# A power cut during an update (B361)

An update runs `wex-setup-machine.sh --update` (`scripts/setup-machine-root.sh`) from the packages' `postinst`. Until batch 1270 it
wrote several files in place. A machine whose power went in the middle had an empty `sysrun.conf`, `wex-sysrun` and `wex-accounts`:
session 0 did not start, no logon got a desktop, and setup stopped at the empty configuration, so running it again repaired nothing.

**The rule:** a file of the system is made beside the old one, with its owner, mode and capabilities, is written to the disk (fsync), takes
the old one's name (rename), and the folder is written to the disk. After a cut there is the old file or the new one, whole.
`wex_put_file`, `wex_put_output` (what a command prints becomes the file) and `wex_put_ready` in `scripts/lib/wex-common.sh` do this, and
`atomic_write` and `put_ready` in `scripts/wexcommon.py`; `scripts/test_wex_common.sh` fails when setup writes in
place again, and `scripts/test_put_whole.sh` stops every script that uses them at each of its steps. Where others can write to the folder (the machine root: the system group), the new file is made in a folder that only
root can write (`WEX_PUT_STAGE`: the backup folder beside the machine root). It arrives as root's, readable only; the permission pass gives
it its owner. With a machine root on a file system of its own this last case is a copy, not a rename.

## What the update writes

| What | Written by | Before B361 | Now |
|---|---|---|---|
| `/etc/wineexplorer/sysrun.conf` | setup | in place (`install`: removed, then made anew) | whole |
| `/etc/wineexplorer/accountsd.conf` | setup | in place (`>`) | whole |
| `/etc/wineexplorer/accounts.map`, `.accounts.initialized` | `wex-accounts` | whole, with fsync | unchanged |
| `wex-is-admin`, `wex-sysrun`, `wex-accounts`, `wex-accountsd` in `/usr/local/libexec/wineexplorer` | setup | in place; `wex-sysrun` got its capability afterwards | whole, the capability before the rename |
| `wex-accounts-blank-reconcile`, `wex-blank-pam.sh`, units in `/lib/systemd/system` | dpkg; setup only from a source checkout | dpkg whole; setup in place | whole |
| drop-ins for another machine root or group (`wex-session0.service.d`, `wex-gpupdate.path.d`, `wex-domain-join.socket.d`) | setup, never on an ordinary installation | in place | whole |
| `/etc/pam.d/lightdm`, `lightdm-autologin` (Safe Mode and domain lines) | the package's `postinst` | lines removed with `sed -i`, then added one by one with `>>`: a cut left a logon without them, which lets everybody log on in Safe Mode | whole, and only when something changes |
| `/etc/pam.d/lightdm` (empty passwords) | `wex-blank-pam.sh` | in place (`cat >`) | whole |
| Debian's PAM profile without `nullok` | `wex-blank-pam.sh` | renamed, no fsync | whole |
| `/etc/pam.d/common-*` | `pam-auth-update`, called by `wex-pam-update.sh` | Debian's own way | written to the disk afterwards; what a cut leaves is made good by the next run (below) |
| `/var/lib/AccountsService/users/administrator` | `postinst`, once | in place | whole |
| `system.reg`, `user.reg`, `userdef.reg` of the machine root | session 0's server | whole, with fsync | unchanged |
| the same, by setup itself (elevation value, an old migration) | setup, only when no session 0 runs (first installation) | in place, or renamed without fsync | whole |
| `/etc/skel/.wine/user.reg` (template of new accounts) | setup, `personalize-prefix.sh` | in place | whole |
| `/etc/skel/.wine/.update-timestamp` | setup | in place | whole |
| links: `dosdevices/z:` of the machine root and the template | setup | removed, then made | replaced by a rename |
| themes and "Windows Components" in the machine root | setup | copied over in place at every update | whole, and only what differs |
| backup of owners and ACLs (for `rollback`) | setup, once | renamed, no fsync | whole |
| `system32`, `syswow64` and the rest of the machine root's Windows | Wine (`wineboot -u`, `regsvr32`) | Wine's own way, in place | on the disk (`sync -f`) before setup writes its own files. The next setup makes them again: most are links; an empty program file, which Wine would keep as somebody's own, is removed first |
| accounts and groups | `useradd`, `usermod`, `gpasswd` | their own way, whole | on the disk before setup ends |
| the packages' own files | dpkg | whole for each file | unchanged |

Outside an update the same rule holds for `system.reg` and the saved control sets (`wex-lastgood`), `/etc/locale.gen`, `ntbtlog.txt`, the lists of
Group Policy, `smb.conf`, `krb5.conf` and `nsswitch.conf` at a domain join, a user's `~/.dmrc`, `/etc/default/keyboard` and `/etc/default/locale`,
the receipts, caches and journal of `wex-components`, and the stage of an installation (`/etc/wineexplorer/setup/stage`).

## An installation that is cut off

The file `/etc/wineexplorer/setup/stage` names what the next start begins again. The text mode writes the first stage, the two runners the others;
`setup.exe` and `oobe.exe` write none (until batch 1275 `setup.exe` wrote `oobe` before the machine root was made, and `oobe.exe` removed the file before
the runner had cleaned up).

| Stage | Who | A start after a cut in it |
|---|---|---|
| `gui` | `wex-gui-setup.sh` | `setup.exe` asks its questions again, with a new template prefix: a cut while Wine made it leaves empty program files, which Wine keeps (B361) |
| `machine` | `wex-gui-setup.sh` | no questions; settings published, template prefix and machine root made again from where they are |
| `oobe` | `wex-oobe.sh` | `oobe.exe` begins again, unless it was done (`stage-oobe-done`): then `cleanup`, and the first logon of each account copies the template again, since the contents of its files may not have reached the disk; the prefix that is there is put aside (`.wine.backup-DATE.XXXXXX`), never removed: it can be an old system's, when the text mode left the file system intact |
| `cleanup` | `wex-oobe.sh` | the installation's account, files and rights go; the stage file last, then the logon screen comes |

`setup-machine-root.sh` moves the template's `windows` folder into the machine root last, after the registry: without the folder everything before it is
done again, with it everything before it is there. What it copies is on the disk (`sync -f`) before the source goes. In the second start session 0 can be
starting beside the runner: `wex-setup.service` comes after it, and setup waits until it runs or does not run before it touches the registry (B81). `oobe` without the file `stage-oobe` is from an older `setup.exe` and means `machine`; any other content
means `machine` when the template belongs to the machine root already, else `gui` (`wex_setup_stage`). A cut while `oobe.exe` makes the
accounts: it has noted each name before (`setup/accounts-begun`), `wex-oobe.sh` makes what is missing (home folder, group, template's files; a half prefix
is put aside), and `oobe.exe` completes the same accounts. Nothing is removed. Not covered: the file of a new account in
`/var/lib/AccountsService/users` (session and picture) can stay empty after a cut in the two seconds after `oobe.exe` was done; the logon works, with
the defaults.

**A step that fails.** The stage stays, nothing restarts by itself (a full disk would do that for ever), and Setup's text screen on tty1 says why:
"Setup could not complete the installation", the last line of what the step said, the log's name; ENTER restarts and the stage goes on. The same for
an Xorg that does not start and a `setup.exe` or `oobe.exe` that ends early (`wex_setup_failed`, from the EXIT trap of both runners). For an unattended
installation the line "Setup could not complete the installation: ..." is in the journal of `wex-setup.service` or `wex-oobe.service` and on the first
serial port at once, and the unit has failed. While the machine's files are made the same screen says "Setup is completing the installation"
(`wex-setup-screen@.service`, `wex-advanced-options --setup-screen`).

**Copies on purpose.** `wex-lastgood` and `wex-pam-update.sh` are the way back after an update that was cut off, whose files can come from two
versions, so they need no other file of ours; `wex-blank-pam.sh` is installed where the library is not; `personalize-prefix.sh` is also used as a
single file in lab guests; `wex-bootmode` is asked by the boot-mode generator and PAM, and writes only to `/run`.

## `pam-auth-update` that is cut off

`pam-auth-update` replaces five files one after the other, and after each one its own record of it in `/var/lib/pam`. Two gaps outlast a restart
(found with BXSRV-12, whose profile is new; both keep every logon working, and nothing reports them):

1. **The file is new, its record is old.** The next run takes the difference for an administrator's change and leaves all five files alone, for
   good. In the measured case `common-auth` had the line of `pam_wexprotect` and the other files did not, so protected data stayed unbound.
2. **The list of offered profiles (`seen`) is written before the first file.** After a cut there the new profile counts as offered and not wanted.

`wex-pam-update.sh` stands before it in the package's scripts, in `wex-blank-pam.sh`, and in the domain join and leave (there gap 1 would keep
winbind out, also when the join is repeated).

- **Gap 1.** The new record is still there under its first name. When it has its content (the program was killed), the second rename is finished. After
  a power cut it is mostly empty: ext4 writes the data of a file at once when the file is renamed over another one, and the record is not renamed yet.
  Then the common file of before the run is put back from a copy in `/var/lib/pam`, which was on the disk before the run began, and the run starts
  again. A common file that was changed after the cut is left alone.
- **Gap 2.** A mark is on the disk while our profile is put in the first time. A run that finds it asks for the profile by name.

It never uses `--force`: files that an administrator changed are left alone as before. `scripts/test_protect_package.sh` stops the program at each of its renames, also
with the record emptied. A test that writes the whole disk before the cut does not show the empty record.

## A `sysrun.conf` that is cut off

Setup reads two choices from the old file: the administrators' group and the built-in Administrator. Before it asks the shared reader
(`wex-is-admin`), it looks whether the file is what a cut leaves (`wex_sysrun_conf_decide`; a file that ends with a line before
`admin_group=` is valid for the reader, which then answers `sudo`): empty, zero bytes, or the exact beginning of what setup writes, key after key, with the
end missing (`wex_sysrun_conf_cut_off`), in a plain file of root that nobody else can write. Then the file is made anew, with the two choices
from what is left of it, else from `accountsd.conf`, else the defaults (`sudo`, `administrator`), and setup and the journal
(`wex-setup-machine`) say so. **Everything else is refused as before:** a whole file with a wrong line, a file that somebody else owns or can
write, a link. The scripts that ask for the machine root (`wex_machine_root`) take no line without its end either, and other values only from
the shared reader (`wex_sysrun_value`).

When the machine root is not the default one, a `sysrun.conf` that does not name it any more (missing, cut off before its line, a key twice, or
writable by others) stops setup before it changes anything: session 0's drop-in still has the root, and setup names both
(`WEX_MACHINE_ROOT` says which). Setup also stops when session 0 runs on another root than the one it is for.

## A session 0 that does not run

Without its files session 0 is down when setup begins, and the machine registry can only be changed through it. Setup puts the files back, starts
session 0, and then runs once more, through it (`WEX_SETUP_AGAIN` keeps it at one). The installation of a new machine is not concerned.

## Measured (2026-12-24, virtual machines with UEFI)

An installed 1269 was updated to 1270 without this change, and another to 1270 with it. On a fresh copy of that machine each round runs the update's
step once more, with the same version, and cuts the power at one moment; only the rounds "the first update" cut the update from 1269 itself. Then the
machine starts again, somebody logs on, `dpkg --configure -a` finishes the update, and somebody logs on again. The machine resets itself without writing anything to the disk (sysrq b); in three rounds the QEMU process was killed instead.

| Moment | 1270 as shipped | With this change |
|---|---|---|
| before `sysrun.conf` is written, and 0.02 s after it begins | 2 rounds, logon works | 2 rounds, logon works |
| 0.1 s to 2 s after setup begins to write `sysrun.conf`, `wex-sysrun`, `wex-accounts`, `wex-accountsd`, `accountsd.conf` | 6 rounds, **no desktop in any**: up to six empty files, session 0 does not start | 7 rounds, logon works |
| before and in the first moments of `wex-is-admin`, `wex-sysrun`, `wex-accounts` | - | 4 rounds, logon works |
| at setup's last line | 1 round, **no desktop** | 1 round, logon works |
| while the Safe Mode lines of the logon stacks are replaced | 2 rounds, logon works (the gap is there but only milliseconds long) | 2 rounds, logon works |
| while the greeter's lines for empty passwords are written | 2 rounds, logon works | 3 rounds, logon works |
| `wineboot -u`, the font import, the restart of session 0 | - | 5 rounds, logon works |
| the permission pass, and between the two packages' scripts | - | 6 rounds, logon works |
| the QEMU process killed 6, 10 and 14 s into setup | - | 3 rounds, logon works |
| the packages installed over the same version, 4 s to 30 s | - | 5 rounds, logon works |
| the first update, from 1269, 5 s to 34 s | - | 5 rounds, logon works |

An ordinary update runs setup once for each package, as before. The machine that broke in earnest was repaired by one run of setup; without its second pass
a value that only the new setup writes was missing from the machine registry.

## What does not happen by itself

Nothing finishes an interrupted update when the machine starts again: the packages stay half configured until `dpkg --configure -a`
(or the next update).

A cut while dpkg unpacks the packages is not covered. Each file is whole then, but Wine's server, its libraries and the scripts can come from two
versions, and `dpkg --configure -a` does not repair a package that is half unpacked: it has to be installed again. In the six rounds cut there a
logon worked, but `dpkg --audit` asked for `wineexplorer` to be installed again, while `dpkg --configure -a` ended without an error, so nobody
notices. That belongs to the design of updates.
