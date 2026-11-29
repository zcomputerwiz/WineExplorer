<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Second test runner: setup log (wexbuild2)

Working notes for a `docs/TOOLING.md` section on a second runner. Machine: Windows 11 Home, 16 CPUs, 15 GB RAM in
WSL, a separate host from wexbuild/wexgpo. Started 2026-11-27 with the owner's agreement (distro, packages, D: disk).

## What was installed, and where

- WSL distro `wexbuild2`: `wsl --install Debian --name wexbuild2 --location D:\WSL\wexbuild2 --no-launch`
  (Debian 13.5, root by default, `/tmp` is tmpfs). The machine's other distro, Ubuntu-24.04, is not used.
- Packages: wexgpo's `apt-mark showmanual` list (250 packages, from the orchestrator) plus `wixl` (so that `c7_msi`
  runs). Not in the repository: ask the orchestrator for the list. Installed by `scripts/lab/wexgpo-provision.sh`
  (writes `/etc/wsl.conf` with systemd, `/root` mode 755, user `wexdev` with UID 1000, i386 architecture, ccache with
  `/var/cache/wex-ccache/ccache.conf`, Wine Mono and Gecko in `/usr/share/wine` and `/usr/local/share/wine`).
- Submodules, in the Windows worktree: `git submodule update --init wine wexcomp vintner` (not recursive). Reached
  GitHub with the existing credentials.
- Build tree `/root/WE-prefetch`: `scripts/lab/wexgpo-setup-tree.sh master development` (shallow clones from GitHub,
  assemble, configure `--enable-archs=i386,x86_64`, first build).

## First results (2026-11-27, master 43449c93, Wine b50318330cf3)

`wex-run.sh full`: ALL PASS in 51 minutes with the UIDs held and warm trees: sync 1, build 0, T1 2, normal 451 checks
36, broker 0, lab build 3, lab 308 checks 8. Cold: tree setup (`wexgpo-setup-tree.sh`) about 30 minutes, first
`wex-run.sh` sync 5 and incremental build 17. `c7_installers` is SKIP (not run in this configuration).

## Paths and commands that had to change

- Scripts run from an LF copy under `/root/lf/scripts/lab` (the Windows checkout has CRLF). The provision and
  setup-tree scripts find their helpers next to themselves, so the whole `scripts/lab` was copied.
- Run WSL commands with `--cd /root`. WSL starts in the caller's directory, and in a git worktree on D: Linux `git`
  fails with `fatal: not a git repository: .../D:/...` (the worktree's `.git` file holds a Windows path).
  `wexgpo-provision.sh` died at its `git config --global` step because of it.
- A long job started from a host-side background task is killed with that task (timeout, 10 minutes at most): start it
  inside the distribution with `setsid nohup ... &` and watch its log.
- **The Windows `wine` submodule must be checked out with LF line ends** before WSL syncs from it. Windows git has
  `core.autocrlf=true`, which Linux git in WSL does not see, so `wex-run.sh`'s sync took every file as changed (11,731)
  and copied CRLF files over the clone (`configure: cannot run config.sub`). Run once in the worktree:
  `git -C wine config core.autocrlf false`, then delete the tracked files and `git -C wine checkout -- .` (a plain
  `checkout-index -f` left them CRLF). Seven files are CRLF in the repository itself and stay so.
- `wex-run.sh` resolves a submodule's relative `gitdir:` path against the caller's directory, not the submodule's: it
  failed with `fatal: not a git repository: '../../../../.git/worktrees/.../modules/wine'` (fixed with B138, master 9dd8dc94
  and later; a checkout where `wine/.git` is a directory takes the old branch and was always fine).
- **UIDs 1001-1006 (B138, fixed on master 9dd8dc94 and later):** `scripts/accountsd-fake-bus.py` used to fix alice to dave at
  1001-1004 and builtin at 1005, and the suite adds its own accounts to it by UID. On a fresh distro `wexadm` and `wexstd`
  are the first users after 1000 and take 1001 and 1002, which replaced alice and bob: `s0_accounts_chain` failed
  ("wexstd cannot read a user through the chain"). The fake users now sit at 50001-50005 (inside the helper's range of
  regular accounts, UID_MIN 1000 to UID_MAX 60000; above that it treats an account as not human). For a head from before
  the fix, hold the numbers with placeholders: `useradd --no-create-home --shell /usr/sbin/nologin --no-user-group -g
  nogroup -u N uidholdN` for N in 1001..1006, and remove them again (`userdel`) once the head has the fix.
- `wsl -d wexbuild2 ... --exec env WEX_SUITE_ONLY=NAME bash ...` passes the variable to a detached run.
- No `deb-src` was needed: the package list names the `-dev` packages, so `apt-get build-dep wine` is not required.

## Optimizations (2026-11-28)

- **ccache and the MinGW compilers.** The Debian package makes its `/usr/lib/ccache` wrappers when it is installed, for the
  compilers that exist then, and `wexgpo-provision.sh` installs ccache after the MinGW packages: the wrappers were there only
  for the versioned names (`i686-w64-mingw32-gcc-14-posix`), not for the plain `i686-w64-mingw32-gcc` and
  `x86_64-w64-mingw32-gcc` that Wine's Makefile calls, so no PE compile used the cache (`ccache -s` after several builds: 943
  calls, 43 MB). `update-ccache-symlinks` adds them (check: `ls -l /usr/lib/ccache | grep mingw32-gcc`; wexbuild has them).
  `wex-make.sh` sets `CCACHE_DIR=/var/cache/wex-ccache` itself; the cache is one per distribution.
- **Packages from a copy, no download.** A second distro was provisioned from the first one's `/var/cache/apt/archives`
  (1,094 `.deb` files) and `/var/cache/wineexplorer/downloads` (Mono, Gecko), copied through a folder on D: before
  `wexgpo-provision.sh`. apt-cacher-ng pays off only for ISO builds.
- Timings (16 CPUs): first tree (`wexgpo-setup-tree.sh`, ccache cold, MinGW through ccache) 20 minutes; a warm sync of the
  same commit 1 minute, of a new Wine commit 5 to 10; a full run with warm trees 48 to 57 minutes (T1 2-3, normal suite 36,
  lab build 0-3, lab suite 8).

## A second distro on the same host, and what two suites at once do (wexbuild3)

Same kind of machine as wexbuild2 (`wsl --install Debian --name wexbuild3 --location D:\WSL\wexbuild3 --no-launch`, same
provisioning). All WSL distributions share one kernel and one network namespace but have their own PID namespaces: a
process of one is invisible to the other (`pgrep`, `/proc/PID`), so `pkill` and x0lab's `/proc/PID/cwd` cannot cross over.
Unix sockets are one shared table (`ss -x` shows the same sockets in both). No fixed abstract socket name was found: the
abstract names seen were kernel autobind names (`@` and 5 hex digits, unique by construction), systemd's per-boot bus
names and `@/tmp/.X11-unix/Xn` (`Xvfb -displayfd` picks numbers that do not collide).

- `scripts/lab/wex-run-split.sh` (normal on one distro, labt1 on the other): the wall time is the normal leg, about 39
  minutes against 48 to 57 for one distro, a saving of a quarter, not half. While the other distro runs a suite, two cases
  are skipped on purpose (kernel settings are shared): the `suid_dumpable=1` case in `c2_ptrace` and
  `c4_file_system_without_leases` in `c4_noleases`; both pass alone (`WEX_SUITE_ONLY=c2_ptrace,c4_noleases`). So the split
  is for fix loops, not a merge check (batches use one distro's `full`).
- Start the two legs from the Windows host, or directly detached inside each distro. Started from inside a WSL distro through
  `wsl.exe`, one leg ended right after T1 with its output lost.
- Races the overlapped runs showed, each its own bug: B146 (c5_concurrent alone has no window for its first request pair), B153
  (the section snapshot's `cp -a` of `/etc/wineexplorer` died on wex-accounts' `.accounts-<hex>` temporaries; fixed, with
  `scripts/test_snap_race.sh`), B155 (c5_concurrent: the approved request of the pair gets error 1062, ERROR_SERVICE_NOT_ACTIVE;
  it happened in one overlapped and one solo run, so overlap is not needed), and a c7_s2/c7_s3 'no consent window' pair in a
  run that had been disturbed by hand. Solo baseline on master + B146 + B153, three `full` runs back to back: 52 and 48
  minutes ALL PASS, the third failed in c5_concurrent (B155). B145 is the umbrella.

## Traps met while running suites

- `wex-run.sh` deletes `build/wow64/.wex-built` when a building mode starts its sync. A run killed after that leaves no marker,
  and the suite-only modes (`normalsuite`, `labsuite`, `t1suite`) then say `the build is not from this worktree: built unknown`:
  run a building mode (`build` is enough) first. After a killed or failed run, `wex-run.sh clean` removes the fixture.
- `WEX_SUITE_ONLY=NAME` runs only the sections NAME needs by `SEC_TABLE`. A section with an undeclared dependency fails alone
  (B146); rerun its group (`c5`) rather than one section. A section failure ends the suite when its restore cannot undo the
  section (c5_concurrent's broker), and every later section reads `not reached`.
- PowerShell: `$pid` is read-only, and `$?` inside a double-quoted string passed to `wsl` is expanded by PowerShell. Put
  commands in a script file and run `wsl -d NAME -u root --cd /root --exec bash FILE`. Git Bash needs `MSYS_NO_PATHCONV=1` and
  `wsl.exe`. A watcher that treats any output of `wsl.exe` as a result fires early: test the file with `test -s` and the exit status.
- A host-side background job lasts at most its timeout; the runs themselves go detached (`setsid nohup`), with start and end
  stamps in files.
