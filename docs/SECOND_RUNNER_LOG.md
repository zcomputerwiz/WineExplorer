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
  failed with `fatal: not a git repository: '../../../../.git/worktrees/.../modules/wine'` (fixed on `claude/fakebus-uids`).
- **Reserve UIDs 1001-1006** (B138): `scripts/accountsd-fake-bus.py` fixes alice to dave at 1001-1004 and builtin at
  1005, and the suite adds its own accounts to it by UID. On a fresh distro `wexadm` and `wexstd` are the first users
  after 1000 and take 1001 and 1002, which replaces alice and bob: `s0_accounts_chain` then fails ("wexstd cannot read a
  user through the chain"). Until the fake users move (`claude/fakebus-uids`), a runner holds the numbers with
  placeholders: `useradd --no-create-home --shell /usr/sbin/nologin --no-user-group -g nogroup -u N uidholdN` for N in
  1001..1006.
- `wsl -d wexbuild2 ... --exec env WEX_SUITE_ONLY=NAME bash ...` passes the variable to a detached run.
- No `deb-src` was needed: the package list names the `-dev` packages, so `apt-get build-dep wine` is not required.
