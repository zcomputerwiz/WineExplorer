# Debian GNU/Linux with WineExplorer Installer & Live System

This document specifies the architecture, implementation, testing procedures, and milestone verification for the Windows XP–cloned installation system for Debian 13 (Trixie, amd64) running the WineExplorer desktop shell.

---

## Current validation status (2026-10-12)

The installer continuation passed the full Wine build and scripted interactive
and zero-input installations on QEMU/KVM. Missing-answer and unavailable-target
boot cases also left the test disk unchanged. See
[INSTALLER_TEST_REPORT.md](INSTALLER_TEST_REPORT.md) for evidence, final ISO
hashes, corrections and test limits. The milestone table below records imported
claims; the new report is the current acceptance evidence.

Build only from the open-resource source tree on the build VM. Do not use the
development VM's source overlay for an ISO. Never run make install in
~/inst/build. The package script uses a configured build from the same
assembled checkout and stages it with DESTDIR.

Native text setup build dependencies include `build-essential`, `pkg-config`,
`libfdisk-dev`, `libblkid-dev`, `libncurses-dev`, `libpam0g-dev` and `libsodium-dev`, in addition to the Wine and
Debian live-build toolchains.

Existing live-build state requires `--clean`; incremental chroot reuse is not
supported. The builder fails early instead of reusing package-stage markers
with a bootstrap filesystem that lacks the kernel. Packaging also requires a
configured `BUILD_DIR` from the same checkout and never falls back to copying `/usr/local` from the
build machine.

```sh
cd ~/src
bash scripts/assemble.sh
bash installer/configure-wine.sh          # build/wow64, as the packages need it (WoW64: 32-bit programs are required)
bash scripts/lab/wex-make.sh -C build/wow64 -j8
sudo -n env BUILD_DIR="$PWD/build/wow64" \
    WORK_DIR=/srv/protonexplorer/wineexplorer-iso-work \
    OUT_ISO=/srv/protonexplorer/wineexplorer.iso bash installer/build-iso.sh
```

Run the scripted installation inside WSL2 Debian or Linux with QEMU/KVM,
ImageMagick and Tesseract installed. It creates a disposable disk, partitions and
formats it, leaves the CD attached across restart, completes GUI setup/OOBE, and
logs on the passwordless second user. Use a dedicated VM name; the script
replaces its state directory and disk.

```sh
bash installer/tests/install-interactive.sh /path/to/wineexplorer.iso \
    /path/to/gitignored/password.txt wex-install
```

The password file must stay outside Git; Windows CR/LF is stripped by the test.
Screenshots are saved under `/tmp/vmtest/wex-install/steps/`. Use
`scripts/vmtest.py text`, `shot`, `key` and `clicktext` to investigate failures.
Do not describe a timed-out test as passing or substitute manual clicks for an
unmodified automated rerun.

Use `vmtest.py shutdown NAME` for normal ACPI shutdown before installed-disk
inspection; `stop` quits QEMU abruptly and can leave an unreplayed filesystem
journal. `installer/tests/install-unattended.sh` now performs this shutdown
before its read-only checks. `boot-safety.sh` compares logical disk contents for
negative cases, using fixtures from `prepare-safety-isos.py`.

Recent fixes include blank-disk enumeration, partition selection, license
reflow, resume-from-disk boot entry, no live-medium eject prompt, template-prefix
generation in the Linux runner, user-specific template paths on first logon,
passwordless account mode, OOBE wording and wizard default-button focus.
Setup/OOBE Win32 programs no longer use `system()` to run Linux commands through
Wine's `cmd.exe`.

The GRUB menu explicitly selects the resume entry when setup is in progress,
including on media whose initial default is unattended installation. This
prevents the added entry from shifting the numeric default to the live desktop
after the first restart.

Unattended mode requires both the kernel argument and a readable answer file.
An absent file falls back to interactive setup. If a specified `TargetDisk`
cannot be found, setup stops without falling back to another disk. An omitted
`TargetDisk` currently selects the first disk; specify it explicitly for tests
(`/dev/vda` with the QEMU virtio configuration). Validate wrong-target behavior
against unchanged disk contents, and validate a complete zero-input install
separately.

LightDM/custom greeter integration (W7) passed fresh installed-system acceptance.
The installer polish work completed the visual parity and integration items:
- GUI setup uses Wizard97 headers, classic styling without themes, sequential billboard step indicator advancement, and an initially empty Owner Name field.
- Date and Time settings use a shared XP time zone list (`wextimezone.h`) with full Unicode CLDR Windows<->IANA mapping, date and time pickers, and DST indicator.
- Automatic Updates choice from OOBE is written to `/etc/wineexplorer/setup/automatic-updates` and applied to `/etc/apt/apt.conf.d/20auto-upgrades` via `unattended-upgrades`; `AutomaticUpdates=Yes/No` is supported in answer files.
- Text setup partition and format screens use Windows XP wording (`C: Partition4 ... on Disk 0 at Id 0 on bus 0 ... [GPT]`) with disk bus adaptation, keeping Linux device paths in logs only; the reboot countdown bar is red/brown without percentage text.
- The installed system starts through Vintner Boot ([VINTNER_BOOT.md](VINTNER_BOOT.md); the default since
  2026-11-10, and since 2026-11-11 the only loader, when the GRUB path was removed). Its menu is hidden and names
  WineExplorer, not Debian (owner decision, 2026-11-10): "WineExplorer (date)", then "WineExplorer (date): Advanced
  Options", which shows the XP Advanced Options menu ([SAFE_MODE.md](SAFE_MODE.md)), and the two Recovery Console
  entries. To open it, press F8 on UEFI machines, or hold Shift on BIOS machines. `/etc/os-release` stays Debian's,
  because other programs read it.
- The desktop template properly displays the Recycle Bin icon on first logon.

---

## 1. Architecture and Stages

The installation medium is a bootable hybrid ISO image produced using Debian's `live-build` tool (`installer/build-iso.sh`). The boot environment and installed target payload share the same compressed root squashfs (`/live/filesystem.squashfs`).

### Package Versioning

`installer/package-wine.sh` versions `wineexplorer` and `wineexplorer-session` from the packaged WineExplorer commit, matching `installer/package-wexcomp.sh`: `11.19+wex<YYYYMMDDHHMMSS>.<hash12>-1` and `1.0+wex<YYYYMMDDHHMMSS>.<hash12>-1` (UTC committer timestamp and the first 12 characters of the commit hash). Because Debian compares `upstream_version` before the debian revision and treats an empty string as sorting below `+`, both sort above the old fixed versions (`11.19-wineexplorer1`, `1.0-1`), while `wineexplorer-session`'s `Replaces: wineexplorer (<< 11.19-wineexplorer2)` still matches only the old pre-split package. `installer/tests/build-test-iso.sh` passes the exported commit's suffix via `WEX_PACKAGE_VERSION_SUFFIX` (e.g. `wex20261222081200.2478c3d1ced0`) through `installer/build-iso.sh` to `package-wine.sh` so the build clone's own `HEAD` is ignored. Without that variable, `package-wine.sh` reads the checkout it lives in, appends `.dirty` when tracked files in the checkout (or submodule gitlinks) differ from `HEAD`, and falls back to the fixed versions with a warning when git or a checkout is unavailable. Dirty submodule working trees are ignored during the check because `scripts/assemble.sh` modifies `wine/` in place during a normal build.

### Stage 1: Text-Mode Setup (`installer/textsetup/`)
- **Console Environment**: Runs on `tty1` via `wex-textsetup.service` with `StandardOutput=tty` and kernel flags `quiet loglevel=3 systemd.show_status=false`.
- **Display**: 80×25 VGA text console cloning Windows XP: blue background (`0x0000AA`), white text, yellow highlight headers, status bar at line 24.
- **Disk Safety**:
  - The default boot entry boots the live system or prompts interactively; no disks are modified without explicit user confirmation.
  - Unattended mode is activated **only** when `wexunattend=<path>` is present on the kernel command line.
- **Partition Editor (`screens.c`)**:
  - Built with native `libfdisk` and `libblkid` (no fragile `sfdisk` shell wrappers).
  - Detects all disks (excluding live boot medium and loop/zram devices) and presents partitions and unpartitioned free regions in Windows XP layout (`Disk 0 (<model>, <size> MB) on <bus>`).
  - Key bindings:
    - **C**: Displays "Create partition" screen with minimum and maximum size prompts, creating the partition in the selected free region.
    - **D**: Displays XP partition deletion confirmation screen requiring **L** to confirm deletion.
    - **ENTER**: Selects an existing partition or creates a partition filling the free space.
  - **Partition layout** (the layout Vintner Boot needs, [VINTNER_BOOT.md](VINTNER_BOOT.md) section 4.1): every disk
    Setup prepares is GPT, on BIOS and UEFI machines alike. A blank disk, or an MBR disk with no partitions, gets a
    new GPT label. An MBR disk that has partitions is refused with a message (delete them first), as Windows Setup
    refuses an MBR disk on UEFI. Setup gives the disk three system partitions, in this order, before the first
    partition the user creates or selects:
    - BIOS boot, 2 MB, no file system: Vintner Boot's GRUB core image on BIOS machines;
    - EFI system, 512 MB, FAT32;
    - Boot storage (XBOOTLDR type `BC13C2FF-59E6-4262-A352-B275FD6F7172`), 2048 MB, FAT32 labelled `BOOTSTORAGE`,
      with GPT attribute 63 ("no-auto") so `systemd-gpt-auto-generator` never mounts it. It is never listed in
      `/etc/fstab`: Vintner Boot mounts it by PARTUUID when it needs it.

    A system partition the disk already has (found by its GPT type, for example the EFI system partition of an
    installed Windows) is reused and never formatted unless it has no FAT file system. A notice lists the
    partitions Setup will add before anything is created; ESC goes back. System partitions are listed without a
    drive letter (`Partition2 (EFI System) [vfat]`) and cannot be selected as the install target; C: is the first
    partition that is not a system partition. Partitions start on 1 MB boundaries. A partition Setup has only
    planned (not yet written) shows `[New (Raw)]`, never the file system of a deleted partition that started at the
    same place, and Setup clears old file system signatures (`wipefs`) from the system partitions it creates
    before formatting them; the BIOS boot partition gets no file system.
  - Unattended mode always writes a new GPT label on the target disk: the three system partitions and the root in
    the rest of the disk.
- **Filesystem Formatting**:
  - "Format the partition using the ext4 file system (Quick)"
  - "Format the partition using the ext4 file system"
  - "Leave the current file system intact" (enabled only when the selected partition is already formatted as ext4). An old system there, an old
    WineExplorer or any other Linux, stays beside the new one but cannot start anything in it (OS-146, `installer/textsetup/previous.c`):
    - Before the EFI partition is mounted, everything on the partition except `/home` and `lost+found` moves by single renames into `/previous-system` (`.2`
      and so on when there is one), which only root can enter. So no program with the setuid bit and no device file of the old system can be reached. Nothing
      is deleted, except the old `/swapfile`, in whose place Setup makes its own; a file of that name without a swap signature moves like the rest.
    - The folder is called `/previous-system.part` until all of it is there; an interrupted Setup goes on from there.
    - The new system is copied into `/new-system.part` (root's, 0700), on a formatted partition, too. When all of it is there and on the disk, each name moves
      to the top by one rename, `usr` last; then the EFI partition is mounted and the start files are written. Of the new home folders only those move that
      `/home` does not have. A `/new-system.part` that Setup finds is an interrupted copy: it is deleted without a question, the only thing that is, and
      its room counts as free. A cut between the renames, or after them, leaves something that the next Setup moves aside like any old system.
    - Both systems need room: the files of `layout.inf` and 8960 MB. Setup says how much there is and how much it needs, at this screen and once
      more before it moves anything, and does not begin without it. When there are `/previous-system` folders of earlier installations, it names them with size
      and date and can delete one at a time, after a question of its own whose default is to keep it. The partition is mounted read-only until then, and the folder is
      compared with the listed one (inode and date) before anything in it goes. An
      unattended Setup deletes nothing and ends with the message. Links are not followed and other file systems not entered in anything that Setup deletes.
    - The new system gives its account numbers anew. So each folder in `/home` becomes root's, 0700 (the folder itself only), and
      `/home/.previous-owners` keeps the numbers. Files that lie in `/home` itself become root's, 0600; links there go to `/previous-system/home`. `/home/administrator`, which
      the layout has as well, stays the old one; the end of OOBE hands it over (`--pending`). When an account of the same name is made, by whatever program, `useradd` runs
      `/etc/shadow-maint/useradd-post.d/50-wineexplorer-home`, and `wex-home-handover` gives it the folder: what had the old owner's number
      inside gets the new one's, links are not followed, a file that has another name outside of the folder keeps its owner. Setuid and setgid bits and capabilities of files in there
      go, and device files become root's: the old system's root could have left them. One handover runs at a time (`/run/wex-home-handover.lock`). Homes of
      domain accounts (`/home/DOMAIN/user`) keep their owners; the join takes the same rights away (`wex-home-handover --clean DOMAIN`) before it opens the
      folder, and leaves it closed when that fails. A `/home` that is a link is not handled (`ADMIN_GUIDE.md` 1.2). The old `.wine` goes into
      `.wine.backup-DATE.XXXXXX/prefix`, and the first logon makes a new one from the template.
  - Nothing is written to disk until the user confirms the format screen.
- **Copy Engine**:
  - Driven by `/run/live/medium/setup/layout.inf` (generated at build time by `installer/tools/mklayout.py`).
  - Uses in-process copying via `copy_file_range` (falling back to buffered `read`/`write`), preserving ownership, modes, extended attributes, and timestamps. Symlinks and device nodes are recreated from file list metadata.
  - Byte-accurate progress bar: `bytes copied / total bytes` updated on every buffer chunk, with real-time file status line.
  - Error handling: Displays Windows XP retry/skip/cancel modal screen if a file read or write fails.
- **Target Sanitization & Swap**:
  - Automatically purges live-boot artifacts (`live-boot`, `live-config`, `/etc/sudoers.d/live`, `/etc/sudoers.d/wineuser`, live `wineuser` home, `/setup`, `/etc/live`, `wex-textsetup.service`).
  - The status line names each part. What the programs write goes to Setup's log, never over the screen (`installer/textsetup/setuplog.c`: only ncurses
    has the terminal): `/run/wineexplorer-setup.log` until the new system is in place, then `/var/log/wineexplorer-setup.log` there, which GUI Setup continues.
    When removing the live packages fails, Setup goes on, and the log has a line that begins with `Setup: warning:`.
  - Creates a dedicated swap file (`/swapfile`) sized at 1.5× RAM (capped at 8 GB) with `/etc/fstab` entry.
  - Installs the start-up files: Vintner Boot (`installer/textsetup/install-vintner.sh`,
    [VINTNER_BOOT.md](VINTNER_BOOT.md) section 4.2). The disk then starts on BIOS and UEFI alike. If this step
    fails, Setup stops with "Setup cannot continue", shows the last five lines of the log and names `/var/log/vintner-install.log` on the new
    installation; there is no other loader to fall back to. (Until 2026-11-10 Setup installed GRUB, and an ISO built
    with `--grub` still did until 2026-11-11.)
  - Sets `/etc/wineexplorer/setup/stage` to `gui` and triggers a 15-second red countdown bar before ejecting media and rebooting.

---

### Stage 2: GUI-Mode Setup (`wine/programs/setup/`)
- **Execution Context**: Runs on the first boot from the installed disk before the display manager starts (`wex-setup.service`).
- **Runner**: Executes as a dedicated unprivileged system account (`wexsetup`) inside an isolated Wine prefix on Xorg `vt7` at 1024×768 resolution.
- **Billboard Slideshow**: Native Win32 billboard featuring the classic Windows XP 5-step progress indicator on the left (Collecting information, Dynamic Update, Preparing installation, Installing Debian, Finalizing installation), rotating feature panels on the right, and remaining time estimation computed from remaining steps.
- **Interactive Wizard Pages**:
  1. *Regional and Language Options*: Locale selection, keyboard layout.
  2. *Personalize Your Software*: Registered Owner, Organization.
  3. *Computer Name and Administrator Password*: Hostname validation (alphanumeric and dashes, max 15 chars), root password input and verification. Since 2026-11-09 (`docs/SAFE_MODE_WORKORDER.md` C4), the same password also goes to the `administrator` account, XP's built-in Administrator. The package creates that account locked, and `wex-gui-setup.sh` copies root's hash to it. Root keeps getting the password as before, and a blank password leaves both locked.
     When the password or the time zone (4) cannot be set, a message offers Retry, or Cancel to go on without it; an answer that only comes too late is
     asked for again for up to an hour (the computer's name and the time zone: ten minutes). An unattended installation goes on, and `/var/log/wineexplorer-setup.log` has the error.
  4. *Date and Time Settings*: Time zone combo, NTP synchronization checkbox.
  5. *Networking Settings*: Typical (DHCP) vs Custom settings.
  6. *Workgroup or Computer Domain*: Workgroup name (`WORKGROUP`).
- **Unattended Mode**: Reads answer file (`unattend.sif`) via `GetPrivateProfileStringW`, applies configured settings directly, and skips interactive wizard dialogs while maintaining full billboard visual status.
- **Privilege & System Integration**:
  - Uses system D-Bus with non-interactive polkit authorization (`interactive = FALSE`):
    - Hostname: `org.freedesktop.hostname1.SetStaticHostname` (`WexHostnameSet`).
    - Timezone: `org.freedesktop.timedate1.SetTimezone` (`WexTimedateSetTimezone`).
    - Regional formats and keyboard layout: `setup.exe` applies the keyboard layout immediately via
      `WexKeyboardSetNow` (`setxkbmap`, no shell) and stages validated 8-hex KLID/LCID files (and decimal GEOID) in
      `/etc/wineexplorer/setup/`. After `setup.exe` exits, `wex-gui-setup.sh` publishes them as root and runs
      `wex-apply-regional`, which writes `/etc/default/keyboard` (updating console-setup via `setupcon --save-only`)
      and `/etc/default/locale` (keeping `LANG` and `LC_MESSAGES` in `en_US.UTF-8` and setting `LC_*` format
      categories only after `wex-locale-gen` and `locale -a` confirm the locale is installed).
      `wex-locale-gen.service` ensures any locale named in `LANG=` or `LC_*=` is generated before OOBE and the
      logon screen (`scripts/wex-locale-gen.sh`). It may take as long as it works, and is tried again when it fails
      (`scripts/wex-while-working.sh`, which session 0's services use too).
    - Root Password: SHA-512 crypt hash passed to AccountsService User0.
  - Polkit authorization is guarded by `/etc/polkit-1/rules.d/49-wexsetup.rules` requiring presence of `/etc/wineexplorer/setup/stage`.
- **User Template Prefix**: Builds clean `/etc/skel/.wine` template prefix via `wineboot -u`, ensuring instant first logon for created users.
- **Stages**: only the runner writes `/etc/wineexplorer/setup/stage`, whole (`wex_setup_set_stage`): `machine` when `setup.exe` has its answers, and
  `oobe` when the template prefix and the machine root are complete; then it reboots into Stage 3. A start after a power cut in `machine` asks
  nothing again and makes the machine's files again. A step that fails leaves the stage as it is and says why on a text screen, in the journal and
  on the serial port; ENTER restarts (`UPDATE_POWER_CUT.md`, "An installation that is cut off").

---

### Stage 3: Out-of-Box Experience (`wine/programs/oobe/`)
- **Execution Context**: Runs on second boot (`wex-oobe.service`) under `wexsetup` on Xorg `vt7`.
- **Wizard Sequence**:
  1. *Welcome*: Windows XP Luna Blue background greeting.
  2. *Automatic Updates*: Records the choice; `wex-oobe.sh` applies it to Debian's packages (`20auto-upgrades`). Our own packages follow with the update service (`OPEN_STEPS.md` OS-79).
  3. *Internet Connectivity*: the state of the network, and the wireless networks with their strength (`oobe_wifi.c`, through wexhost and
     NetworkManager). Connect asks for the password (with "Show characters", again after a wrong one), "Other network" for the name of a
     hidden one; the page says so when there is no wireless adapter, when its driver or firmware is missing, and when it is turned off.
     A network with WPA3 takes about 25 seconds to say that a password is wrong (NetworkManager tries until then), and a weak
     signal looks the same, so the page names both. A password is put on the disk only when the network has accepted it: an attempt
     that fails or is cut off leaves nothing, and a saved network keeps the password it had there. (After one that is cut off,
     NetworkManager itself goes on with the new password until the computer restarts.)
     "Next" is "Skip" without a connection and always works. The connection belongs to all users, and its password is given to NetworkManager
     only. polkit lets wexsetup do this while Setup's stage file is there (`49-wexsetup.rules`). Networks that ask for a user name are not
     joined here (OS-29). Tests: `scripts/setup-wifi-check.sh`, and
     `scripts/lab/wifi-vm.sh` in a VM.
  4. *User Account Creation*: Five user name fields, individual password entry dialogs.
  5. *Thank You*: Final transition summary.
- **User Provisioning**:
  - Accounts created via AccountsService `CreateUser` (`WexUserCreate`). The service copies `/etc/skel` before it answers, and a call waits 2 minutes: when the
    answer comes too late, OOBE looks for the account for as long as the service lives (an hour at most) and completes it. The stage goes only when every account
    has its password and its session; otherwise a message offers Retry, or Cancel to change the name or the password. Check: `scripts/setup-slow-check.sh`.
  - Meanwhile the finish page (in an unattended installation the blue background) says "Setup is creating the accounts. This can take several minutes
    on a slow computer." and its buttons are gray. After a failure, Cancel leaves Back and Finish usable.
  - Each name is noted in `/etc/wineexplorer/setup/accounts-begun` before its account is made. When OOBE is interrupted (a power cut), OOBE asks
    again, and the same names are completed. `useradd` writes `/etc/passwd` first and the home folder after that, so such an account can be locked, without a home
    or with half a Wine prefix: `wex-oobe.sh` makes what is missing before (`wex_setup_mend_begun`). It removes nothing, since the home folder can be an old system's.
    A name that was begun and then given up for another one goes after OOBE (`wex_setup_drop_unfinished`); its folder is closed again and waits for an account
    of that name (`wex-home-handover --take-back`).
  - First user is provisioned with `AccountType=1` (administrator, automatically assigned to `sudo` group).
  - The user name fields refuse Administrator, in any case, because the package makes that account (since 2026-11-09, `docs/SAFE_MODE_WORKORDER.md` C4).
  - Copies template prefix from `/etc/skel/.wine` to `/home/<user>/.wine` with proper user ownership.
- **Display Manager & Autologin**:
  - If exactly one user was created and that user has no password: `WexUserSetSession` asks AccountsService to enable automatic login. In Debian 13 this writes LightDM's main configuration (the legacy `[SeatDefaults]` section).
  - If multiple users or passwords exist: displays the Wine `logonui.exe` Welcome screen, running as the unprivileged `lightdm` account with its own prefix, `/var/lib/lightdm/.wine` (until 2026-11-08 `.wine-logon`, which the greeter moves on its next start). GTK greeter remains installed for recovery.
- **Cleanup** (the stage `cleanup`, from the moment `oobe.exe` is done; the stage file goes last):
  - Terminates running Wine instances and user processes.
  - Deletes temporary user `wexsetup` (`userdel -r -f wexsetup`).
  - Removes `/etc/wineexplorer/setup` staging directory.
  - Deletes `/etc/polkit-1/rules.d/49-wexsetup.rules`.
  - Sets `/etc/wineexplorer` directory permissions to `755 root:root`.
  - Sets `/var/log/wineexplorer-*.log` permissions to `640 root:adm`.
  - Disables setup systemd units and starts LightDM.

---

## 2. Unattended Installation

An unattended response file (`unattend.sif`) can automate the complete installation process from boot to desktop:

```ini
; Unattended installation answer file for WineExplorer
[Data]
AutomaticUpdates = Yes

[Unattended]
UnattendMode = FullUnattended
OemSkipEula = Yes
AutomaticUpdates = Yes
TargetDisk = /dev/sda
Repartition = Yes
; MokPassword = ""           (with Secure Boot on: 1-256 printable ASCII chars, no spaces)

[GuiUnattended]
TimeZone = "UTC"
AdminPassword = ""
OEMSkipRegional = 1

[UserData]
FullName = "Administrator"
OrgName = "WineExplorer Organization"
ComputerName = "WEX-PC"

[Networking]
InstallDefaultComponents = Yes

[WexOobe]
User1 = "wineuser"
User1Admin = 1
```

- Build with `--unattended --clean`: `sudo ./installer/build-iso.sh --unattended --clean` (sets GRUB default entry to `Install (unattended)`).
- The ISO carries Vintner Boot's `vintner-core` and `vintner-platform` packages as files under `/setup/vintner`,
  together with Setup's step, and their dependencies (`systemd-boot-efi`, `systemd-ukify`, `sbsigntool`) are in the
  live system.
  - By default `build-iso.sh` builds the packages from the `vintner` submodule (Vintner Boot, pinned like `wine`
    and `wexcomp`; `git submodule update --init vintner`). It uses that project's `ci/package/build-debs.sh`, which
    needs Debian 13 and the build dependencies in `vintner/debian/control`: debhelper and golang-go, plus git,
    dpkg-dev, fakeroot, curl, cpio, kmod, xz-utils, binutils, grub-pc-bin, systemd-boot-efi and python3-pefile.
    The build downloads the recovery image's Debian packages.
  - `--vintner=DIR` takes packages already built in DIR instead.
  - The live system, which Setup copies to the disk, has no stock boot loader. Of GRUB it has only `grub-common`,
    whose `grub-mkimage` Vintner Boot uses for the BIOS core image; the ISO's own GRUB comes from live-build.
- Boots directly into Stage 1, partitions `TargetDisk`, formats, copies files, reboots into Stage 2 (applies hostname, timezone, locale), transitions to Stage 3 (provisions `wineuser` as administrator), configures LightDM autologin, cleans up temporary setup state, and launches into the WineExplorer desktop session without a single keystroke.

### Running Automated Install Tests in WSL2 (`wexbuild`)
From the repository root inside `wexbuild`:
```bash
# 1. Package Wine into the live-build staging area
./installer/package-wine.sh

# 2. Build the live hybrid ISO
WORK_DIR=/root/iso-work/work OUT_ISO=/root/iso-work/wineexplorer.iso ./installer/build-iso.sh --clean

# 3. Run interactive end-to-end installation test in QEMU/KVM
./installer/tests/install-interactive.sh /root/iso-work/wineexplorer.iso /root/install-test-password.txt wex-test-vm
```

---

## Secure Boot

Text-mode Setup supports UEFI installations with Secure Boot enabled using Vintner Boot tier B (a per-machine signing
key enrolled once as a Machine Owner Key through MokManager):

- **Detection**: Setup reads `/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c` (4 attribute
  bytes followed by a single value byte; `1` means enabled). On BIOS, without `efivarfs`, or on any read error, Setup
  treats Secure Boot as off and behaves unchanged; on UEFI it says so in `/var/log/vintner-install.log`.
- **Notice and one-time password**: When Secure Boot is on, Setup shows an early notice page (before anything is
  written to disk) explaining the one-time MokManager step. At the end of Stage 1, Setup generates an 8-character
  password from `/dev/urandom` (no modulo bias) out of 23 lowercase letters and digits: without `l`, `o`, `i`, `0`, `1`, `u`,
  `v` (easily confused), and without the letters that a German or French keyboard has elsewhere (`a m q w y z`), because MokManager assumes a US
  keyboard; shows it spaced out clearly with the MokManager steps (**Enroll MOK**, **Continue**, **Yes**, password,
  **Reboot**), and waits for **ENTER** with no countdown. The page says that the blue screen asks only once: MokManager
  deletes the request before it shows its menu, so after "Continue boot", or when the computer is turned off there, the installed
  system does not start with Secure Boot on. F1 shows the way back: at "Verification failed" ENTER, then any key
  within 10 seconds, "Enroll key from disk", the disk EFI (Setup gives its EFI partition that label; BOOTSTORAGE is listed too and
  does not have the file), `EFI/vintner/machine-cert.cer`, Continue, Yes, Reboot, without a password. Or Secure Boot off in the
  firmware settings. Nothing is lost either way.
- **Password handling**: Setup writes the password to a mode-`0600` temporary file on `/run` (tmpfs, bind-mounted into
  `/target/run`), passes its filename as the optional 7th argument to `install-vintner.sh` using `execv`, and unlinks
  the file on every exit path (including failure). `install-vintner.sh` never reads or logs the file's contents; it
  passes `--secure-boot B --mok-password-file <chroot path>` to `vintner install` when an ESP is also present.
- **`sbsigntool` requirement**: `installer/build-iso.sh` adds `sbsigntool` (`sbsign` and `sbverify`) to the live
  system through `vintner.list.chroot`. `layout.inf` copies it into the target and text-mode Setup does not purge it.
  `install-vintner.sh` verifies both `sbsign` and `sbverify` inside the target chroot and fails with a clear message if
  either is missing. Installs with `--firmware both` (BIOS boot + ESP) remain supported.
- **Failure screen**: If the start-up step fails for any reason, Setup shows the last five meaningful lines of the target's
  `/var/log/vintner-install.log` (control characters filtered and cut to the screen width) alongside
  "Setup cannot continue". With Secure Boot on it adds what to do if MokManager appears at the next start (the request may
  already be written, for a password that nobody has seen): "Continue boot".
- **Unattended installs**: `[Unattended] MokPassword` supplies a 1–256 character printable ASCII password with no
  spaces. If omitted or empty with Secure Boot on, Setup generates one, shows the final password page, and waits for
  **ENTER**; if provided and valid, Setup reboots without waiting.
- **Important**: Turning Secure Boot **on** later on a system that was installed with Secure Boot off stops the system
  from starting, because its boot loader was not set up and enrolled for Secure Boot.
- **Test script**: `installer/tests/secureboot-install.sh ISO [VM_PREFIX]` tests both a Secure Boot on install (via
  `scripts/vmtest.py start --efi-secure`, driving MokManager by OCR and key presses, reporting Secure Boot state,
  kernel lockdown status, and `vintner status`) and an unchanged Secure Boot off install.

---

## 3. Milestones and Acceptance Evidence

This is the imported milestone report. Each batch since installs on BIOS and UEFI
(`TOOLING.md`), so what counts today is there; GRUB and GDM in the table are history.

| Milestone | Description | Status | Evidence Location | Verification Summary |
|---|---|---|---|---|
| **F1** | Repository & Build Cleanliness | **DONE** | Repository git log & `.gitignore` | History rewritten; binaries and deb packages removed from git; `.gitignore` enforced; `setup.exe` and `oobe.exe` built in Wine build system (`wine/programs/setup`, `wine/programs/oobe`). |
| **F2** | Disk Safety on Boot Timeout | **DONE** | `installer/test-evidence/F2/` | Booted ISO without keys; GRUB timeout booted Live session; hard disk VDI remained byte-for-byte identical (`sha256sum` matched). |
| **F3** | Partition Preservation & Editor | **DONE** | `installer/test-evidence/F3/` | Pre-partitioned disk with test file; partition list displayed all partitions and free spaces; delete required `L` confirmation; "Leave intact" preserved file across install. |
| **F4** | Progress Bar & Quiet Console | **DONE** | `installer/test-evidence/F4/` | Copy progress driven by `layout.inf` byte count; updated smoothly; quiet console with zero kernel or systemd message bleed. Screenshots at 25%, 50%, 75%. |
| **F5** | Clean Target State & Bootloader | **DONE** | `installer/test-evidence/F5/` | Target disk verified clean: no `live-*` packages, no `wineuser`, no live sudoers, `/swapfile` created and active, GRUB MBR installed. |
| **F6** | Interactive Stage 2 GUI Wizard | **DONE** | `installer/test-evidence/F6/` | All 6 wizard pages displayed over billboard; computer name, timezone, locale, and admin password applied via D-Bus; input sanitized against shell injection. |
| **F7** | Interactive Stage 3 OOBE | **DONE** | `installer/test-evidence/F7/` | Two user accounts created, first user in `sudo`; password prompts honored; GDM greeter displayed (autologin suppressed for multi-user); both users logged into WineExplorer desktop. |
| **F8** | Unattended Mode End-to-End | **DONE** | `installer/test-evidence/F8/` | Zero-touch install from ISO boot to desktop; answer file settings applied with return code 0; `wexsetup` and setup rules cleanly purged; logs secured to 640 `root:adm`. |
| **F9** | Documentation & Verification | **DONE** | `docs/INSTALLER.md` | Comprehensive documentation matching code, tests, and security architecture. |

---

## 4. Current Limitations & Missing Features

1. **Text-Mode Repair Subsystem**: The "To repair Debian GNU/Linux with WineExplorer... press R" option is not there (the welcome screen has no such line). The Recovery Console is an entry of the start menu of the installed system. `OPEN_STEPS.md` OS-89.
2. **Offline PackageKit Repository (`/pool`)**: Dynamic component installation (e.g. LibreOffice, Samba) from an offline optical pool repository during Stage 2 does not exist; all default system packages are currently pre-installed in the base squashfs. `OPEN_STEPS.md` OS-80.
3. **Active Directory / Domain Join**: Stage 2 and OOBE currently support Workgroup membership (`[Identification] JoinWorkgroup`); joining a domain is not possible in Setup. After the installation it is, in System Properties (`DOMAIN_JOIN.md`). `OPEN_STEPS.md` OS-86.
# Refactor acceptance — 2026-10-13

The installer now packages the same checkout's assembled Wine submodule
and owned src modules. Fresh full build/install, public ISO build and
interactive QEMU installation pass; see [refactor/P4.md](refactor/P4.md)
for source pins, ISO hash and exact evidence. Default build directory is
build/wow64. Packaging rejects a different configured source and the legacy
~/inst/build; never run make install there, including staged installation.
Current build instructions are [BUILDING.md](BUILDING.md).
