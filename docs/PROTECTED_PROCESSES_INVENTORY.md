# B238 protected processes: the release-image route inventory (WO-0a)

The design (`docs/PROTECTED_PROCESSES.md`, section 2, "Routes to an unconfined process of session 0's account") holds
only while every process of session 0's account (`wexsys`) that runs code an attacker could influence is in a
Landlock domain. This document gives every line that `scripts/b238-route-inventory.sh` prints on an installed release
image a disposition. `scripts/b238-route-inventory-check.py` reads the table under "Dispositions" and fails on any
line without one; a disposition that starts with `FINDING` is explained but must be fixed before protection is
enabled (WO-9), by the work order it names.

## How to run

On a build machine with no batch running (the wrapper refuses otherwise), as root:

```sh
WEX_TEST_FIRMWARE=bios bash scripts/lab/b238-route-inventory-vm.sh /var/tmp/vmtest-gpt/<tag>-bios/disk.qcow2 <name>
python3 scripts/b238-route-inventory-check.py docs/PROTECTED_PROCESSES_INVENTORY.md /var/tmp/b238-wo0a/<name>/out/inv.out
```

The wrapper boots a copy-on-write overlay of the installed disk (the disk is never written), sends the inventory in
over the serial console, shuts the machine down and copies the output, the kernel, its config and `/boot`'s listing
out of the overlay. The inventory itself is read-only; the only processes it starts as `wexsys` are `find` under
`setpriv`, which check access with `access(2)` and open nothing.

## Runs

| Date | Image | Firmware | Lines | Unexplained | Findings |
| --- | --- | --- | --- | --- | --- |
| 2026-12-05 | batch 1173 (WE ef777236, Wine 19b3dba3), `b1173b-bios` | BIOS | 247 | 0 | see below |
| 2026-12-05 | batch 1173, `b1173b-uefi` (script with the socket-template and socket-group fix) | UEFI | 247 | 0 | same 20 lines (F1-F8) |

Outputs: `docs/b238/wo0a-inventory-b1173b-bios.txt`, `docs/b238/wo0a-inventory-b1173b-uefi.txt`. The two runs differ only in the boot line (UEFI has no `BOOT_IMAGE=` and no `vintner.image=`), pids, the order of
D-Bus names, `user.max_user_namespaces` (scales with memory) and the `Accept=yes` socket templates that the second
run's script resolves. The script's template lookup reads `User=`/`DynamicUser=` from `systemctl cat`; a template
without either line (root) prints `User=,`.

The release kernel is `6.12.118+deb13-amd64` (Debian 6.12.118-1, 2026-11-20), booted with
`root=UUID=... ro quiet splash vt.global_cursor_default=0 plymouth.ignore-serial-consoles vintner.bootstorage=...
vintner.image=os-1`: no security-relevant parameter (no `lsm=`, no `landlock`, no Yama change). WO-0b on that kernel
with those parameters: 101/101 (`docs/PROTECTED_PROCESSES_GATES.md`).

## Findings (fix before protection is enabled)

| # | Finding | Line(s) | Fix, work order |
| --- | --- | --- | --- |
| F1 | `wexsys`'s passwd home is the machine root (`/var/lib/wineexplorer/machine`, `root:wexsys 2775`), writable by the account (known from the design) | `account home` | **B242**; passwd home `/var/lib/wineexplorer/session0-home`, root-owned 0555, empty; WO-6 takes B242 over or references it (fixed once) |
| F2 | `wex-session0-services.service` runs session 0's Wine services (services.exe, lsass.exe, svchost.exe, winedevice.exe, plugplay.exe, wexaccounts.exe, wexpolicy.exe) as unconfined `wexsys` processes (known: Q1) | `process *` in that cgroup | moves onto `wex-s0-run` with B241 (aimed at batch 1174; no second launcher); WO-5 then adds Landlock, seccomp and the helper cgroup to `wex-s0-run` and its admission. **The F2 dispositions keep matching until WO-5**: after B241 the services still run unconfined, only through the one launcher |
| F3 | `wex-domain-join@.service` (Accept=yes, one instance per connection, **root**, `NoNewPrivileges`, no `User=` on the image: checked in the installed unit) runs `wex-domain-join.sh serve` for any client of `wex-domain-join.socket` (root:wexsys 0660), which every session 0 client can reach; its `refresh_state()` starts `wex-domain-state.sh` as `wexsys` through `systemd-run`, an unconfined Wine client (known: design section 2, own-units table, and the join helper's who-may-join question) | `unit wex-domain-join.socket` | `refresh_state()` onto `wex-s0-run` with B241, confined by WO-5; who may join is **B243**, which WO-6 takes over or references (fixed once) |
| F4 | `wex-gpupdate.path` is triggered by a file `wexsys` writes; the root service's Wine step starts an unconfined `wexsys` client (known: Q1; triggering is intended) | `unit wex-gpupdate.path`, `unit wex-gpupdate.timer` | its Wine step onto `wex-s0-run` with B241, confined by WO-5 |
| F5 | `user@996.service` (`wexsys`'s systemd user manager) is `static`, not masked, as the design requires; nothing runs it today (no PAM login, no linger) | `usermgr user@996*` | `systemctl mask user@<uid>.service` in setup; WO-6 |
| F6 | `/etc/security/access.conf` is empty; the design adds `-:wexsys:ALL` (counts only in `login`, the one stack that calls `pam_access`) | `pam access.conf` | setup writes the line; WO-6 |
| F7 | cron is installed (live-build adds it), with neither `/etc/cron.allow` nor `/etc/cron.deny`; `crontab` is setgid; `PR_SET_NO_NEW_PRIVS` (set on every `wexsys` process found: `NoNewPrivs: 1`, all started by the service units) stops it there. **Not on every path yet**: `wex-s0-run` started from a root shell does not set NoNewPrivs, so F7 is not stopped on that path until B241 R4 (`prctl(PR_SET_NO_NEW_PRIVS)` after the uid change, asked of X0 by the reviewer) | `cron *` | the X3 "neither file" case: create `/etc/cron.deny` with `wexsys` only (everyone else's permission unchanged), remove any `wexsys` crontab; WO-6 |
| F8 | The server's and the services' bounding sets are full (`CapBnd: 000001ffffffffff`); the design says the server's unit keeps an empty `CapabilityBoundingSet=`. Not a route today (all other capability sets are 0 and `NoNewPrivs` is 1, so no exec can gain a capability), but the design's statement is not yet true | `process *` `CapBnd` | `CapabilityBoundingSet=` (empty) on `wex-session0.service` and the services unit, checked by the server at start-up; WO-3 |

No line showed a route the design did not already know, except F5's "static" state (the design assumed it would be
masked), F8, and the device and namespace lines explained below, which extend the design's expected list.

Dependencies (reviewer, WO-0 review): every "NNP" disposition below assumes NoNewPrivs on every `wexsys` process; it
holds for the processes the units start, and for `wex-s0-run` from a root shell only after B241 R4. One launcher
only: F2, F3's `refresh_state()` and F4 move onto `wex-s0-run` with B241; WO-5 confines `wex-s0-run`. The
`wex-s0.scope` row is a placeholder that WO-3 renames to its real scope name.

**Release mode (WO-9's enabling gate):** `b238-route-inventory-check.py --strict` fails on any FINDING as well as
on an unexplained line. Protection is enabled only when a fresh release image passes it on BIOS and UEFI.

## Dispositions

Rows are matched in order; the first match wins. Keys and details are `fnmatch` globs.

| Section | Key (glob) | Detail (glob, empty = any) | Disposition |
| --- | --- | --- | --- |
| `kernel` | `release` | `6.12.*` | Debian 13's 6.12 series; WO-0b reran on this exact kernel (101/101) |
| `kernel` | `cmdline` | | no security-relevant parameter; WO-0b reran with these parameters |
| `kernel` | `lsm` | `*landlock*yama*` | Landlock active; Yama present (the scope does not lean on it) |
| `sysctl` | `kernel.yama.ptrace_scope` | `0` | WO-0b measured at 0: the scope results hold without Yama |
| `sysctl` | `fs.suid_dumpable` | `0` | non-dumpable processes produce no core and stay non-dumpable across setid exec |
| `sysctl` | `vm.unprivileged_userfaultfd` | `0` | and the filter makes `userfaultfd` `ENOSYS` anyway (WO-0b) |
| `sysctl` | `kernel.unprivileged_bpf_disabled` | `[12]` | unprivileged BPF off |
| `sysctl` | `kernel.io_uring_disabled` | | the filter makes `io_uring_setup` `ENOSYS` (WO-0b); the sysctl is not relied on |
| `sysctl` | `kernel.unprivileged_userns_clone` | | a confined client may create a user namespace: its Landlock domain and seccomp filter are inherited and cannot be removed, and capabilities inside the namespace do not reach the initial namespace's processes; not a route |
| `sysctl` | `user.max_user_namespaces` | | as above |
| `sysctl` | `kernel.kptr_restrict` | | information only (kernel addresses), not a route to a process |
| `sysctl` | `kernel.dmesg_restrict` | | information only |
| `sysctl` | `kernel.perf_event_paranoid` | | 2 or more: no unprivileged kernel profiling of other processes |
| `kconfig` | `CONFIG_SECURITY_LANDLOCK` | `*=y` | required |
| `kconfig` | `CONFIG_SECCOMP_FILTER` | `*=y` | required |
| `kconfig` | `CONFIG_IA32_EMULATION` | `*=y` | 32-bit clients; the filter covers the `int 0x80` entry (WO-0b) |
| `kconfig` | `CONFIG_X86_X32_ABI` | | x32 system calls are refused by the filter (WO-0b `filter_x32_refused`) |
| `kconfig` | `CONFIG_USERFAULTFD` | | refused by the filter and by the device's mode |
| `kconfig` | `CONFIG_PROC_MEM_ALWAYS_FORCE` | `*=y` | the server's forced writes through the handed-over descriptor work (WO-0b) |
| `kconfig` | `CONFIG_PROC_MEM_*` | | the other choices of the same option: not set |
| `kconfig` | `CONFIG_SECURITY_YAMA` | | present; not relied on |
| `kconfig` | `CONFIG_LSM` | `*landlock*` | Landlock in the default list |
| `kconfig` | `CONFIG_CGROUPS` | `*=y` | the helper's delegated subtree |
| `kconfig` | `CONFIG_IO_URING` | | refused by the filter |
| `account` | `passwd` | `wexsys:*:/usr/sbin/nologin` | system account, no login shell |
| `account` | `home` | `/var/lib/wineexplorer/machine *` | FINDING F1 (WO-6) |
| `account` | `home` | `/var/lib/wineexplorer/session0-home root:root 555` | the fixed home |
| `account` | `shell` | `/usr/sbin/nologin` | no login shell |
| `account` | `password` | `L` | locked |
| `groups` | `wexsys` | `allow-listed=yes` | primary group |
| `groups` | `wexsession0` | `allow-listed=yes` | session 0's system group |
| `home-file` | `*` | | FINDING F1: nothing may exist in the passwd home (WO-6) |
| `process` | `*` | `*cgroup /system.slice/wex-session0-services.service *CapBnd:*[1-9a-f]* CapAmb:*` | FINDING F2 (WO-5) and F8 (WO-3): unconfined Wine service with a non-empty bounding set |
| `process` | `*` | `*CapBnd:*[1-9a-f]* CapAmb:*` | FINDING F8 (WO-3): any non-empty bounding set on a `wexsys` process, ahead of every other process row so that no later row hides it |
| `process` | `wineserver` | `*cgroup /system.slice/wex-session0.service *` | the server: outside every domain by design |
| `process` | `*` | `*cgroup /system.slice/wex-session0-services.service *` | FINDING F2 (WO-5): today unconfined Wine services; NoNewPrivs 1, no capabilities |
| `process` | `*` | `*cgroup /system.slice/wex-session0.service/*` | started by the server inside its own unit: allowed by the sweep |
| `process` | `*` | `*cgroup /wex.slice/wex-s0.scope/*` | inside the helper's delegated subtree (placeholder name: WO-3 renames this glob to its real scope, G8) |
| `usermgr` | `user@*.state` | `inactive (enabled: masked)` | as designed |
| `usermgr` | `user@*.state` | `inactive *` | FINDING F5 (WO-6): not masked; nothing runs it today |
| `usermgr` | `user@*` | `masked` | as designed |
| `usermgr` | `user@*` | `static` | FINDING F5 (WO-6) |
| `usermgr` | `linger` | `absent` | as designed |
| `usermgr` | `runtime-bus` | `absent` | as designed: no `/run/user/<uid>/bus` |
| `usermgr` | `dbus-daemon` | | a bus of `wexsys` outside a domain: the sweep ends it; on a fresh boot it is a finding to explain |
| `setid` | `/usr/local/libexec/wineexplorer/wex-sysrun` | `*root:wexsys*` | the machine root's setgid launcher for desktop users (group `wexsys`, not the account's uid); NNP ignores it for `wexsys` processes |
| `setid` | `/usr/lib/xorg/Xorg.wrap` | | Debian's; NNP on every `wexsys` process ignores setuid/setgid bits |
| `setid` | `/usr/sbin/pppd` | `-rwsr-xr--*root:dip*` | not executable by `wexsys` (not in `dip`) |
| `setid` | `/usr/bin/crontab` | | FINDING F7 (WO-6) for the allow/deny files; NNP stops it today |
| `setid` | `/usr/bin/passwd` | `*root:root passwd` | Debian's setuid/setgid tools, named one by one so that a new one shows as unexplained: NNP on every `wexsys` process started through the service units (`NoNewPrivs: 1`; not yet on every path, G3) means their bits give nothing; su, sudo and pkexec also need authentication `wexsys` cannot give |
| `setid` | `/usr/bin/chfn` | `*root:root passwd` | as `passwd` |
| `setid` | `/usr/bin/chsh` | `*root:root passwd` | as `passwd` |
| `setid` | `/usr/bin/gpasswd` | `*root:root passwd` | as `passwd` |
| `setid` | `/usr/bin/chage` | `*root:shadow passwd` | as `passwd` |
| `setid` | `/usr/bin/expiry` | `*root:shadow passwd` | as `passwd` |
| `setid` | `/usr/bin/newgrp` | `*root:root login` | as `passwd` |
| `setid` | `/usr/bin/su` | `*root:root util-linux` | as `passwd` |
| `setid` | `/usr/bin/sudo` | `*root:root sudo` | as `passwd` |
| `setid` | `/usr/bin/pkexec` | `*root:root pkexec` | as `passwd` |
| `setid` | `/usr/bin/mount` | `*root:root mount` | as `passwd` |
| `setid` | `/usr/bin/umount` | `*root:root mount` | as `passwd` |
| `setid` | `/usr/bin/fusermount3` | `*root:root fuse3` | as `passwd` |
| `setid` | `/usr/bin/vmware-user-suid-wrapper` | `*root:root open-vm-tools-desktop` | as `passwd` |
| `setid` | `/usr/lib/dbus-1.0/dbus-daemon-launch-helper` | `*root:messagebus dbus` | NNP; it only starts activatable system services (`dbus` rows) |
| `setid` | `/usr/lib/polkit-1/polkit-agent-helper-1` | `*root:root polkitd` | NNP; authentication `wexsys` cannot give |
| `setid` | `/usr/lib/x86_64-linux-gnu/utempter/utempter` | `*root:utmp libutempter0` | NNP |
| `setid` | `/usr/sbin/unix_chkpwd` | | PAM's password checker: NNP |
| `filecaps` | `getcap` | `not installed` | no file capabilities can be listed; NNP blocks file capabilities anyway |
| `filecaps` | `*` | | file capabilities do not apply under NNP |
| `dbus` | `org.wineexplorer.*` | `*User=root*` | WineExplorer's own services, polkit-gated (design section 2, own units table) |
| `dbus` | `*` | `*User=root*` | Debian's system services, root or their own system users, never `wexsys`; their state-changing methods are polkit-gated and refused for `wexsys` (design rows) |
| `dbus` | `*` | `no activation file found` | must not happen; investigate |
| `unit` | `dbus.socket` | | the system bus; activation rows above |
| `unit` | `spice-vdagentd.socket` | | VM guest agent (root), serves the desktop's agent; no `wexsys` process |
| `unit` | `syslog.socket` | | no syslog daemon in the image (inactive) |
| `unit` | `systemd-creds.socket` | | systemd's own sockets, named one by one so that a new one shows as unexplained: root services (networkd its own user), varlink APIs check the caller's uid; none starts a `wexsys` process |
| `unit` | `systemd-hostnamed.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-initctl.socket` | | as `systemd-creds.socket` (FIFO, 0600) |
| `unit` | `systemd-journald.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-journald-dev-log.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-journald-audit.socket` | | as `systemd-creds.socket` (netlink, disabled) |
| `unit` | `systemd-networkd.socket` | | as `systemd-creds.socket` (netlink, disabled) |
| `unit` | `systemd-pcrextend.socket` | | as `systemd-creds.socket` (0600) |
| `unit` | `systemd-pcrlock.socket` | | as `systemd-creds.socket` (0600) |
| `unit` | `systemd-rfkill.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-sysext.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-udevd-control.socket` | | as `systemd-creds.socket` |
| `unit` | `systemd-udevd-kernel.socket` | | as `systemd-creds.socket` (netlink) |
| `unit` | `uuidd.socket` | | runs as `uuidd` |
| `unit` | `wex-accountsd.socket` | | `wexaccounts` account, root:root 0660: not reachable by `wexsys` |
| `unit` | `wex-domain-join.socket` | | FINDING F3 (WO-5, WO-6): root per connection, reachable by group `wexsys`; starts an unconfined `wexsys` Wine client |
| `unit` | `wex-domain-query.socket` | | `DynamicUser=` per connection, no capability: never `wexsys` |
| `unit` | `wex-journal-bridge.socket` | | `wexjournal` account; group `wexjournal`: not reachable by `wexsys` |
| `unit` | `wexprefetchd.socket` | | `wexcache` account; any user may ask for prefetch; never `wexsys` |
| `unit` | `wex-gpupdate.timer` | | FINDING F4 (WO-5) |
| `unit` | `wex-gpupdate.path` | | FINDING F4 (WO-5) |
| `unit` | `wex-accounts.timer` | | root, reads accounts; no `wexsys` input, no Wine client |
| `unit` | `wex-accounts*.path` | | root, triggered by `/etc/passwd`, `/etc/group`, `/etc/shadow` (root-only writable) |
| `unit` | `*.timer` | | Debian's maintenance timers (apt, dpkg, e2scrub, fstrim, logrotate, man-db, mdadm, tmpfiles): root or their own users, no `wexsys` input |
| `unit` | `systemd-ask-password-*.path` | | root, `/run/systemd/ask-password` is root-only |
| `pam` | `lightdm` | `[[]pam_exec]*` | WineExplorer's two `account` lines (Safe Mode check, domain admission) run root scripts with the logging-in user as data; `wexsys` cannot log in (nologin, locked); no `pam_access` (access.conf counts only in `login`) |
| `pam` | `lightdm-autologin` | `[[]pam_exec]*` | as above |
| `pam` | `lightdm-greeter` | | the greeter's own account (`lightdm`) |
| `pam` | `login` | `[[]pam_access]*` | console login; locked password, nologin; access.conf: F6 |
| `pam` | `runuser*` | | root only (`pam_rootok`); `runuser` has no `pam_systemd`, `runuser-l` has it as optional; uses move to `wex-s0-run` (WO-5) |
| `pam` | `su*` | | NNP; authentication `wexsys` cannot give |
| `pam` | `sudo*` | | NNP; `wexsys` not in sudoers |
| `pam` | `cron` | | FINDING F7 (WO-6) |
| `pam` | `access.conf` | | FINDING F6 (WO-6) unless it holds `-:wexsys:ALL` |
| `pam` | `*` | | Debian's stacks (common-*, chfn, chsh, chpasswd, newusers, other, passwd, ppp, vmtoolsd): no `pam_exec`; `wexsys` cannot authenticate |
| `cron` | `cron` | | FINDING F7 (WO-6) |
| `cron` | `crontab` | | FINDING F7 (WO-6) |
| `cron` | `/etc/cron.deny` | `*wexsys*` | the fix for F7 |
| `cron` | `/var/spool/cron/crontabs` | | must stay without a `wexsys` file; F7's fix removes one |
| `cron` | `/etc/crontab` | | root's system crontab |
| `cron` | `/etc/cron.*` | | root's packaged jobs |
| `udev` | `*` | | Debian's packaged rules: they run on kernel and daemon device events. `wexsys` can open only the devices in the `device` rows; opening them raises no uevent, and network devices a client creates in its own user and network namespace raise events only in that namespace, which the initial udevd does not see. A later change that lets `wexsys` cause such an event shows here |
| `nm-dispatcher` | `*/01-ifupdown` | | runs root-owned `if-*.d` scripts with the interface and method as data; NetworkManager's changes are polkit-gated and refused for `wexsys` |
| `nm-dispatcher` | `*` | | must be reviewed: a script that runs anything chosen by `wexsys`-writable data is a finding |
| `cups` | `backends` | `not installed` | not in the package list |
| `mta` | `sendmail` | `not installed` | no mail delivery that could run a pipe as the user |
| `crash` | `core_pattern` | `core` | no crash helper (no `systemd-coredump`, no pipe); non-dumpable processes produce no core |
| `crash` | `*` | | a debugger or crash helper installed: must be reviewed |
| `device` | `/dev/userfaultfd` | `crw------- root:root` | root only (and the filter blocks the ioctl range) |
| `device` | `/dev/null` | | expected |
| `device` | `/dev/zero` | | expected |
| `device` | `/dev/full` | | expected |
| `device` | `/dev/random` | | expected |
| `device` | `/dev/urandom` | | expected |
| `device` | `/dev/tty` | | expected |
| `device` | `/dev/ptmx` | | expected |
| `device` | `/dev/fuse` | | expected (FUSE mounts are not uevents) |
| `device` | `/dev/net/tun` | `crw-rw-rw- root:root` | Debian's default; creating an interface needs `CAP_NET_ADMIN` in the network namespace's owner, so a client can do it only in its own user and network namespace, invisible to the initial udevd; not a route (extends the design's expected list) |
| `device` | `/dev/vfio/vfio` | `crw-rw-rw- root:root` | Debian's default VFIO container node; without a group device (root-only) it reaches no hardware; not a route (extends the expected list) |
| `device` | `/dev/autofs` | `crw-r--r-- root:root` | read-only node; its ioctls need `CAP_SYS_ADMIN`; not a route |
| `device` | `/dev/kmsg` | `crw-r--r-- root:root` | reading is limited by `dmesg_restrict=1`; information only |
| `device` | `/dev/bus/usb/*` | `crw-rw-r-- *` | read-only USB descriptors (Debian's default 0664); writing (control transfers) is refused; information only |
| `device` | `/dev/rfkill` | `crw-rw-r-- root:netdev` | read-only for `wexsys` (not in `netdev`): radio state events; information only |
| `cgroup` | `/sys/fs/cgroup/system.slice/wex-session0*/memory.pressure` | `-rw-r--r-- wexsys:wexsys` | systemd hands a service's `memory.pressure` to its user so it can register a PSI trigger (MemoryPressureWatch); it changes no limit and reaches no other process |
| `cgroup-owned` | `/sys/fs/cgroup/system.slice/wex-session0*/memory.pressure` | | as above |
| `cgroup` | `*` | | must not happen: nothing in the hierarchy is delegated to `wexsys` (the helper's subtree belongs to root) |
| `cgroup-owned` | `*` | | as above |
