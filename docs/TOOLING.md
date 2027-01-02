# Agent tooling catalog

This is a static inventory of the requested snapshot and lab workflows, not every repository tool. Entries below
were checked against the named files; they describe commands for later use, not
commands executed during this inventory. Hundreds of additional files exist under
`scripts/`; do not infer their arguments, safety, or runtime from their names.
Read the entry point and its dependencies before using an unlisted tool. Runtime
estimates below are script sleep/timeout bounds, not measured durations.

The `scripts/wexbuild-root` files are a read-only 2026-11-05 mirror, not proof of the live `/root` contents. Commands are for later use and have not been run in this inventory. `scripts/wexdev.sh` and `docs/WEXDEV.md` are untested; acceptance is pending.

## Decision table

| I want to… | Use | Constraints |
|---|---|---|
| Build / sync | `bash scripts/wexdev.sh build [wine-relative paths...]` | Untested, acceptance pending; calls live `/root/sync-wine.sh`, which does not propagate deletions. |
| Create a prefix / run a probe | `wexdev.sh prefix NAME [--gate K=V]`; `wexdev.sh run NAME [--arch 32\|64\|both] EXE [args...]` | Untested, acceptance pending; unique prefix and owned Xvfb. |
| Run Wine module tests | `wexdev.sh test MODULE [TEST...]` | Untested, acceptance pending; both architectures, but no composited-shell guarantee. |
| Provision roles / run service | `wexdev.sh sysrole up\|status\|down\|reset`; `wexdev.sh svc NAME EXE [args...]` | Untested, acceptance pending; root and exclusive fixture paths. See WEXDEV.md for account and arch options. |
| Push last build to guest / run elevated | `wexdev.sh guest PORT push`, `guest PORT elev PROG [ARGS]`, `guest PORT debug CH` | Accepted 2026-11-06 on VM B (push of both architectures with md5 round trip, elev with a Windows path, debug off). Needs the manifest and build in the running distro (`WEXDEV_HOME`, `WEXDEV_BUILD`), a staged guest (`restage.sh`) and an exclusive guest. `guest PORT sysrole status` reports `foreign or unmarked machine root` for a guest provisioned by the lab scripts (no `.wex-lab-owned` marker); use `sysrole up` on a guest made for it. |
| Run an owned Linux graphics fixture | `scripts/run-isolated-graphics.py` | Private namespaces and socket directory; nested runner owns process cleanup. |
| Test fresh-prefix Explorer startup | `scripts/test_b4_explorer_fresh.sh` | Unprivileged Linux user; fresh temporary prefix and owned Xvfb. |
| Check sysrun security | `scripts/test_wex_sysrun.sh` | Root; creates temporary users, group and `/opt` fixture. |
| Check machine-root metadata rollback | `scripts/test_b3_machine_root.sh` | Root; creates disposable users, groups and fixtures. |
| Inspect DWM reference behavior | `scripts/dwm-probes-README.md` | Build project probes; visible-pixel acceptance still needs guest evidence. |
| Inspect style controls | `scripts/theme-gallery-probe.c` | Changes active visual style unless passed `-`; displays for 40 seconds. |
| Run old DWM visual or clock fixtures | Lab copies of `p4-visual.sh` or `p6-test.sh` below | Global process kills and fixed prefixes; exclusive distro use. |
| Use ChromiumLab VM B | `launch-16g-b.py`, `wait-ssh-b.sh`, `g-b.sh` | Separate overlay and SSH port 2236; coordinate VM ownership. |
| Sync a selected source delta | `scripts/sync-files.py`, `sync-archive.py`, `sync-overlay.py` | Archive streams to stdout; deletion is a separate destructive step. |
| Compare package relationships | `scripts/compare_package_relations.py OLD NEW [--json]` | Searches `.deb` files recursively and exits 0/1/2 for no outside new requirement/new external requirement/call or package error. |
| Add project license headers | `python3 scripts/add-license.py --dry-run` | Without `--dry-run` modifies eligible source files. |
| Check an installed test disk for files of the wrong width | `scripts/lab/installed-disk-widths.sh DISK...` | Read-only, as root where the disks are; for installed and updated images before a batch ships (B356). |
| Make a disk with an old system for Setup to go over, and check it afterwards (OS-146) | `scripts/lab/old-disk.sh make IMAGE`, `check IMAGE`; `plant DIR` puts the same traps into a real old system | Root, loop devices; a second or two for each. `FREE_MB=N` (too little room), `DIRTY=1` (a journal to replay), `OLDER_MB=N` (a `/previous-system` that Setup can delete), `PLAIN_SWAPFILE=1`; the made system does not start. `check` reads the shut-down disk and changes nothing |

## Tests that provision a system role

Tests that provision a system role (`test_sysrun_server.sh`,
`test_e1s6_transport.sh`, `test_pam_worker.sh --disposable-guest`) run as root
in **wexbuild or a throwaway VM** and must never remove `/etc/wineexplorer` or
`/usr/local/libexec/wineexplorer` in shared lab guest **VM B**. A job once deleted
them from VM B and the guest had to be re-provisioned with
`guest-sysrole/push.sh`. NEVER run these provisioning fixtures in VM B. A refusal
because system-role paths or users already exist is correct: select a clean
owned machine instead of deleting or moving installed state. S6/S10 need the
clean sysrun fixture; S7 also needs its disposable S2 identities/password file
provisioned in that owned environment. Do not borrow VM B's live role for them.

## Recipes

These are source-derived commands for a later coordinated run, not tested by this documentation pass. In Debian WSL set `LAB=/mnt/d/DeepThought/ChromiumLab`. VM B uses SSH 2236; the fixed MSI tracing/deployment wrappers below use VM A on 2235. Coordinate disk and guest ownership first.

1. **Boot B and wait.** In a separate terminal, use `wsl -d Debian -u root --exec unshare --mount --propagation private env WEX_G4_RUN_NAME=vmb-run-01 python3 -B /mnt/d/DeepThought/ChromiumLab/launch-16g-b.py`, with a fresh run name. Then in Debian: `bash "$LAB/wait-ssh-b.sh" 60` and `bash "$LAB/g-b.sh" 'uptime'`. Default B lifetime is 900 seconds (`WEX_VMB_SECONDS`); a 60-second SSH wait is not a guest-test completion check.
2. **Deploy rebuilt DLLs.** Once accepted, `wexdev.sh guest 2236 push` can push its last successful manifest from an environment with both artifacts and SSH credentials. For the historical combase experiment on **A**, place both builds under `msi-fixval-20261105/dlls/{x86_64-windows,i386-windows}/combase.dll`, then `bash "$LAB/msi-fixval-20261105/deploy.sh"`. It replaces the shared runtime and retains one dated backup per architecture; verify hashes and restore deliberately. The services variant is `bash "$LAB/msi-svc-r4-20261105/deploy-svc.sh"` on A.
3. **Browser fixture and result.** On B, with the fixture, helper scripts, installer and runtime already in their hardcoded guest locations, `bash "$LAB/chromium-installer-20261105/run-validate5.sh"`; it deletes guest `chromium-5` and launches asynchronously. Poll `bash "$LAB/g-b.sh" 'cat /home/debian/development-validation-20261101/chromium-5/result.json'` until `finished` appears; inspect `error`, `install_exit`, `fixture` and `chromium_functional`, not merely launcher success. The private-loopback fixture installs from the local mini installer and uses a local HTTP fixture.
4. **Fresh installer with internet.** On B, with the named Edge MSI and runtime already present, `bash "$LAB/chromium-installer-20261105/run-edge-net.sh"`; poll `bash "$LAB/g-b.sh" 'tail -30 /home/debian/edge-net.log'` for `DONE` and `MSI_EXIT`, then inspect `/home/debian/edge-net-20261105/msi.log`. This deletes that fixed output/prefix, uses the guest network, and has 120-second wineboot and 600-second MSI timeouts; do not wrap it in `--private-loopback`.
5. **Pull results.** After completion, `bash "$LAB/chromium-installer-20261105/pull5.sh"` copies four named B artifacts into existing `run5/`, overwriting names. For the A fixval trace use `bash "$LAB/msi-fixval-20261105/pull.sh"`; for service round 4 use `bash "$LAB/msi-svc-r4-20261105/pull-r4.sh"`. Those overwrite their dated local result names and tolerate some missing files; check completeness.

## Per-tool reference

### wexdev (untested, acceptance pending)

See [WEXDEV.md](WEXDEV.md) for exact commands, overrides, dependencies and acceptance plan. Defaults are build `/root/WE-prefetch/build/wow64`, clone `/root/WE-prefetch/wine`, state `/root/wexdev`, timeout 120 seconds per bounded operation, 2 MiB log cap and a shared lock. Build has no overall make timeout. Prefixes are under state; sysrole creates `/var/lib/wexdev-sys` and fixed system configuration and must refuse foreign setup. `svc` restores the hive on cleanup, retaining a backup if restoration fails. Guest push retains `.bak-wexdev`, checks MD5 and can leave earlier files replaced on failure. Once accepted, its build supplies a status-checked interface over sync (not a replacement for the still-called sync helper); test replaces ordinary p6 module-test use, but not its composited desktop; run/prefix can replace generic dc setup, but not dc2's screen-color capture. Preserve those visual fixtures until equivalent evidence exists.

### GPO lab runners (wexgpo; docs/GPO_LAB.md, "Everyday commands on wexgpo")

* `scripts/lab/gpolab-batch.sh [BRANCH [SHA]]` (root, wexgpo; about 40 min warm): ISO of BRANCH (`wexgpo-iso.sh`),
  clone checked at SHA, then `gpo-lab.sh machines wex-gpo` with the build's own `join-ps` files. Log
  `/var/tmp/gpolab-batch.log`. The `gpolab` check of a batch head.
* `scripts/lab/gpolab-machines.sh [GUEST...]` (root, wexgpo): the installed-machine guests on the disk already there,
  with this tree's tools and gpupdate script in the overlays. Log `/var/tmp/gpolab-machines.log`.
* `scripts/lab/wex-suite-only.sh SECTIONS` (root, wexgpo): build, then `WEX_SUITE_ONLY=SECTIONS wex-run.sh normal`
  (partial, never a merge check); the section results are printed.
* `installer/tests/ad/gpo-lab.sh machines SOURCE_VM [GUEST...]` (the three above call it), `machine.sh`
  (`WEX_AD_BASELINE=make|use|check`) and `base-guest.sh`: the base disk and the guests.

### Repository

* `scripts/run-isolated-graphics.py`: `python3 scripts/run-isolated-graphics.py --socket-root /var/tmp/owned-lab/sockets -- python3 scripts/check-g3-correctness.py --wine-build BUILD --output-dir OUT --g4-correctness`. Requires privileged Linux namespace/mount support and an absolute owned socket root. Creates private mount and network namespaces and a temporary filesystem X socket directory; `--private-loopback` verifies a fresh network namespace and brings up only its loopback. The child must bound and clean its own Wine/Xvfb. Empty generated socket directory is removed; nonempty directory is retained. Runtime is that of the nested command. Interrupt forwards SIGINT then, after 30 seconds, SIGKILL to its process group.
* `scripts/test_b4_explorer_fresh.sh`: `bash scripts/test_b4_explorer_fresh.sh WINE_BUILD_DIR`, optionally `WEX_B4_HELPER=1`. Requires unprivileged user, Xvfb and x86_64 MinGW C++; builds a tray probe, boots a temporary prefix and exercises 32/64-bit console and tray startup. Prints PASS or failure and diagnostics; cleans its own prefix, wineserver and Xvfb. Wine commands have 120-second bounds; no measured overall runtime. Its comments explicitly say this smoke test alone does not reproduce the original conhost crash.
* `scripts/test_wex_sysrun.sh`: `sudo bash scripts/test_wex_sysrun.sh`; requires gcc, python3, setpriv and runuser. Creates throwaway users/group, a setgid fixture under `/opt/wexsysrun-test-$$`, and temporary homes; trap removes them and kills fixture processes. Prints individual PASS/refusal results. Runtime not stated. `tools/wex-sysrun/wex-sysrun.c` is the launcher and `tools/wex-sysrun/sysrun-probe.c` its fixture, not standalone harness commands.
* `scripts/test_b3_machine_root.sh`: `sudo bash scripts/test_b3_machine_root.sh`. Exercises `scripts/setup-machine-root.sh` against disposable `/tmp` fixtures using `WEX_MACHINE_ROOT`, `WEX_SKEL_PFX`, `WEX_MACHINE_GROUP`, `WEX_BACKUP_DIR`, `WEX_SKIP_WINEBOOT=1`, `WEX_SYSRUN_ENABLE=0`. Creates/deletes test users/groups and directories, changes fixture ACLs and modes, and writes temporary logs. Requires ACL utilities; runtime not stated. This is Unix-tier testing, not proof of Windows elevation.
* `scripts/textmatch-check.sh`: `W=BUILD bash scripts/textmatch-check.sh` (optional `OUT`, `WINEPREFIX`, made new and removed at the end). Builds and runs `scripts/textmatch-test.c` with `src/dlls/wexsearch/textmatch.c` for 64- and 32-bit (B349): UTF-8 (with/without BOM), UTF-16LE (with/without BOM), UTF-16BE (with BOM) and CP1252, case modes, chunk borders, empty/truncated/invalid/random inputs against a reference decoder, plus a 200 MB ASCII benchmark; then `scripts/textmatch-fuzz.c`, random files, phrases and block sizes with a fixed seed (`ROUNDS=20000`). Last line `PASS textmatch-check`.
* `scripts/search-stop-check.sh`: `W=BUILD bash scripts/search-stop-check.sh` (optional `OUT`, `WINEPREFIX`, made new and removed at the end; `ENGINE_DIR` to test another `search_engine.c`). Builds `scripts/search-stop-test.c`, which includes `src/dlls/wexsearch/search_engine.c` with file functions that block on request, for 64- and 32-bit: `search_stop` returns within 100 ms while a read or a folder listing hangs, no message after it, no leak, 1000 quick starts and stops leave no thread, unstopped searches find the right files. Each run is limited to 180 s. Last line `PASS search-stop-check`.
* `scripts/check-dcomp-surface-screen.sh`: `bash scripts/check-dcomp-surface-screen.sh` in its expected wexbuild environment. Hardcodes `/root/WE-prefetch/build/wow64`, `/root/dc-pfx`, display `:79`; kills all matching wineserver and Xvfb processes, replaces `/root/grab`, captures up to 400 X screen frames and reports green/yellow observations. Requires Xvfb, xwd, xwdtopnm and Pillow; Wine test timeout 90 seconds, initialization up to 150 seconds. It is not safe in a shared distro.
* Screen captures: `xwd -root` (Debian x11-apps 7.7) can return black for a window that lies wholly inside another window of the same visual and colormap, because it reads the overlap through the lower window. This caused B136's false "black Save As". Before chasing anything black, confirm it with `import -window root` or a direct root `XGetImage`. `check-dcomp-surface-screen.sh` and `scripts/wexbuild-root/dc2.sh` still capture with xwd.
* `scripts/dwm-probes-README.md` lists exact MinGW commands for the four host measurement probes, their outputs and what they measure. For example, from repo root: `x86_64-w64-mingw32-gcc -Wall -O2 scripts/dwm-frame-metrics-probe.c -o dwm-frame-metrics-probe.exe -lgdi32 -luser32 -ldwmapi`. The executable writes stdout and `Z:\tmp\dwm-frame-metrics-probe.txt`; runtimes are not stated. Other `scripts/dwm-*-probe.c` files are separate visual probes; inspect each source and its caller for arguments and lifetime.
* `scripts/wexbuild-root/wayland-placement-cases.sh` (`CASE=...`, the list is in its header), `wayland-scale-cycle.sh`,
  `wayland-hosted-resize.sh`, `wayland-shell-cpu.sh`: the headless Wayland cases, without a VM. Set `W` (the wow64 build) and
  `COMP` (wexcomp's `labwc`); there is no default for either, and the run is refused without them. The helper programs
  (`wex-winctl`, `scale-window-probe`, `wex-vpointer`, `vkey-client`, `fs-twowin`, wexcomp's zone clients) are built from the
  checkout into `$OUT/tools` at every run by `lib-lab-tools.sh`; nothing in `/root` is used. `PROBE`, `CTL`, `VP`, `DM`,
  `ZONE_CLIENT` and `ZONE_ORPHAN_CLIENT` name a built one instead. The protocol files come from the source `COMP` was built
  from (meson's record), else the `wexcomp` submodule, or `WEXCOMP_SRC`. Needs gcc, make, x86_64 MinGW, wayland-scanner,
  libwayland-dev, libxkbcommon-dev, wayland-protocols (for `NATIVE=resnap`), wlr-randr, grim, foot, python3-pil. Without a DRM render node (WSL) `COMP` must be a build without
  SceneFX (`-Dscenefx=disabled`): a SceneFX build stops with "Failed to find any DRM render node". WSL's read-only
  `/tmp/.X11-unix` (no sticky bit; wexcomp cannot start Xwayland) is handled: as root the scripts run in a mount
  namespace with a directory of their own. Do not type with `wtype`
  into Wine: it uploads its own keymap, and Wine reads the key codes as other keys; use `scripts/vkey-client.c`. Give
  sessions that run at the same time their own `WINEPREFIX` and `OUT`. The scripts
  stop only what runs in their own `WINEPREFIX` (`lib-stop-mine.sh`), never by name alone: a `pkill -f app-id=wex-` at the end of
  `wayland-hosted-resize.sh` once took the foot of another run, whose `CASE=max` then failed with "not on the output".
* `scripts/wexbuild-root/appbar-room.sh` (`W=BUILD`, `SESSION=x11` or `SESSION=wayland COMP=LABWC`, about four minutes): docked bars of programs take their place out of the work area (BINT-113, `appbar-room-probe.c`), 64- and 32-bit, with a hiding taskbar, with a maximized program that hangs while a bar docks (the taskbar has to go on), on X11 also at 144 DPI with a program that knows nothing of the DPI, on Wayland also on a second monitor. The expected values are those of Windows 11 (`docs/WINDOWS_APPBARS.md`). Last line `PASS appbar-room x11` or `PASS appbar-room wayland`.
* `scripts/audio-power-check.sh` (`W=BUILD PARTS="devices card sound power sleep"`): Volume Control, the default devices in Sounds and Audio Devices (64- and 32-bit), the sockets of a sound card (`card`, with the stand-in `fake-sound-card.c`) and Power Options through their dialogs, against a real PulseAudio of its own (or, for `devices`, `card` and `sound`, `SOUND_SERVER=pipewire`: PipeWire with WirePlumber) and stand-ins for logind, UPower, power-profiles-daemon and LightDM (`power-fake-bus.py`); no VM. Needs pulseaudio, pulseaudio-utils, python3-dbus, python3-gi and xserver-xorg-video-dummy; about thirteen minutes, four of them `sleep`. Last line `PASS audio-power-check`.
* `scripts/audio-power-check.sh` (`W=BUILD PARTS="sound power sleep"`): Volume Control and Power Options through their dialogs, against a real PulseAudio of its own and stand-ins for logind, UPower, power-profiles-daemon and LightDM (`power-fake-bus.py`); no VM. Needs pulseaudio, pulseaudio-utils, python3-dbus, python3-gi and xserver-xorg-video-dummy; about eight minutes, four of them `sleep`. Last line `PASS audio-power-check`.
* `scripts/wexbuild-root/x11-power-requests.sh` (`W=BUILD PARTS="service shell sleep" BITS=64|32`; `power-requests-probe.c`, `x-idle.py`): Windows programs and services that keep the monitor or the computer awake, what the shell and the service `Power` do for them, with `power-fake-bus.py` for logind and the X server's screen saver for DPMS. A minute and a half without `sleep`, six to seven minutes with it. The harness does not run it. Not covered: a real logind. The service `Power` in a session 0 with a server of its own: section `s0_power` of `test_sysrun_server.sh` (`WEX_SUITE_ONLY=s0_power`, a minute), which the first run of the normal suite has.
* `scripts/wexbuild-root/x11-two-monitors.sh` (`W=BUILD PARTS="layouts place metrics plug icons restart start settings one dock" BITS=64|32`): the X11 session on two monitors of different sizes, plugged, moved and unplugged while running; `one`: a session with one monitor, `dock`: a laptop that goes on with another monitor, `place`: what `GetWindowPlacement` and `SetWindowPlacement` say on each monitor (`placement-monitors-probe.c` with `check-placement-monitors.py`, which also checks logs made on Windows; B385) (Xorg's dummy driver, no VM; BINT-65). `PARTS=composition` has all effects on and needs a run of its own. `CASE=unplug-windows STATE=normal|max|full OUTPUTS=2` of `wayland-placement-cases.sh` is the Wayland session's test of where windows go. `monitor-gone-probe.c` measures the same on Windows; it changes the display settings, so only in a VM.
* `scripts/wexbuild-root/x11-font-smoothing.sh` (`W=BUILD`, about one minute): the names under the desktop's icons and the Start button follow the font smoothing setting without a new logon (B320). Last line `PASS x11 font smoothing`; the harness runs it in `bint` (`smoothing`).
* `scripts/wexbuild-root/x11-clip-gone.sh` (`W=BUILD`, about two minutes): programs that confine the cursor and let it go on a desktop whose manager is there, was closed or was killed: none ends with an X error, and no window is hidden or resized because it got the id of the manager's clip window (B278, `x11-clip-gone-probe.c` in 64 and 32 bit).
* `scripts/wexbuild-root/x11-desktop-late.sh` (`W=BUILD`, about three minutes): the places of the desktop's icons when the user's Desktop folder cannot be read, or hangs (`ui-freeze-preload.c` holds it), while the shell starts, and is there later; goes away while the shell runs, with nothing or an empty folder in its place; an icon dragged meanwhile; large icons; the pictures of the files beside shortcuts to a folder and a program that do not answer (B389), with a drag, F5 and a menu meanwhile; the taskbar in a first logon while the Desktop hangs (B383). Needs `x86_64-w64-mingw32-gcc`. Last line `PASS x11 desktop-late`; the harness runs it in `bint` (`late`).
* `scripts/wexbuild-root/x11-themed-menus.sh` (`W=BUILD`, about eight minutes; `STYLES`, `DPIS`): All Programs, the classic Start menu, the desktop's and the taskbar's menu with
  Wine's own style, Classic, Luna, Aero, Fluent and high contrast at 96 and 144 DPI, looked at by columns of pixels: pictures, texts and arrows have places of their own (B402). Then
  `scripts/menu-bitmap-probe.c` in 64 and 32 bit against the numbers of Windows 11. The probe also runs on Windows (`OUT.txt 60`: only while nobody has touched the computer
  for 60 seconds). Last line `PASS x11 themed menus`.
* `scripts/icon-pick-probe.c` (`OUT.txt`; seconds, no window, here and on Windows): which image of an icon `LoadImage`, `PrivateExtractIcons` and `LookupIconIdFromDirectoryEx` take
  for a size that it does not have, and how it is scaled (B402). The numbers of Windows 11 are in user32's `cursoricon` test.
* `scripts/wexbuild-root/x11-exefile.sh` (`W=BUILD`, up to a quarter of an hour beside builds; `scripts/exefile-probe.c`): program files and their class (B391). Programs start once, directly
  from who asked, in the right directory and with their exact arguments: ShellExecuteEx in seven ways from and to 64 and 32 bit, the context menu, `start`, cmd, a shortcut, the Run
  dialog, double clicks; types, pictures; an older prefix gets the class. Last line `PASS x11 exefile`.
* `scripts/user-accounts-check.sh` (`W=BUILD`, root; no VM): User Accounts (also its colours with a dark theme and in high contrast), Change Password, Windows Security and Ctrl+Alt+Delete through their dialogs, with `user-accounts-probe.c` as the driver and as the accounts service, `accountsd-fake-bus.py` as AccountsService and logind, and `fake-passwd.sh` bound over `/usr/bin/passwd` and a script in place of `wex-protect-blank` in a mount namespace. Last line `PASS user-accounts-check`; the harness runs it in `bint` (`accounts`). `scripts/test_password_exchange.sh` (no build, seconds): the exchange of `src/dlls/wexhost/password.c` (passwd, wex-protect-blank, polkit's helper; all through `child.c`, wexhost's one way to run a program and talk to it) with that stand-in and, as root, with the machine's own `passwd` and PAM on a private copy of `/etc`.
* `scripts/setup-slow-check.sh` (`W=BUILD`, root; no VM; about two minutes): `setup.exe` and `oobe.exe` on a slow computer, with `accountsd-fake-bus.py` in place of AccountsService and copies of `/etc` and `/home`: an answer that comes too late, a refused password with Retry and Cancel, an account that is somebody else's, a `useradd` cut off in the middle; the computer name, the Administrator password and the time zone late or refused; the component list late, and answers lost during a download (`oobe-fake-coordinator.py`). `REAL=1 LATE=130` waits for the call's real limit.
* `scripts/setup-wifi-check.sh` (`W=BUILD`, root; no VM; about three minutes): the wireless networks on the first start's page for the Internet connection, with `net-fake-bus.py` in place of NetworkManager: the list, a wrong password (WPA2, WPA3, both together), an open and a hidden network, a network that is gone, a name that is not there, "Skip", no adapter, no firmware, turned off, no NetworkManager.
* `scripts/lab/wifi-vm.sh IMAGE OUT BUILD` (root, `/dev/kvm`, 6 GB of free memory; about ten minutes; `BITS=64` or `32` for one of them): the same page with the kernel, NetworkManager and wpa_supplicant of an installation image, in a VM with simulated adapters (`mac80211_hwsim`): WPA2, WPA3, both together, a hidden and an open network, wrong passwords, an access point that is switched off, no adapter, turned off and on, the program stopped in the middle of an attempt, and the connection after a restart. Pictures of the page are in `OUT/wifi-vm-64` and `-32`. The image is only read, nothing is downloaded. It starts oobe.exe itself, not `wex-oobe.sh`.
* `scripts/updates-window-check.sh` (`W=BUILD OUT=DIR`, root; no VM; `OUT` is made new): Windows Update (`wupdmgr.exe`), Automatic Updates (`wuaucpl.cpl` and the page of `sysdm.cpl`) and the shield in the notification area, in 64 and 32 bit, against a stand-in for `org.wineexplorer.Update1` (`updates-fake-bus.c`, or `.py` without libdbus) on a private bus (`docs/UPDATES_WINDOWS.md`). Needs `Xvfb`, libpng and both MinGW compilers; without a free `/tmp/.X11-unix` (WSL) give it a mount namespace of its own.
* `scripts/tray-icon-check.sh` (`W=BUILD`, under a minute): the icons that the shell keeps in the notification area (`src/include/wextray.h`) with a taskbar that refuses the first add, loses an icon or starts again. Last line `PASS tray-icon-check`; the harness runs it in `bint` (`trayicon`).
* `scripts/evtlog-write-check.sh` (`W=BUILD`, `WINE_INCLUDE` when the checkout has no `wine`; under a minute): `wex_evtlog_write` (Wine's `include/wine/wex_evtlog_write.h`, for the programs of session 0 that write events themselves) against a stand-in for the EventLog service that is busy, refuses, hangs or is missing. Last line `PASS evtlog-write-check`; the harness runs it in `bint` (`evtwrite`).
* `scripts/winver-check.sh` (`W=BUILD`, half a minute; from batch 1276 on): winver names WineExplorer's version beside Wine's, 64 and 32 bit.
* `scripts/wexbuild-root/x11-new-programs.sh` (`W=BUILD`, two minutes): "Highlight newly installed programs" in both styles of
  the Start menu, on Xvfb: a program that comes while the shell runs, after a restart, once it was started, after a week, and the option.
* `scripts/account-picture-check.sh` (`W=BUILD`, under a minute): an account's picture as wexres (`picture.c`) gives it to User Accounts, the Welcome screen and the Start menu: the middle square, and nothing at once for a small file that says it is 40000 x 40000 pixels, a long, broken or relative one, or a GIF whose frames are larger than it says or too many; the Unix path (the logon screen's) takes no GIF and at most 4096 x 4096. `COMPARE=1` shows what GDI+ alone needs for the former. Last line `PASS account-picture-check`; the harness runs it in `bint` (`accpicture`).
* `scripts/updates-restart-check.sh` (`W=BUILD`, root; no VM; about three minutes): "Restart now" of Windows Update asks the programs first: one that refuses at once, one that asks its user for longer than five seconds, one that agrees, one that is hung, one that goes on and never answers ("End Program" after 20 seconds: Cancel, again, End Now), one with a question of its own on the screen (the box does not cover it) and one that never returns from `WM_ENDSESSION`; `updates-fake-bus.c` is the update service and logind. Last line `PASS updates-restart-check`; the harness runs it in `bint` (`updrestart`).
* `scripts/wexbuild-root/x11-remade-focus.sh` (`W=BUILD`, about four minutes): the window in front keeps the keyboard when Wine makes its X window again, because the program extends its frame into the client area or calls `UpdateLayeredWindow` (BINT-76, `x11-remade-window-probe.c`); with all DWM settings, without `DwmFrameEffects` and without any (the default), 64- and 32-bit. Last line `PASS x11 remade-focus`.
* `scripts/wexbuild-root/theme-effects.sh` (`W=BUILD`, `SESSION=x11` or `wayland` with `COMP`, `LUNA`, `BITS=32` for a 32-bit shell, `PART="themes guards"` or one of `safe`, `taken`, `slow`, `busy`; about five minutes, nine more for the guards): Aero, Fluent and Fluent's frame turn the desktop effects on, Luna or Classic and high contrast off, for programs that are open; the two boxes in Display Properties > Appearance > Effects (OS-40, OS-42). The guards: no effects in Safe Mode and all of them after it; none, and nothing black, when another program composes the screen, at a start on a computer that draws too slowly, and when it gets too slow later; a computer that is only busy keeps them.
* `scripts/wexbuild-root/x11-start-menu-front.sh` (`W=BUILD`, less than a minute): the Start menu opens in front of a window over its place, three times by a click and twice by the Windows key (BGFX-14)
* `scripts/swap-child-probe.c`: is the last frame that OpenGL draws into a child window on the screen (BGFX-13)? Say `LOAD=N` for work for the GPU, `SAY=1` for each wrong frame. It shows the fault only on an X server that carries out swaps later than they are asked for. `scripts/child-redirection-probe.c`: what a child window with `WS_EX_LAYERED` and `WS_EX_NOREDIRECTIONBITMAP` shows of its GDI painting; layered children need a manifest for Windows 8 or later
* `scripts/wexbuild-root/x11-max-caption.sh` (`W=BUILD`, `BITS=32`, `THEMES=FOLDER` for other sources of the styles; half a minute): the title bar of a maximized window with Luna and Aero at 96 and 144 DPI is the same from the left to the right (BINT-132). It builds `scripts/caption-row-probe.c`; the pictures `*.bmp` in `OUT` show the bar and a tool window.
* `scripts/wexbuild-root/x11-hosted-remade.sh` (`W=BUILD`, about four minutes): Linux programs in Wine frames go on when the theme changes to one with desktop effects and back, twice, then maximized, then minimized (BINT-179): they run, fill their frames, were never given back to the root window, keep the keyboard, and their frames follow their size. `x11-hosted-client.c`: a plain one, one with a dialog, one with a window inside, one that shows its parent's background, one with OpenGL; and xterm and glxgears where they are installed ("SKIP" says that one is not). A run in which the frames were not made again fails. Last line `PASS x11 hosted-remade`.
* `scripts/wexbuild-root/x11-fluent-style.sh` (`W=BUILD`, `BITS=32` for 32-bit programs, about four minutes): the Fluent visual style after a live change of theme, the shell's bar with it, scroll bars under the mouse, menus, tool tips, lists and trees, the dark parts and which programs get them, and Classic, Luna and Aero as they were after the way back. Last line `PASS x11 fluent-style`.
* `scripts/wexbuild-root/wayland-menu-glass.sh` (`W=BUILD COMP=labwc`, `BITS=32`, a minute and a half): under Aero and Fluent in the Wayland session the menu bar and the scroll bars have no holes, also after they were taken away and given back; `x11-menu-glass.sh` is the same for X11.
* `scripts/wexbuild-root/x11-high-contrast.sh` (`W=BUILD`, `BITS=32` for 32-bit programs, about two minutes): high contrast switched on and off by a program and by a theme; the flag, the theme, the way back, frames (also of a program without `uxtheme`, `plain-frame-probe.c`), menus. Last line `PASS x11 high-contrast`.
* `scripts/wexbuild-root/x11-run-missing.sh` (`W=BUILD`, about a minute): what Run and `ShellExecuteEx` say about a program that is not there, 64 and 32 bit; the names of Wine's driver hosts in Services; the title of the Add Printer Wizard. Last line `PASS x11-run-missing`.
* `scripts/wexbuild-root/x11-shell-dpi.sh` (`W=BUILD`, `BITS=32` for a 32-bit probe, `LUNA=` a folder with the built Luna.msstyles, about three minutes): the shell at 96, 144, 120,
  192 and again 96 DPI in the X11 session, chosen in Display Properties > Settings > Advanced each time: programs started before the next logon keep the old DPI,
  then the taskbar, the Start button, the clock, the Start menu and the desktop's icons have the size for the new one, and an icon the user moved is in its cell.
* `scripts/wexbuild-root/x11-secure-pointer.sh` (`W=BUILD`, `BITS=32` for a 32-bit program, about a minute): on the secure desktop in the X11 session the pointer has the picture of the window under it, and an arrow beside it (BINT-160). The desktop is one with the same name, without the elevation of an installed system.
* `scripts/wexbuild-root/copy-skip.sh` (`W=BUILD`, half a minute): what each answer to "replace it?" does with one file, several and a folder, 64 and 32 bit (BINT-177). Last
  line `PASS copy-skip`.
* `scripts/wexbuild-root/desk-pages.sh` (`W=BUILD`, a minute): which page `control desk.cpl` opens for a number or a name (BINT-190). Last line `PASS desk-pages`.
* `scripts/wexbuild-root/folder-focus.sh` (`W=BUILD`, `WAYLAND=1` for the Wayland session, three minutes): which part of a folder window has the keyboard after questions, other
  programs, minimizing, going to another folder and with search results (BINT-178). Last line `PASS folder-focus`.
* `scripts/wexbuild-root/undo-files.sh` (`W=BUILD`, about four minutes): Undo of a copy and of a move, 64 and 32 bit: folders over folders, files added since, Cancel in the
  middle, two drives, 3000 files (BINT-184). `scripts/undo-files-probe.c` says how a case is written. Last line `PASS undo-files`.
* `scripts/wexbuild-root/x11-start-looks.sh` (`W=BUILD`, `BITS=32` for a 32-bit probe, about two minutes): what a user sees first in the X11 session: every program of the Start menu has a picture, Media Player and WordPad start by their names and by a click, the shortcuts of All Programs lead somewhere, and the names on the desktop can be read in high contrast and on a light desktop colour (BINT-141, BINT-142, `start-looks-probe.c`). Pictures in `OUT`.
* `scripts/wexbuild-root/x11-desktop-color.sh` (`W=BUILD`, `BITS=32`, a quarter of a minute; `desktop-color-probe.c`): a background colour chosen in Display Properties is there at once and at the next logon.
* `scripts/wexbuild-root/x11-theme-colors.sh` (`W=BUILD`, `BITS=32`, about three minutes; `sys-colors-probe.c`): after each change of the theme programs get its colours, during the change never the old ones again, and the links of an open Control Panel have the theme's colour; the themes of `LOGON`, chosen after high contrast, have the same colours after the next logon. `THEMES="Luna on off"` lets a program switch high contrast.
* `scripts/wexbuild-root/x11-open-window-colors.sh` (`W=BUILD`, `BITS=32` for the 32-bit Explorer, about half a minute; `scripts/open-window-colors-probe.c`): My Computer is open while the
  system colors change to loud ones; its bars, left pane and list must show the new ones and none of the old (BINT-145).
* `scripts/wexbuild-root/x11-shell-pictures.sh` (`W=BUILD`, `CASES`, `THEMES`, `DPI`, about three minutes for each case): the taskbar and the Start menu in five styles, 25 pictures for each case (`one`, `many`, `three`, `classic`). With `BEFORE=OUT` of a run with another build each picture has to be the same to the pixel; for changes that must not show. Run each case at the same time with its own `OUT` and `WINEPREFIX`, three at most. The pictures stay on the test machine. Last line `PASS x11 shell-pictures`.
* `scripts/wexbuild-root/x11-start-names.sh` (`W=BUILD`, `BITS=32` for a 32-bit probe, `DPI`, under two minutes): the Start menu with two columns for programs that read the screen (BINT-170): every entry with name, kind, place and state, by MSAA and UI Automation, the events, the default action, the focus apart from the mouse. Its program `scripts/start-menu-probe.c` is for other tests too: `place NAME` gives the middle of an entry on the screen, so that a test does not click at a fixed place.
* `scripts/wexbuild-root/x11-start-room.sh` (`W=BUILD`, `BITS=32` for a 32-bit probe, two and a half minutes): the same menu with little room (BINT-171): up to a hundred pinned programs on 1024x768 and 800x600, 144 DPI, what gives way and what scrolls, the wheel, the scroll bar, Home, End, Shift+F10, letters.
* `scripts/wexbuild-root/x11-taskmgr-pages.sh` (`W=BUILD`, about a minute): Ctrl+Tab and Ctrl+Shift+Tab in the 64-bit and the 32-bit Task Manager (BINT-163, `taskmgr-pages-probe.c`).
* `scripts/wexbuild-root/x11-remade-order.sh` (`W=BUILD`, about eleven minutes): a window that gets another X window under the mouse stays above the shell's desktop, in Wine's z-order and in X's (BINT-77, `x11-remade-order-probe.c`); the mouse, clicks and the cursor go through the hole of a window (a region, a color key, transparent pixels), a held button keeps the mouse when it is captured, and not without a capture (on Wayland `wayland-placement-cases.sh CASE=held`), a caption drags its window; without the DWM settings (the default) and with all, 64- and 32-bit. Last line `PASS x11 remade-order`.
* `scripts/wexbuild-root/x11-mouse-echo.sh` (`W=BUILD`, `ROUNDS=10`, about seven minutes): the mouse position in a virtual desktop that is smaller than the screen (B322, `mouse-echo-probe.c`, `x11-grab-move.c`): a program that moves the mouse several times in a row gets no earlier position back; the pointer comes back into the desktop somewhere else, or another X program takes it, moves it and lets go, as a native menu does: programs learn where it is; games that put the mouse back to the middle every frame, by position, with raw input and with ClipCursor. 64- and 32-bit. Last line `PASS x11 mouse-echo`.
* `scripts/wexbuild-root/wayland-mouse-resize.sh` (`W=BUILD COMP=LABWC`, under two minutes): the mouse resizes a Windows program's window
  under a headless wexcomp (BINT-100, `mouse-resize-probe.c`): each side and corner outwards and back, a program that limits its size
  (WM_GETMINMAXINFO), and a drag of the title, which only moves the window, also of an inactive one. After each drag the window is still
  the active one, a key pressed then arrives, and one pressed during the drag of a title does not (BINT-104; needs `wtype`); the same with a Linux program in front (`foot`). A program that makes itself narrower just after the drag, two drags one right after the other with a program that is late with its picture, one that is behind the mouse, and one that is dragged past its limit by the left edge and at once by the right one. Drags in haste: the pointer goes on in the same moment as the press, in part or all the way (BINT-121). The compositor takes one step of a resize per frame, so a test
  has to wait between the pointer's moves. `PROBE_CC=i686-w64-mingw32-gcc` for a 32-bit program. For a SceneFX build: `modprobe vgem`,
  `WLR_RENDERER=gles2` and `WEX_BLUR_TEST_VGEM=1`. Last line `PASS wayland mouse-resize`.
* `scripts/late-move-probe.c`: a program that starts to move its window only after the pointer has gone 20 pixels, in four ways, and how far the window goes (BINT-121). By itself with SendInput (Windows 11, X11); `late-move-probe wait` for a pointer from outside (Wayland).
* wexcomp `tests/wex/run-consent.sh` (root, about a minute): the screen and the input for the administrator's consent prompt alone (BINT-103): who may hold them, a lock screen and layer surfaces, and real keys and buttons, by running the compositor inside another one. It needs a build that reads another configuration file (`-DWEX_SYSRUN_CONF`, see the script's head); the rule is the same as in the build that ships.
* `scripts/wexbuild-root/wayland-consent.sh` (`W=BUILD COMP=LABWC`, root, under a minute): the same with Wine's driver and a stand-in for the elevation broker (`consent-hold-probe.c`): the rest of the screen is dimmed, keys and clicks go to the prompt, pictures are refused, the user's program is as before afterwards, also when the prompt is killed; without the system group the prompt is shown and the log says so. `COMP` is the build for `run-consent.sh`. `PROBE_CC=i686-w64-mingw32-gcc` for 32-bit programs. Last line `PASS wayland consent`.
* `scripts/wexbuild-root/x11-own-frame.sh` (root, about a minute): a Linux program with its own frame in the X11 session (`scripts/x11-own-frame-client.c`): maximized beside the taskbar, full screen over it, and back (BINT-123). `W` = the Wine build under test.
* `scripts/wexbuild-root/wayland-own-frame.sh` (`W=BUILD COMP=LABWC`, about ten minutes): a Linux program goes full screen, is maximized and comes back, three
  times (BINT-123, BINT-124), once with its own frame (`wayland-resnap-client.c` with `RESNAP_CSD=1`) and once with the Windows frame. The one with its own frame is also sized by its four corners (in 2 and in 7 steps of the mouse, an even and an odd number, and as fast as a hand does it), moved by its header bar, and pulled by it while it is maximized, which must do nothing. Its group ends while it is maximized or full screen and is made again (`WEX_TEST_DROP_GROUP`). On a second monitor at 150 % and without a taskbar it is sized by its left corners, maximized and full screen (BINT-128). With a taskbar that hides itself, the taskbar comes over the maximized program and not over full screen. `KIND=own`, `windows`, `again-max`, `again-fs`, `again-restored`, `hiding` or `scaled`: only one.
* `scripts/wexbuild-root/wayland-drag-monitors.sh` (`W=BUILD COMP=LABWC OUT=DIR`, `LOGPIXELS`, `TRIPS`, about eight minutes; `OUT` must not exist yet): a
  window is dragged by its title from a monitor at 100 % to one at 150 % and back under a headless wexcomp (BINT-109, `mouse-resize-probe.c`): it ends where the
  pointer let it go, in Win32 and on the screen, and its program asked the compositor for no place; the same with a program that is slow, that moves
  itself away and back, that knows the DPI, that snaps or refuses; a change of the monitor's scale. Renderer and 32-bit programs as above.
  Last line `PASS wayland drag-monitors`.
* `scripts/wexbuild-root/x11-dwm-frame.sh` (`W=BUILD`, about nine minutes): the frames of windows with all DWM settings on in the X11 session (`dwm-frame-probe.c`): sizes at 96 to 192 DPI, border, shadows and corners against the values measured on Windows (`docs/probe-results/WINDOWS11_SHADOW.md`), light, dark, active, inactive, maximized; Aero's buttons; Classic keeps its own frame. `PROBE_CC=i686-w64-mingw32-gcc` for a 32-bit program. Last line `PASS x11 dwm-frame`. A change of frames or shadows also changes the picture of `x11-effects-compare.sh`: its reference has to be made again.
* `scripts/test-pc/build.sh OUT`: the folder for a USB stick: `measure.exe` (speed), `checks.exe` (`/quiet`, `/only:demp`, `/watch:N`: drawing, Edge minimized and back, a film of its menus, PDFgear started eight times; then it watches for programs that stop answering and writes down their backtraces), `hung.sh`, `logs.sh`
* `scripts/mouse-leave-probe.c`: when `WM_MOUSELEAVE` comes, by the clock that `wex-vpointer.c` prints too
* `scripts/partial-present-probe.c`: a Direct3D 9 window that presents its picture in parts, as WPF programs do; reads the screen itself on X11, with the argument `wait` it stays for a picture from outside (Wayland, `grim`)
* `scripts/settings-address-probe.c` (ADDRESS...): opens addresses such as `ms-settings:printers` and says which window came
* `scripts/wexbuild-root/wayland-foreign-views.sh` (`W=BUILD COMP=LABWC OUT=NEW_FOLDER`, about a minute): a window whose views another process draws, as with WebView2 (`foreign-view-probe.c`): a hidden view goes from the screen, and there is a mouse pointer over a view
* `scripts/wexbuild-root/wayland-frameless-windows.sh` (`W=BUILD COMP=LABWC OUT=NEW_FOLDER`, about a minute): windows without a frame that draw themselves once (`frameless-windows-probe.c`) stay on the screen
  in the Wayland session when another window has the front, after a move and when the window behind them is hidden, and take no focus when they are shown without being activated (BINT-114). `PROBE_CC=i686-w64-mingw32-gcc` for 32 bits.
* `scripts/wexbuild-root/wayland-start-maximized.sh` (`W=BUILD COMP=LABWC OUT=NEW_FOLDER`, about three minutes): windows that start maximized, or minimized to be maximized (`start-maximized-probe.c`), come up on their own monitor and are restored to their place, on two outputs, also when the steps follow each other without a pause and when the compositor is busy (it is stopped for two seconds, five times); a maximized window moved to the other monitor and back is seen there (pictures); a maximized window with a size of its own is seen at that size (BINT-119), also when the program changes its mind before the compositor has answered; 90 checks. `PROBE_CC=i686-w64-mingw32-gcc` for a 32-bit program.
* `scripts/wexbuild-root/x11-scaled-window.sh` (`W=BUILD OUT=NEW_FOLDER`, about three minutes): windows of programs that know nothing of the DPI, enlarged by Wine, in the X11 session (`scaled-window-alpha-probe.c`): titles, glass, a region, a picture with alpha, a colour key, drawing in pieces and the last pixels at a window's edge, 64 and 32 bits, at 120, 144 and 96 DPI, and the time of a frame (BINT-107)
* `scripts/wexbuild-root/altgr-layout.sh` (`W=BUILD`, `SESSION=x11` or `SESSION=wayland COMP=LABWC`, about five minutes each): a program runs already when another keyboard's layout comes, and AltGr types @ and the euro sign in a dialog's text field (B340, `altgr-probe.c`), with and without a key pressed before, and in a program started later or whose first window comes later (KNOWN on X11, BINT-89); Alt+Shift changes between an American and a Russian layout while the program runs. 64- and 32-bit. On X11 `x11-key-device.c` presses the keys of one device: xdotool types on the XTEST keyboard, whose AltGr is keycode 92 and shows nothing of this. On Wayland `vkey-client` with `XKB_DEFAULT_LAYOUT`. Last line `PASS altgr-layout x11` or `PASS altgr-layout wayland`.
* `scripts/wexbuild-root/wayland-layout-change.sh` (`W=BUILD COMP=LABWC`, `ROWS`, `BITS`, about 80 seconds for each width): the layouts, change messages, virtual keys and characters that a program gets in the Wayland session with us,de, us,ru, de alone and us,us(dvorak), as measured on Windows 11 (BINT-91, `layout-switch-probe.c`). Rows `dead`, `tables` and `brazil`: dead keys, the keys of signs, and virtual keys and Caps Lock with German, French, Swiss German, US and Brazilian, against Windows 11's answers (BINT-136, BINT-137, `dead-key-probe.c`). Row `letters`: layouts that Windows does not have. Row `codes`, only when named (four minutes): the virtual keys of 64 national layouts (BINT-138).
* `scripts/wexbuild-root/x11-metrics-change.sh` (`W=BUILD`, `BITS`, about 100 seconds): an open program while the sizes and fonts of windows change, by `SPI_SETNONCLIENTMETRICS` and by six themes (BINT-96). It builds `scripts/metrics-change-probe.c`, which also runs on Windows: `watch FILE SECONDS`, `once FILE`, `touch` (`WM_SETTINGCHANGE` without another size), `set CAPTION SCROLL FONT FLAGS [BORDER]` (use FLAGS 2 there, so nothing is saved, and set the old sizes again).
* `scripts/wexbuild-root/hosted-theme-change.sh` (`W=BUILD SESSION=x11|wayland`, `COMP` for wayland, `THEMES`, about 140 seconds): a Linux program in a Wine frame while the theme changes (BINT-96): normal it keeps its size, maximized it gets the place that maximizing it again gives, and its picture fills the frame. On X11 it found that the X server moves pixels of the frame along with the program's window; `x11_wm_configure` has the program drawn again after such a move.
* `scripts/wexbuild-root/temporary-mode.sh` (`W=BUILD`, `SESSION=x11 MONITORS=1|2` or `SESSION=wayland COMP=LABWC`, `DPI=144`, `AWARE=1`, `ROWS`, `BITS`; about two minutes for each width): other programs' windows while a program has changed the mode with CDS_FULLSCREEN, and afterwards (BINT-84, `temporary-mode-probe.c`): it is killed, changes the mode twice, goes back in its own way; windows made, moved and maximized meanwhile, or hidden before and shown meanwhile (BINT-90); another program changes the mode of the same or the other monitor; the monitor is unplugged, and after it is back a game is killed once more (BINT-88). Last line `PASS temporary-mode x11 2` (session, monitors).
* `scripts/wexbuild-root/wayland-dwm-frame.sh` (`W=BUILD COMP=LABWC`, about six minutes): the same checks of border, shadows and corners
  (`dwm-frame-check.py`) under a headless wexcomp, that the invisible band around a frame still resizes the window, at 125 %, 150 % and
  175 % that the title is sharp and the border one pixel wide, and at 100 %, 125 % and 150 % that a change of 10x10 pixels redraws no more
  than it must (`output-damage-log.c`, preloaded into the compositor, and `small-damage-probe.c`). `grim` resizes a picture when the scale does not divide the mode evenly. For a SceneFX
  build: `modprobe vgem`, `WLR_RENDERER=gles2` and `WEX_BLUR_TEST_VGEM=1`. Last line `PASS wayland dwm-frame`.
* `scripts/wexbuild-root/x11-key-codes.sh` (`W=BUILD`, `ROWS`, `BITS`, `LAYOUTS`, about three minutes): the virtual key of every key of the main block in 64 national layouts against Windows 11 (`key-codes-windows11.txt`), there and back and as typed; `VkKeyScanEx`; the number pad; a layout changed while the program runs; the languages of Brazil and Portugal (BINT-138, `key-codes-probe.c`).
* `scripts/wexbuild-root/altgr-keys.sh` (`W=BUILD`, `SESSION=x11` or `wayland` with `COMP`, `BITS`, under a minute): the key messages, modifiers and low-level hook of AltGr with a German and an American keyboard against Windows 11 (`altgr-keys-windows11.txt`, `altgr-keys-probe.c`), raw input, AltGr that goes up in another program, and a Polish keyboard in an edit field and two rich edit fields: letters with AltGr, shortcuts with Ctrl, copy and paste (BINT-140, BINT-144). KNOWN lines are differences of stock Wine.
* `scripts/wexbuild-root/x11-layout-change.sh` (`W=BUILD`, `ROWS`, `BITS`, about four minutes for each width): two keyboard layouts and Alt+Shift between them (B345, BINT-92, `layout-switch-probe.c`): the messages, virtual keys and characters a program gets with us,de and us,ru, in both directions, with Ctrl+C, Ctrl+V, Alt+F, AltGr+Q and a dead key; a program that sets the layout itself in front, behind, on a desktop that is not shown and beside another Wine that has the keyboard; one that asks for keys only; one without a focus window; one started after the change; the layout taken away. A single layout has the results of batch 1267, but for one without Latin letters (row `cyrillic`, BINT-93). All programs share the virtual desktop of the registry: a second `explorer /desktop=` replaces the first one's. `keyboard-layout-probe.c` is the probe that ran on Windows 11 (its windows must come to the front; lines with `VOID` say when one did not). Last line `PASS x11-layout-change`.
* `scripts/wexbuild-root/x11-work-area.sh` (`W=BUILD ELEVATION=1`, without it nothing is limited): the first 64-bit and the first 32-bit program of an X11 session (Xvfb, one monitor) see the work area end at the taskbar, and their maximized windows end there (BINT-74, `work-area-probe.c`).
* `scripts/wexbuild-root/x11-system-properties.sh` (`W=BUILD`, about two minutes): every line of System Properties > General is what the registry, `RtlGetVersion` and `GlobalMemoryStatusEx` say, and no other text stands there (B409, `system-properties-probe.c`): as Windows 10, as Windows XP with its service pack, with a registered owner, and with nothing in the registry; the 64-bit and the 32-bit page. Before that `WexReleaseGet` (wexhost) with good and broken release files, and the page with our own version at 96 and 144 DPI.
* `scripts/wexbuild-root/x11-control-categories.sh` (`W=BUILD`, `BITS=32` for the 32-bit Explorer, about four and a half minutes): the Control Panel by category (OS-2): every page's links and left pane, the window and tab that each link opens, Back, Forward and Up, keyboard and mouse, the classic view and back, the policy, an applet and a folder of a program, an applet that shows a message box while the folder is read (then another folder, and the window closed), a narrow window, "Use Windows classic folders", the left pane in high contrast, 144 DPI. `scripts/control-categories-probe.c` reads and works the window from outside. Pictures in `OUT`. Last line `PASS x11 control-categories (64 bit)`.
* Which WineExplorer is installed: `/usr/lib/wineexplorer/release` (NAME, VERSION, STAGE, BUILD, PACKAGE_VERSION, as in os-release), written into `wineexplorer-session` by `installer/package-wine.sh`. `WEX_BUILD=1276` (digits) gives BUILD, through `build-iso.sh` and `build-test-iso.sh` too; without it the page shows the commit. `package-wine.sh --print-release` prints the file. In C only `WexReleaseGet` reads it; `WEX_RELEASE_FILE` names another file for tests.
* `scripts/wexbuild-root/x11-work-area.sh` (`W=BUILD ELEVATION=1`, without it nothing is limited): the first 64-bit and the first 32-bit program of an X11 session (Xvfb, one monitor) see the work area end at the taskbar, and their maximized windows end there (BINT-74, `work-area-probe.c`); then "Auto-hide" applied in the taskbar's properties, on and off, takes effect at once (BINT-122).
* `scripts/wexbuild-root/x11-fullscreen-taskbar.sh` (`W=BUILD ROW=below|close|mode ROUNDS=5`): the taskbar comes back over a full-screen program in the X11 session (Xvfb, our shell as the window manager). Measure a baseline with the shell that shipped with the older Wine, not with a newer one: the full-screen rule of BINT-37 waits for a message older Wine builds never send. Runs with other `OUT` and `WINEPREFIX` may run at the same time. `ROW=mode` here and `CASE=fs-monitor` of `wayland-placement-cases.sh` (`OUTPUTS=1` a mode change, `OUTPUTS=2` the other monitor) are the only rows that see a full-screen window change what it covers; the harness runs both.
* Session 0's server is not dumpable (B404): when it crashes on an installed machine it writes no core, and only the journal of
  `wex-session0.service` tells of it. To look into it, attach gdb as root before the crash.
* A setup step of `x11-shell-kill.sh`, `x11-fullscreen-taskbar.sh` or `wayland-placement-cases.sh` that takes over two minutes writes `OUT/slow-STEP.txt` (processes, threads with wait channels and stacks, gdb backtraces) and a `NOTE` line; after five minutes the run fails. So does a shell in the two X11 scripts that opens no desktop or taskbar.
* `scripts/wexbuild-root/x11-effects-compare.sh` (with `x11-effects-compare.py` and `scripts/dwm-effects-probe.c`, built with `x86_64-w64-mingw32-gcc -municode -mwindows -o /root/dwm-effects-probe.exe scripts/dwm-effects-probe.c -luser32 -lgdi32 -ldwmapi`): the X11 composer's rounded corners, class drop shadows and backdrops as pixels, for changes to `src/dlls/wexhost/compose.c` and `x11wm.c`. Run it in the wexbuild distribution on the old build with `SAVE=DIR`, then on the new build with `COMPARE=DIR` (`MAXDIFF` pixels allowed, default 0; the taskbar is not compared). Without either it runs four sanity checks on the screenshot. Uses display `:97`, prefix `/root/x11fx-pfx` (made when missing, kept), `W` (default `/root/WE-prefetch/build/wow64`), `OUT` (default `/root/x11fx-out`); kills every Xvfb and wineserver, so exclusive distro only; about 45 s. Two runs of the same build give 0 differing pixels; halving the corner radius gives 304. The test map (`scripts/lab/test-map.txt`) names it as `x11fx`, which `wex-test.sh` prints rather than runs.
* `scripts/popup-frame-probe.c`: which windows DWM gives a border and a shadow, by the pixels beside them (BGFX-18); on Windows and Wine, ten seconds. The command to build it is in its head, as for the next.
* `scripts/swap-resize-probe.c`: is the first OpenGL frame after a change of a window's size at its place (BGFX-20).
* `scripts/theme-gallery-probe.c`: from repo root, `x86_64-w64-mingw32-gcc -municode -mwindows -o theme-gallery-probe.exe scripts/theme-gallery-probe.c -luxtheme -lcomctl32 -lgdi32 -luser32 -ladvapi32`. Run `theme-gallery-probe.exe STYLE LOG`, where STYLE is a `.msstyles` path or `-` to keep the current style and LOG is optional. It applies a style, opens two control galleries for 40 seconds and overwrites the specified log. Inspect source for temporary manifest behavior before use. `THEME_PAGE=states` in the environment: the second window has edits, combo boxes, command links and check boxes in their states and is in front; `THEME_DPI_AWARE=1`: laid out for the system's DPI with the message font.
* `scripts/style-numbers-probe.c`: from repo root, `x86_64-w64-mingw32-gcc -O2 -municode -o style-numbers-probe.exe scripts/style-numbers-probe.c -luxtheme -lgdi32 -luser32`. Run `style-numbers-probe.exe LOG [DPI [CLASS...]]`: sizes, margins, text colours and a few pixels of every part and state of the active visual style, and the system's colours, fonts and sizes. Opens no window and changes nothing, so it can be run on Windows; compare its log with one from Wine. A CLASS of the form `17x40` sets the size (at 96 DPI) for the classes after it and adds the runs of one colour along the middle row and column.
* `scripts/high-contrast-probe.c`: build line in its head. `high-contrast-probe.exe LOG` writes the state, with `on [SCHEME]` or `off` it switches high contrast and lists the messages that come. It puts nothing back: in a lab only.
* `scripts/control-layout-probe.c`: build line in its head. Run `control-layout-probe.exe OUT` in a virtual desktop: menus, tool tips, lists and trees; the measures go to `OUT.txt`, pictures to `OUT-*.bmp`. It moves the mouse and types for about half a minute, and stops if another window is in front. Pictures of a run on Windows stay out of the repository. `x11-fluent-style.sh` runs it.
* `scripts/task-dialog-probe.c`: the same for three task dialogs (`task-dialog-probe.exe OUT`, about ten seconds).
* `scripts/dark-controls-probe.c`: the same for a dark window with controls that have the dark parts by name (`dark-controls-probe.exe OUT`).
* `scripts/dark-mode-probe.c`: which windows get the dark parts in each mode of `SetPreferredAppMode` (`dark-mode-probe.exe LOG [dark|light]`). Shows no window; with the second argument it changes `AppsUseLightTheme` of the user and puts it back.
* `scripts/scroll-hover-probe.c`: from repo root, `x86_64-w64-mingw32-gcc -municode -mwindows -o scroll-hover-probe.exe scripts/scroll-hover-probe.c -lgdi32 -luser32 -lcomctl32`. Run `scroll-hover-probe.exe LOG` with the Fluent style active: two windows, moves the mouse itself for about 15 seconds, and reads how thick the thumbs are. Last line `PASSED` or `FAILED n`. Needs captions drawn by Wine (a virtual desktop, or `Managed` = `N`). `x11-fluent-style.sh` runs it.
* `scripts/sync-files.py`: `python3 scripts/sync-files.py BASE [--deleted] [--full]` prints selected project and stock paths; `--deleted` selects deletions, `--full` includes tracked `src` files. Requires initialized Wine submodule; does not itself copy. `python3 scripts/sync-archive.py PATH_LIST > archive.tar` streams listed repo files as tar, normalizing known text extensions to LF and preserving tracked Git modes. `python3 scripts/sync-overlay.py SOURCE PATH_LIST > overlay.tar` streams mapped private overlays. `python3 scripts/sync-delete.py DEST_ROOT < PATH_LIST` unlinks listed files/symlinks inside that root: destructive, validate the list and destination first. Runtime depends on selected files.
* `scripts/add-license.py`: `python3 scripts/add-license.py --dry-run` reports eligible files; omit `--dry-run` to rewrite eligible project-authored C/H/RC files lacking a license notice. It consults the Wine `wine-11.19` tag, skips named upstream/ReactOS paths and preserves detected line endings. Runtime depends on tree size.
* `scripts/kbunshipped.py`: `python3 scripts/kbunshipped.py [--bugs FILE] [--we REV] [--wine REV] [--wine-git DIR] [--accepted FILE] [--all]` reads the working tree's `docs/KNOWN_BUGS.md` (not the one of `--we`) and checks every row's branch and commit references against the WineExplorer revision and its Wine gitlink, printing unshipped commits (with `git cherry` patch counts), rows marked shipped whose text disagrees with git, and unresolved or other-repository references, ending with a summary line. Known superseded branches, deleted old branches, and non-branch log paths are recorded with reasons and tip hashes in `docs/kb-unshipped-accepted.txt`, and stale or moved entries there are reported again so the list does not rot. Run it before a batch is assembled, after fetching every `claude/*` branch of both repositories (the Wine clone fetches three branches by default).
* `wexbuild` WSL distro on the owner's Windows machine (since 2026-11-09). It is Debian 13 at `C:\WSL\wexbuild`,
  separate from the shared `Debian` distro, with Wine's build dependencies and both MinGW cross compilers.
  - Its `/root/WineExplorer` is a clone of this repository with its own `wine` clone at the branch's gitlink, so
    the Windows checkout's `wine` tree is never assembled into.
  - `scripts/assemble.sh` was run there. The build is `build/wow64` (`--enable-archs=i386,x86_64`); a full build
    takes about 21 minutes on 16 threads.
  - To test uncommitted changes, copy the working tree in without `.git`, `wine`, `build` or `wexcomp`. Touch
    the files that differ from the clone's commit, because a sync can carry older times, then run `make`.
    Also leave out the ignored `references/` and `archives/` (9 GB, 290,000 files, nothing a build reads): with
    them an `rsync --checksum` over `/mnt/d` took 33 minutes (2026-11-09).
  - `make install prefix=/usr/local DESTDIR=...`, packed as a `.tar.gz`, feeds `safe-mode.sh` through
    `WEX_TEST_WINE`.
  - The Safe Mode Wine branch (`claude/vintner-boot-integration`, `docs/SAFE_MODE_WORKORDER.md`) has its own tree,
    `/root/WE-safemode`. It holds a copy of this repository with that branch's `wine` assembled into it, and its
    WoW64 build is in `build/wow64`. To build a changed WineExplorer source there, copy the file into both
    `src/...` and the assembled `wine/...`, then run `make`. Its latest install tarball (576 MB) is
    `D:\WSL\wex-iso\wine-safemode-b5.tar.gz`. As of 2026-11-12 it holds B1-B7, the buffered paint fix
    (`4a1d6d5a25e`), uxtheme's Safe Mode check (`cdda62d0ad7`), this repository's wexhost (shell keys, saved sessions)
    and `logonui.c`, and wexcomp `0d524d63` as
    `usr/local/bin/wexcomp`. Repacking keeps that binary (`tar -xzf` it from the old tarball into the stage first).
    A tarball that holds only `usr/local/bin/wexcomp` also works with `WEX_TEST_WINE`, over an installed image whose
    Wine is current (`D:\WSL\wex-iso\wexcomp-pp.tar.gz`, wexcomp `1f8e5d3a`, over the `wex-master` disks).
    Commits on that branch reach the Windows checkout's `wine` repository through a bundle (`git bundle create`, then
    `git fetch` from the bundle). Git for Windows cannot fetch from the `\\wsl.localhost` path.
  - `installer/package-wine.sh` needs python3-pil and fetches third-party assets (icons, ReactOS sources, runtime
    payloads), so run it only with the owner's agreement to those downloads (given 2026-11-09).
  - The same commit gives the same packages (OS-154): `package-wine.sh` and `package-wexcomp.sh` set `SOURCE_DATE_EPOCH`
    to the commit's time, and the umask and the time zone to fixed values. `--print-source-date` shows the time. A tree with changes
    (`.dirty`) gets none, because an update knows new files by their time (`wine.inf`'s, in `wineboot`). The check, about 2 minutes:
    `BUILD_DIR=... bash installer/tests/test-packages-twice.sh`. It packs one Wine build twice. Wine itself
    is built with its own commit's time (`scripts/lab/wex-make.sh`): the linkers write that into each DLL. In a tree that is built again, the
    DLLs that did not change keep the time of the older commit. So a build that is to be compared starts from nothing.
    A tree with changes gets the commit's time as well, so the DLLs of two states can differ in nothing but their contents.
  - A checkout in any folder gives the same packages when Wine is configured with `installer/configure-wine.sh [BUILD_DIR]` (OS-154):
    the compilers and the assembler write `/usr/src/wineexplorer/wine/...` for the sources, whatever the folder is, and the prefix is
    `/usr/local`. `package-wine.sh` refuses a build that is configured otherwise (`WEX_ANY_CONFIGURE=1` takes it). Backtraces name function, file and line as before.
    Leave BUILD_DIR at `build/wow64`: Wine's tools write the relative path to the sources into 389 headers and into winegcc.
    To see the source lines: gdb `set substitute-path /usr/src/wineexplorer CHECKOUT`; winedbg `dir "Z:\\CHECKOUT\\wine\\dlls\\ntdll"`,
    the folder of the file itself, then `list`; or a checkout (or a link to one) at `/usr/src/wineexplorer`.
    The checks, by hand, which hold the build lock: `WINE_SRC=... bash installer/tests/test-wine-twice.sh` (45 minutes) builds Wine
    twice from nothing, in two folders, and says which files differ and in which section;
    `WINE_TOO=1 BUILD_DIR=... bash installer/tests/test-packages-twice.sh` (30 minutes; 7 with `SECOND=DIR`, a
    second checkout whose Wine is built) makes a second checkout in another folder, builds Wine there and compares all three packages.
    Both need the same commit and the same versions of the compilers. 2026-12-27: no file differs.
  - The ISO is built there as well, as root, from the clone:
    `WORK_DIR=/root/iso-build OUT_ISO=/root/out/NAME.iso bash installer/build-iso.sh --clean [--vintner=DIR]`.
    It needs live-build, debootstrap, squashfs-tools, xorriso, mtools, msitools, zstd, unzip, the textsetup libraries
    (libncurses-dev, libfdisk-dev, libblkid-dev) and `apt-get build-dep labwc` for the compositor package. The
    `wexcomp` submodule is cloned from the Windows checkout's `wexcomp` at the branch's gitlink. On 2026-11-09
    packaging plus `lb build` took 11 minutes, giving a 2.4 GB ISO. Delete `/root/iso-build` afterwards: the
    distro's disk is on C:.
  - Package cache: `scripts/lab/apt-cache.sh setup` (once, as root in wexbuild; `status`, `purge`) runs apt-cacher-ng
    on 127.0.0.1:3142, for this machine only. `build-iso.sh` uses it on its own whenever it answers (debootstrap and
    the live system's apt; `WEX_APT_PROXY=URL` names another, `WEX_APT_PROXY=none` fetches directly), so every ISO
    build, test or full, from any distro, downloads a Debian package once. All WSL distributions share the address
    (wexgpo reaches it too), and QEMU guests with user networking reach it at 10.0.2.2:3142. The image keeps no trace
    of the proxy. Test ISOs also keep live-build's own cache (`WEX_LB_CACHE=/root/lb-cache`); the proxy adds the
    index files (about 28 MB, six times a build) and builds without that cache. Vintner Boot's recovery packages
    still come over https from Debian.
  - Vintner Boot, the only loader since 2026-11-11 (`--grub` is gone): without `--vintner=DIR`, `build-iso.sh` builds
    its packages from the `vintner` submodule with `ci/package/build-debs.sh` (golang-go, debhelper, grub-pc-bin,
    systemd-boot-efi, python3-pefile, git, dpkg-dev, fakeroot). The submodule, like `wexcomp`, is cloned from the
    Windows checkout at the branch's gitlink, as a git checkout, because `build-debs.sh` archives its tree with git.
    It takes about three minutes and downloads the recovery image's packages. `--vintner=DIR` reuses packages built
    earlier, for example from a branch of `D:\Projects\vintner-boot`.
  - wexcomp's own suite (`wexcomp/tests/wex/run.sh`, headless, about a minute) runs there as root:
    `WEX_CHECK_COMP_BUILD=BUILD_DIR bash tests/wex/run.sh`. It needs xterm, xwayland, grim, wlr-randr, xfonts-base and
    x11-utils (installed 2026-11-12), and python3-pil. Build with
    `meson setup DIR SRC --prefix=/usr/local -Dxwayland=enabled -Dman-pages=disabled -Dtest=disabled`.
    - A copy of the Windows working tree has CRLF line ends (`core.autocrlf`). Strip the `\r` from the copy's
      scripts and sources before running, or build from a commit (a worktree of the wexbuild clone fetched from
      the Windows checkout).
    - WSLg mounts `/tmp/.X11-unix` read-only without the sticky bit, so XWayland, and with it the compositor, cannot
      start. `run.sh` remounts it; do the same for a compositor started by hand.
    - Keep `tests/wex/output` in the copy: `check-handles.py` writes there.
    - `run.sh` ends with `run-closed-protocols.sh` (nobody gets the session lock and the layer shell, BINT-54).
    - `run-late-place.sh` (alone, a few seconds, pixman): a client that sends the place of an earlier step of a drag back
      (BINT-123). A client that moves a virtual pointer has to send real times: with time 0 the steps of a drag are dropped.
    - The SceneFX build (`-Dscenefx=enabled`) runs the same suites with `modprobe vgem` and
      `WLR_RENDERER_ALLOW_SOFTWARE=1 WEX_BLUR_TEST_VGEM=1`. There, `run-effects.sh` fails its one check for the pixman
      renderer ("Surface Effects (Pixman)"); that is expected.
* `tests/uwp/lab-helpers/` (the UWP / Windows App SDK lab in the owned U1 guest): `lab.sh` drives the guest from the host
  (`push`, `wait`; put anything with `$`, quotes or `;` in a pushed script, not inline), `notepad-run.sh` and
  `notepad-bypass-run.sh` run Notepad on a candidate build (the bypass is lab-only and restored by the script),
  `candidate-diff.sh` checks a changed Wine file against the candidate's older tree before copying it in.
  `tests/uwp/alpc/wintrace.c` traces a packaged app on the Windows host at run-time entry points only; set
  `WINTRACE_WATCH=Notepad.exe` for Notepad. Details: [uwp/HANDOFF_NOTEPAD.md](uwp/HANDOFF_NOTEPAD.md).
* `installer/tests/ad/gpo-lab.sh` (the GPO VM lab, [GPO_LAB.md](GPO_LAB.md)): one entry point for the lab domain
  below: `up`, `fixtures` (an OU, a domain user, a domain-linked and an OU-linked test object with a security
  template), `check`, `member`, `machine`, `status`, `down`. On this host run it through
  `scripts/lab/gpo-lab-run.sh` (an LF copy of the scripts); the command line is in GPO_LAB.md.
* `installer/tests/ad/dc-create.sh` and `client-create.sh` (the lab Active Directory domain for Group Policy tests;
  `docs/GROUP_POLICY.md`, "The lab domain"): as root in the Debian WSL distribution, `bash installer/tests/ad/dc-create.sh`
  (first run about 5 minutes: a Samba controller for `AD.WEXLAB.EXAMPLE` from a Debian cloud image), then
  `bash installer/tests/ad/client-create.sh` (a member guest that joins and checks `wex-domain-state.sh`; prints
  `PASS: join detection`). Each takes `stop` and `ssh CMD`. Disks, key and the throwaway Administrator password are
  in `/var/tmp/wex-ad-lab` (about 2 GB); SSH ports 2241 and 2242 on 127.0.0.1. Passed on 2026-11-13. The guests stay
  running until stopped. `gpo-create.sh [N]` makes or changes the test policy object.
* `installer/tests/ad/machine.sh` (Group Policy end to end on an installed machine): as root where the installed
  disk is, `VMTEST_DIR=DIR bash installer/tests/ad/machine.sh SOURCE_VM [TEST_VM]`, with the controller running.
  SOURCE_VM is a session 0 disk as for `session0.sh`, from an image that has `wex-gpupdate.sh`. It needs the lab
  password file `/var/tmp/wex-ad-lab/admin_password.txt` in the distribution it runs in (the controller is in
  Debian, the installed disks are in wexbuild; QEMU's multicast network does cross the two distributions). About
  15 minutes (the guest installs Samba); passed on 2026-11-13 with `/root/vmtest-s0/wex-s0`. It uses
  `VMTEST_QEMU_EXTRA`, which `scripts/vmtest.py start` appends to QEMU's arguments. Pitfall found: the installed
  system's network service takes a hand-set address off the second card unless told not to manage it.
* `installer/tests/elevation.sh` (enforced elevation on an installed machine; `docs/SYSTEM_TIER_WORK_ORDERS.md`,
  "Enforced elevation on an installed machine"): as root, `VMTEST_DIR=DIR bash installer/tests/elevation.sh SOURCE_VM
  [TEST_VM]`. SOURCE_VM is a disk installed from an ISO with session 0 and enforced elevation (the default since
  2026-11-18; before, `WEX_SESSION0=1 WEX_ELEVATION=1` for `package-wine.sh` and `build-iso.sh`; `=0` now makes an
  image without them). It builds `scripts/wexelevate_probe.c` with MinGW, copies it into an
  overlay, and answers the real consent dialog on the screen (Enter for Cancel, a click on "Continue"). About 8
  minutes; passed on 2026-11-13 in wexbuild (`/root/vmtest-el/wex-el`, ISO `/root/out/wex-el.iso`). Pitfall: the
  screen reading does not find "Cancel" under the default button's focus mark.
* `installer/tests/session0.sh` (system tier, session 0 on an installed machine; `docs/SYSTEM_TIER_WORK_ORDERS.md`): as
  root, `VMTEST_DIR=DIR bash installer/tests/session0.sh SOURCE_VM [TEST_VM]`. SOURCE_VM is a disk installed by
  `install-unattended.sh` from an ISO with session 0 (the default since 2026-11-18; `WEX_SESSION0=0` for
  `package-wine.sh` and `build-iso.sh`, which packages again, makes one without); it is never written. The test runs in an overlay, gives its root a throwaway password
  offline, sends `session0-guest.sh` in over the serial console and decides from its 16 `ok`/`not ok` lines (units,
  the user's session, registry through session 0, a second user, a forwarded service, a restart of session 0).
  About 4 minutes; passed on 2026-11-13 in wexbuild (`/root/vmtest-s0/wex-s0`, ISO from `/root/WE-s0`). It takes the
  first free NBD device, so run one VM test at a time. `build-iso.sh` needs Go and the other Vintner Boot build
  dependencies in the build distro (in wexbuild since that day).
* `installer/tests/safe-mode.sh` (Safe Mode VM test, `docs/SAFE_MODE.md` section 6): as root in WSL Debian, from a
  script file, `VMTEST_DIR=/var/tmp/vmtest-gpt WEX_TEST_FIRMWARE=bios|uefi bash installer/tests/safe-mode.sh SOURCE_VM TEST_VM [PHASE...]`.
  It replaces TEST_VM with a new qcow2 overlay of the installed disk SOURCE_VM, which is never written; an existing
  TEST_VM disk that is not an overlay of SOURCE_VM is refused. Every run starts with one provisioning boot (the test
  accounts). By default (`WEX_SAFEMODE_FILES=installed`) it tests what an ISO installed; `branch` also copies this
  checkout's Safe Mode files onto the overlay and runs the package postinst's Safe Mode part (files Vintner Boot reads
  only when it publishes, `installer/vintner/`, stay as installed). `WEX_TEST_PROBES` (a directory with
  `safeboot-probe32.exe` and `safeboot-probe64.exe`, built from `installer/tests/safeboot-probe.c` with MinGW in
  wexbuild) adds what Windows programs see in Safe Mode (phase B); `WEX_TEST_SAFE_BOX=required` demands the message
  box after a Safe Mode logon (C2). The test reaches the menu through Vintner Boot's Advanced Options variant. Its
  BIOS GRUB checks Shift within 2 seconds of power-on, and QEMU takes no input while a VM is paused. So the VM starts
  with `vmtest.py start --paused`, and `vmtest.py hold VM KEY SECONDS --cont` runs it and holds the key in one QMP
  session: Shift for 6 seconds on BIOS, F8 for 25 on UEFI (systemd-boot). QEMU serves one QMP client at a time, so
  other `vmtest.py` calls wait for a hold. (Until 2026-11-11 it also took GRUB installs, `WEX_TEST_LOADER=grub`, with
  a `failed` phase, and `WEX_SAFEMODE_FILES=upgrade` for a GRUB install from before `14286423`.) Run it from a
  copy of `scripts/` and `installer/` when the checkout may change during the run: bash reads a script as it goes,
  and an edit made meanwhile breaks the running test (this happened on 2026-11-09). Then one boot per
  phase (`safe safenet safecmd nowine bootlog startnormal oschoices normal lastgood vfailed lastgoodgen`, plus
  `accounts` with `WEX_TEST_WINE`, a
  tarball of this branch's Wine unpacked over `/` first and the machine root updated, as the Wine package's
  postinst does, and `waylandsafe` and `waylandcmd`, the Wayland session, only when named), each checked on the
  screen (OCR) and over the
  serial console as `WEX_TEST_USER` (default `wineuser`, a password generated at provisioning unless `WEX_TEST_PASSWORD_FILE`: blank passwords log on at the greeter only, so the serial login and `sudo -S` cannot use an empty one; `wexhidden` stays blank; on the
  Welcome screen the first tile unless `WEX_TEST_TILE` names one). `nowine` hides `/usr/local/bin/wine` on the
  overlay for its boot and puts it back. `vfailed` holds LightDM back 90 seconds with a drop-in it removes
  afterwards, presses the VM's Reset button (`vmtest.py reset`) once the serial console answers, and boots three
  times more. `lastgoodgen` publishes a generation 2 on the overlay, so it runs last. Each boot reports the guest's disk use (a warning from 80%, a failure from
  95%). The overlay is replaced on every run, so runs do not pile up; delete superseded test disks of your own once a
  newer base exists. A boot that
  changes a file under `/etc` or `/var/lib/AccountsService`, or a `.dmrc`, fails. It mounts the overlay through the
  first free NBD device, so run one at a time. Needs QEMU/KVM, qemu-nbd, Tesseract and ImageMagick; the VM ends
  stopped; evidence in `$VMTEST_DIR/TEST_VM/safe-mode/`. All six phases took about 13 minutes per firmware
  (2026-11-08).
* B93 diagnostics (`installer/tests/test-diag.sh`, `wex-stuck-dump.py`, `diag-check.sh`): the `safe-mode.sh` overlay gets
  `wex-test-stuck-dump.service` (test images only), LightDM with `-d`, accounts-daemon with `--debug` and logind with
  `SYSTEMD_LOG_LEVEL=debug`. When a phase fails, `fail()` presses Alt+SysRq+W before it stops the VM; the guest then
  writes the state of its units, the bus (a ping of AccountsService, logind and polkit, whose timeout tells a wedged
  service from a slow one), the sessions, the LightDM and Xorg logs and the blocked tasks to the serial port and to
  `/var/log/wex-test/` (needs no login and no D-Bus). The evidence directory gets `PHASE-stuck-state-serial.txt`
  (read live) and `PHASE-stuck-state.txt` (read from the disk), and the failure line names them.
  `VMTEST_DIR=DIR bash installer/tests/diag-check.sh SOURCE_VM` is the one check: it SIGSTOPs accounts-daemon five
  seconds into a boot and verifies both files hold the whole dump (passed 2026-12-10 on `int-ra-bios`: the
  accounts-daemon ping reports "Connection timed out"). Other test scripts (`session0.sh`, `elevation.sh`) can
  source `test-diag.sh` the same way.
* Busy wineservers (`installer/tests/wex-busy-server.py`, installed by `diag_install` and by `update-in-use.sh` as
  `wex-test-busy-server.service`, test images only): a wineserver, session 0's or a user's, that uses half a processor for 60 seconds is
  recorded while it does: its requests by type and by process, its messages on the links between servers, what wakes it, the stacks of
  the server and of its busiest clients, its sockets and the last minutes of the journal, in the guest's
  `/var/log/wex-test/busy-server-*.txt`. The stage's evidence directory gets the file with the names of requests and functions, and
  the log a line `NOTE: a wineserver kept a processor busy`, also when the test passed. It is no failure: a slow machine makes such a
  record during an update. `wex-busy-server.py now PID` (root) records any wineserver at once, also in the lab, and
  `wex-busy-server.py resolve FILE ROOT wine/include/wine/server_protocol.h` puts the names in.
* `scripts/vmtest.py` provides `start`, `stop`, `shutdown`, `shot`, `key`, `type`, `click`, `doubleclick`, `drag`, `clicktext`, `wait` and `sh` subcommands. It controls real VMs and disks; inspect its current source for exact arguments, disk locations, shutdown semantics and dependencies before use. `scripts/open_assets.py`, setup scripts, remaining `test_*`, `check-*`, `sysrun_*`, `wayland-pointer-move.c`, `reg-acl-probe.c` and other tools have not yet been individually verified in this catalog.
* A virtual machine with an accelerated card (virgl): `modprobe vgem` first if `/dev/dri` is not there (after each restart of WSL), then `VMTEST_QEMU_EXTRA="-vga none -device virtio-vga-gl -display egl-headless,rendernode=/dev/dri/renderD128"`
  on wexbuild2. The arithmetic is done by llvmpipe, but Xorg has glamor, DRI3 and a provider, wexcomp runs its GL renderer, and Edge and
  Copilot take the paths of a real computer: use it for faults that the machines with `-vga std` do not show. `vmtest.py shot` and `text` do
  not work with it once Linux has the card (`screendump: no surface`): take pictures inside (`grim`), and use the serial console.

### wexbuild `/root`: snapshot reference

The live distro remains inaccessible; these entries now refer to the 2026-11-05 snapshot, not the formerly inspected lab copies. Invoke live scripts as `bash /root/NAME.sh` with arguments stated below, only after checking for drift. Unless stated otherwise runtime is unbounded and output is stdout; all build variants overwrite their fixed clone/build outputs. Phase experiments are historical one-offs, not general interfaces.

* `sync-wine.sh`: see below; `build-wine.sh [N]` calls it, runs full `make -j16`, logs `/root/build-p1.log`, prints make exit and first N (30 default) diagnostics; final grep can mask failure. `p2-build.sh` assembles and reconfigures, builds dwm/explorer; `p3-build.sh` copies dwm overlay and builds server, dwmapi and tests, dwm/explorer; `p4-build.sh regen` additionally copies wexhost/wexshell/headers and optionally regenerates, then builds those targets but omits dwmapi tests. These are successive phase-specific subsets, not interchangeable full builds. All use `/root/WE-prefetch`; p2/p3/p4 filter make output through pipelines that can mask errors.
* `bisect-build.sh SHA` deletes `/root/WE-bisect-$SHA`, clones prefetch, checks out SHA in Wine, assembles, configures, builds and installs into `/root/bisect-stage-$SHA`; logs `/root/bisect-$SHA-*.log`. Old stage is not cleared. `build-v4.sh` fetches a public clone into `/root/verify-v4`, resets master and pins Wine `6d7ccf81a1f542c6959ba35abdee8ae359047baa`; logs `/root/verify-v4-logs`. Both are revision-specific one-offs, not current development builds.
* `do_configure.sh`, `do_make.sh`, `do_package_iso.sh`, `do_test_interactive.sh` use `/root/WineExplorer`: `installer/configure-wine.sh`, make -j16, package then clean ISO `/root/wineexplorer-wow64.iso` via `/root/iso-work`, and invoke interactive installer VM `gemini-wow64-test` with `/root/install-test-password.txt`, respectively. One-off older tree; packaging cleans its work area and interactive test controls a VM. No stated timeouts.
* `iso-build-prefetch.sh` assembles/configures/builds the existing prefetch tree then packages and clean-builds `/root/wineexplorer-prefetch.iso` in `/root/iso-work-prefetch`. `iso-build2.sh` installs packages and fast-forward pulls before packaging that existing build, without rebuilding it: ISO can contain stale binaries. `iso-fresh.sh` installs packages, deletes `/root/WE-iso` and `/root/iso-work-fresh`, clones and builds `/root/wineexplorer-fresh.iso`; make log `/root/iso-fresh-make.log`. `p15-iso.sh` deletes `/root/WE-rel`, clones, builds and packages `/root/wineexplorer-rel.iso` using `/root/iso-work-rel`; clone/configure 1200s each, assemble 600s, make 3600s, package 2400s, ISO 3600s; logs `/root/p15-*.log`. Apt and other steps are not bounded. Historical release recipes with different source freshness.
* `p2-dbg.sh`, `p2-test.sh`, `p2-lifecycle-test.sh` use `/root/dwm-pfx6`, globally kill matching Wine processes and delete the prefix; lifecycle also kills matching Explorer/DWM processes and tests restart/orphan behavior with PASS/failure count. `p2-shot.sh 0|1` uses the same prefix and display `:0`, globally kills wineserver and writes `/root/shot-dwmN.png`. Debug/test log `/root/p2-expl.log`; boot timeout 120s, explorer 12/60/40s respectively; test sleeps 66s plus boot. Lifecycle uses 60s explorer timeouts and repeated waits, not an overall timeout. These are P2 lifecycle one-offs.
* `p13-parts.sh NAME WINPATH` compiles the parts probe, calls p4 visual with 300s timeout and writes `ChromiumLab/p13-parts-NAME.png`; `p13-run.sh NAME WINPATH` uses gallery and writes `p13-NAME.png`; `p13-trace.sh` fixes aeroblue and filters `/root/p4-wine.log`; `caps-win.sh` invokes parts for win10/win11 with DA/FX/MAT disabled. They inherit p4's destructive cleanup. `p14-measure.sh [fast768|fast1080|move768|move1080|move4k ...]` compiles blur probe, invokes p4 with 300s per scenario, prints frame stats and writes `p14-NAME.png`; default move1080/move4k. Historical theme/performance experiments.
* `p5-wayland.sh` and `p5-peek-lf.sh` run headless labwc default `/root/wexcomp-dev/build/labwc`, temporary `/tmp/wex-p5-*`, fixed `/root/dwm-pfx9`, and `/root/p5-wine.log`; globally kill wineserver/services, delete prefix and temporary compositor directory. Both accept `COMP`, `PROBE`, `PARGS`, `DA`, `FX`, `MAT`, `FS`, `COL`, `OUT`, `WINEDEBUG`; ordinary p5 also `PROBE_CMD` and `HOLD` (12s), peek enables thumbnail/Peek and `KEEP`/`HOLD` (120s when kept). Outputs `/root/p5-wl.png` or `/root/p5-peek.png`, `/root/p5-comp.log`; boot 150s, server wait 30s, shell 120s, probe 60s or command 90s, socket wait 12s. These are distinct Wayland visual experiments.
* `dxgi-plain.sh` uses display `:80`, `/root/dxgi-pfx`, globally kills wineserver/Xvfb; boot 150s and dxgi test 180s, filtered stdout. `shot.sh BUILD PREFIX OUT [themes...]` uses `:23`, local `/root/themes-local` and `/root/ctrls`, changes prefix theme and writes per-theme/arch PNG and log; kills Xvfb matching :23 and the selected prefix server, sleeps 7s per architecture, no overall bound; `DESK` enables virtual desktop. `guest-dbg.sh` stops `wex-gui-setup.service`, kills wexsetup's prefix server and starts setup on :0 into `/tmp/dbg.log`; `guest-st.sh` kills wexsetup processes, restarts setup and attaches strace to three processes into `/tmp/st-*.txt`, with 31s sleeps. Guest-specific intrusive diagnostics.
* `swap-wine.sh STAGE_DIR` stops VM `prefetch-fresh2`, mounts its qcow2 through `/dev/nbd0`, deletes `wine.cur`, moves installed Wine there and copies staged runtime/binaries; no rollback trap or timeout. `start_monitor.sh` is an empty snapshot, obsolete as a tool. `wexcomp-sync.sh [nobuild]` copies D: wexcomp into `/root/wexcomp-dev`, strips CR from source, runs ninja (1500s), and unless argument is `nobuild` runs effects tests (900s) to `/root/wexcomp-out2`, `/tmp/eff.log`; `TAILN` defaults 40. Despite its name `nobuild` skips tests, not ninja; both pipelines can hide failure.

The following detailed descriptions also apply to the named snapshot files:

* `sync-wine.sh`: `bash /root/sync-wine.sh` in the environment it expects; copies changed/untracked Wine files from the D: checkout to `/root/WE-prefetch/wine`, excluding `include/Makefile.in`. It overwrites destination files and does not propagate deletions. Despite its comment, the accessible copy does not build.
* `p4-build.sh`: `bash /root/p4-build.sh [regen]` calls sync, copies selected `src` overlays and headers, optionally assembles/autoconfs/reconfigures, then builds listed DWM targets with `make -j16`; logs include `/tmp/recheck.log` and `/tmp/status.log`. It overwrites the clone and build outputs. Its filtering pipeline can hide build status; `build-done` alone is not proof of success. Runtime unspecified.
* `p4-visual.sh`: `bash /root/p4-visual.sh [on|off]`; fixed display `:77`, prefix `/root/dwm-pfx7`, log `/root/p4-wine.log`, screenshot `/root/p4-$MODE.png`. Optional `COMP`, `TB`, `FX`, `DA`, `MAT`, `PEEK`, `AT`, `PROBE`, `HOVER`, `HOVER2`, `CLICK`, `ALTTAB`, `XWIN`, `WINEDEBUG` alter registry/probe/interactions. Deletes the prefix, `/root/fb`, log and X socket/lock; kills all matching wineserver, services.exe and Xvfb processes. Sleeps at least 30 seconds plus initialization; multiple timeouts apply. Exclusive distro only.
* `p6-test.sh`: `MOD=dwmapi TESTS=dwm_clock WAIT=20 FX=1 bash /root/p6-test.sh`. Runs both architectures on display `:78`; MOD selects test module, TESTS its test names, WAIT seconds between launching and reading each result, FX sets frame effects. Overwrites `/root/p6-wine.log`, deletes `/root/dwm-pfx8` and result text files, and kills all matching wineserver, services.exe and Xvfb processes. At least 58 seconds of explicit sleeps by default, plus boot and shutdown. Exclusive distro only; reading after WAIT is not necessarily completion.
* `dc1.sh` and `dc2.sh`: `bash /root/dc1.sh` or `bash /root/dc2.sh`; both use `:79` and `/root/dc-pfx`, stop only their own prefix's Wine and their own Xvfb, and reuse the prefix. `dc1` runs `dcomp` with the dcomp, d3d and dxgi traces into `/root/dc1.log` and prints the failures and the lines about surfaces and frames. `dc2` runs `dcomp` while capturing screen frames, replaces `/root/grab`, then uses Pillow to find colors. Its test timeout is 90 seconds; both have a 150-second boot timeout. The repo screen checker above is a close derivative.

### ChromiumLab guest lab

Sources are outside the repository at `D:/DeepThought/ChromiumLab`; their paths are local infrastructure, not portable project paths. `README-vmb.md` documents the lab; `launch-16g.py` forwards VM A SSH 2235, and `launch-16g-b.py` forwards VM B SSH 2236. B uses `/var/tmp/wex-vmb/vmb-overlay.qcow2`; A's stock launcher uses the base read-write, whereas `launch-16g-a2.py` uses an A overlay. The README describes bypassing backing-file locking: concurrent writes to a backing image can invalidate overlay assumptions, so coordinate owners. VM B can auto-stop; inspect `WEX_VMB_SECONDS` in the launcher before allocating a run.

The README's launch pattern is `wsl -d Debian -u root --exec unshare --mount --propagation private env WEX_G4_RUN_NAME=vmb-run-01 python3 -B /mnt/d/DeepThought/ChromiumLab/launch-16g-b.py`. It starts a real 16 GiB guest and creates an overlay if missing. From Debian, `bash /mnt/d/DeepThought/ChromiumLab/wait-ssh-b.sh 60` polls SSH up to 60 seconds (default 120), then `bash /mnt/d/DeepThought/ChromiumLab/g-b.sh 'COMMAND'` runs a command as debian on 2236 using `/var/tmp/wex-g4-lab-credentials/vm_key`. `g.sh` targets A. These connect to and can mutate the live guest; do not use during someone else's run.

`chromium-installer-20261105/run-validate.sh`, `run-validate3.sh`, `run-validate4.sh`, `run-validate5.sh` are historical, hardcoded VM B invocations: they copy the corresponding Chromium fixture and installer, delete respectively `chromium-2`, `chromium-3`, `chromium-4`, `chromium-5` in `/home/debian/development-validation-20261101`, then start a background `systemd-run` through `run-isolated-graphics.py --socket-root /var/tmp/edge-sock --private-loopback`. They write matching `.log` and fixture results; `5` runs the fixture as debian. Return after launch is not completion. `validate-chromium.py`, `validate-chromium-dcomp.py`, `validate-chromium-user.py` are Chromium fixtures; `validate-edge-msi.py` and `edge-dev-r1-20261101/validate-edge.py`, `edge-dev-r2-20261101/validate-edge2.py` target Edge; `msi-trace/validate-gchrome.py` targets Google Chrome. These are dated fixture variants with different prerequisites; prefer their matching launch scripts and inspect their arguments and output schema before reuse.

`chromium-installer-20261105/summ.sh` reads `chromium-2/result.json` on the guest and prints selected status fields; numbered `summ*.sh` are one-off result readers and must be read before reuse. `pull*.sh` copy historical results; inspect destination and overwrite behavior individually. `msi-fixval-20261105/deploy.sh` pushes both architecture combase DLLs to VM A and invokes `deploy-combase.sh`, which overwrites the runtime DLLs after making one dated backup per architecture. `msi-svc-r4-20261105/deploy-svc.sh` similarly replaces VM A's 64-bit services.exe with a one-time backup. These and the numbered Chromium deploy/pull scripts are experiment-specific, not general deployment commands; inspect exact paths before running.

For A tracing, `msi-fixval-20261105/push-scripts.sh`, then `bash "$LAB/g.sh" 'bash /tmp/launch.sh'`, launches `run-trace.sh`; poll with `bash "$LAB/g.sh" 'bash /tmp/poll.sh'`. It deletes `/home/debian/msi-fixval-20261105`, creates a fresh prefix, runs the local Chrome enterprise MSI (wineboot 180s, MSI 900s), writes trace and registry logs and ends with `ALL_DONE`. Round 4's corresponding `push-scripts.sh`, `launch-r4.sh`, `poll-r4.sh`, `run-trace-r4.sh` add service tracing and forensics (MSI 700s). These launch detached and can outlast an SSH session. Their fixed A output directories are destructive on rerun; traces can consume many gigabytes. `forensics-r4.sh OUT`, `getlog.sh` and the pull scripts inspect or collect that specific run. `run-trace-r6.sh` is a later dated experiment; inspect before reuse.

### Lab machines, disk layers and retention (docs/LABS.md)

`docs/LABS.md` lists every long-lived lab machine with its owner, base disk and how long it is kept, and the layering
(base, lab disk as an overlay, scratch overlay per spike). A session that makes a lab machine adds it there.
`scripts/lab/vm-prune.sh` (root, wexbuild) deletes the disk images and ISOs of old install-chain runs, keeping the
newest two batches, runs named in `/var/tmp/vmtest-gpt/.keep`, recent runs, running ones and every base of a kept disk;
logs and screenshots stay. It is a dry run unless given `--apply`. The orchestrator runs it after each pushed batch.

### Lab disk hygiene (VM B and WSL)

Run `bash D:/DeepThought/ChromiumLab/guest-sysrole/guest-cleanup.sh dry` (through `wsl -d Debian --exec bash /mnt/d/...`) to list stale clutter in VM B and without `dry` to remove it: dated validation and replay copies, finished Chromium test prefixes, old repair sources, apt cache and journal. It keeps `/opt/wex-rt2`, the machine root, the fixture accounts, the non-replay entries of `/home/debian/wex-g4` and `/tmp/gsr*`, and skips while a validation run is active. `guest-trim.sh` then runs `fstrim` so the qcow2 overlay can give the space back (discard works on VM B). `disk-survey.sh` and `wsl-survey.sh` only report sizes. Run the cleanup when the guest passes 80 percent use, after each job that made a prefix or a runtime copy, and before pushing a runtime tarball; jobs delete their own prefixes and temporary trees when they finish. VM B had 94 percent use on 2026-11-06 and 40 percent after the first cleanup (71 GB to 30 GB). The WSL distros have far more room (about 1 TB each); the old multi-hundred-gigabyte trees under Debian `/var/tmp` belong to earlier work and are not touched by these scripts.

### Agent bridges

`C:/Users/Owner/.agents/skills/qwen-bridge/SKILL.md` documents native `qwen_status`, `qwen_run` and `qwen_job` and the JSON CLI fallback. Use an absolute forward-slash workspace; select `mode: edit` for authorized edits, and `allow_shell: true` only when shell execution is authorized. One job at a time; save its exact ID and poll `qwen_job` (`status`, `result`, `cancel`, `list`). Foreground wait is at most 120 seconds, not the job lifetime. Only `state=done` with an actual response proves completion; process exit 0 does not establish job success, and denied tool calls can lead to failure. Prompts/logs persist in the bridge job directory; exclude secrets.

Antigravity: user-reported operational guidance is `agy_run`, `mode: edit` for writes. Models (owner, 2026-12-21): prefer Gemini Helium (`gemini-helium-high`, the bridge's default) when available; Gemini Neon (`gemini-4-neon-high`) is the mid model and Gemini Carbon (`gemini-4-carbon-high`) the top one. `agy models` lists the current names; Gemini 3.8 Flash and Argon are no longer offered. Keep jobs short because of a reported 10-minute print timeout and poll long commands. The installed implementation and exact argument schema were not verified in this inventory. For Codex, launch from the repo root and specify `--model` and the supported effort option for the installed CLI; exact version-specific syntax was not verified here.

## Pitfalls and standing rules

* Git Bash: set `MSYS_NO_PATHCONV=1` when passing Linux paths through `wsl`; Git Bash `/tmp` and WSL `/tmp` are different locations.
* Never pass C escapes or backslashes through heredocs, `sed`, or `python -c`; inspect edited lines. Windows Python text mode can rewrite LF to CRLF: use `newline=''` when editing Wine text and inspect `git diff --stat` and the actual diff.
* Several legacy harnesses kill wineserver, services.exe or Xvfb globally, delete fixed prefixes, and overwrite logs. Only one agent may use such a distro at a time. An owned prefix alone does not protect other processes from `pkill`.
* Guest disks fill: remove only confirmed superseded, owned prefixes after coordinating with their owner. VM B can auto-stop (`WEX_VMB_SECONDS`); check its configured lifetime against the test.
* Never fetch the Wine submodule recursively over master's whole history (`git fetch --recurse-submodules=yes`): 146
  older pins (2026-10-05..13, and three local test merges of 2026-11-15) point at Wine commits that no longer exist
  anywhere, so such a fetch always fails. Fetch only the pin of the commit you build (`git ls-tree HEAD wine`). Before
  pushing a superproject commit, check that its Wine pin is on a pushed Wine branch.
* Copy files into a running lab VM with `vmtest.py put NAME USER PWFILE LOCAL GUESTPATH`, not base64 over the serial
  console: the guest downloads the file from a one-shot server on 127.0.0.1 of the host (10.0.2.2 in QEMU's user
  network) and checks its SHA-256. 15 MB take about 2 s; the console copy took close to an hour. The guest needs python3.
* On the Windows host, execute only our own test executables. A compile, window-DC sample or screenshot alone does not establish presented-pixel correctness; validate visible screen pixels and fresh-prefix guest behavior when required.

## Shared helpers of the source (2026-12-26)

Look here before writing one of these jobs again; each had two to eight copies that did not agree.

| Job | Function, file |
|---|---|
| Shut down, restart, log off | `power_mgmt_execute_action`, msgina (`src/include/wexpower.h`): asks the programs, says why not, asks the user about one that does not answer ("End Program") |
| A pipe's descriptor, ending an impersonation, who opened it | `WEX_PIPE_CLIENT_ACCESS` (`0x12018b`; `_GENERIC`, `0x12019b`, for clients that ask for GENERIC_WRITE), `wex_pipe_user_sddl`, `wex_revert_to_self`, `wex_pipe_opener_token`, Wine's `include/wine/wex_pipe.h` |
| Who calls a broker of the user's | `wex_caller_identify`, `src/include/wexcaller.h` |
| An event from a program of session 0 | `wex_evtlog_write`, Wine's `include/wine/wex_evtlog_write.h` |
| A Linux program that gets input or can hang | `child_start`, `child_read`, `child_finish` (0: how it ended is not known, never "it worked"), `src/dlls/wexhost/child.h` (Unix side of wexhost) |
| A typed password in UTF-8, its length and buffer | `wex_password_utf8`, `wex_get_dlg_text`, `WEX_PASSWORD_CHARS` (`src/include/wexdlgtext.h`), `WEX_PASSWORD_UTF8_MAX` (`wexhost.h`) |
| The picture of an account | `wexres_account_picture` (a file that the user browses for), `wexres_unix_account_picture` (one that an account has: no GIF, a smaller limit), `src/include/wexres.h` |
| A logon name from a full name | `wex_make_account_name`, `src/include/wexusername.h` |
| A valid name for a computer | `wex_valid_computer_name`, `src/include/wexhostname.h` |
| The joined domain; is a named computer this one | `wex_joined_domain`, `wex_is_this_computer`, `src/include/wexjoin.h` |
| Safe Mode, for what is shown or saved | `wex_safe_mode`, `src/include/wexsafemode.h` |
| An icon in the notification area | `wex_tray_show` and the others of `src/include/wextray.h` |

## Added 2026-11-10: R8 lab chain

* Lab tree for the R8 standard-user chain: `bash scripts/lab/r8-lab-build.sh` (wexbuild, root; copies the main
  WoW64 build to `/root/owned-r8` and rebuilds the server, wexhost, the profile DLLs, wexelevate and consent
  with the lab switches). Then `WINE_BUILD_DIR=/root/owned-r8/build/wow64 bash scripts/test_e1s6_transport.sh`;
  the R8 end-to-end case is the last of its section. A failed R8 case leaves the lab broker and consent under
  the build tree's normal file names: rebuild the lab tree before the next run.
* After a WSL restart WSLg mounts `/tmp/.X11-unix` read-only (`mount | grep X11`) and every suite that starts
  Xvfb fails at once with no message. Run it in a private mount namespace with an owned directory bound over
  it: `unshare --mount --propagation private sh -c 'mount --bind /var/tmp/wex-r8-x /tmp/.X11-unix && exec bash
  scripts/test_e1s6_transport.sh'` (directory mode 1777). `chmod` on the WSLg mount has no effect.

## Added 2026-11-18: Builds (one at a time, low priority, ccache)

Every Wine build on the test machine goes through `scripts/lab/wex-make.sh [MAKE ARGUMENTS]` instead of `make`:
`wex-run.sh`, `r8-lab-build.sh`, `build-test-iso.sh`, `wexgpo-iso.sh` and `wexgpo-setup-tree.sh` do, and so does any
session building a tree of its own (`bash .../scripts/lab/wex-make.sh -C <build/wow64> -j16 [targets]`).

- One build at a time on the whole machine: the lock is `/mnt/wsl/wex-build.lock`, shared by all WSL distributions. A
  build that has to wait prints whose build it waits for (`/mnt/wsl/wex-build.lock.owner`).
- `nice 10` and the idle I/O class, so that suites and VMs running meanwhile keep their share.
- ccache when installed (Debian's `/usr/lib/ccache` wrappers for gcc and the MinGW compilers), one cache per
  distribution in `/var/cache/wex-ccache`: a rebuild of a tree with a few changed files, or of a second tree of the
  same commit, recompiles only what differs.
- `SOURCE_DATE_EPOCH` is the Wine commit's time (`scripts/lib/wine-source-date.sh`), unless the caller has set one (OS-154).

Rules for sessions: never run `make -jN` directly on the test machine; never build or check out in another session's
tree (the ISO build's `/root/WineExplorer` included); stop lab VMs that are no longer needed (each holds 4-8 GB and a
share of the CPU). A queue that keeps ready builds per commit for all sessions is the next step (not yet).

## Which checks when, until the project is feature complete (2026-12-22)

The owner left the amount of testing to the Orchestrator: there is no production release and no user yet, and only lab machines
are affected. This replaces "the full suite and the image before every merge" in the two sections below; their commands still hold.

1. **Each change: the targeted run** (`wex-test.sh`, "Targeted runs" below), by its author, with a new test for what it fixes. A second
   session reviews changes to the server, session 0, permissions, protocols, the installer and booting.
2. **Merging a batch: the landing check, about an hour,** on the merged tree. It answers one question: does the result build,
   install, log on and draw, and do the areas the batch touches still work?

   ```
   WEX_HARNESS_STEPS="mode0 static modules" WEX_HARNESS_M0_FWS=uefi \
   WEX_HARNESS_M0_STAGES="rundialog shellkeys wayland waylandrestart" \
   WEX_BATCH_SUITE=normal WEX_SUITE_ONLY=SECTIONS scripts/lab/wex-harness.sh REV TAG BASE
   ```

   (`normal` builds first; `normalsuite` expects the batch's build and refuses another.) SECTIONS are the suite sections of the
   touched areas. Add `bint`, `x11fx` and `wexcomp` to the steps when the batch changes
   windows, drawing or the compositor; add BIOS and the stages `defaults startrec` when it changes booting, Setup or the packages; add
   the package update when it changes setup scripts or packages. A failure is explained before the merge, as always.
3. **Once a night: the whole harness** on what master holds by then, composition on reduced (full about once a week, or after a
   change to the composition code). It does not hold a merge that has passed its landing check. A failure is the first work of the
   next day, and nothing more is merged into that area until it is understood.
4. **Full before the merge, still,** for what can lose data or lock people out on a machine that takes the update: how session 0
   stores accounts, keys, permissions or hives, encryption of stored secrets, and Setup's partitioning.
5. **At the feature-complete milestone and for every release from then on:** everything, both composition modes in full, on both
   firmwares, with updates from the release before it, real installers and the Windows comparisons, and no unexplained failure.

Why: the faults that mattered in batches 1258 to 1263 were found by targeted runs on the merged tree, by review and by updating
installed disks; the four-hour runs mostly found faults of tests and of the test machine. They stay useful for what nobody thought
of, and a night costs nobody a day.

## Added 2026-11-18: Which checks when (owner's rule)

- **While iterating:** the quickest check that covers the change: a module's own Wine tests (both architectures),
  the T1 lab (`wex-run.sh labt1`), one VM phase (`safe-mode.sh` with `diag=PHASE`, `installer/tests/quick-run.sh`
  onto an installed disk), or the app's own test. Wine's own tests of descriptors and tokens (`advapi32:security`
  above all) run as an ordinary account, never as root: root's server keeps no stored descriptors (step 3, 1276), so
  as root the step-3 cases skip or fail.
- **Before a merge:** (since 2026-11-23: per batch of changes, not per change; see "Targeted runs" above) the full
  suite (`wex-run.sh full`), plus the VM stages the change touches. A change
  that cannot affect booting (a Wine module, a program, a test) gets the image smoke check: `WEX_BATCH_FWS=uefi
  wex-batch.sh REV NAME rundialog` (an ISO, a fresh install on UEFI and the Run dialog on the desktop, beside the
  suite). Rebuilding the image does not by itself make a change an image change (owner, 2026-11-22).
- **The whole chain** (an ISO, install and every stage on both firmwares; `wex-batch.sh REV NAME`): for changes to
  booting, the installer, the session, the greeter or logon, Vintner Boot, systemd units or a default, and at
  milestones (a finished feature, an image the owner will install).

## Added 2026-11-23: Targeted runs, reruns, and the full suite on batches (owner's rule)

The owner, 2026-11-23: test what changed, quickly; run the full suite and the image on large batches of changes.

- **Each change (a branch, a fix): the targeted run.** `scripts/lab/wex-test.sh [BASE]` (wexbuild, root, from the
  worktree; BASE defaults to `origin/master`) takes the paths changed since BASE in both trees (committed,
  uncommitted, untracked), looks each up in `scripts/lab/test-map.txt`, builds incrementally, runs the own Wine tests
  of every changed module that has tests (both architectures), then the suites the map names (`t1suite`,
  `normalsuite`, `lab`), each once. VM checks are printed as the command to run (`image`: the UEFI smoke check or
  `installer/tests/quick-run.sh` onto an installed disk; `chain`: the whole chain; `gpolab`: the GPO lab's
  installed-machine guests on wexgpo, docs/GPO_LAB.md). Static tests: `py:FILE` and `sh:FILE` (since 2026-11-23, the
  Group Policy and domain tests). Desk tests (`desk:NAME`, since 2026-12-27) are printed with their seconds; the map declares each
  with its script, and whether it runs in every batch, when its files change, or every few batches. `WEX_TEST_PLAN=1` prints the
  plan only. A path no rule matches gets the normal suite and a note: add a rule. A targeted pass is what a branch
  needs to join a batch; it is never a merge to master by itself.
- **Batches: the full suite and the image.** Branches with a targeted pass are merged together onto one head; that
  head gets `wex-batch.sh` (the full suite and the UEFI smoke check, or the whole chain when a branch of the batch
  calls for it) before it goes to master and development. A batch should hold several changes, not one.
- **Reruns: the part that failed, not the batch.** `WEX_BATCH_PARTS=suite` or `image` runs one part of a batch;
  `WEX_BATCH_SUITE=normalsuite` (or `t1suite`, `labsuite`) runs only that suite, on the build the batch made
  (`wex-run.sh` refuses a build that does not match the worktree's Wine commit and `src`, recorded in
  `build/wow64/.wex-built`). A rerun after a fix to a test script needs only the failed suite; a fix to product code
  needs the targeted run of that fix and the failed part again.
- **Builds:** `wex-run.sh` runs autoconf, configure and `make_requests` at every sync. Skipping them when
  `configure.ac` was unchanged was tried on 2026-11-23 and broke a build: Wine commits its generated `configure`, so
  a checkout of another tree's commit (another session's run on the same machine) restores the stock one without the
  WineExplorer modules, and make reruns config.status from it ("library themeui not found"). The lab tree is updated
  with rsync instead of copied whole (`R8_LAB_FRESH=1` copies it whole).

## Added 2026-11-18: Batches (the suite and the image side by side)

`scripts/lab/wex-batch.sh REV NAME [STAGE...]` runs the checks before a merge at the same time instead of one after
the other: the full suite of the worktree (`wex-run.sh full`; the worktree must be at REV with nothing changed) and,
meanwhile, a test ISO from REV, the probes and the VM chain on it (install and the STAGEs, default all; 3 VMs at once,
`WEX_BATCH_LANES`, firmwares `WEX_BATCH_FWS`, default `bios uefi`). Both Wine compiles take turns through
`wex-make.sh`. About an hour where the parts in sequence took about two. As root in wexbuild:
`wsl.exe -d wexbuild -u root --exec bash /mnt/d/DeepThought/Projects/<worktree>/scripts/lab/wex-batch.sh REV NAME`.
Logs in `/var/tmp/wex-batch/NAME-{suite,iso,chain}.log`; the chain's summary in `/var/tmp/wex-chain/NAME/summary.txt`.

Desktop composition on, for a comparison run only (added 2026-11-24): `WEX_DWM_COMPOSITION=1` in the batch's
environment. The packaging puts the marker `dwm-composition.enable` in the image, and its first setup runs
`setup-machine-root.sh` with the switch. The suite's fixtures run that script with the caller's environment. Either
way the template prefix gets `Composition`, `DwmService` and `DwmAlpha` = 1 in `HKCU\Software\WineExplorer\Shell`, so
every account made from it, the chain's and the suite's, has composition on. Off by default: the product default
stays `Composition=0` until the owner decides.
The suite's section `c4_dwm_popup` (added 2026-11-25) shows what the switch changes for popups: a probe draws a translucent popup the way Chromium and Edge do (`scripts/dwm-popup-probe.cpp`) over an orange window, on an X server of its own with the compositor's extensions, and the section reads the screen: shaped to its card without composition, the soft shadow blended with it (`WEX_DWM_COMPOSITION=1`). It needs ImageMagick's `import` and `convert` and, with composition, libXdamage; it skips otherwise, saying why.
The section `c4_dwm_menu` (same date) does the same for a standard popup menu (`scripts/dwm-menu-probe.c`): `SPI_GETDROPSHADOW` is on by default (Wine commit `eb00215e`), the menu has a soft shadow with composition on and none with it off. Before that default the shell's menus had no shadow even with composition on.

UEFI test VMs (`vmtest.py start --efi`) have a variable store of their own (`STATE/efivars.fd`, OVMF's split
`OVMF_CODE_4M.fd`/`OVMF_VARS_4M.fd`), and `vmtest.py loader-timeout NAME SECONDS` writes systemd-boot's
`LoaderConfigTimeoutOneShot` into it while the VM is off (`virt-fw-vars`, package python3-virt-firmware): the Vintner
Boot menu then shows at the next start without a key press. `safe-mode.sh` opens the menu that way on UEFI (F8 taps
only as the fallback), so the menu no longer depends on catching a key press on a busy host, and chains may run more
VMs at once.

## Added 2026-11-14: wex-run (system tier build and suites in one command)

`scripts/lab/wex-run.sh MODE` does the whole chain above for the worktree it lives in (wexbuild, root):
`wsl.exe -d wexbuild -u root -- bash /mnt/d/DeepThought/Projects/<worktree>/scripts/lab/wex-run.sh MODE`.
Run it from PowerShell, not Git Bash (Git Bash rewrites the `/mnt/d/...` path). One run at a time in wexbuild; it
answers `BUSY` when a suite or build is running. **Runners only** (since 2026-11-28): it refuses (exit 2, before it
creates anything) unless the WSL distribution is named `wexbuild*` or `wexgpo*` or has the marker
`/etc/wineexplorer-runner` (`wexgpo-provision.sh` creates it); `WEX_RUNNER_OK=1` accepts a throwaway machine. Never in
the owner's `Debian` (the VM test distro, with other agents' guests in it).

| Mode | Does | When | Minutes (2026-11-14) |
|---|---|---|---|
| `labsuite` | lab suite only (its own sections and a smoke set since 2026-11-23) | lab scripts, verifier, worker or the suite script changed | about 16 before 2026-11-23, 7 after |
| `normalsuite` | normal suite (its two runs) and broker test on the recorded build | a rerun after a fix to the normal suite's script | about 23 (85 by 1168) |
| `normal1suite`, `normal2suite` | one of the normal suite's two runs (`normal1suite` with the broker test) | a rerun of the run that failed | about 31, about 32 (wexgpo2) |
| `t1suite` | T1 on the recorded build | a rerun of T1 | about 2 |
| `lab` | sync, build, lab build, lab suite | only code behind the lab build flags changed | about 20 |
| `normal` | sync, build, normal suite (two runs), broker test | product code, lab suite not needed | about 20 (90 by 1168) |
| `full` | sync, build, T1, normal suite, broker test, lab build, lab suite | product code changed | about 37 |
| `labt1` | sync, build, T1, lab build, lab suite | the half of `full` that `normal` leaves (`wex-run-split.sh`) | about 20 |
| `build` | sync and build only | code the suites do not cover; run its own tests after (e.g. Wine's conformance tests) | about 4 |
| `clean` | removes a suite fixture a killed run left behind | | |

- The suites run from a copy of `scripts`, `tools`, `src`, `installer` in `/root/wex-snap/<worktree>`; editing the
  worktree during a run is safe (an edit under a running suite corrupts it: bash reads a script as it goes).
- The sync checks out the worktree's Wine commit in `/root/WE-prefetch/wine`, copies its changed and new files and
  `src/` over, runs `assemble.py`, autoconf, `config.status` and `make_requests` there. It reads a git worktree's
  Windows `gitdir:` path through `/mnt/d` (plain `git -C` fails on worktrees inside WSL).
- Most of the time is the suites, not the builds. The lab suite is the normal suite again on the lab build plus 74
  lab checks, so `full` runs the normal checks twice. First `full` run with it (2026-11-14): sync 3, build 0, T1 1,
  normal 18, broker 0, lab build 1, lab 16 minutes, 39 in all.
- Each check prints the seconds since the previous one (`name=PASS +12s`). Measured 2026-11-14: the normal suite is
  1,042 s over 347 checks with no hot spot (the slowest is 37 s, the top 15 a third of the time); in the lab suite
  about 257 s are the lab-only checks and the rest repeats the normal checks. A lab-only mode would save about 11
  minutes per `full` run but needs the suite's setup separated from its checks first. (Done 2026-11-23: the lab
  suite now runs its own sections and a smoke set, "Sections of the system tier suites" below.)
- What exists only on the build machine and how to recreate it: `/root/WE-prefetch` is a WoW64 build (see "Repository"
  and the snapshot reference above); `/root/owned-r8` is made by `r8-lab-build.sh`; `/root/wex-snap` is temporary.
- Logs are in `/var/tmp/wex-run/` (since 2026-11-15; `/tmp` is a tmpfs on the Debian 13 build machines, emptied when
  WSL stops the idle distribution).

### Quicker runs (2026-11-15)

- **Two build machines.** `wexgpo` and `wexgpo2` are WSL distributions of their own (`docs/GPO_LAB.md`, "The build
  machine"), so sessions do not queue on wexbuild; the commands above work there with `-d wexgpo` and `--exec`.
- **A full run on two machines at once:** `scripts/lab/wex-run-split.sh [A [B]]` (defaults `wexgpo`, `wexgpo2`) runs
  `normal` on A and the new mode `labt1` (sync, build, T1, lab build, lab suite) on B at the same time and prints
  one ALL PASS or FAILED line; about half of a `full` run on one machine.
- **Part of a suite while working on one area:** `WEX_SUITE_ONLY=NAME[,NAME...]` (for example
  `wsl.exe -d wexgpo -u root --exec env WEX_SUITE_ONLY=gp,c4_frozen bash .../wex-run.sh normal`) runs only the named
  sections or groups and the sections they need (since 2026-11-23, "Sections of the system tier suites" below; an
  unknown name stops the run with the list). Such a run prints PARTIAL in its stage line and its last line.
- **Rule: the full suite runs before every merge** (since 2026-11-23: on every batch of merges, "Targeted runs") (`full`, or `wex-run-split.sh`, without `WEX_SUITE_ONLY`). A
  partial run is for working on one area only.
- Measured on wexgpo, 2026-11-15 (normal suite 1,142 s): c2 341 s, of which one check,
  `c2_wineboot_init_with_system_group_writes_machine_root`, takes 301 s, the launcher's 5-minute wait for the
  system-group `wineboot --init` (`dlls/ntdll/unix/env.c`) running out; C3 62 s; broker 95 s; consent 52 s; secure
  desktop 85 s; callers 87 s; session 0 and Group Policy 340 s; own prefix 38 s. Cause, found by the system tier
  session: the build machines had no Wine Mono where the build tree's Wine looks (`/usr/share/wine`; only the
  ISO's Wine, in `/usr/local`, looks in `/usr/local/share/wine`), so the machine root's `wineboot` sat on the Mono
  download dialog. With the packages there (`scripts/lab/wexgpo-wine-addons.sh`) the check takes 11 s and the
  normal suite 13 minutes on wexbuild.
- Wine Mono and Gecko must be in `/usr/share/wine/mono` and `/usr/share/wine/gecko` on a build machine (2026-11-15):
  a build-tree Wine looks in its own prefix's `share/wine` (`/root/WE-prefetch/build/wow64/install/share`) and in
  `/usr/share/wine`; only the ISO's Wine (prefix `/usr/local`) looks in `/usr/local/share/wine`. Copy
  `wine-mono-11.3.0-x86.msi` and `wine-gecko-2.47.4-x86{,_64}.msi` from `/var/cache/wineexplorer/downloads` (or
  `scripts/lab/wexgpo-wine-addons.sh`); `control.exe appwiz.cpl install_mono` then takes 7 s. Without them the system-group
  `wineboot --init` (the launcher's environment cannot carry `WINEDLLOVERRIDES=mscoree=`, by design) opens Mono's
  download dialog and the normal suite's `c2_wineboot_init_with_system_group_writes_machine_root` takes 300 s, the
  end of `start_wineboot`'s wait, instead of seconds. A check that suddenly takes 300 s means a dialog nobody sees.

### Sections of the system tier suites (2026-11-23)

`scripts/test_sysrun_server.sh` (the normal suite, and the lab suite through `test_e1s6_transport.sh`) runs its
checks in named sections (`SEC_TABLE` at the top of the script: name, the sections it needs, the suites it is in,
its group). Before 2026-11-23 the first failed check ended the whole run (b1123a lost most of both suites to one
check at minute 4); now:

- **A failed check ends its section, not the suite.** Each section runs in a subshell. When it fails, the suite
  kills every process of the test accounts and the fixture's helpers, puts back the kernel settings
  (`suid_dumpable`, `leases-enable`), mounts, the account watcher and the R8 case's build-tree files, restores
  from the snapshot taken before the section the machine root's files (hives), `/etc/wineexplorer`, the
  launcher's directory, the local policy stores, the names in system32/syswow64 and the test programs the sections
  replace there, and the users' prefix links, compares everything with the snapshot, starts again what runs
  between sections (session 0, the lab's S6 service, a user's session) and goes on with the next section.
- **Dependants are skipped** with the reason (`needs c5_build: FAIL`).
- **Fatal stays fatal:** the fixture, every setup step between sections (they are what later sections rely on:
  the enforcement switch, the test broker's install, session 0's start, ...) and a restore that does not compare
  equal end the suite: damaged shared state must never give passes. `fatal()` in a section does the same.
- **The summary** (`=== sections ===`, one `SECTION name RESULT (why)` line each) lists every section, skipped and
  not reached included; the last line is `=== sysrun server: N checks passed; sections failed: ... ===` and the exit
  status is 1 when a section failed. `wex-run.sh` shows the failed sections in its stage line.
- **Two runs of the normal suite (2026-11-30):** batch 1167's normal suite took 83 of the 90-minute cap, so it
  runs as two runs, each with its own cap and `SUITE TIME` line: `WEX_NORMAL_PART=1` (`normal.log`: c2 to c7 and the
  s0 group but `s0_xsection`) and `WEX_NORMAL_PART=2` (`normal2.log`: `s0_xsection`, `s0_accounts_chain`, the gp group,
  `dom_logon`, `s0_save`, the own group). Measured on wexgpo2 with every section in run 1 but run 2's: 45 and 18
  minutes, so `s0_xsection` (14 minutes) moved to run 2: about 31 and 32. `SEC_TABLE`'s suites column says which: `n`
  the first run, `2` the second. A run also runs, again, the sections of the other run that its own sections need
  (run 2: `c4_build`, `c5_build`, `s0_base`, `s0_token`, about 80 s). They are computed from `SEC_DEPS`, transitively
  (`sec_partdep`), not listed by hand: a section that joins a run later brings its dependencies with it. `wex-run.sh` runs both in `normal`, `full` and
  `normalsuite` and fails if either fails (so does `wex-batch.sh`); `normal1suite` and `normal2suite` run one.
  Without `WEX_NORMAL_PART` the script runs both in one, as before. `WEX_SUITE_ONLY` works across both: each run
  takes the named sections that are its own and what they need. Keep the runs balanced when sections grow: move a
  section's letter (from 1167's or a later batch's `--- section NAME: PASS (N s)` lines and the checks' `+Ns`).
- **Reruns:** `WEX_SUITE_ONLY=NAME[,NAME...]` takes section names and group names (`c2 reg c3 c4 c5 sd c7 s0 gp
  lab own`) and also runs the sections they need. PARTIAL, never a merge check. Rerun the failed sections of a batch
  this way; the full suite runs on the batch.
- **A test of the restore:** `WEX_SECTION_FORCE_FAIL=NAME[:N|:end][,...]` makes section NAME fail after its Nth check
  (default 1) or after its whole body, so that the restore, the dependants' skips and the later sections can be seen
  on the real fixture. The run fails by design: never set it in a merge run. Rerun this check whenever the snapshot or
  restore code changes (2026-11-23: `WEX_SUITE_ONLY=c4_r8,s0_hive,own_prefix WEX_SECTION_FORCE_FAIL=c4_r8:1,s0_base:end
  wex-run.sh normalsuite`, about 3 minutes; expect c4_r8 and s0_base FAIL with "shared state restored", s0_hive SKIP,
  own_prefix PASS, exit 1). Its first run found a restore that gave the restored folders the snapshot's owner and mode.
- **What a section defines is handed back** to the suite's shell (functions and variables, through a file). After
  a failure only the names that are new are handed back, so the suite's state stays that of the restored snapshot.
  Writing a new section: keep setup that later sections need between sections (outside `if section ...`), put a
  section's own temporary changes inside it, and end it with the state it found (sessions down, files back).
  A section may define its own helpers but must not change a function defined before it (the suite's or an earlier
  section's): every later section would get the changed one. The section fails with "redefines functions defined
  before it"; give the helper a new name (s0_xproc's two-argument `val` broke the gp sections that way).
- **Lab suite (review decision 1):** `WEX_E1S6_LAB=1` runs the lab's sections (`c4_lab`, `r8e2e`, the R8 cases in
  `c4_r8`) and a smoke set of ordinary sections with the lab build, instead of the whole normal suite again: the
  lab build changes the server (registry, token, process, file, fd, named pipe), wexhost, the profile DLLs of both
  ABIs and the broker and consent, so the smoke set is `reg_hku` (HKU profiles through the S13 DLLs, 64 and 32 bit),
  `c3_std` (tokens and the system role), `c4_build` to `c4_frozen` (the broker path, leases), `c4_r8`, `c5_build`,
  `c5_click` (the consent window), `s0_base`, `s0_token`, `s0_hive` (session 0 and the user's hive). Lab flags
  changing ordinary behaviour show there; the rest of the ordinary checks run once, in the normal suite.
  `WEX_LAB_FULL=1` runs every section with the lab build (the lab suite as it was).
- **Measured 2026-11-23** (`wex-run.sh full` on wexbuild, Wine c82a1353, against b1123c on the same Wine): sync 6,
  build 0, T1 2, normal 21 (377 checks, was 23), lab build 0, lab 7 (249 checks in 16 sections, was 25 and 451),
  37 minutes in all (was 57). The slowest normal sections: gp_secpol 132 s, gp_template 82 s, s0_token, gp_list
  62 s; in the lab suite r8e2e 127 s and s0_token 59 s.
- **Readiness instead of sleeps:** `el_up` waits for the WinSta0 holder's `hold=ready` line (at most 60 s) instead of
  a fixed 4 s. The account watcher hold (`watch_hold`) stops `wex-accounts.path`, `.timer` and a running
  `wex-accounts.service`, waits until the sync has ended, and `watch_release` (also on a failure) starts again what
  ran.

## Added 2026-11-05: lessons that cost hours (do not rediscover)

* A guest or distro without the system role gives services the user's filtered token: provisioning recipe and every failure
  it hit are in `docs/GUEST_SYSROLE.md` (scripts in `scripts/lab/guest-sysrole/`). Do that before any installer test.
* The launcher refuses runtimes under a non-root-owned path (use `/opt/...`), the in-tree build symlinks `nls` and `fonts` into the
  source tree, and `setup-machine-root.sh` does not follow a moved runtime (edit `sysrun.conf`, re-link).
* `wexdev build <paths...>` copies only the named files (fast). Without paths it scans every tracked file over `/mnt/d` and
  takes minutes (`WEXDEV_SYNC_TIMEOUT`, default 900 s).
* `test_sysrun_server.sh` correctly refuses an installed `/etc/wineexplorer` or foreign fixture users. Run as root in clean wexbuild or a throwaway VM; never reset/remove VM B's installed role to bypass that check.
* To see why a server request is denied, instrument `wine/server` (the client trace never shows it), rebuild with
  `wexdev build server/...`, and push only `server/wineserver` to the guest runtime; revert with `git checkout` after.
* Compare with the native Windows 11 result with a tiny probe (`scripts/keywrite_dacl.c` is the pattern) before assuming
  Wine's behaviour is right: both the elevated-token theory and the handle-access theory were checked this way.
* Codex runs in a sandbox: it cannot reach WSL, the QEMU guests or `D:/DeepThought/ChromiumLab`. Give it static work only.
* Antigravity's quota is per model: a 429 ("Individual quota reached") on one model does not stop the others; name
  another one with `model` (or `cli-default`) and test with a trivial prompt.
* Scripts that go through `wsl ... bash -c '...'` from PowerShell lose their quotes: put the commands in a script file and run
  `wsl -d <distro> --exec bash /mnt/d/.../script.sh`.
* The lab scripts for the Edge/Chrome work are in `D:/DeepThought/ChromiumLab/guest-sysrole/` (`run-edge-trace.sh`,
  `poll-edge-trace.sh`, `set-debug.sh`, `set-display-env.sh`, `deploy-combase.sh`, `run-probe.sh`); the fixture variants for an
  installed browser are `validate-chrome-installed.py` / `validate-edge-installed.py` in `chromium-installer-20261105/`.
* A test that needs HKLM registration skips on the non-elevated Windows host; the Wine tests should fall back to per-user
  registration (`RegisterTypeLibForUser`) so they can be verified natively without UAC.
* Write C, Python and shell helpers with the Write tool, never `python -c` or heredocs with backslashes: `
` became a real
  newline three times in one session (always `grep` the edited line or build before trusting it).

## Added 2026-11-14: the Safe Mode chain in two commands (test ISO, then stages side by side)

From a commit to a tested ISO, without the session wrappers used before (`D:\WSL\wex-iso\session-scripts`):

1. In wexbuild, as root: `bash /mnt/d/Projects/WineExplorer/installer/tests/build-test-iso.sh REV NAME` builds
   `/mnt/d/WSL/wex-iso/NAME.iso` from commit `REV` of the checkout (any branch; the working tree and its `wine`
   checkout are not used). It needs the build clone `/root/WineExplorer` and configures its `build/wow64` with
   `installer/configure-wine.sh`; a build configured otherwise is deleted first. Wine is
   rebuilt only when `REV`'s wine gitlink or the assembled sources (`src/`, `scripts/assemble.*`) differ from the
   last build's (about 17 minutes saved; `WEX_FORCE_WINE_BUILD=1` to rebuild anyway; `=clean` from nothing: for an image to
   publish, whose packages others can then build bit by bit). The last line is `ISO DONE`.
2. In WSL Debian, as root: `bash /mnt/d/Projects/WineExplorer/installer/tests/run-chain.sh --iso
   /mnt/d/WSL/wex-iso/NAME.iso NAME` installs `NAME-bios` and `NAME-uefi` at once, then runs the stages
   (`defaults startrec wayland classic accounts rundialog`, or the ones named) on both firmwares, three jobs at a
   time (`-j`). Without `--iso` it reuses the installed disks. `WEX_TEST_PROBES=/mnt/d/WSL/wex-iso/probes` adds
   the 32- and 64-bit probes to `defaults`. Results in `/var/tmp/wex-chain/NAME/summary.txt`, one log per job, the
   failure screenshots beside them.

Notes:

* Each VM has 4 GB and 2 CPUs. WSL has 15 GB on the test machine, so `-j 3` is the most that fits; the CPUs are
  not the limit. WSL does not give its page cache back to Windows: on 2026-11-14 the WSL VM held 15.6 GB of the
  machine's 31.7 GB, 8.6 GB of it cache, and Windows had 1.2 GB free. So `vmtest.py` opens the disk with
  `cache=none` (`VMTEST_HOST_CACHE=1` for a file system without O_DIRECT) and gives each VM a virtio balloon with
  free page reporting, and `run-chain.sh` drops the clean cache after each job. By hand:
  `sync; echo 1 > /proc/sys/vm/drop_caches` as root in any WSL distro (they share one kernel). The Vintner Boot session shares the machine and runs its own VMs in the `vbtest` distro: tell it
  before a long run.
* Tests running at once take NBD devices under a lock (`installer/tests/nbd-connect.sh`, `/run/lock/
  wex-test-nbd.lock`), from `nbd0`-`nbd7` (`WEX_NBD_FIRST`, `WEX_NBD_LAST`).
* Times on 2026-11-13/14 with one job at a time: Wine 17 min, ISO 12 min, install 8 min, the stages 79 min (the
  defaults 41 of them, `vfailed` alone 8.5 min per firmware). Side by side the stages take about as long as the
  defaults on one firmware.
* On OVMF the held F8 sometimes misses systemd-boot's menu (the test tries twice); a stage that fails that way
  passes when run again on its own: `run-chain.sh --fws uefi NAME defaults`.

## Added 2026-11-23: the chain's rework (the owner's test efficiency review)

* **One provisioning per firmware.** `run-chain.sh` first makes `NAME-base-bios` and `NAME-base-uefi`
  (`safe-mode.sh` with `WEX_SAFEMODE_BASELINE=make`: the overlay, the test accounts and prefixes, the provisioning
  boot and its checks, then the disk read-only with a record of the inputs), and every stage's overlay is forked
  from it (`WEX_SAFEMODE_BASELINE=use`, with the baseline's UEFI variable store and passwords): two provisioning
  boots per chain instead of twelve. The stages start from the disk the provisioning boot left, so Vintner Boot's
  counts and generation are what they were before (the start blessed, generation 1). Other inputs (Wine tarball,
  probes, the provisioning part of `safe-mode.sh`, the installed disk) are refused: make the baseline again.
  `WEX_CHAIN_BASELINE=0` provisions each overlay itself, as before. A single stage by hand:
  `WEX_SAFEMODE_BASELINE=use safe-mode.sh NAME-base-uefi NAME-mine-uefi PHASE`.
* **The update stage** (since batch 1262). No batch had ever updated an installed machine until 1258's update locked everybody
  out (BXSRV-28). `WEX_CHAIN_UPDATE_FROM=OLD` adds the stage `update` to the chain: OLD's installed disks (`OLD-bios`, `OLD-uefi`, from
  the last shipped image; never written) get the new image's packages with dpkg, twice, each with a restart; then session 0's
  private files, the user's settings and files, elevated programs' locked files, every installed file against the packages, session
  0's service logs, and five logons (automatic, Welcome screen and safe mode on X11, three Wayland sessions). `vm-prune.sh` must keep OLD's disks; if they
  are gone, `run-chain.sh --iso OLD.iso OLD defaults` installs them again. The packages come out of the new image
  (`installer/tests/packages-from-iso.sh`, needs Debian's `dpkg-repack`), because `build-iso.sh` deletes the ones it built. By hand:
  `installer/tests/update-install.sh --help`. OLD is the last shipped image before the one tested. About 20 minutes for each firmware.
* **A failed install or baseline** leaves that firmware out; the other firmware's stages still run, and the chain
  still fails.
* **Readiness from windows, not OCR.** The desktop is up when the X11 session's X server shows the shell's
  screen-sized desktop view and its taskbar (`session-run.py --wait-desktop`, read over the serial console); Notepad, the Run dialog's windows, System Properties, Startup and Recovery and the Safe Mode
  box ("Desktop") by their titles (`--wait-window`, `--gone-window`; `--windows` lists them, for debugging:
  `vmtest.py sh VM wineuser PWFILE 'python3 /usr/local/libexec/wex-tests/session-run.py --user wineuser --windows'`).
  OCR stays for images without `xwininfo`, the loader's and the Advanced Options menus (no X there), and the
  deliberate appearance checks (which tab shows, a dialog's text, colours and sizes by pixel). Screenshots are taken
  as before.
* **Named subresults.** `startrec` and `rundialog` report each check (`PASS startrec/dialog`, `FAIL
  rundialog/folder`, `SKIP startrec/password (needs dialog)`) under the phase in the summary, and a failure no
  longer hides the rest; each has its screenshot `PHASE-NAME-fail.png`. What the phase changes (as root, on the
  stopped disk) and puts back stays fatal. After closing a window the test waits for it to go (bounded) instead of
  fixed sleeps.
* A provisioning boot that does not power off leaves `provision-fail.png` and `provision-journal.txt`.
* `vmtest.py sh` sends nothing until the getty's prompt shows (exit 124 after 30 s): a command typed into the login
  prompt became the user name and left the getty at "Password:", so every later call timed out. Probe the serial
  console with short calls (`echo serial=up`, 20 s) while the machine starts, then make the long one.
* Checked 2026-11-23 on b1123a-uefi: baseline (provisioning boot 40-50 s), then rundialog, classic, lastgood and
  startrec on overlays of it, all subresults passing. In the shell's X11 session the virtual desktop window is
  "Wine Desktop"; the desktop view (screen-sized) and the taskbar are its children, class explorer.exe.
* **Where the probe cannot answer, OCR.** The Wayland session's shell runs without `DISPLAY` (Wine's Wayland
  driver), so no X server sees its windows: the probe prints `probe=unavailable` (exit 3) and the Wayland phases use
  OCR of "Recycle Bin" as before. A structured readiness signal there (from the compositor) is open in the review.
  A serial console that gives no prompt for 60 s, or a probe with no answer (B78: silent after a warm reboot), also
  falls back to OCR for the desktop, and the log says so; later checks that need the console still fail.
* **startrec's own changes after a failure.** It records `$OUT/startrec-restore` before its first change; if it
  fails before putting them back, the main loop restores them on the stopped disk (`startrec_restore`) before the
  /etc comparison, which then shows only the boot's changes. A file the comparison cannot read on the stopped disk
  is reported as "could not read", not as a change (batch b1124a).
* **Traps.** Run the stages with `WEX_TEST_PROBES=/var/tmp/wex-probes` (wex-batch sets it): without it the wayland
  stage fails "no display probe". A failed chain job leaves its guest journal (`*-journal.txt`) and
  `serial-transcript.log` beside its screenshots in the chain's log directory. The classic dialog fills in the last
  user up to ~10 s after it shows; the test waits 30. Base disks: `NAME-base-FW` is read-only (mode 444, with
  `baseline.stamp` and `baseline.source` beside its disk); a stage's overlay `NAME-STAGE-FW` backs onto it,
  all under `VMTEST_DIR` (the chain uses `/var/tmp/vmtest-gpt`). Never write to a base; fork your own overlay
  (`qemu-img create -f qcow2 -F qcow2 -b BASE/disk.qcow2`) under your own `VMTEST_DIR`.

## Added 2026-11-15: quicker builds and a quick path that copies only what changed

Measured on the test machine (WSL wexbuild, 16 CPUs; the numbers are minutes):

* Full test ISO (`build-test-iso.sh`): the image step (`build-iso.sh --clean`) was about 13, now about 8 with two
  options that `build-test-iso.sh` sets: `WEX_LB_CACHE=/root/lb-cache` (live-build's bootstrap and package cache
  lives outside the work directory, so `--clean` does not download the ~900 Debian packages again; the first build
  fills it) and `WEX_FAST_SQUASH=1` (lz4 instead of xz for the root file system; zstd does not work: the WSL
  kernel cannot mount a zstd squashfs, which the layout hook does). `WEX_BUILD_TIMES=1` time-stamps every line of
  the live-build log (`/root/iso-build-NAME.log` in wexbuild) to see which stage is slow; installing the packages
  into the image is the largest part, then the Wine and Vintner packaging before it. Releases keep xz: leave
  `WEX_FAST_SQUASH` unset in `build-iso.sh` itself.
* Quick path (`installer/tests/quick-run.sh REV NAME BASE [--start]`, in WSL Debian as root): no ISO and no
  install. `quick-stage.sh` (run in wexbuild by it) builds Wine incrementally (`build-test-iso.sh` with
  `WEX_STAGE_ONLY=1`: the Wine build is skipped when the commit is the one built last) and stages what the image
  would install (`package-wine.sh` with `WEX_STAGE_DIR` leaves its trees instead of .deb files; the compositor
  is unpacked from its package). `quick-run.sh` makes an overlay of an installed disk (`BASE`, e.g. `b10-bios`;
  `NAME-bios`/`NAME-uefi` from `run-chain.sh`'s install), compares SHA-256 of the staged files with it, and
  streams only the differing ones from wexbuild into the overlay (tar through `wsl.exe`). 2 minutes from a commit
  to a VM ready to start, with Wine already built (about 120 files differ between two nearby Wine commits).
  Not done: package maintainer scripts (enabling units, rewriting configuration), files the new version dropped,
  and packages other than Wine, the session and the compositor (Vintner Boot, Debian's): when the packaging or a
  unit changes, build an ISO. Do not run it while a `build-test-iso.sh` of another commit uses the wexbuild clone.

## Added 2026-11-22: offline component payloads for test images

- `scripts/seed-component-cache.sh IMAGE_ROOT [HOST_CACHE]` copies pinned component payloads from a host-side cache
  (`D:\WSL\wex-iso\component-cache\VERB\FILE`, WSL `/mnt/d/WSL/wex-iso/component-cache`, or
  `WEX_COMPONENT_HOST_CACHE`) into a mounted test image's root-owned `/var/cache/winetricks/VERB/` (directory 0700,
  file 0600), where `cache_pinned_download` in `scripts/wex-components.py` looks first. A run then installs the
  component without downloading it. The backend still checks size and SHA-256 against its pin, and the terms are
  still accepted as usual; only the download is skipped. Today the cache holds `powershell/PowerShell-7.7.0-win-x64.zip`
  (115330228 bytes). After a pin bump, put the new file there and delete the old one.

## Added 2026-11-25: the Edge and components lab (efr)

Used for B107 to B112 (Edge sign-in, the optional components, Gecko, the IE crash). The scripts are local to this
machine, in `D:\WSL\wex-iso` (WSL `/mnt/d/WSL/wex-iso`), not in the repository; read one before running it, since
most have fixed names and paths. `efr-*.sh` run in a WSL distro; `r-*.sh` are bodies that run as root inside a lab
VM through `efr-root.sh`. Out of `wsl ... bash -c '...'` from PowerShell the quotes get lost: always run a file.

Where things are:

- WSL **Debian** runs the QEMU lab VMs (`VMTEST_DIR=/var/tmp/vmtest-gpt`). Run the VM scripts as root
  (`wsl -d Debian -u root --exec bash /mnt/d/WSL/wex-iso/NAME.sh`): as another user `vmtest.py sh` fails with
  `PermissionError` on the VM's `serial.sock`.
- WSL **wexbuild** has the Wine build clone `/root/WineExplorer/wine` and its WoW64 build
  `/root/WineExplorer/build/wow64`. Changed files are copied in from the worktree with `tr -d '\r'` (the Windows
  checkout has CRLF), then only the touched target is made (`make -j12 server/wineserver`, a test exe). The clone's
  HEAD stays the commit the lab image was built from, so a rebuilt file matches the image's server protocol
  (`wine --version` in the VM shows that commit).
- **WinRef-EFR**, a Windows 11 VirtualBox VM, runs the Windows half of a Wine test (clean room: observing only):
  `VBoxManage guestcontrol WinRef-EFR run --username tester --passwordfile D:\WSL\wex-iso\winprobe\efr\winref-password.txt
  --exe C:\probe\X.exe -- ARGS`. VBoxManage passes argv[0] itself: repeating the exe name after `--` makes it the
  first argument (a Wine test then says `test 'ntdll_test64.exe' does not exist`). `efr-zd-copy.sh` copies built
  test exes to `winprobe\efr` for it. Save its state when done.

Lab VMs:

- `efr-comp-setup2.sh NAME` makes `NAME` from the clean image `efr2-bios` (an overlay: never delete `efr2-bios`
  while overlays use it). `efr2-bios`, `efrc4` and the `efrt*` VMs were deleted on 2026-11-25: install an ISO of the
  current pin first (the Safe Mode chain's install step makes `NAME-bios`), then set `BASE` in the script to it. Into the disk it puts this worktree's `wex-components.py`, `session-run.py` and a root
  hook (`efr-helper.service` runs `/tmp/root-cmd.sh` when `/tmp/go-root` appears), then starts the VM visibly
  (`-display gtk` on WSLg, title "QEMU (Debian)", 6 GiB) and waits for the desktop. `wineuser` logs on by itself; its
  password file is `/var/tmp/efrc-vm/password` (empty). `efr-comp-retry.sh NAME GB` grows the disk and installs
  components; `efr-comp-v158.sh` is the clean-image run of the 158 pins (made `efrc4`).
- `[PW=FILE] [WAIT=s] [TO=s] efr-root.sh NAME SCRIPT OUTFILE` runs SCRIPT as root in NAME through the hook and writes
  its output to OUTFILE. Give OUTFILE: `/dev/stdout` fails under `wsl --exec` ("Permission denied").
- `vmtest.py put NAME wineuser PWFILE LOCAL GUESTPATH` copies a file in (checked by SHA-256); a root script then
  moves it into place.
- `vm-list.sh` (running VMs, overlay space), `vm-inventory.sh` (every overlay with its backing file) and
  `efr-cleanup.sh` (deletes named superseded overlays, children first, only when nothing backs onto them and they are
  stopped) keep `/var/tmp/vmtest-gpt` tidy. Never delete an overlay another disk backs onto.

Putting a rebuilt Wine file into a lab VM (B112's server; the same for a DLL):

1. `efr-b108-stage.sh` (wexbuild) prints the clone's commit and protocol version, strips the built `wineserver` into
   `D:\WSL\wex-iso\efr-b108` and prints its SHA-256.
2. `efr-b108-deploy.sh` (Debian root) puts it into `efrc4`, installs it over `/usr/local/bin/wineserver` with one
   backup (`wineserver.pre-b108`), reboots through `systemd-run --on-active=5` (session 0 and the logged-on user
   both restart), and waits for the desktop. The SHA-256 in `r-b108-install.sh` must be the staged file's.
3. `IE=run|32|64 efr-b108-ie.sh` drives the session: Win+R (`vmtest.py key efrc4 meta_l-r`), types the command,
   Enter, waits `HOLD` seconds, saves a screenshot (`efr-b108/ieIE.png`) and runs `r-b108-check.sh` (IE and debugger
   processes, crash lines in `~/.wine-session.log`, `xul.dll` in each IE's maps). `iexplore` from Run opens the
   32-bit IE.

Wine runs without a VM (wexbuild, root):

- Each script re-runs itself in a private mount namespace with its own `/tmp/.X11-unix` and starts `Xvfb :88`, so
  it cannot meet another job's X server (`efr-b108-build.sh` shows the pattern), and uses the build tree's server
  (`WINESERVER=$B/server/wineserver`). Scratch prefixes go under `/root`, not `/tmp` (Wine refuses a prefix whose
  parent is not the user's: "'/tmp' is not owned by you"), and are deleted at the end.
- With Gecko: make the prefix with `WINEDLLOVERRIDES=mscoree=` only. `mscoree,mshtml=` also stops mshtml from
  registering, so `about:` is missing and Gecko never loads, which looks like a pass. The Gecko MSIs are in
  `/var/cache/wineexplorer/downloads`. Check `+loaddll` for `xul.dll` before trusting a result.
- A crash with no backtrace (`winedbg --file`, a piped stdin and `ShowCrashDialog=0` gave none for Gecko): a relay
  trace of only the program's own DLLs (`HKCU\Software\Wine\Debug` `RelayFromInclude`, C runtime calls filtered out)
  shows the last failing call; `efr-gecko-relay.sh` is the example (it found `NtOpenThread() => c0000022`).
- Probes are our own C in `D:\WSL\wex-iso\winprobe\efr`, built with MinGW for both architectures
  (`efr-openthread.sh` builds and runs `openthread.c`: `OpenThread` per access right on the probe's own thread, the
  thread and process descriptors, the token's user, owner and elevation type). Run the same exe in Wine and on
  WinRef-EFR.
- Checks against a baseline: put git's version of the file back, rebuild, run the test, then the fix again
  (`efr-b108-baseline.sh` for `advapi32:security`). As root, `advapi32:security` has 10 failures and the
  `ntdll:file` read-only cases fail with or without a change.
- The machine root as session 0's account (Gecko into the machine root, `r-gecko7.sh`):
  `runuser -u wexsys -- env -i HOME=TMPDIR WINEPREFIX=/var/lib/wineexplorer/machine ... /usr/local/bin/wine`. A
  standard user's Wine refuses that prefix ("no session 0 server is running for it"); use `/home/wineuser/.wine`.
- `timeout` cannot run a shell function ("failed to run command"): put `timeout` inside the function.

**Stopping what a test started (`scripts/wexbuild-root/lib-stop-mine.sh`).** The headless test scripts of `scripts/wexbuild-root`
stop only their own wineserver (by prefix), foot clients and Xvfb (`stop_mine`), and processes of their own prefix that match a
pattern (`kill_mine_matching`), never `pkill -9 -x wineserver` or `pkill Xvfb`: another session's suite on the same machine
uses them (all scripts of the directory were converted; the remaining `pkill` lines are scoped by user, display or app id).

## Added 2026-12-18: The batch harness (one script, one verdict)

`scripts/lab/wex-harness.sh REV TAG [BASE]` runs every check a batch gets before it ships and ends with one line,
`HARNESS PASS TAG ...` or `HARNESS FAILED TAG: N checks` with each failed check above it; its exit status is 0 only for
a pass. It replaces the per-batch scripts that were copied from batch to batch outside the repository. As root in
wexbuild, from the batch's worktree:

    wsl.exe -d wexbuild -u root -- bash /mnt/d/DeepThought/Projects/<worktree>/scripts/lab/wex-harness.sh REV b1244 BASE

REV is the batch head (the worktree's HEAD), BASE the head the batch was built on (the last one shipped). With BASE
the harness reads what the batch changes in both trees and sizes two steps by it; without BASE both run in full.

The report-only watchdog records stalls in `TAG-harness/stall.txt` and `keep-TAG/stall.txt` and adds a verdict NOTE.
It reports no worker after `WEX_HARNESS_STALL_IDLE` seconds (default 600), or no log or worker CPU progress after
`WEX_HARNESS_STALL_QUIET` seconds (default 7200); neither condition kills the run.

**Before the run (Windows side).** A worktree made with `git worktree add` has an empty `wine` folder. Give it the
pinned commit: `git -C <main checkout>\wine worktree add --detach <worktree>\wine <pin>`. `wex-batch.sh` refuses a
worktree whose `wine` folder is not at the pin (before 2026-12-18 the suite's sync failed at once and the image part
ran on for an hour).

**Steps** (`WEX_HARNESS_STEPS="mode0 mode1 static modules appsvc bint x11fx wexcomp desk"`, default all; a run of some
steps says PARTIAL and is the way to rerun what failed):

| Step | What | Sized by |
|---|---|---|
| `mode0` | `wex-batch.sh`, composition off (the product default): full suite, whole chain on both firmwares | `WEX_HARNESS_M0_STAGES`, `WEX_HARNESS_M0_FWS` |
| `mode1` | composition on: reduced (the drawing sections and stages, UEFI, on mode0's build) or full (as mode0) | `WEX_HARNESS_MODE1=auto\|reduced\|full\|off` |
| `static` | the python unittest files that need no build, `test_pipefail_check` among them (no `cmd \| grep -q`, `head -1` and the like where a script has pipefail and looks at the status: `scripts/pipefail_check.py`, which says what to write instead); `test_b3_machine_root.sh` (setup's permission pass) | the lists in the script |
| `modules` | Wine tests on the batch build, both architectures, against the baseline file | `WEX_HARNESS_MODTESTS=auto\|all`, `WEX_HARNESS_JOBS` |
| `appsvc` | app-service fixtures: broker, client, packaged, wexappx, XAML; package updates that are staged or cut off at each step (`tests/uwp/staged`, about 2 min; it builds a `wexappx` of its own that stops there, outside the build tree); the U1.1 fixture (`tests/uwp/u1_1/run-fixture.sh`, about 90 s) from `/root/u11-fx`, the unpacked tar of `make-fixture.ps1` on the host: made again after a change of `view.cpp`, `plm.cpp` or the launcher, else the step fails with "did not run" | |
| `bint` | the Wayland frame rounding sweep (BINT-7) and its regression check; `x11-shell-kill.sh`: the shell, and programs with the front, killed in the X11 session: same wineserver, a window in front that takes keys (BINT-57). Log `x11-shell-kill.log`, last line `PASS x11 shell-kill`. `x11-fullscreen-shape.sh` (`W`, `OUT`, `WINEPREFIX`; about a minute): a borderless full-screen window is seen whole (GDI, OpenGL, Direct3D 11, Vulkan), a layered window keeps its shape while it grows, a region and a color key stay through a resize (BINT-73), last line `PASS x11 fullscreen shape`. `x11-fullscreen-taskbar.sh ROW=mode`: the taskbar stays below a full-screen program that changes the display mode (BINT-37, BINT-60). Log `x11-taskbar-mode.log`, last line `PASS x11 full-screen taskbar mode (5 of 5)`. `x11-shell-gone.sh`: programs run on and get their windows back when the shell is killed and started again, with and without `WINE_X11_RETAIN_DESKTOP` (BINT-63; `COMPOSITION=1`, `WAYS=0 SAME_ID=1`), last line `PASS x11 shell-gone`. `x11-alttab-icons.sh`: Alt+Tab shows a different picture for every program, last line `PASS x11 alttab-icons`. `x11-work-area.sh`, also with `ELEVATION=1`: a maximized window ends at the taskbar (BINT-74), last line `PASS x11 work area`. `x11-menu-glass.sh` (log `x11-menuglass.log`): menu bar, scroll bars and clock under Aero, last line `PASS x11 menu-glass`. `x11-thumbnails.sh` (log `x11-thumbs.log`): live thumbnails with the default style and Aero, last line `PASS x11 thumbnails`. `x11-two-monitors.sh` (log `x11-two.log`): BINT-65, needs xserver-xorg-core and xserver-xorg-video-dummy, last line `PASS x11 two monitors`. `scripts/folder-options-check.sh` (log `x11-folderopt.log`): Folder Options through its dialog, last line `PASS folder-options-check`. `x11-desktop-click.sh` (log `x11-deskclick.log`): the desktop's icons with single click, and what its menu deletes, last line `PASS x11 desktop click`. `x11-desktop-drag.sh` (log `x11-deskdrag.log`, 4 minutes): files dragged between a folder window, the desktop and another program (OS-201), last line `PASS x11 desktop drag`; by hand also with `WAYLAND=1` (needs BINT-79's cure) and `BITS=32`. `x11-remade-focus.sh` (log `x11-remade.log`): a window whose X window is made again keeps the keyboard (BINT-76), last line `PASS x11 remade-focus`. `x11-remade-order.sh` (log `x11-order.log`): and does not go below the desktop; mouse and cursor through the holes of windows (BINT-77), last line `PASS x11 remade-order` | |
| `x11fx` | the X11 composer's pixels against `/root/x11fx-golden`, 0 pixels of difference | `WEX_X11FX_BLESS=1` |
| `wexcomp` | wexcomp's own tests at the commit REV pins, then the placement cases on that compositor, `CASE=shell-kill` (log `pc-shell-kill.log`) and `CASE=fs-monitor` with one and two outputs (`pc-fs-monitor-mode.log`, `pc-fs-monitor-move.log`) and `CASE=fs-output` (`pc-fs-output.log`: a full-screen window is on its own monitor, also when it moves before its first picture) and `CASE=max-monitor` twice (a window maximized on the second monitor, right at 150% and left at 100%) and `CASE=unplug-windows` in three states (`pc-unplug-*.log`) among them; `wayland-thumbnails.sh` (COMP, W; log `thumbs.log`): x11-thumbnails' window in the Wayland session at 100% and 150%, and the first Alt+Tab, about 2 minutes, last line `PASS wayland thumbnails` | |
| `desk` | the tests of the desktop with real windows that `test-map.txt` declares, three at a time, each in a network namespace of its own (`scripts/lab/desk-tests.sh`): "batch" always, "files" when a changed path calls for them, "full" every few batches. A tool that is not installed is a SKIP, named in the verdict; a script that is not in the tree is a failure. Logs `TAG-harness/desk.log` and `desk/` | `WEX_HARNESS_DESK=all` or `WEX_HARNESS_MODE1=full`: all; `WEX_DESK_JOBS`; `WEX_HARNESS_COMP` |

**Composition on (`mode1`), owner's decision 2026-12-18.** Composition is off by default, so the full run is mode0's.
`auto` runs mode1 reduced only when every path the batch changes is on a short list of paths that cannot change what
is drawn (`NONGFX_WINE` and `NONGFX_WE` in the script: the server's registry, token and process code, services,
the security and installer modules, the policy and elevation programs, docs and tests); any other path, a new wexcomp
pin, or no BASE gives the full run (review, 2026-12-19: a list of graphics paths always missed some). Reduced: the
sections `c4_dwm`, `c4_dwm_popup`,
`c4_dwm_menu`, `c4_dwm_restart`, `c4_wex_protocol` and the groups `c5` and `sd` (`WEX_HARNESS_M1_SECTIONS`), and the
stages wayland, classic, rundialog, popups, shellrestart, uwpxaml and waylandrestart on UEFI
(`WEX_HARNESS_M1_STAGES`). Run it full every few batches as well (`WEX_HARNESS_MODE1=full`). When composition becomes
the default the two modes change places.

**Wine tests that skip themselves.** The harness also writes down how many tests ran (`/var/tmp/wex-batch/module-counts.txt`)
and fails a test that ran fewer than three quarters of the last batch's: a test in a folder it cannot write skips its
comctl32 version 6 half, say, and has no failures then. When fewer are meant: `WEX_HARNESS_FEWER_OK="MODULE:TEST ..."`. In a
run by hand compare the number of tests as well, not only the failures.

**Wine tests and their baseline.** `scripts/lab/module-test-baseline.txt` has one row per test: the failures it is
known to have on wexbuild at each architecture, and flags (`core`: every batch; `serial`: never beside another test;
`user`: as wextest; `inter`: interactive). `auto` runs the core rows and the rows of modules the batch changes, and
every row when the batch changes a module nearly every test loads (`WIDE_WINE`: the server, loader, nls, headers,
libs, tools, the build files, wineboot, services, ntdll, win32u, kernelbase, kernel32, combase, ole32, oleaut32,
rpcrt4, advapi32, sechost, ucrtbase, msvcrt, user32). Tests run four at once, the serial ones alone afterwards.

A test whose count differs from its row runs once more alone, and both logs are kept. The difference is forgiven as
flaky (a NOTE, and a line in `/var/tmp/wex-batch/flaky-history.txt`) only when all of these hold: the rerun has the
baseline's count, the batch run ended with a summary (no crash, no timeout), the batch does not change that module,
and the test was not flaky in either of the last two batches. Anything else fails the batch: a regression that fails
half the time would otherwise pass three batches in four. A module the batch changes that has Wine tests but no row
fails the batch until its row is added with the count it has. A count changes only in the commit that changes it.

Counts miss a swap: one known failure fixed and a new one added leave the number as it was. For the rows with known
failures (user32:msg 188, dxgi 67 and the like) comparing the set of failing `file.c:line` messages would catch that;
not done yet.

**What the suites read.** `wex-run.sh` copies the worktree for the suites and gives the copy the file modes git
records. The worktree is on a Windows drive, where every file looks executable, so a script that is 644 in git ran
here and nowhere else (B221's `personalize-prefix.sh`, 2026-12-18). `wex-run.sh` also moves the logs of the run before
into `/var/tmp/wex-run/prev` at its start, so a run that ends before a suite starts leaves no older run's results.

**Evidence.** Logs are `/var/tmp/wex-batch/TAG*`; what a failed or flaky check left is copied to
`/var/tmp/wex-batch/keep-TAG`, which `vm-prune.sh` leaves alone. x11fx compares with `/root/x11fx-golden`, made by
hand from a shipped batch's picture (the first: batch 1243's, which matched 1242's to the pixel); a run never makes
it by itself, and without it the step fails. It changes only with `WEX_X11FX_BLESS=1`, after a deliberate change to
what the composer draws, and is only as good as the run it came from. The static tests run from a copy of `scripts`
with git's modes, as the suites do.
